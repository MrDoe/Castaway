#version 460
#extension GL_GOOGLE_include_directive : require
#ifdef VF_MOBILE
#extension GL_EXT_demote_to_helper_invocation : require
#define discard demote
#define VF_MICRO_CHEAP_LIGHT 1
#endif
// The skins of the sea round the isle: its floor, corals, sharp rocks, grass and fish. The
// colours and patterns are those of the opening film (tools/film/reef.py: living, coat and the
// fish's paints), worked out here where Blender's nodes did it there. Writes the G-buffer as the
// world does (hit type 1); drawn before the micro objects, which so stand before or behind it.
#include "micro_shade.glsl"

layout(early_fragment_tests) in;

layout(set = 1, binding = 0) uniform sampler2D uReef;
layout(set = 1, binding = 1) uniform sampler2D uReefN;
layout(set = 1, binding = 2) uniform sampler2D uSand;
layout(set = 1, binding = 3) uniform sampler2D uSandN;
layout(set = 1, binding = 4) uniform sampler2D uStone;
layout(set = 1, binding = 5) uniform sampler2D uStoneN;
struct Skin { vec4 low, tip, more; }; // voxel::SeaSkin
layout(std430, set = 1, binding = 6) readonly buffer Skins { Skin uSkins[]; };
layout(set = 0, binding = 42, rgba16f) uniform writeonly highp image2D uOutMotion;

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec3 vRest;
layout(location = 3) in vec3 vPart;
layout(location = 4) flat in uint vInfo;
layout(location = 5) in vec3 vBefore;
layout(location = 6) flat in float vSize;

float cell3(ivec3 c)
{
    uint h = uint(c.x) * 374761393u + uint(c.y) * 668265263u + uint(c.z) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xFFFFu) / 65535.0;
}

float noise3(vec3 p)
{
    const ivec3 i = ivec3(floor(p));
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    const vec4 a = vec4(cell3(i), cell3(i + ivec3(1, 0, 0)), cell3(i + ivec3(0, 1, 0)), cell3(i + ivec3(1, 1, 0)));
    const vec4 b = vec4(cell3(i + ivec3(0, 0, 1)), cell3(i + ivec3(1, 0, 1)), cell3(i + ivec3(0, 1, 1)), cell3(i + ivec3(1, 1, 1)));
    const vec4 c = mix(a, b, f.z);
    return mix(mix(c.x, c.y, f.x), mix(c.z, c.w, f.x), f.y);
}

// as Blender's noise: around a half, seldom beyond 0.3 .. 0.7
float cloud(vec3 p, int octaves, float rough)
{
    float sum = 0.0, all = 0.0, a = 1.0;
    for (int i = 0; i < octaves; ++i) {
        sum += a * noise3(p);
        all += a;
        a *= rough;
        p = p * 2.03 + 17.1;
    }
    return sum / all;
}

// distance to the nearest point of a scattered lattice, 0 .. about 1; y: to the cell's edge
vec2 pits(vec3 p)
{
    const ivec3 i = ivec3(floor(p));
    const vec3 f = fract(p);
    float one = 9.0, two = 9.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            for (int z = -1; z <= 1; ++z) {
                const ivec3 o = ivec3(x, y, z), c = i + o;
                const vec3 at = vec3(o) + vec3(cell3(c), cell3(c + 71), cell3(c + 139)) - f;
                const float d = dot(at, at);
                if (d < one) { two = one; one = d; }
                else two = min(two, d);
            }
    return vec2(sqrt(one), 0.5 * (sqrt(two) - sqrt(one)));
}

float band(float x, float at, float wide, float soft)
{
    return smoothstep(at - wide * 0.5 - soft, at - wide * 0.5 + soft, x) *
           (1.0 - smoothstep(at + wide * 0.5 - soft, at + wide * 0.5 + soft, x));
}

vec3 shifted(vec3 c, float hue, float value, float saturation)
{
    const float a = 6.2831853 * hue;
    const vec3 k = vec3(0.57735);
    c = c * cos(a) + cross(k, c) * sin(a) + k * dot(k, c) * (1.0 - cos(a));
    const float grey = max(c.r, max(c.g, c.b));
    return max(mix(vec3(grey), c, saturation) * value, vec3(0.0));
}

// one of a fish's paints: what is where on it (tools/film/reef.py, line by line)
vec3 paintOf(uint kind, float along, float up, float fin)
{
    vec3 c;
    if (kind == 0u) { // anthias
        c = mix(vec3(0.95, 0.36, 0.28), vec3(0.95, 0.20, 0.035), smoothstep(-0.12, 0.10, up));
        return mix(c, vec3(0.85, 0.20, 0.42), 0.8 * smoothstep(0.75, 1.2, along));
    }
    if (kind == 1u) // chromis
        return mix(vec3(0.45, 0.85, 0.80), vec3(0.03, 0.42, 0.46), smoothstep(-0.13, 0.12, up));
    if (kind == 2u) { // blue tang
        c = mix(vec3(0.012, 0.09, 0.62), vec3(0.010, 0.055, 0.50), smoothstep(-0.2, 0.2, up));
        const float ring = length(vec2((along - 0.60) * 0.52, up - 0.055));
        c = mix(c, vec3(0.003, 0.004, 0.012), band(ring, 0.125, 0.045, 0.008));
        c = mix(c, vec3(0.003, 0.004, 0.012), smoothstep(0.10, 0.14, up) * smoothstep(0.22, 0.30, along));
        return mix(c, vec3(0.95, 0.62, 0.01), smoothstep(0.90, 0.99, along) * (1.0 - smoothstep(0.10, 0.26, abs(up))));
    }
    if (kind == 3u) // yellow tang
        return mix(vec3(0.80, 0.47, 0.004), vec3(0.72, 0.36, 0.003), smoothstep(0.2, 0.9, along));
    if (kind == 4u) { // butterflyfish
        c = mix(vec3(0.88, 0.86, 0.78), vec3(0.95, 0.60, 0.01), smoothstep(0.45, 0.72, along + up * 0.8));
        const float lines = sin((along - 0.9 * up) * 62.0);
        c = mix(c, vec3(0.05, 0.05, 0.07), smoothstep(0.72, 0.95, lines) * (1.0 - smoothstep(0.7, 0.85, along)));
        c = mix(c, vec3(0.004), band(along, 0.165, 0.060, 0.008));
        return mix(c, vec3(0.004), band(along, 0.97, 0.035, 0.008));
    }
    if (kind == 5u) { // parrotfish
        const float net = pits(vec3(along * 17.0, up * 17.0, 0.5)).y;
        c = mix(vec3(0.85, 0.28, 0.38), vec3(0.02, 0.46, 0.42), smoothstep(0.03, 0.10, net));
        return mix(c, vec3(0.10, 0.62, 0.50), 1.0 - smoothstep(0.12, 0.25, along));
    }
    c = mix(vec3(0.95, 0.26, 0.012), vec3(0.88, 0.16, 0.006), smoothstep(-0.2, 0.2, up)); // clownfish
    const vec2 stripes[3] = vec2[3](vec2(0.29, 0.085), vec2(0.60, 0.095), vec2(0.955, 0.055));
    for (int i = 0; i < 3; ++i) {
        const float bent = along - cos(up * 7.0) * 0.03;
        c = mix(c, vec3(0.004), band(bent, stripes[i].x - 0.03, stripes[i].y + 0.035, 0.006));
        c = mix(c, vec3(0.92, 0.93, 0.95), band(bent, stripes[i].x - 0.03, stripes[i].y, 0.006));
    }
    return mix(c, vec3(0.006, 0.005, 0.005), smoothstep(0.86, 0.97, fin));
}

const vec3 kEyes[7] = vec3[7](vec3(0.11, 0.030, 0.030), vec3(0.11, 0.030, 0.030), vec3(0.13, 0.055, 0.026),
                              vec3(0.16, 0.075, 0.028), vec3(0.165, 0.045, 0.030), vec3(0.15, 0.065, 0.020),
                              vec3(0.13, 0.040, 0.034));

vec3 coat(uint kind, vec3 part, float own, out float bare)
{
    const float along = part.x, up = part.y, fin = part.z;
    vec3 c = paintOf(kind, along, up, fin);
    const float flecks = cloud(vec3(along, up, own) * 26.0, 4, 0.7);
    c = mix(c, mix(c, vec3(0.02, 0.02, 0.015), 0.72), 0.5 * (1.0 - smoothstep(0.36, 0.62, flecks)));
    c = mix(c, vec3(0.015, 0.02, 0.02), 0.40 * smoothstep(0.02, 0.24, up));
    const float gill = abs(sqrt((along - 0.12) * (along - 0.12) + up * up * 0.7) - 0.135);
    c = mix(c, vec3(0.02, 0.012, 0.008), 0.55 * (1.0 - smoothstep(0.0, 0.010, gill)) * smoothstep(0.14, 0.20, along));
    const vec3 eye = kEyes[min(kind, 6u)];
    const float far = length(vec2(along, up) - eye.xy);
    bare = fin < 0.02 ? 1.0 : 0.0;
    c = mix(c, vec3(0.75, 0.62, 0.30), bare * (1.0 - smoothstep(eye.z * 0.92, eye.z * 1.05, far)));
    c = mix(c, vec3(0.004, 0.004, 0.006), bare * (1.0 - smoothstep(eye.z * 0.60, eye.z * 0.72, far)));
    const float rib = sin((up + along * 1.3) * 190.0);
    return mix(c, vec3(0.01), fin > 0.3 ? (rib + 1.0) * 0.16 : 0.0);
}

// a photo laid on from three sides, each where the surface looks that way
vec3 sides(sampler2D s, vec3 p, vec3 w)
{
    return texture(s, p.zy).rgb * w.x + texture(s, p.xz).rgb * w.y + texture(s, p.xy).rgb * w.z;
}

vec3 bumped(sampler2D s, vec3 p, vec3 w, vec3 n, float much)
{
    const vec2 x = texture(s, p.zy).rg * 2.0 - 1.0, y = texture(s, p.xz).rg * 2.0 - 1.0, z = texture(s, p.xy).rg * 2.0 - 1.0;
    return normalize(n + much * (vec3(0.0, x.y, x.x) * w.x + vec3(y.x, 0.0, y.y) * w.y + vec3(z.x, z.y, 0.0) * w.z));
}

// the height h (metres) laid on the surface by its slope across the screen
vec3 risen(vec3 n, float h)
{
    const vec3 dx = dFdx(vWorld), dy = dFdy(vWorld);
    const vec3 r1 = cross(dy, n), r2 = cross(n, dx);
    const float det = dot(dx, r1);
    const vec3 g = sign(det) * (dFdx(h) * r1 + dFdy(h) * r2);
    return normalize(max(abs(det), 1e-12) * n - g);
}

void main()
{
    kSunDir = normalize(pc.sunDir.xyz);
    gRenderFlags = int(pc.misc.x + 0.5);
    gTexOv = 0.0;
    const ivec2 pix = ivec2(gl_FragCoord.xy);
    const vec3 ro = pc.camPos.xyz, p = vWorld;
    const float dist = length(p - ro);
    const vec3 rd = (p - ro) / max(dist, 1e-4);
    gUnderwater = true; // (sea_pass.cpp draws only then)
    const uint kind = vInfo >> 16, skin = vInfo & 255u;
    const float own = float((vInfo >> 8) & 255u) / 255.0;

    vec3 n = normalize(vNormal);
    if (dot(n, rd) > 0.0 && kind != 4u && kind != 2u) // fins, blades and fans have two sides
        n = -n;
    const float wide = length(fwidth(p)); // what one pixel covers
    vec3 bump = n, colour;
    float rough = 0.8, shine = 0.03, open = 1.0, through = 0.0, beach = 0.0;

    if (kind == 4u || kind == 2u) {
        vec3 w = pow(abs(n), vec3(4.0));
        w /= w.x + w.y + w.z;
        if (kind == 4u) {
            const vec3 q = p / 1.7;
            vec3 stone = sides(uReef, q, w);
            stone = mix(vec3(dot(stone, vec3(0.333))), stone, 0.55); // (the picture is orange, reef rock is not)
            stone *= vec3(0.46, 0.42, 0.38) * 1.7 * (0.75 + 0.5 * vnoise(p.xz * 0.9)); // (its lime and sponge)
            const float close = 1.0 - smoothstep(1.5, 6.0, dist); // (an arm's length away the picture alone is a blur)
            if (close > 0.0)
                stone *= mix(1.0, 0.40 + 1.5 * dot(sides(uReef, p / 0.37 + 0.2, w), vec3(0.333)), 0.75 * close);
            const vec3 tint = mix(vec3(1.0, 0.92, 0.80), vec3(0.84, 0.96, 1.02), smoothstep(0.3, 0.7, vnoise(p.xz * 0.31 + 4.0)));
            const vec2 sq = p.xz / 2.2;
            vec3 sand = texture(uSand, sq).rgb * mix(vec3(1.0), texture(uSand, sq.yx * 0.37 + 0.3).rgb * 2.2, 0.35);
            sand *= vec3(2.1, 2.05, 1.95) * 2.6;
            // the film's lane: ripples that wander, darker in their hollows
            const float wave = dot(p.xz, vec2(0.93, 0.37)) * 23.0 + 5.0 * vnoise(p.xz * 0.8) + 2.3 * sin(p.x * 1.7 + p.z * 0.6);
            const float fine = 1.0 - smoothstep(0.03, 0.12, wide);
            const float crest = 0.5 + 0.5 * sin(wave), scour = smoothstep(0.30, 0.70, vnoise(p.xz * 0.24 + 21.0)) * fine;
            sand *= mix(1.0, 0.72 + 0.42 * crest, scour);
            // sand lies in the rock's hollows
            const float lies = vPart.x + (dot(stone, vec3(0.6)) - 0.35) * 0.9 - 0.5 * smoothstep(0.82, 0.97, n.y) * (1.0 - vPart.x);
            const float rocky = smoothstep(0.30, 0.62, lies);
            colour = mix(sand, stone * tint, rocky);
            // round the isle it is the beach's own bed, and only further out the film's
            beach = (1.0 - rocky) * (1.0 - 0.6 * smoothstep(1.0, 16.0, max(abs(p.x), abs(p.z)) - 0.5 * pc.b.x));
            const vec3 sn = texture(uSandN, sq).rgb * 2.0 - 1.0;
            bump = mix(normalize(n + vec3(sn.x, 0.0, sn.y) * 0.5 + vec3(0.93, 0.0, 0.37) * 0.35 * cos(wave) * scour),
                       bumped(uReefN, p / 0.37 + 0.2, w, bumped(uReefN, q, w, n, 1.5), 0.9 * close), rocky);
            open = mix(1.0, 0.55 + 0.9 * dot(sides(uReef, q, w), vec3(0.5)), rocky);
        } else { // the sharp rocks: brown on top, ochre where they broke, dark in the joints
            const vec3 q = p / 1.1 + own * 7.0;
            const vec3 photo = sides(uStone, q, w);
            const float top = smoothstep(0.30, 0.75, n.y);
            const vec3 tint = mix(vec3(0.90, 0.84, 0.72), vec3(0.52, 0.48, 0.42), top) * (0.62 + 0.38 * smoothstep(0.25, 0.75, vnoise(p.xz * 1.1 + p.y)));
            colour = mix(photo, vec3(dot(photo, vec3(0.333))) * vec3(1.06, 1.0, 0.92), 0.34) * tint * 0.9;
            // the sea has settled on it: pink lime and green fur in patches
            const float grown = smoothstep(0.52, 0.66, cloud(p * 1.7, 4, 0.6)) * (0.25 + 0.75 * top);
            const vec3 moss = mix(vec3(0.30, 0.13, 0.17), vec3(0.12, 0.17, 0.06), smoothstep(0.4, 0.6, vnoise(p.xz * 0.7 + 9.0)));
            colour = mix(colour, moss * (0.6 + photo.g), 0.62 * grown);
            bump = bumped(uStoneN, q, w, n, 0.8);
            open = clamp(vPart.x, 0.45, 1.0);
        }
    } else if (kind == 1u) {
        float bare;
        const vec3 part = vec3(vPart.x, vPart.y, vPart.z);
        colour = coat(skin, part, own, bare);
        rough = 0.36;
        shine = 0.05;
        through = 0.35 * smoothstep(0.3, 1.0, part.z);
        const float scales = pits(vec3(part.xy * 95.0, 0.5)).x;
        if (wide < 0.0012)
            bump = risen(n, 0.0012 * vSize * scales * bare);
    } else {
        const Skin s = uSkins[skin];
        const vec3 q = vRest;
        const float far = smoothstep(0.004, 0.016, wide); // its grain is finer than a pixel there
        const float spots = cloud(q * 7.0 + own * 3.0, 3, 0.5);
        const float fine = far < 1.0 ? mix(cloud(q * 38.0, 4, 0.65), 0.5, far) : 0.5;
        colour = mix(s.low.rgb, s.tip.rgb, pow(clamp(vPart.x, 0.0, 1.0), 1.7));
        colour = mix(colour, 0.35 * s.low.rgb, 0.55 * smoothstep(0.42, 0.68, spots));
        colour = mix(colour, 0.30 * s.low.rgb, 0.55 * (1.0 - smoothstep(0.35, 0.62, fine)));
        if (s.more.x > 0.5) { // a brain coral's ridges
            const vec3 warp = q * 9.0 + 1.2 * (vec3(noise3(q * 9.0 + 3.0), noise3(q * 9.0 + 7.0), noise3(q * 9.0 + 13.0)) - 0.5);
            const float ridge = abs(sin(noise3(warp) * 42.0));
            colour = mix(colour, s.tip.rgb, (1.0 - ridge) * (1.0 - 0.6 * far));
            colour *= mix(0.55 + 0.45 * smoothstep(0.0, 0.7, 1.0 - ridge), 0.75, far);
            if (far < 1.0)
                bump = risen(n, -0.012 * s.tip.w * ridge * vSize * (1.0 - far));
        } else if (kind == 0u && far < 1.0) {
            const float polyp = 1.0 - pits(q * s.low.w).x;
            colour *= 0.80 + 0.40 * smoothstep(0.25, 0.75, polyp) * (1.0 - far) + 0.20 * far;
            bump = risen(n, 0.010 * s.tip.w * (polyp + 1.4 * fine) * vSize * (1.0 - far));
        }
        // (its hue turns a little from one to the next)
        colour = shifted(colour, -0.03 + 0.06 * own, 0.62 + 0.46 * own, 0.95);
        rough = s.more.y;
        // light gets lost between the branches
        open = kind == 3u ? 0.45 + 0.55 * vPart.x : 0.42 + 0.58 * smoothstep(0.0, 0.75, vPart.x);
        if (s.more.x > 0.5)
            open = 0.55 + 0.45 * smoothstep(-0.05, 0.12, vRest.y);
        through = kind == 3u ? 0.5 : 0.12;
    }

    // LIGHT. The sun comes through the surface as a moving net (kSunDir leads to it), the rest
    // from the whole bright water above; the sand throws some back up.
    const float deep = max(kWaterLevel - p.y, 0.0);
    const vec2 up = p.xz + kSunDir.xz / max(kSunDir.y, 0.25) * deep * 0.75;
    const float net = causticAt(up * 0.62, pc.misc.y * 0.9);
    const float sharp = exp(-deep * 0.10) * (1.0 - smoothstep(0.05, 0.25, wide));
    const float sunny = mix(1.0, 0.52 + 1.55 * net, clamp(sharp + 0.25, 0.0, 1.0));
    const vec3 sunDir = normalize(vec3(kSunDir.x * 0.75, max(kSunDir.y, 0.05), kSunDir.z * 0.75)); // (bent by the water)
    const float facing = max(dot(bump, sunDir), 0.0);
    const float behind = through * max(dot(-bump, sunDir), 0.0);
    const vec3 sun = sunCol() * exp(-deep * vec3(0.060, 0.018, 0.014)) * sunny;
    const vec3 sky = skyIrradiance(vec3(0.0, 1.0, 0.0)) * vec3(0.72, 1.0, 1.02) * dayAmbient(0.0);
    const float hemi = 0.55 + 0.45 * bump.y;
    vec3 lit = sun * (facing + behind) * mix(open, 1.0, 0.45) + sky * open * (0.45 + 0.70 * hemi);
    lit += sun * vec3(0.80, 0.95, 0.95) * (0.07 + 0.12 * (1.0 - hemi)) * open; // thrown about by the water and the sand
    // the water's own light, all that is left of it at dusk and by night
    lit += vec3(0.10, 0.30, 0.36) * exp(-deep * vec3(0.20, 0.07, 0.04)) * seaDay(kSunDir.y) * open * (0.55 + 0.45 * hemi) *
           (1.0 - smoothstep(0.0, 0.45, kSunDir.y));
    lit += moonLight(bump, open);
    vec3 col = colour * lit;
    const vec3 h = normalize(sunDir - rd);
    const float gloss = 2.0 / max(rough * rough * rough * rough, 0.002) - 2.0;
    col += sun * facing * shine * (gloss + 8.0) * 0.04 * pow(max(dot(bump, h), 0.0), gloss) * open;
    // in the film colours are soft: all of them have a little of the water's light in them
    col = mix(vec3(dot(col, vec3(0.299, 0.587, 0.114))), col, 0.70);
    if (beach > 0.0)
        col = mix(col, seaBedColour(p, n, 1.0, 1.0, dist), beach);
    col = underwaterFog(col, dist, seaLitTo(p));

    // nearer than what the voxels put here (one writer to a pixel: the depth pass went before)
    const vec4 there = imageLoad(uOutGPos, pix);
    const bool stands = !(there.xyz == vec3(0.0));
    if (p.y > kWaterLevel - 0.004 || (stands && dot(there.xyz - ro, rd) < dist))
        discard;
    imageStore(uOutHdr, pix, vec4(col, 1.0));
    imageStore(uOutGPos, pix, vec4(p, 1.0));
    imageStore(uOutGNorm, pix, vec4(n, 1.0));
    if ((gRenderFlags & (1 << 15)) != 0)
        imageStore(uOutMotion, pix, vec4(vBefore, 1.0));
}
