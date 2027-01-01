#version 460
#extension GL_GOOGLE_include_directive : require
#ifdef VF_MOBILE
#extension GL_EXT_demote_to_helper_invocation : require
#define discard demote
#define VF_MICRO_CHEAP_LIGHT 1
#endif
// A binary glTF model's surface (glb_mesh.vert). Writes the G-buffer the other
// micro paths write (hdr / gpos / gnorm, hit type 2) and is lit by the same
// model; colour and normal come from the file.

#include "micro_shade.glsl"
#include "glb_lids.glsl"
#include "glb_eye.glsl"
#include "hair_strands.glsl"

layout(early_fragment_tests) in;

// the world's own surface, from before any mesh drew (see micro_mesh.frag)
layout(set = 0, binding = 41, rgba16f) uniform readonly highp image2D uSceneGPos;

// The model's own material textures (set 1, bound per world at draw time):
// base colour (sRGB) and tangent-space normal (linear). Untextured models
// bind a 1x1 white / flat-normal dummy, so the multiplies below are identity.
layout(set = 1, binding = 0) uniform sampler2D uAlbedo;
layout(set = 1, binding = 1) uniform sampler2D uNormal;
// G = roughness; A > 0.5 marks a real map (the dummy has A = 0).
layout(set = 1, binding = 2) uniform sampler2D uOrm;
// The studio's reference picture (set 2; the 1x1 black dummy when none).
layout(set = 2, binding = 0) uniform sampler2D uRef;
// The figures' own sun shadows, one tile each side by side (MicroSvoPass, kOwnShadowTile).
layout(set = 2, binding = 1) uniform sampler2D uOwnShadow;
// What the mirror in view shows (record_mirror.cpp): the room drawn from the eye's image
// behind the glass, so that the pixel to read is this one with left and right swapped.
layout(set = 2, binding = 2) uniform sampler2D uMirror;
// Her face's table (glb_mesh.vert)
layout(std430, set = 0, binding = 15) readonly buffer FaceTable { vec4 uFace[]; };
layout(std430, set = 0, binding = 15) readonly buffer FaceBits { uvec4 uFaceBits[]; }; // the same, as bits
const int kFaceRows = 16; // MicroSvoPass::kFaceRows

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec4 vColor;
layout(location = 3) in float vAo;
layout(location = 4) in vec2 vUV;
layout(location = 5) in vec4 vTangent; // xyz tangent, w = handedness sign
layout(location = 6) in float vSkin;    // 0..1: skin, shaded as skin
layout(location = 7) in vec3 vRefH;     // homogeneous reference picture coords
layout(location = 8) in float vFold;    // the smile's folds: log of the skin's shade
layout(location = 9) in float vFlameWide; // a flame's half width (0: a torch's)
layout(location = 10) in vec3 vHemi; // light from above, for one lying down: world up, its length the strength (0: none)
layout(location = 11) flat in vec4 vShadow;     // own shadow tile: centre (world), half size
layout(location = 12) flat in float vShadowTile; // its place in uOwnShadow; -1: none
layout(location = 13) in float vShell; // 1: a hair shell (hair_edge.comp frays its edge)
layout(location = 14) in vec3 vRest;   // her rest-pose place (m)
layout(location = 15) in vec3 vBefore; // from here to where it was one frame ago (m)
// for taa_resolve.comp: from a mesh's surface to where it was one frame ago (m); w = 1
layout(set = 0, binding = 42, rgba16f) uniform writeonly highp image2D uOutMotion;

// SKIN UP CLOSE: the painted texture is about a millimetre a texel, too coarse
// for a face at arm's length. Pores (dark specks about 0.7 mm apart) and a fine
// unevenness are added in her rest frame, so they ride with her; returns the
// albedo's factor and bends n. Faded in from 1.6 m to 0.6 m, and out where a
// pore is smaller than a pixel (it would only shimmer).
float flameNoise(vec3 q); // (below: soft value noise)

float skinPores(vec3 r)
{
    // a speck where the cell's random point lies near: cheap cellular noise
    const vec3 c = floor(r), f = fract(r);
    float best = 1.0;
    for (int k = 0; k < 8; ++k) {
        const vec3 o = vec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        const vec3 h = fract(sin(vec3(dot(c + o, vec3(127.1, 311.7, 74.7)),
                                      dot(c + o, vec3(269.5, 183.3, 246.1)),
                                      dot(c + o, vec3(113.5, 271.9, 124.6)))) * 43758.5453);
        best = min(best, length(o + h - f));
    }
    return 1.0 - smoothstep(0.16, 0.40, best);
}

float skinDetail(vec3 rest, float camDist, inout vec3 n)
{
    const float nearK = 1.0 - smoothstep(0.6, 1.6, camDist);
    if (nearK <= 0.0)
        return 1.0;
    const vec3 q = rest * 1400.0;                       // ~0.7 mm cells
    const float aa = 1.0 - smoothstep(0.35, 0.9, length(fwidth(q)));
    const float k = nearK * aa;
    if (k <= 0.0)
        return 1.0;
    const float pore = skinPores(q);
    const float grain = flameNoise(q * 0.45) - 0.5;     // the skin's fine unevenness
    // the surface dips at a pore: bend the normal by the pores' slope
    const vec3 e = vec3(0.35, 0.0, 0.0);
    const vec3 g = vec3(skinPores(q + e.xyy) - pore, skinPores(q + e.yxy) - pore, skinPores(q + e.yyx) - pore);
    n = normalize(n - 0.30 * k * (g - n * dot(n, g)));
    return 1.0 - k * (0.22 * pore - 0.14 * grain);
}

// How much sun the figure's own body lets through to p: her hair on her face,
// her head on her neck and chest. A little off the surface and a little nearer
// the sun than the depth it is tested against, so a surface does not shade itself;
// a soft edge, as light reaching round a strand makes it, on skin and cloth alike.
float ownShadow(vec3 p, vec3 n)
{
    const int stride = 6; // texels between the samples: an edge of about 2 cm
    vec3 sr, su, sf;
    ownShadowFrame(kSunDir, sr, su, sf);
    const float he = max(vShadow.w, 1e-3);
    const vec3 q = (p + n * 0.005 - vShadow.xyz) / he;
    const vec2 uv = vec2(dot(q, sr), dot(q, su));
    if (abs(uv.x) > 0.995 || abs(uv.y) > 0.995)
        return 1.0;
    // (less, and the tile's texels shade a slanting cheek in steps: a grid of lines)
    const float d = 0.5 + 0.5 * dot(q, sf) - 0.010 / (2.0 * he);
    // a 4 x 4 grid `stride` texels apart, its outer row weighted by where p falls
    // between grid points: the edge moves smoothly instead of in steps
    const vec2 g = (uv * 0.5 + 0.5) * kOwnShadowTile / float(stride);
    const ivec2 c = ivec2(floor(g));
    const vec2 fr = g - vec2(c);
    const int x0 = int(vShadowTile + 0.5) * int(kOwnShadowTile);
    const int top = int(kOwnShadowTile) - 1;
    float lit = 0.0;
    for (int j = -1; j <= 2; ++j) {
        const float wy = j == -1 ? 1.0 - fr.y : j == 2 ? fr.y : 1.0;
        for (int i = -1; i <= 2; ++i) {
            const float wx = i == -1 ? 1.0 - fr.x : i == 2 ? fr.x : 1.0;
            const ivec2 t = clamp(stride * (c + ivec2(i, j)), ivec2(0), ivec2(top));
            lit += wx * wy * (texelFetch(uOwnShadow, ivec2(x0 + t.x, t.y), 0).r >= d ? 1.0 : 0.0);
        }
    }
    return lit / 9.0; // (each row's weights sum to 3)
}

// A small fire: soft noise drawn upwards through a tapering body of flame,
// marched along the view ray. rgb = its light, a = how much of what lies behind
// it hides.
float flameNoise(vec3 q)
{
    const vec3 i = floor(q), f = fract(q), u = f * f * (3.0 - 2.0 * f);
    float s = 0.0;
    for (int k = 0; k < 8; ++k) {
        const vec3 c = vec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        const vec3 w3 = mix(1.0 - u, u, c);
        s += fract(sin(dot(i + c, vec3(127.1, 311.7, 74.7))) * 43758.5453) * w3.x * w3.y * w3.z;
    }
    return s;
}

vec4 flameAlong(vec3 ro, vec3 rd, vec3 foot, float height, float halfWide, float t)
{
    const float wide = halfWide > 0.0 ? halfWide : 0.19 * height;
    // a broad fire burns in several tongues, a torch in one
    const float many = smoothstep(0.22, 0.45, wide / height);
    const vec3 mid = foot + vec3(0.0, 0.5 * height, 0.0);
    const float near = dot(mid - ro, rd);
    const float reach = 0.5 * height;
    const int kSteps = 26;
    vec3 light = vec3(0.0);
    float through = 1.0;
    for (int k = 0; k < kSteps; ++k) {
        const vec3 q = ro + rd * (near + reach * (2.0 * (float(k) + 0.5) / float(kSteps) - 1.0)) - foot;
        const float y = q.y / height;
        if (y < -0.12 || y > 1.0)
            continue;
        // it licks sideways, more the higher it is
        const vec2 bend = vec2(flameNoise(vec3(q.y * 9.0 - t * 2.1, 3.7, t * 0.9)) - 0.5,
                               flameNoise(vec3(q.y * 9.0 - t * 2.1, 8.3, t * 0.9)) - 0.5) *
                          wide * 1.6 * y;
        float r = length(q.xz - bend);
        if (many > 0.0) // between the tongues it reaches less high
            r /= mix(1.0, 0.45 + 0.95 * flameNoise(vec3(atan(q.z, q.x) * 1.9, q.y * 3.0 - t * 1.6, 5.1)), many * smoothstep(0.05, 0.4, y));
        // a torch's flame swells above the cloth; a fire's is broadest at its foot
        const float body = wide * mix((0.66 + 0.95 * y) * pow(clamp(1.0 - y, 0.0, 1.0), 0.85),
                                      1.05 * pow(clamp(1.0 - y, 0.0, 1.0), 1.35), many);
        const float n = flameNoise(vec3(q.xz * 62.0, q.y * 26.0 - t * 6.5)) * 0.65 +
                        flameNoise(vec3(q.xz * 130.0, q.y * 55.0 - t * 11.0)) * 0.35;
        // a fire's tongues thin out before the top and the sides of the hull they burn
        // in (fire_flame.py: 1.6 times as wide): at its end they looked cut off
        const float hull = 1.6 * wide * (1.0 - 0.45 * pow(clamp(y, 0.0, 1.0), 1.4));
        const float room = mix(1.0, (1.0 - smoothstep(0.50, 0.92, y)) *
                                    (1.0 - smoothstep(0.62, 0.95, length(q.xz) / hull)), many);
        // it starts in tongues on the charred cloth, not at a line
        const float d = clamp((body - r) / wide + (n - 0.46) * (0.35 + 1.7 * y) * room - 0.45 * (1.0 - room), 0.0, 1.0) *
                        mix(smoothstep(0.02, 0.22, y + (n - 0.5) * 0.26), 1.0, many);
        if (d <= 0.0)
            continue;
        const float hot = clamp(d * 1.7 * (1.15 - 0.75 * y), 0.0, 1.0);
        const vec3 c = mix(vec3(1.0, 0.16, 0.02), vec3(1.0, 0.62, 0.16), hot) +
                       vec3(0.25, 0.32, 0.25) * hot * hot;
        const float a = 1.0 - exp(-d * 34.0 * (2.0 * reach / float(kSteps)) / wide * 0.30);
        light += through * a * c * (1.1 + 2.9 * hot);
        through *= 1.0 - a;
    }
    return vec4(light, 1.0 - through);
}

// A wood fire (a flame with a hull of its own: fire_flame.py): tongues that rise from
// the embers, lean together, tear off at the top and are gone, marched only as far as
// `solid`, the distance of what stands in or behind it, so logs and a pot stand in the
// flames. rgb = its light, a = how much of what lies behind it hides.
vec4 fireAlong(vec3 ro, vec3 rd, vec3 foot, float height, float wide, float t, float solid)
{
    const vec3 mid = foot + vec3(0.0, 0.5 * height, 0.0);
    const float near = dot(mid - ro, rd);
    const float reach = 0.5 * length(vec2(height, 2.4 * wide));
    const float from = max(near - reach, 0.0), to = min(near + reach, solid);
    if (to <= from)
        return vec4(0.0);
    const int kSteps = 64, kTongues = 7;
    const float dt = 2.0 * reach / float(kSteps);
    // a different start for every pixel hides the steps
    const float first = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec4 tongue[kTongues]; // where it stands (x, z), how high it reaches now, how broad it is
    for (int k = 0; k < kTongues; ++k) {
        const float a = float(k) * 2.399 + 0.4;
        const float r = wide * 0.62 * sqrt((float(k) + 0.3) / float(kTongues));
        const float life = flameNoise(vec3(t * (0.9 + 0.13 * float(k)), float(k) * 7.1, 1.7));
        const float high = height * mix(0.95, 0.55, r / wide) * (0.40 + 0.85 * life);
        tongue[k] = vec4(r * cos(a) + 0.08 * wide * sin(t * 1.3 + float(k)),
                         r * sin(a) + 0.08 * wide * cos(t * 1.1 + 2.0 * float(k)),
                         high, wide * (0.34 + 0.16 * fract(float(k) * 0.618)));
    }
    vec3 light = vec3(0.0);
    float through = 1.0;
    for (int i = 0; i < kSteps; ++i) {
        const float at = from + dt * (float(i) + first);
        if (at > to || through < 0.05)
            break;
        vec3 q = ro + rd * at - foot;
        const float y = q.y;
        if (y < -0.04 * height || y > height)
            continue;
        const float up = clamp(y / height, 0.0, 1.0);
        // the hot air rolls: the whole of it sways, its edges curl, both upwards with it
        const float s = 1.0 / wide;
        const vec2 sway = vec2(flameNoise(vec3(y * 2.6 * s - t * 3.0, 3.7, t * 0.7)),
                               flameNoise(vec3(y * 2.6 * s - t * 3.0, 8.3, t * 0.7))) - 0.5;
        const vec2 curl = vec2(flameNoise(vec3(q.x * 5.0 * s, y * 3.2 * s - t * 5.2, q.z * 5.0 * s)),
                               flameNoise(vec3(q.z * 5.0 * s + 9.0, y * 3.2 * s - t * 5.2, q.x * 5.0 * s))) - 0.5;
        const vec2 xz = q.xz + (sway * 0.75 * up + curl * (0.10 + 0.62 * up)) * wide;
        float body = 0.0, heat = 0.0;
        for (int k = 0; k < kTongues; ++k) {
            const float h = y / tongue[k].z;
            if (h > 1.0)
                continue;
            // broad over the wood, drawn out to a tip; the draught pulls them to the middle
            const float w = tongue[k].w * (0.55 + 1.1 * h) * pow(1.0 - max(h, 0.0), 0.9);
            const float r = length(xz - tongue[k].xy * (1.0 - 0.75 * smoothstep(0.0, 0.9, up)));
            const float in_ = clamp(1.0 - r / max(w, 1e-3), 0.0, 1.0);
            body = max(body, in_);
            heat += in_ * (1.0 - 0.55 * h);
        }
        // licks: long streaks that rise faster than the body and eat holes into it
        const float lick = flameNoise(vec3(xz * 9.0 * s, y * 2.6 * s - t * 6.4)) * 0.62 +
                           flameNoise(vec3(xz * 21.0 * s, y * 6.0 * s - t * 9.5)) * 0.38;
        float d = clamp(body * 1.55 - (1.0 - lick) * (0.55 + 0.75 * up), 0.0, 1.0);
        d *= smoothstep(-0.04, 0.06, y / height) * (1.0 - smoothstep(0.80, 0.98, up)) *
             (1.0 - smoothstep(1.35, 1.58, length(q.xz) * s));
        if (d <= 0.0)
            continue;
        // burning soot: yellow where it is thick and low, orange, then a dark red at the tips
        const float hot = clamp(d * (0.55 + 0.65 * heat) * (1.18 - 0.85 * up), 0.0, 1.0);
        vec3 c = mix(vec3(0.85, 0.095, 0.008), vec3(1.0, 0.33, 0.045), smoothstep(0.05, 0.42, hot));
        c = mix(c, vec3(1.0, 0.63, 0.20), smoothstep(0.42, 0.95, hot));
        const float a = 1.0 - exp(-d * 5.2 * dt / wide);
        light += through * a * c * (0.55 + 3.1 * hot * hot);
        through *= 1.0 - 0.85 * a;
    }
    // sparks, each on a winding way up
    for (int k = 0; k < 9; ++k) {
        const float every = 1.5 + 0.37 * float(k), n = t / every + float(k) * 0.619;
        const float age = fract(n), who = floor(n) * 17.0 + float(k);
        const float a = 6.2832 * fract(sin(who * 12.9898) * 43758.5453);
        const float rise = age * (0.55 + 0.45 * fract(who * 0.37));
        const vec3 p = foot + vec3((0.35 + 0.5 * age) * wide * cos(a) + 0.10 * wide * sin(t * 5.0 + who),
                                   height * (0.12 + 0.86 * rise),
                                   (0.35 + 0.5 * age) * wide * sin(a) + 0.10 * wide * cos(t * 4.3 + who));
        const float far = dot(p - ro, rd);
        if (far <= 0.0 || far > solid)
            continue;
        const float off = length(ro + rd * far - p) / max(0.0022, far * 0.0011);
        light += vec3(1.0, 0.36, 0.06) * 5.0 * exp(-off * off) * (1.0 - age) * smoothstep(0.0, 0.08, age);
    }
    return vec4(light, 1.0 - through);
}

// What lies in the fire glows where it is hottest: under the logs and in the cracks
// of the coals, breathing with the draught. `p`: the solid thing's place.
vec3 embers(vec3 p, vec3 foot, float wide, float t)
{
    const vec3 q = p - foot;
    const float r = length(q.xz) / wide, y = q.y / wide;
    if (r > 1.5 || y < -0.5 || y > 1.1)
        return vec3(0.0);
    const float heat = (1.0 - smoothstep(0.25, 1.35, r)) * (1.0 - smoothstep(-0.05, 0.85, y));
    // turned out of the axes and bent, or the noise's own grid shows on the flat ash
    const mat3 turn = mat3(0.36, 0.48, -0.80, -0.80, 0.60, 0.00, 0.48, 0.64, 0.60);
    vec3 w = turn * p;
    w += 0.022 * (vec3(flameNoise(w * 23.0), flameNoise(w * 23.0 + 7.0), flameNoise(w * 23.0 + 13.0)) - 0.5);
    const float coal = flameNoise(w * 31.0) * 0.6 + flameNoise(turn * w * 71.0) * 0.4;
    const float crack = 1.0 - abs(2.0 * flameNoise(turn * w * 44.0 + 5.0) - 1.0);
    const float draught = 0.70 + 0.55 * flameNoise(vec3(q.xz * 7.0, t * 0.9));
    const float g = heat * draught * (smoothstep(0.42, 0.78, coal + 0.35 * heat - 0.12) * 0.75 + 0.55 * pow(crack, 5.0));
    return mix(vec3(0.95, 0.085, 0.006), vec3(1.0, 0.40, 0.07), clamp(g * 1.1, 0.0, 1.0)) * g * 2.6;
}

#include "jelly.glsl"
// A chimney's smoke: soft noise rising through a plume that widens and drifts
// downwind as it climbs and thins to nothing at the hull's top. `wide` is the
// hull's half width over 1.6, as for a flame. Returns its opacity.
float smokeAlong(vec3 ro, vec3 rd, vec3 foot, float height, float wide, float t, float solid)
{
    const vec2 drift = vec2(0.8, 0.6);
    const vec3 mid = foot + vec3(0.0, 0.5 * height, 0.0);
    const float near = dot(mid - ro, rd);
    const float reach = 0.5 * height + 1.6 * wide;
    // slender: the smoke of an open fire, or steam. It has no mouth to come out of but
    // gathers over the flames, and one looks through it
    const float open_ = smoothstep(4.0, 5.0, height / wide);
    const int kSteps = 28;
    const float dt = 2.0 * reach / float(kSteps);
    float through = 1.0;
    for (int k = 0; k < kSteps; ++k) {
        const float at = near + reach * (2.0 * (float(k) + 0.5) / float(kSteps) - 1.0);
        if (at > solid)
            break;
        const vec3 q = ro + rd * at - foot;
        const float y = q.y / height;
        if (y < 0.0 || y > 1.0)
            continue;
        const vec2 wobble = vec2(flameNoise(vec3(q.y * 1.3 - t * 0.35, 2.1, t * 0.2)) - 0.5,
                                 flameNoise(vec3(q.y * 1.3 - t * 0.35, 7.9, t * 0.2)) - 0.5);
        const vec2 centre = drift * wide * 0.55 * pow(y, 1.6) + wobble * wide * 0.25 * y;
        const float radius = wide * (mix(0.24, 0.34, open_) + 0.50 * y);
        const float r = length(q.xz - centre);
        if (r > radius)
            continue;
        const float n = flameNoise(vec3(q.xz * 3.0, q.y * 2.2 - t * 0.55)) * 0.6 +
                        flameNoise(q * 7.0 - vec3(0.0, t * 1.1, 0.0)) * 0.4;
        const float core = 1.0 - r / radius;
        // dense at the mouth, torn into wisps and thinning as it climbs
        const float d = core * mix(1.0, clamp(n * 1.8 - 0.35, 0.0, 1.0), smoothstep(0.0, 0.35, y)) *
                        pow(1.0 - y, 1.1) * mix(1.0, smoothstep(0.0, 0.30, y), open_);
        through *= exp(-d * mix(16.0, 30.0, open_) * dt);
    }
    return 1.0 - through;
}

// Her upper lid as it comes down. The skin painted round the open eye has nothing to show
// for what slides out from under the fold: stretched over it, it drew the lashes out into
// long lines and pulled the fold into waves. The picture of her closed eyes has that skin,
// and it goes down with the lid's edge; its lashes lie before what is under the edge.
// `fine`: metres of her rest pose per pixel; `ball`: this is the eyeball.
vec3 lidPaint(vec3 paint, int w, float fine, bool ball)
{
    const float lid = uFace[w * kFaceRows + 0].w;
    const vec3 eyeL = uFace[w * kFaceRows + 2].xyz, eyeR = uFace[w * kFaceRows + 3].xyz;
    // (shut for good, a patch with that picture stands before the eye: glb_mesh.vert)
    if (lid > 0.995 || lid < 0.125 || uFace[w * kFaceRows + 11].y == 0.0)
        return paint;
    const bool left = distance(vRest, eyeL) < distance(vRest, eyeR);
    const float mm = distance(eyeL, eyeR) / 67.0;
    const vec3 d = (vRest - (left ? eyeL : eyeR)) / mm;
    if (dot(d, d) > 25.0 * 25.0 || d.z < 0.0)
        return paint;
    const vec4 at = uFace[w * kFaceRows + (left ? 11 : 12)]; // u = x + y * l, v = z + w * y
    const float l = dot(d, normalize(eyeR - eyeL)), i = left ? l : -l, y = d.y;
    const float shut = lidShut(lid);
    const float line = lidLine(i, shut), fold = lidFold(i), drawn = lidLashLine(i);
    const float lod = log2(max(fine / mm * abs(at.y) * float(textureSize(uAlbedo, 0).x), 1e-3)) - 0.7;
    const float under = smoothstep(0.15, -0.15, y - line); // below the lid's edge
    if (!ball) {
        const float k = min((fold - drawn) / max(fold - line, 1.0), 1.0);
        // (in the shade of the fold it is as dark and cool as round the open eye)
        const vec3 skin = textureLod(uAlbedo, vec2(at.x + at.y * l, at.z + at.w * (drawn + (y - line) * k)), lod).rgb *
                          mix(vec3(0.515, 0.595, 0.70), vec3(1.0), smoothstep(0.3, 1.0, shut));
        // the open eye's own lashes stay on the edge, shorter the further they lean forward
        const float lash = 5.5 - 3.2 * smoothstep(0.0, 0.6, shut);
        const float own = (1.0 - smoothstep(0.4 * lash, lash, y - line)) * (1.0 - smoothstep(0.5, 1.0, shut));
        const float side = smoothstep(-19.0, -12.5, i) * smoothstep(18.0, 13.5, i);
        float on = side * (1.0 - under) * (1.0 - smoothstep(-0.9, 0.1, y - fold)) * (1.0 - own) *
                   smoothstep(0.03, 0.3, shut);
        // and the corner by the nose closes with it
        on = max(on, smoothstep(8.0, 11.5, i) * smoothstep(15.5, 12.0, i) * smoothstep(0.2, 0.65, shut) *
                         (1.0 - smoothstep(2.0, 4.5, line - y)) * under);
        paint = mix(paint, skin, on);
    }
    const float len = mix(0.45, 1.0, min(shut, 1.0));
    const vec3 lashes = textureLod(uAlbedo, vec2(at.x + at.y * l, at.z + at.w * (drawn + (y - line) / len)), lod).rgb;
    const float dark = pow(clamp(dot(lashes, vec3(0.3, 0.6, 0.1)) / 0.172, 0.0, 1.0), 0.4545);
    const float before = smoothstep(-16.5, -12.0, i) * smoothstep(14.0, 11.0, i) * under *
                         (1.0 - smoothstep(3.5, 6.5, (line - y) / len)) * smoothstep(0.2, 0.7, shut);
    return paint * pow(1.0 - before * (1.0 - dark), 2.2);
}

// The ledge between her lower lid's edge and the eyeball, seen from above when her head is
// bowed, and what lies behind the ball in the corners. The file has a few stretched texels for it,
// which showed as stripes: the lid's wet rim before, then the white, shaded, up to the ball.
vec3 lidLedge(vec3 paint, int w)
{
    const vec3 eyeL = uFace[w * kFaceRows + 2].xyz, eyeR = uFace[w * kFaceRows + 3].xyz;
    if (uFace[w * kFaceRows + 11].y == 0.0)
        return paint;
    const bool left = distance(vRest, eyeL) < distance(vRest, eyeR);
    const vec3 d = (vRest - (left ? eyeL : eyeR)) / (distance(eyeL, eyeR) / 67.0);
    const float l = dot(d, normalize(eyeR - eyeL)), i = left ? l : -l;
    if (abs(i) > 15.0 || d.y > -0.5 || d.y < -8.0 || d.z < 0.0)
        return paint;
    const vec3 face = cross(dFdx(vRest), dFdy(vRest));
    const float flat_ = abs(face.y) / max(length(face), 1e-12);
    const vec2 edge = lidEdges(clamp(i, -12.4, 12.6));
    const float shade = 1.0 - 0.5 * exp(-max(edge.x - d.y, 0.0) / 2.5);
    const vec3 white = eyeWhite(i) * 0.70 * shade, wet = vec3(0.21, 0.092, 0.078) * mix(1.0, shade, 0.5);
    // (in the corner by the nose the white goes on beside the ball to the small red flesh, and the lid
    // rises to it; elsewhere only the lid's rim shows)
    vec3 deep = mix(white, wet, max(smoothstep(8.6, 11.6, i), smoothstep(4.0, 2.0, i)));
    deep = mix(deep, vec3(0.215, 0.112, 0.090) * mix(1.0, shade, 0.5), smoothstep(-2.6, -0.4, d.z - sqrt(max(12.7 * 12.7 - l * l - d.y * d.y, 0.0))) * smoothstep(2.0, 5.0, i));
    deep *= 0.85 * (1.0 - 0.62 * clamp(1.4 * lidShut(uFace[w * kFaceRows + 0].w), 0.0, 1.0)); // (in the shade of the lid as it closes)
    return mix(paint, deep, smoothstep(0.55, 0.8, flat_) * smoothstep(15.0, 12.0, abs(i)));
}

void main()
{
    const int w = int(pc.b.z + 0.5);
    kSunDir = normalize(pc.sunDir.xyz);
    gRenderFlags = int(pc.misc.x + 0.5);
    gTexOv = 0.0;
    for (int i = 0; i < 10; ++i)
        gSkyOnly[i] = uFaceBits[w * kFaceRows + 13 + i / 4][i % 4];
#ifdef VF_MICRO_CHEAP_LIGHT
    gMicroBakedAo = vAo;
#endif

    const ivec2 pix = ivec2(gl_FragCoord.xy);
    const vec3 ro = pc.camPos.xyz;
    const vec3 p = vWorld;
    const vec3 rd = normalize(p - ro);
    gUnderwater = ((gRenderFlags & 8) != 0) && seaAt(ro);
    if ((gUnderwater && p.y > kWaterLevel - 0.004) || underFarSea(ro, p) || outOfCave(p, ro))
        discard;

    // nearer than the world wins; the slack keeps soles standing on the ground
    const vec4 gp = imageLoad(uSceneGPos, pix);
    const float sceneT = dot(gp.xyz - ro, rd);
    const bool sceneHasGeometry = !(gp.xyz == vec3(0.0)) && sceneT > 0.0;
    // A SELF-LEAK in the snapshot. Frames overlap in the queue, and this pass's
    // own G-buffer stores are graphics writes that can land AFTER the next
    // frame's copy into uSceneGPos - so the snapshot can hold my OWN surface
    // from one frame ago. That is not geometry to hide behind, and the tie it
    // creates against my current fragment discards the whole body for a frame
    // (the reported Sophia flicker). A micro hit type (2 = surface, 3 = flame
    // hull) within a hand's width of my own point is exactly that: ignore it.
    // Nothing real is lost by this: two raster actors are already ordered by
    // the shared mesh-depth prepass, and every genuine world or water surface
    // carries hit type 0..1.25 or sits farther away than this. The WATER plane
    // also carries hit type 2 (common_base) and is real geometry to hide
    // behind, so a hit sitting on the water level is never treated as a leak.
    const bool selfLeak = gp.w > 1.5 && abs(gp.y - kWaterLevel) > 1e-3 &&
                          length(gp.xyz - p) < 0.08;
    if (sceneHasGeometry && !selfLeak && length(p - ro) >= sceneT - 0.5 * wt.uWorlds[w].geo.x)
        discard;


    const bool glass = vSkin < -3.5; // a mirror's
    if (!glass && vSkin < -2.5 && vFlameWide < 0.0 && vFold < 0.0) { // a jellyfish, over what lies behind
        const vec4 there = imageLoad(uOutGPos, pix);
        const float solid = there.w > 0.0 && there.w < 3.2 ? dot(there.xyz - ro, rd) : 1e9;
        const float deep = max(kWaterLevel - vRefH.y, 0.0);
        // the sun shines through it: brightest against the light
        const vec3 sun = sunCol() * clamp(kSunDir.y * 2.0, 0.0, 1.0) * exp(-deep * vec3(0.16, 0.06, 0.05));
        const float through = 0.10 + 0.22 * pow(max(dot(rd, kSunDir), 0.0), 3.0);
        const vec3 light = sun * through + skyIrradiance(vec3(0.0, 1.0, 0.0)) * vec3(0.55, 0.85, 0.95) * exp(-deep * vec3(0.10, 0.04, 0.03));
        vec4 jelly = jellyAlong(ro, rd, vRefH, -vFold, -vFlameWide, pc.misc.y, float(w) * 1.7, length(dFdx(rd)), solid, light, sun);
        if (jelly.a <= 0.0)
            return;
        vec3 col = jelly.rgb / jelly.a;
        if (gUnderwater)
            col = underwaterFog(col, max(dot(vRefH - ro, rd), 0.0), seaLitTo(p));
        const vec4 behind = imageLoad(uOutHdr, pix);
        imageStore(uOutHdr, pix, vec4(mix(behind.rgb, col, jelly.a), behind.a));
        return;
    }
    if (!glass && vSkin < -2.5 && vFlameWide < 0.0) { // a chimney's smoke, over what lies behind
        const vec4 there = imageLoad(uOutGPos, pix);
        // drawn after the grass and leaves (type 3), which hide it where they are nearer; a fire is no wall
        const float solid = there.w > 0.0 && there.w < 3.2 ? dot(there.xyz - ro, rd) : 1e9;
        const float a = smokeAlong(ro, rd, vRefH, vFold, -vFlameWide, pc.misc.y, solid);
        // grey smoke lit by the sun and the sky (dim at night with them)
        const vec3 lit = vec3(0.16, 0.16, 0.155) *
                         (sunCol() * 0.30 * clamp(kSunDir.y * 3.0 + 0.2, 0.0, 1.0) +
                          skyIrradiance(vec3(0.0, 1.0, 0.0)));
        const vec4 behind = imageLoad(uOutHdr, pix);
        imageStore(uOutHdr, pix, vec4(mix(behind.rgb, lit, a), behind.a));
        return;
    }
    if (!glass && vSkin < -2.5) { // a flame's hull: what burns in it, over what lies behind
        const vec4 there = imageLoad(uOutGPos, pix);
        const bool stands = there.w > 0.0 && there.w < 2.5;
        const float solid = stands ? dot(there.xyz - ro, rd) : 1e9;
        const bool wood = vFlameWide / vFold > 0.25;
        const vec4 fire = wood ? fireAlong(ro, rd, vRefH, vFold, vFlameWide, pc.misc.y, solid)
                               : flameAlong(ro, rd, vRefH, vFold, vFlameWide, pc.misc.y);
        vec4 behind = imageLoad(uOutHdr, pix);
        if (wood && stands)
            behind.rgb += embers(there.xyz, vRefH, vFlameWide, pc.misc.y);
        imageStore(uOutHdr, pix, vec4(behind.rgb * (1.0 - 0.75 * fire.a) + fire.rgb, behind.a));
        if (fire.a > 0.12) { // leaves and grass behind are drawn later: not over it
            imageStore(uOutGPos, pix, vec4(p, 3.5));
            imageStore(uOutGNorm, pix, vec4(0.0, 1.0, 0.0, 1.0));
        }
        return;
    }
    vec3 n = normalize(vNormal);
    if (glass) {
        vec3 flat_ = normalize(cross(dFdx(p), dFdy(p)));
        flat_ *= sign(dot(flat_, n));
        vec4 seen;
        if (vSkin < -4.5) {
            // the ground edge is a little prism: it shifts what one sees in it
            const vec3 tilt = n - flat_ * dot(n, flat_);
            const vec2 shift = clamp(vec2(-dot(tilt, pc.camRight.xyz), -dot(tilt, pc.camUp.xyz)) * 90.0,
                                     vec2(-22.0), vec2(22.0));
            const ivec2 size = ivec2(pc.a.zw);
            seen = texelFetch(uMirror, clamp(ivec2(size.x - 1 - pix.x, pix.y) + ivec2(shift),
                                             ivec2(0), size - 1), 0);
        } else { // too far off to be drawn: the light of the room it hangs in
            seen = vec4(0.35 * skyIrradiance(reflect(rd, n)) * (0.05 + skyVisibilitySvo(p, n)), 1.0);
        }
        // (old silver: a touch darker and warmer than what stands before it)
        imageStore(uOutHdr, pix, vec4(seen.rgb * vec3(0.93, 0.92, 0.88), seen.a < 0.0 ? -1.0 : 1.0));
        imageStore(uOutGPos, pix, vec4(p, 2.0));
        imageStore(uOutGNorm, pix, vec4(flat_, 1.0));
        return;
    }
    // Four finer taps over the pixel instead of one: the patches of her atlas lie
    // two or three texels apart, and the coarser level one tap takes let the
    // neighbour's colour in as thin lines along their seams.
    const vec2 du = dFdx(vUV), dv = dFdy(vUV);
    vec3 paint = 0.25 * (texture(uAlbedo, vUV + 0.125 * du + 0.375 * dv, -1.4).rgb +
                               texture(uAlbedo, vUV - 0.375 * du + 0.125 * dv, -1.4).rgb +
                               texture(uAlbedo, vUV + 0.375 * du - 0.125 * dv, -1.4).rgb +
                               texture(uAlbedo, vUV - 0.125 * du - 0.375 * dv, -1.4).rgb);
    const float fine = max(length(dFdx(vRest)), length(dFdy(vRest)));
    EyeSpot eye;
    if (vSkin < 0.0 && vSkin > -1.5 && uFace[w * kFaceRows + 11].y != 0.0) {
        const vec3 eL = uFace[w * kFaceRows + 2].xyz, eR = uFace[w * kFaceRows + 3].xyz;
        eye = eyeSpot(vRest, p, rd, eL, eR, uFace[w * kFaceRows + 0]);
        paint = eyePaint(eye, fine * 67.0 / distance(eL, eR), smoothstep(0.05, 0.6, dot(sunCol(), vec3(0.30, 0.59, 0.11)))) *
                mix(eyeShade(eye), 1.0, 0.35 * min(length(vHemi), 1.0));
    }
    if (vSkin > 0.5 || (vSkin < 0.0 && vSkin > -1.5))
        paint = lidPaint(paint, w, fine, vSkin < 0.0);
    if (vSkin > 0.5)
        paint = lidLedge(paint, w);
    vec3 albedo = vColor.rgb * vColor.rgb * paint;
    // The studio's reference picture projected onto the rest surface: mix 0
    // leaves the albedo untouched. Faded where the surface turns away from
    // the reference camera, so the back of the head does not carry the face.
    {
        const vec4 refInfo = wt.uWorlds[w].refInfo;
        if (refInfo.x > 1e-4 && abs(vRefH.z) > 1e-5) {
            const vec2 ruv = vRefH.xy / vRefH.z;
            if (all(greaterThanEqual(ruv, vec2(0.0))) && all(lessThanEqual(ruv, vec2(1.0)))) {
                vec3 c = texture(uRef, ruv).rgb;
                // display-referred sRGB -> the linear albedo the lighting wants
                c = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)),
                        step(vec3(0.04045), c));
                const float facing =
                    dot(normalize(vNormal), normalize(refInfo.yzw - p));
                const float wMix =
                    clamp(refInfo.x, 0.0, 1.0) * smoothstep(-0.05, 0.20, facing);
                albedo = mix(albedo, c, wMix);
            }
        }
    }
    // the folds of a smile (laughter lines): shade on the skin, redder where deep; above 0 a
    // cheek takes colour
    albedo *= exp(vFold * (vFold > 0.0 ? vec3(1.0, 0.74, 0.70) : vec3(0.90, 1.0, 1.05)));
    // Tangent-space normal detail through the file's own vertex tangents
    // (interpolated, hence stable at every distance). Both derivative-frame
    // forms tried before this (height-gradient, then cotangent) built the
    // frame per-pixel from screen derivatives and turned close-up skin
    // into camouflage blotches - the frame flipped per texel where the
    // surface curves. Models without tangents keep the vertex normal.
    const bool eyeball = vSkin < 0.0 && vSkin > -1.5;
    const bool hair = vSkin <= -1.5;
    // a strand runs across its own tangent (u goes over the ribbon)
    const vec3 strand = hair && dot(vTangent.xyz, vTangent.xyz) > 1e-6
                            ? normalize(cross(n, normalize(vTangent.xyz)))
                            : vec3(0.0, 1.0, 0.0);
    if (!hair) {
        vec3 mapN = normalize(texture(uNormal, vUV).rgb * 2.0 - 1.0);
        // (on skin barely at all: the file's relief was made for the face its
        // scan came with, and showed as blotches under the one painted now)
        mapN = eyeball ? vec3(0.0, 0.0, 1.0)
                           : normalize(vec3(mapN.xy * mix(0.5, 0.08, vSkin), mapN.z));
        vec3 T = dot(vTangent.xyz, vTangent.xyz) > 1e-6 ? normalize(vTangent.xyz) : vec3(0.0);
        T -= n * dot(n, T);
        // (a tangent along the normal itself - boxes that carry one for all sides - has no
        // direction left but rounding: the relief drew speckles there)
        if (dot(T, T) > 1e-4) {
            T = normalize(T);
            const vec3 B = cross(n, T) * (vTangent.w < 0.0 ? -1.0 : 1.0);
            n = normalize(T * mapN.x + B * mapN.y + n * mapN.z);
        }
    }
    // a hair shell's picture runs along the hair: red the strands' relief across
    // it, green how each strand lies (it shifts the strand's gleam, so that the
    // gleam breaks up from strand to strand instead of lying over them as a band),
    // blue how much it may gleam there at all (less at the parting's roots)
    float hairLie = 0.0, hairGloss = 1.0, strandAcross = 0.0;
    // wet hair (the ship's wreck look, weatherGlbVertex: its roughness has come down):
    // strands cling together, dark gaps between them, and shine
    const float wetHair = hair && vShell > 0.5 ? 1.0 - smoothstep(0.58, 0.70, vColor.a) : 0.0;
    // dry, it is a brunette's that goes to dark blonde: her picture's own strands (nearly black,
    // it was taken in the shade) say how light each one is. (Not on the studio stage, whose
    // lamps were fitted to the picture as it is.)
    if (hair && vShell > 0.5 && !(lights.lightCount > 0 && lights.lightPosRadius[0].w < 0.0)) {
        const float lum = dot(albedo, vec3(0.30, 0.59, 0.11));
        const float light = clamp((log2(max(lum, 1e-5)) + 10.5) / 7.0, 0.0, 1.0);
        const vec3 tone = mix(vec3(0.019, 0.0108, 0.0062), vec3(0.150, 0.094, 0.056), pow(light, 1.6));
        const float dry = 1.0 - wetHair;
        // where on her head, in millimetres from between her eyes
        const vec3 eL = uFace[w * kFaceRows + 2].xyz, eR = uFace[w * kFaceRows + 3].xyz;
        const float mm = max(distance(eL, eR), 1e-3) / 67.0;
        const vec3 from = (vRest - 0.5 * (eL + eR)) / mm, lat = (eL - eR) / (67.0 * mm);
        const float side = dot(from, lat), ahead = from.z;
        // dark at the roots, lighter down the lengths
        const float roots = smoothstep(-95.0, 55.0, from.y) * (dot(vHemi, vHemi) > 0.0 ? 0.25 : 1.0); // (in bed her hair was matched without)
        vec3 own = tone * mix(vec3(0.90, 0.80, 0.72), vec3(0.33, 0.345, 0.37), roots);
        // strand by strand (hair_strands.glsl): the further out, the more light; the shell under them is the dark in their gaps
        if (vShell > 1.5) {
            const HairStrand one = hairStrand(vUV, length(vec2(dFdx(vUV.x), dFdy(vUV.x))));
            own = mix(vec3(0.033, 0.0240, 0.0175), vec3(0.165, 0.124, 0.090), one.light * one.light) *
                  mix(vec3(0.90, 0.80, 0.72), vec3(0.34, 0.36, 0.39), roots) * mix(0.55, 1.35, one.outer) * mix(0.75, 1.28, one.tone);
            strandAcross = one.across;
        } else
            own *= 0.5;
        // the parting: her scalp in a thin uneven line over the crown, the hair darkest beside it
        const float line = abs(side - 3.0 - 2.0 * sin(ahead * 0.095) - 1.0 * sin(ahead * 0.31));
        const float crown = smoothstep(56.0, 72.0, from.y) * smoothstep(-150.0, -105.0, ahead);
        own *= 1.0 - 0.5 * crown * smoothstep(16.0, 2.0, line);
        own = mix(own, vec3(0.050, 0.031, 0.022), (0.35 + 0.35 * hairHash(vec2(floor(ahead * 0.7), 3.0))) * crown * smoothstep(2.2, 0.6, line));
        albedo = mix(albedo, own, 0.92 * dry);
    }
    if (hair && vShell > 0.5 && dot(vTangent.xyz, vTangent.xyz) > 1e-6) {
        const vec3 relief = texture(uNormal, vUV).rgb * 2.0 - 1.0;
        const vec3 T = normalize(vTangent.xyz - n * dot(n, vTangent.xyz));
        if (vShell > 1.5 && dot(n, p - ro) > 0.0) // (a ribbon seen from its inner side)
            n = -n;
        n = normalize(n + T * (vShell > 1.5 ? 0.45 * strandAcross : relief.x * mix(0.9, 1.15, wetHair)));
        hairLie = relief.y;
        hairGloss = clamp(relief.z * 1.03, 0.0, 1.0);
    }
    // close up, her skin's own fine structure (not on eyes, hair, cloth)
    if (vSkin > 0.5 && !hair)
        albedo *= skinDetail(vRest, length(p - ro), n);
    // Roughness: skin can carry a spatial map (T-zone gloss, matte cheeks);
    // without one it keeps the old constant-0.52 sheen. Hair/eyes keep their
    // analytic values.
    const vec4 orm = texture(uOrm, vUV);
    const float skinRough = orm.a > 0.5 ? mix(vColor.a, orm.g, vSkin)
                                        : mix(vColor.a, 0.52, vSkin);
    vec2 rr = vec2(0.0, eyeball ? 0.22 : hair ? 0.85 : mix(skinRough, max(skinRough, 0.58), max(vSkin, 0.0)));
    // a tool: its own map of roughness and metal (alpha 3/4, loadGlb)
    if (orm.a > 0.6 && orm.a < 0.9)
        rr = vec2(orm.b, clamp(orm.g, 0.06, 1.0));

    gMeshSun = -1.0;
    // (grown strands take none: they lie on their own shell, and would shade it in specks)
    // (on skin not all the way dark: light goes into skin and comes out beside the shadow)
    const float skinK = clamp(vSkin, 0.0, 1.0);
    // (an eyeball takes little of it: brow and lid shading it fully left one eye
    // much darker than the other with the sun from one side)
    gOwnSun = vShadowTile > -0.5 && (!hair || vShell > 0.5)
                  ? mix(1.0, ownShadow(p, n),
                        eyeball ? 0.3 : hair ? 0.75 : 0.75 - 0.15 * skinK)
                  : 1.0;
    // (without a tile of its own the sun map shades it, itself included; with one
    // the map starts where the ball round the figure ends)
    gSelfReach = 0.0;
    if (vShadowTile > -0.5) {
        const vec3 c = p - vShadow.xyz;
        const float b = dot(c, normalize(kSunDir));
        gSelfReach = max(0.0, sqrt(max(0.0, b * b - dot(c, c) + vShadow.w * vShadow.w)) - b);
    }
    gSkipOwnShadow = 1.0; // our field is a coarse collision box, not geometry
    // (skin takes little of it: where two sheets of skin overlap, under the chin
    // and along the cheeks, it ends in a hard line)
    const float skinAo = mix(vAo, 1.0, 0.97 * clamp(vSkin, 0.0, 1.0));
    gMeshAo = skinAo;
    gGivenAo = skinAo;
    vec3 col = shadeMicroLit(w, p, p, n, rd, albedo, rr, 0u);
    // The fur cards over this surface take more of the sky than a micro
    // object's skin does (fur_composite.comp): without the difference made up,
    // the body shows as dark speckles between them. Only as far as the sky is
    // in sight, so the barn stays dim.
    // (greyed: the clear sky's own blue turned cream wool slate)
    const vec3 sky = skyIrradiance(n);
    const vec3 fill = mix(sky, vec3(dot(sky, vec3(0.30, 0.55, 0.15))) * vec3(1.08, 1.0, 0.88), 0.8);
    const float open = skyVisibilitySvo(p, n) * (1.0 - buried(p));
    col += albedo * fill * (0.20 + 0.20 * skinAo) * open;
    // light that has gone into skin and come out again: shadows on a face are
    // softer and a shade redder than on cloth
    col += max(vSkin, 0.0) * albedo * fill * vec3(0.30, 0.24, 0.22) * (0.35 + 0.65 * open);

    // Skin close up: light goes into it and spreads, so a face is far more evenly
    // lit than a hard surface. The contrast is taken towards the light a face
    // gets on average here. It may pass 1 as in a photograph; the mark in alpha
    // keeps it out of the glow pass (post.comp), which would smear its red
    // channel, the first to clip, over hair and clothes.
    // Only by daylight: lamps and fire are not in that average, and the evening
    // keeps the light it has.
    const vec3 kLum = vec3(0.30, 0.59, 0.11);
    const float day = smoothstep(0.10, 0.60, dot(sunCol(), kLum));
    col *= 1.0 + 0.9 * max(vSkin, 0.0) * (1.0 - day);
    const float soft = day * (eyeball ? 0.85 : clamp(vSkin, 0.0, 1.0));
    // The soft light on one who lies, and on the bedding, is the room's own: it goes down with
    // the sun to a dim blue night (it was one brightness at every hour: a white bed in the dark).
    const vec3 lieLight = mix(vec3(0.085, 0.095, 0.13), vec3(1.0), smoothstep(0.01, 0.50, dot(sunCol(), kLum)));
    if (soft > 0.0) {
        // one colour of light over the whole face: the sky alone, in the small
        // shadows under nose and chin, turned them lilac
        const vec3 lightC = sunCol() * 0.42 + fill * (0.25 + 0.65 * open);
        const vec3 even0 = albedo * lightC / max(dot(albedo * lightC, kLum), 1e-4) * dot(col, kLum);
        col = mix(col, even0, 0.65 * soft);
        const float sunL = dot(sunCol(), kLum) * max(gLitSun, 0.0);
        const float mean = sunL * 0.42 + dot(fill, kLum) * (0.25 + 0.65 * open);
        const float got = dot(col, kLum) / max(dot(albedo, kLum), 1e-3);
        // a soft run from light to shade: mostly the light wrapped round her form
        // (no line where the sun just stops reaching), the rest as it was found
        // (lying, the sun's own pattern through the window is not kept: the light above shapes her)
        const float x = log(max(got, 1e-4) / max(mean, 1e-4)) * (dot(vHemi, vHemi) > 1e-6 ? 0.15 : 1.0);
        const float found = exp(0.38 * 1.4 * tanh(x / 1.4));
        // (lying in the loft, under the roof, the light comes from above, not the sun's way)
        const vec3 keyDir = dot(vHemi, vHemi) > 1e-6 ? normalize(vHemi) : kSunDir;
        const float wrap = pow(0.5 + 0.5 * dot(n, keyDir), 1.6) / 0.58;
        // (stronger than it was: her cheekbones and the hollow under them showed hardly at all)
        const float formed = 1.0 + 1.2 * (sunL * 0.42 / max(mean, 1e-4)) * (wrap - 1.0);
        const float want = 1.60 * mean * (1.0 + 0.45 * length(vHemi)) * (eyeball ? found : mix(found, formed, 0.85));
        vec3 lit = col * mix(1.0, want / max(got, 1e-4), soft);
        // (in the shade the tone curve deepens a colour as it darkens it, and a face
        // that is rosy in the sun went blotchy red beside her arms: a little paler there)
        const float shade = 1.0 - smoothstep(0.25, 0.80, dot(lit, kLum) / max(dot(albedo, kLum), 1e-3) / max(dot(sunCol(), kLum), 1e-3));
        lit = mix(lit, vec3(dot(lit, kLum)), eyeball ? 0.0 : 0.12 * shade);
        const float top = max(lit.r, max(lit.g, lit.b));
        lit *= top > 2.0 ? (2.0 + 0.9 * (1.0 - exp(-(top - 2.0) / 0.9))) / top : 1.0;
        col = mix(col, lit, soft);
    }

    // The wet front of the eye mirrors what is before her: the sky between brow and
    // horizon, and the sun as a small bright point.
    if (eyeball && uFace[w * kFaceRows + 11].y != 0.0) {
        const vec3 nc = normalize(n + eye.toWorld * (corneaNormal(eye) - eye.q));
        const vec3 r = reflect(rd, nc);
        const float facing = clamp(-dot(rd, nc), 0.0, 1.0);
        const float mirrors = min(0.028 + 0.972 * pow(1.0 - facing, 5.0), 0.25);
        const float up = dot(r, eye.toWorld * vec3(0.0, 1.0, 0.0)); // (steeply up are her lashes and brow)
        const vec3 before = skyColorFast(normalize(vec3(r.x, max(r.y, 0.02), r.z)));
        // (what stands round her is darker than the sky and hides its lower part; her lashes comb it)
        const float comb = mix(1.0, 0.45 + 0.55 * sin(eye.i * 5.2 + 0.8 * eye.y), smoothstep(3.6, 1.6, eye.before) * smoothstep(0.35, 0.12, fine * 1000.0));
        const float free = smoothstep(0.95, 0.70, up) * smoothstep(0.6, 1.8, eye.before) * comb;
        const float iris = smoothstep(1.05, 0.85, length(eye.q.xy) / kIrisHalf);
        col += before * mirrors * open * free * (0.5 + 1.5 * iris * smoothstep(0.10, 0.60, r.y));
        // the brightest piece of sky before her, a little to the sun's side: the light in her eye
        // (seen from above it stands lower, or her lid would hide it)
        const float aside = 0.42 * clamp(dot(kSunDir, eye.head[0]), -1.0, 1.0);
        const vec3 rh = transpose(eye.head) * r;
        const float high = rh.y - 0.5 * min(dot(rd, eye.head[1]), 0.0) - 0.42;
        const float spot = smoothstep(0.26, 0.10, abs(atan(rh.x, max(rh.z, 1e-3)) - aside)) * step(0.0, rh.z) *
                           smoothstep(-0.34, -0.16, high) * smoothstep(0.32, 0.18, high) * mix(0.45, 1.0, smoothstep(-0.2, 0.1, high));
        const vec3 key = eye.head * normalize(vec3(aside, 0.45, 1.0));
        col += skyColorFast(normalize(vec3(key.x, max(key.y, 0.25), key.z))) * spot * 1.3 * open * iris * mix(0.35, 1.0, comb) * smoothstep(0.1, 0.8, eye.before);
        col += sunCol() * gLitSun * smoothstep(0.985, 0.996, dot(r, kSunDir)) * 0.7 * free;
        // (in bed: the roof window)
        if (dot(vHemi, vHemi) > 1e-6)
            col += vec3(0.30, 0.31, 0.32) * iris * smoothstep(0.972, 0.992, dot(r, normalize(vHemi))) * min(length(vHemi), 1.0) * smoothstep(0.2, 1.4, eye.before);
    }

    // Hair shines along the strand, not as a surface (Kajiya and Kay): a
    // narrow pale glint and a wider one in the hair's own colour, shifted
    // against each other and broken up from strand to strand.
    if (hair) {
        const vec3 hairBase = col;
        const vec3 V = -rd;
        // The reference-matched hair colour/contrast response is calibrated
        // against the studio stills' lamps. Keep the game's hair lighting
        // exactly as before (lightPosRadius[0].w < 0 marks the studio set).
        const bool studioHair = lights.lightCount > 0 && lights.lightPosRadius[0].w < 0.0;
        // The strand colour is dark brown; the photo references are a warm
        // brown with lighter caramel lengths, not an ash/grey brown. Keep the
        // studio highlight lobes slightly warm and nearly saturated (only a
        // small neutral lift) so the hair does not read grey.
        const float hairY = dot(albedo, vec3(0.30, 0.59, 0.11));
        const vec3 hairWarm = studioHair ? albedo * vec3(1.12, 0.96, 0.88) : albedo;
        const vec3 hairLit = studioHair
                                 ? mix(hairWarm, vec3(hairY) * vec3(1.04, 1.00, 0.94), 0.10)
                                 : albedo;
        const bool shell = vShell > 0.5;
        const float jitter = shell ? hairLie * mix(2.2, 1.3, wetHair)
                                   : fract(sin(floor(vUV.x * 8192.0) * 12.9898) * 43758.5453) * 0.55 - 0.275;
        // (a whole surface of it would shine like silk; wet it does shine, in thin streaks)
        float gleam = 1.0;
        if (shell) {
            // strand by strand (about half a millimetre each), each gleaming for a few
            // centimetres of its length; from afar, where they are finer than a pixel, their mean
            const vec2 q = vec2(vUV.x * 1300.0, vUV.y * 110.0);
            const vec2 i = floor(q), f = smoothstep(vec2(0.0), vec2(1.0), fract(q));
            #define WET_HASH(p) fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453)
            const float st = mix(mix(WET_HASH(i), WET_HASH(i + vec2(1.0, 0.0)), f.x),
                                 mix(WET_HASH(i + vec2(0.0, 1.0)), WET_HASH(i + vec2(1.0, 1.0)), f.x), f.y);
            const float seen = smoothstep(1.2, 0.4, fwidth(q.x));
            gleam = mix(0.85 * mix(0.34, smoothstep(0.40, 0.95, st), 0.85 * seen), 1.6 * mix(0.22, smoothstep(0.52, 0.92, st), seen), wetHair);
        }
        gleam *= hairGloss;
        const float thin = mix(1.0, 2.4, wetHair);
        const vec3 H = normalize(kSunDir + V);
        const float a = dot(normalize(strand + n * (-0.06 + 0.16 * jitter)), H);
        const float b = dot(normalize(strand + n * (0.14 + 0.16 * jitter)), H);
        const float glint = pow(max(1.0 - a * a, 0.0), shell ? mix(20.0, 132.0, wetHair) : 55.0) * (shell ? mix(0.45, 1.0, wetHair) : 1.0);
        const float sheen = pow(max(1.0 - b * b, 0.0), shell ? mix(6.0, 26.0, wetHair) : 11.0);
        // (the dark shell under the strands does not gleam: it is baked shut)
        const float side = smoothstep(-0.25, 0.55, dot(n, kSunDir)) * smoothstep(0.58, 0.64, vAo);
        col += sunCol() * gLitSun * side * vAo *
               ((studioHair ? vec3(0.16, 0.15, 0.135) : vec3(0.14)) * gleam * glint +
                hairLit * 0.95 * sheen);
        const vec3 Hs = normalize(vec3(0.0, 1.0, 0.0) + V);
        const float c = dot(normalize(strand + n * (0.10 * jitter)), Hs);
        // the sky's own gloss: in the shade the hair still gleams
        col += fill * (0.35 + 0.65 * open) * vAo * smoothstep(0.58, 0.64, vAo) *
               ((studioHair ? vec3(0.12, 0.115, 0.105) : vec3(0.11)) * gleam *
                    pow(max(1.0 - c * c, 0.0), 45.0 * thin) +
                hairLit * 0.45 * pow(max(1.0 - c * c, 0.0), 10.0));
        // The animation studio's lamps (studioLamps) light the hair only as a
        // rough surface: they glint along the strands as the sun does. Only
        // there are lamps marked by a radius below zero, so the game is untouched.
        if (studioHair) {
            for (int i = 0; i < min(lights.lightCount, 8); ++i) {
                const float kind = lights.lightPosRadius[i].w;
                if (kind < -1.5 || kind > -0.5)
                    continue; // the ambient one
                const vec3 l = lights.lightPosRadius[i].xyz;
                const vec3 Hl = normalize(l + V);
                // (narrower and more broken up than the sun's: the pictures show
                // thin cool streaks, not a band)
                const float al = dot(normalize(strand + n * (-0.06 + 0.40 * jitter)), Hl);
                const float bl = dot(normalize(strand + n * (0.14 + 0.40 * jitter)), Hl);
                const float lit = smoothstep(-0.25, 0.55, dot(n, l)) * smoothstep(0.58, 0.64, vAo);
                col += lights.lightColorIntensity[i].rgb * lights.lightColorIntensity[i].w * lit * vAo *
                       ((hairLit * 0.95 + vec3(0.050, 0.044, 0.038) * mix(1.0, 3.6 * gleam, wetHair)) *
                            pow(max(1.0 - al * al, 0.0), 140.0) +
                        hairLit * 0.60 * pow(max(1.0 - bl * bl, 0.0), 24.0));
            }
        }
        // Lift the diffuse mass toward the reference's medium-dark brown while
        // leaving the glint/sheen additions as they are: the earlier dark pass
        // matched hue (a/b) but left the crown and lengths near black.
        if (studioHair)
            col += hairBase * 0.42;
        // lying: the soft light from above that her skin has too, and its gloss along the strands
        if (dot(vHemi, vHemi) > 1e-6) {
            const float hemi = length(vHemi);
            const vec3 above = vHemi / hemi;
            const vec3 Hb = normalize(above + V);
            const float d = dot(normalize(strand + n * (-0.06 + 0.22 * jitter)), Hb);
            const float e = dot(normalize(strand + n * (0.12 + 0.22 * jitter)), Hb);
            const float lit = smoothstep(-0.5, 0.7, dot(n, above)) * mix(0.35, 1.0, vAo);
            const vec3 lying = lieLight * (albedo * vec3(1.0, 0.97, 0.92) * mix(0.35, 1.15, lit) +
                                           lit * (vec3(0.55, 0.49, 0.40) * gleam * pow(max(1.0 - d * d, 0.0), 40.0) +
                                                  albedo * 1.5 * pow(max(1.0 - e * e, 0.0), 9.0)));
            col = mix(col, lying, 0.85 * min(hemi, 1.0));
        }
    }

    // Lying down, the even close-up light of her skin loses where the light
    // comes from: the side turned up takes more of it than the side on the pillow.
    const float kBedLight = 1.62;
    if (dot(vHemi, vHemi) > 1e-6) {
        const float hemi = length(vHemi);
        const float up = dot(n, vHemi / hemi);
        // soft light from the roof window over the bed: even, the upper side a little brighter
        // (the sun's and the lamps' own pattern on her face is mostly let go)
        // (the bedding: from the window's side, so that every fold and rounding has a light and a dark flank)
        const float shape = hemi > 1.5 ? mix(0.30, 1.42, pow(0.5 + 0.5 * dot(n, normalize(vec3(-0.75, 0.75, 0.55))), 1.8))
                                       : mix(0.55, 1.50, smoothstep(-0.6, 0.7, up));
        const vec3 bed = lieLight * albedo * vec3(1.00, 0.97, 0.92) * kBedLight * shape * mix(0.85, 1.0, vAo);
        // what lies close keeps the light off: her head and neck off the pillow and the sheet
        // (row 4: the middle of her head, w its radius; row 10: her shoulder)
        float near = 1.0;
        if (hemi > 1.5) {
            const vec4 ball[2] = { uFace[w * kFaceRows + 4], uFace[w * kFaceRows + 10] };
            for (int i = 0; i < 2; ++i)
                if (ball[i].w > 0.0) {
                    const vec3 to = ball[i].xyz - p;
                    const float q = ball[i].w * ball[i].w / max(dot(to, to), ball[i].w * ball[i].w);
                    near *= 1.0 - 0.62 * q * clamp(0.35 + dot(n, normalize(to)), 0.0, 1.0);
                }
        } else if (!hair) {
            // she goes in under the blanket: darker the further down (her own rest measure, eyes 62 mm apart)
            const vec3 eL = uFace[w * kFaceRows + 2].xyz, eR = uFace[w * kFaceRows + 3].xyz;
            const float mm = distance(eL, eR) / 62.0;
            near = mix(0.50, 1.0, smoothstep(-330.0, -150.0, (vRest.y - 0.5 * (eL.y + eR.y)) / max(mm, 1e-6)));
        }
        near = mix(1.0, near, min(hemi, 1.0));
        // (only her skin: hair and her top keep their own light, a little turned)
        if (hemi > 1.5) // the bedding: whiter, its own folds kept
            col = mix(col, bed, 0.80) * mix(0.30, 1.0, vAo) * mix(vec3(1.0, 0.93, 0.86), vec3(1.0), near) * near;
        else if (vSkin > 0.5 || eyeball) { // (the eyes too: beside lit skin they were two black holes at night)
            // (in the dark an eye still catches what light there is, and a face loses its red)
            col = mix(col, eyeball ? bed * mix(1.9, 1.0, lieLight.g) : bed, 0.85 * min(hemi, 1.0)) * near;
            col = mix(col, dot(col, kLum) * vec3(0.93, 0.98, 1.12), 0.45 * (1.0 - lieLight.g));
        }
        else if (!hair) // (that has had it)
            col *= near * mix(1.0 - 0.2 * hemi, 1.0 + 0.3 * hemi, smoothstep(-0.6, 0.7, up));
    }
    // One who dives: the sun comes to her through the waves as it does to the sand under
    // her (seaBedColour), as a moving net, and the water has taken some of its red.
    if (gUnderwater && vShadowTile > -0.5) {
        const float deep = max(kWaterLevel - p.y, 0.0);
        const float net = causticAt((p.xz + kSunDir.xz / max(kSunDir.y, 0.25) * deep * 0.75) * 0.62, pc.misc.y * 0.9);
        const vec3 sunDir = normalize(vec3(kSunDir.x * 0.75, max(kSunDir.y, 0.05), kSunDir.z * 0.75)); // (bent by the water)
        const float gets = smoothstep(-0.15, 0.75, dot(n, sunDir)) * clamp(gLitSun, 0.0, 1.0) * exp(-deep * 0.10);
        col *= mix(1.0, 0.62 + 1.35 * net, gets) * exp(-deep * vec3(0.060, 0.018, 0.014));
        col += albedo * vec3(0.10, 0.30, 0.36) * exp(-deep * vec3(0.20, 0.07, 0.04)) * seaDay(kSunDir.y) *
               (0.55 + 0.45 * clamp(0.5 + 0.5 * n.y, 0.0, 1.0)) * (0.45 + 0.55 * vAo);
    }
    // the water between the eye and it, as for the bed and the stones round it
    if (gUnderwater)
        col = underwaterFog(col, length(p - ro), seaLitTo(p));
    const bool pool = inPool(p, ro);
    if (pool)
        col = poolOver(col, p, ro);
    // alpha: -1 skin (kept out of the glow, post.comp), 2..3 a wet hair shell (hair_edge.comp), 4 dry hair,
    // 1.25 the bedding (hair lies on it with loose strands, hair_edge.comp), else 1
    // (a hair shell first: its file marks it skin too)
    imageStore(uOutHdr, pix, vec4(col, vShell > 0.5 ? (wetHair > 0.0 ? 2.0 + wetHair : 4.0) : vSkin > 0.5 || eyeball ? -1.0 : dot(vHemi, vHemi) > 2.25 ? 1.25 : 1.0));
    imageStore(uOutGPos, pix, vec4(p, 2.0));
    if ((gRenderFlags & (1 << 15)) != 0)
        imageStore(uOutMotion, pix, vec4(vBefore, 1.0));
    // (w = 1: no reflections in ssr.comp. Hit type 2 is water to that pass, which
    // laid a tenth of sky over skin, hair and cloth, more at a slant.)
    imageStore(uOutGNorm, pix, vec4(n, pool ? kPoolMark : 1.0));
}
