#version 460
// Tree leaf cards (fragment stage): the photo is cut out by its alpha, hidden
// behind whatever the world has already drawn, and depth tested against the
// other leaves. What survives goes into the targets of the card composite
// (fur_composite.comp) with a large alpha, so that it covers its pixel.

layout(set = 0, binding = 14, rgba16f) uniform readonly highp image2D uOutGPos;
layout(set = 0, binding = 22) uniform sampler2DArray uTexAtlas;

layout(push_constant) uniform PC {
    vec4 camPos;
    vec4 camRight;
    vec4 camUp;
    vec4 camFwd;
    vec4 a;
    vec4 b;
    vec4 sunDir;
    vec4 misc;
} pc;

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vN;
layout(location = 2) in vec2 vUV;
layout(location = 3) flat in vec4 vCard; // layer, openness, seed, 0 = leaves, else 1 + how the limb is cut
layout(location = 4) flat in vec3 vTint;
layout(location = 6) in vec3 vMove;
layout(location = 7) flat in vec4 vEndA; // bark: xyz, radius
layout(location = 8) flat in vec4 vEndB;
layout(location = 9) flat in vec2 vRun;

layout(location = 0) out vec4 oA;
layout(location = 1) out vec4 oB;
layout(location = 2) out vec4 oC;
layout(location = 3) out vec4 oD;
layout(location = 4) out vec4 oE;

const float kWaterLevel = -0.9;
const float kCover = 6.0; // 1 - exp(-6): the composite's coverage is whole

bool hidden(vec3 rd, vec3 at, float slack)
{
    const vec4 gp = imageLoad(uOutGPos, ivec2(gl_FragCoord.xy));
    return !(gp.xyz == vec3(0.0)) &&
           dot(at - pc.camPos.xyz, rd) > dot(gp.xyz - pc.camPos.xyz, rd) + slack;
}

// Ray against a rounded cone (Inigo Quilez): returns the distance, or -1.
float roundedCone(vec3 ro, vec3 rd, vec3 pa, vec3 pb, float ra, float rb, out vec3 n)
{
    const vec3 ba = pb - pa, oa = ro - pa, ob = ro - pb;
    const float rr = ra - rb;
    const float m0 = dot(ba, ba), m1 = dot(ba, oa), m2 = dot(ba, rd), m3 = dot(rd, oa);
    const float m5 = dot(oa, oa), m6 = dot(ob, rd), m7 = dot(ob, ob);
    const float d2 = m0 - rr * rr;
    const float k2 = d2 - m2 * m2;
    const float k1 = d2 * m3 - m1 * m2 + m2 * rr * ra;
    const float k0 = d2 * m5 - m1 * m1 + m1 * rr * ra * 2.0 - m0 * ra * ra;
    const float h = k1 * k1 - k0 * k2;
    n = vec3(0.0);
    // one ball holds the other: only the larger one is there
    if (d2 > 0.0) {
        if (h < 0.0)
            return -1.0;
        const float t = (-sqrt(h) - k1) / k2;
        const float y = m1 - ra * rr + t * m2;
        if (y > 0.0 && y < d2) {
            n = normalize(d2 * (oa + t * rd) - ba * y);
            return t;
        }
    }
    const float h1 = m3 * m3 - m5 + ra * ra;
    const float h2 = m6 * m6 - m7 + rb * rb;
    float t = 1e9;
    if (h1 > 0.0) {
        t = -m3 - sqrt(h1);
        n = (oa + t * rd) / ra;
    }
    if (h2 > 0.0) {
        const float tb = -m6 - sqrt(h2);
        if (tb < t) {
            t = tb;
            n = (ob + t * rd) / rb;
        }
    }
    return t < 1e8 ? t : -1.0;
}

// Ray against a cone cut flat at both ends (Inigo Quilez): the distance, or -1. Both cuts are
// square to `up`; the ends need not lie straight over one another.
float cutCone(vec3 ro, vec3 rd, vec3 pa, vec3 pb, float ra, float rb, vec3 up, out vec3 n, out bool face)
{
    const float high = dot(pb - pa, up);
    const vec3 lean = (pb - pa) / high - up; // pushed upright, traced, and pushed back
    const vec3 oa = ro - pa - lean * dot(ro - pa, up), ba = up * high, ob = oa - ba;
    rd -= lean * dot(rd, up);
    const float far = 1.0 / length(rd);
    rd *= far;
    const float m0 = dot(ba, ba), m1 = dot(oa, ba), m2 = dot(rd, ba), m3 = dot(rd, oa), m5 = dot(oa, oa), m9 = dot(ob, ba);
    face = true;
    if (m1 < 0.0) {
        const vec3 q = oa * m2 - rd * m1;
        if (dot(q, q) < ra * ra * m2 * m2) {
            n = -up * sign(high);
            return -m1 / m2 * far;
        }
    } else if (m9 > 0.0) {
        const float t = -m9 / m2;
        const vec3 q = ob + rd * t;
        if (dot(q, q) < rb * rb) {
            n = up * sign(high);
            return t * far;
        }
    }
    face = false;
    const float rr = ra - rb, hy = m0 + rr * rr;
    const float k2 = m0 * m0 - m2 * m2 * hy;
    const float k1 = m0 * m0 * m3 - m1 * m2 * hy + m0 * ra * (rr * m2);
    const float k0 = m0 * m0 * m5 - m1 * m1 * hy + m0 * ra * (rr * m1 * 2.0 - m0 * ra);
    const float h = k1 * k1 - k2 * k0;
    if (h < 0.0)
        return -1.0;
    const float t = (-k1 - sqrt(h)) / k2;
    const float y = m1 + t * m2;
    if (y < 0.0 || y > m0)
        return -1.0;
    n = m0 * (m0 * (oa + t * rd) + rr * ba * ra) - ba * hy * y;
    n = normalize(n - up * dot(lean, n));
    return t * far;
}

float grain(vec2 p)
{
    const vec2 i = floor(p), f = smoothstep(0.0, 1.0, p - i);
    const vec4 h = fract(sin(vec4(dot(i, vec2(127.1, 311.7)), dot(i + vec2(1, 0), vec2(127.1, 311.7)),
                                  dot(i + vec2(0, 1), vec2(127.1, 311.7)), dot(i + vec2(1, 1), vec2(127.1, 311.7)))) * 43758.5453);
    return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y);
}

// Freshly cut wood at `q` (m, across the limb from its middle) and `along` it: a sawn-looking
// face shows its rings, the slopes the axe has left its chips' flat scars, which tilt `n`.
vec3 cutWood(vec2 q, float along, vec3 axis, float radius, bool face, inout vec3 n)
{
    const float r = length(q) * (1.0 + 0.10 * (grain(q * 30.0 + vCard.z * 90.0) - 0.5));
    const float ring = 0.5 + 0.5 * sin(r * 6.2831853 / 0.011 + 3.0 * vCard.z);
    const vec3 light = vec3(0.62, 0.43, 0.24), dark = vec3(0.44, 0.26, 0.12);
    const float turn = atan(q.y, q.x);
    if (face) {
        const vec3 c = mix(light, dark, 0.5 * ring) * mix(vec3(0.80, 0.72, 0.62), vec3(1.0), smoothstep(0.0, 0.35, r / radius));
        return c * (0.80 + 0.25 * grain(q * 160.0) + 0.15 * grain(q * 25.0));
    }
    // scars about 5 cm wide and high, each row set off from the last
    const vec2 at = vec2(turn * radius, along);
    const vec2 bent = at + 0.035 * vec2(grain(at * 26.0), grain(at * 26.0 + 9.0)); // no two alike
    const float row = floor(bent.y / 0.05 + 0.8 * bent.x / 0.05);
    const vec2 cell = vec2(floor(bent.x / 0.07 + 0.37 * row), row);
    const vec2 h = fract(sin(vec2(dot(cell, vec2(127.1, 311.7)), dot(cell, vec2(269.5, 183.3)))) * 43758.5453);
    n = normalize(n + 0.35 * (h.x - 0.5) * cross(axis, n) + 0.35 * (h.y - 0.5) * axis);
    const float fibre = grain(vec2(turn * radius * 420.0, along * 22.0)) * 0.6 + grain(vec2(turn * radius * 130.0, along * 9.0)) * 0.4;
    return mix(light, dark, 0.70 * (1.0 - fibre) + 0.10 * h.x) * (0.90 + 0.14 * h.y);
}

// A length of trunk or limb: traced round, textured round its own axis.
void barkMain(vec3 rd)
{
    vec3 n;
    const int cut = int(vCard.w + 0.5) - 1;
    bool face = false;
    float t = (cut & 4) != 0 ? cutCone(pc.camPos.xyz, rd, vEndA.xyz, vEndB.xyz, vEndA.w, vEndB.w, vTint, n, face)
                             : roundedCone(pc.camPos.xyz, rd, vEndA.xyz, vEndB.xyz, vEndA.w, vEndB.w, n);
    if (cut != 0 && (cut & 4) == 0) { // its round end gives way to a flat one
        const vec3 way = normalize(vEndB.xyz - vEndA.xyz);
        for (int e = 0; e < 2; ++e) {
            const vec4 end = e == 0 ? vEndB : vEndA;
            const vec3 out_ = e == 0 ? way : -way;
            if ((cut & (1 << e)) == 0 || (t > 0.0 && dot(pc.camPos.xyz + rd * t - end.xyz, out_) <= 0.0))
                continue;
            const float to = dot(end.xyz - pc.camPos.xyz, out_) / min(dot(rd, out_), -1e-4);
            t = -1.0;
            if (dot(rd, out_) < 0.0 && to > 0.0 && distance(pc.camPos.xyz + rd * to, end.xyz) <= end.w) {
                t = to;
                n = out_;
                face = true;
                break;
            }
        }
    }
    if (t <= 0.05)
        discard;
    const vec3 p = pc.camPos.xyz + rd * t;
    if ((int(pc.misc.x + 0.5) & 65536) != 0 && p.y > kWaterLevel + 0.01)
        discard; // a trunk is cut where it is seen, not where its card hangs
    const vec3 ba = vEndB.xyz - vEndA.xyz;
    const bool hewn = face || (cut & 4) != 0;
    const vec3 axis = (cut & 4) != 0 ? vTint : normalize(ba); // (hewn wood keeps the way of its stem there)
    const float along = dot(p - vEndA.xyz, axis) / max(dot(ba, axis), 1e-3);
    const float radius = mix(vEndA.w, vEndB.w, clamp(along, 0.0, 1.0));
    // the thinner voxel wood inside may stand out a little: draw over it
    if (hidden(rd, p, 0.02 + 0.5 * radius))
        discard;
    const float vz = dot(p - pc.camPos.xyz, pc.camFwd.xyz);
    gl_FragDepth = vz / (abs(vz) + 1.0);

    const vec3 e1 = normalize(cross(axis, abs(axis.x) < 0.9 ? vec3(1, 0, 0) : vec3(0, 0, 1)));
    const float round_ = max(dot(n, -rd), 0.0);
    // the picture goes twice round; its mip from the pixel's size on the bark
    // (screen derivatives break where the angle wraps)
    const float u = atan(dot(n, cross(axis, e1)), dot(n, e1)) / 3.14159265;
    const float texels = float(textureSize(uTexAtlas, 0).x) / (3.14159265 * max(radius, 0.02));
    // (towards its rim a pixel covers ever more of it round the stem: with the front's mip that was noise)
    const float lod = log2(max(t * 2.0 * pc.a.x / pc.a.w * texels, 1.0) / max(sqrt(round_), 0.2)) - 0.6;
    // relief: the picture's alpha is the bark's height. A step of parallax
    // shifts what is seen into the furrows, the slope of the height tilts the
    // normal, and the furrows themselves lie in shade.
    const vec3 around = face ? e1 : normalize(cross(axis, n));
    const float perU = 3.14159265 * max(radius, 0.02);       // metres per u
    const float perV = max(length(ba), 1e-3) / max(abs(vRun.y), 1e-3) * sign(vRun.y);
    const float relief = hewn ? 0.0 : min(0.035, 0.35 * radius); // metres
    vec2 uv = vec2(u, vRun.x + vRun.y * along); // (no offset of its own, or the lengths of a stem would not join)
    const float facing = max(dot(n, -rd), 0.35);
    // (from a softer height: each pixel its own step into the furrows tore the picture to grains)
    const float h0 = textureLod(uTexAtlas, vec3(uv, vCard.x), max(lod + 1.5, 3.0)).a;
    uv -= vec2(dot(-rd, around) / perU, dot(-rd, axis) / perV) * ((1.0 - h0) * relief * smoothstep(0.05, 0.5, round_) / facing);
    const float fine = max(lod + 1.2, 1.5);
    const float step_ = exp2(fine) / float(textureSize(uTexAtlas, 0).x);
    const vec4 here = textureLod(uTexAtlas, vec3(uv, vCard.x), lod);
    const float hu = textureLod(uTexAtlas, vec3(uv + vec2(step_, 0.0), vCard.x), fine).a -
                     textureLod(uTexAtlas, vec3(uv - vec2(step_, 0.0), vCard.x), fine).a;
    const float hv = textureLod(uTexAtlas, vec3(uv + vec2(0.0, step_), vCard.x), fine).a -
                     textureLod(uTexAtlas, vec3(uv - vec2(0.0, step_), vCard.x), fine).a;
    vec2 slope = vec2(hu / (2.0 * step_ * perU), hv / (2.0 * step_ * perV)) * relief;
    const float steep = length(slope);
    slope *= 1.0 / (1.0 + steep); // (evenly less: cut off at a limit, all of it was equally steep, like crumpled foil)
    n = normalize(n - around * slope.x - axis * slope.y);
    vec3 tex = here.rgb * (0.55 + 0.6 * here.a);
    if (hewn) {
        const vec3 q = p - vEndA.xyz - ba * along; // from its middle there
        tex = cutWood(vec2(dot(q, e1), dot(q, cross(axis, e1))), along * length(ba), axis, radius, face, n);
        if (face && (cut & 4) == 0 && length(q) > 0.93 * radius)
            tex = here.rgb * 0.8; // the rim is bark
    }
    const vec3 sun = normalize(pc.sunDir.xyz);
    const float lit = 0.5 * max(dot(n, sun), 0.0) * vCard.y;
    const vec3 alb = tex * (hewn ? vec3(0.8) : vTint * 0.8);
    oA = vec4(kCover, kCover * lit, kCover * (0.35 + 0.35 * round_) * vCard.y, 0.0);
    oB = vec4(kCover * p, kCover); // w: a tree covers this pixel
    oC = vec4(kCover * n, kCover); // w: solid and still, no leaf (for the TAA)
    oD = vec4(kCover * alb, 0.0);
    oE = vec4(0.0); // (a limb does not move)
}

void main()
{
    const vec2 ndc = gl_FragCoord.xy / vec2(pc.a.z, pc.a.w) * 2.0 - 1.0;
    const vec3 rd = normalize(pc.camFwd.xyz + ndc.x * pc.a.x * pc.a.y * pc.camRight.xyz -
                              ndc.y * pc.a.x * pc.camUp.xyz);
    if (vCard.w > 0.5) {
        barkMain(rd);
        return;
    }
    if ((int(pc.misc.x + 0.5) & 65536) != 0 && vWorld.y > kWaterLevel + 0.01)
        discard; // above the sea, seen from in it (splat.frag draws the surface)
    gl_FragDepth = gl_FragCoord.z;
    // sharper than the default mip: a crown wants its single leaves, and TAA
    // takes care of the sparkle
    const vec4 tex = texture(uTexAtlas, vec3(clamp(vUV, 0.002, 0.998), vCard.x), -0.9);
    // the smaller mips hold less alpha: cut lower there, or far crowns thin out
    const float lod = textureQueryLod(uTexAtlas, vUV).x;
    if (tex.a < max(0.5 - 0.09 * lod, 0.18))
        discard;

    if (hidden(rd, vWorld, 0.02))
        discard;

    const vec3 sun = normalize(pc.sunDir.xyz);
    const vec3 n = normalize(vN);
    const float open = vCard.y;
    // lit on the sunny side of the crown; light through the leaves when one
    // looks towards the sun
    float lit = open * open * (0.02 + 0.36 * max(dot(n, sun), 0.0));
    lit += 0.22 * open * pow(max(dot(rd, sun), 0.0), 3.0);

    // a little greyer than the photo: living crowns are duller than one leaf
    const float lum = dot(tex.rgb, vec3(0.3, 0.55, 0.15));
    const vec3 alb = mix(vec3(lum), tex.rgb, 0.60) * 0.66 * vTint * (0.55 + 0.9 * vCard.z);

    // the third term is how much sky light reaches this leaf
    oA = vec4(kCover, kCover * lit, kCover * open * open * 0.8, 0.0);
    oB = vec4(kCover * vWorld, kCover); // w: a tree covers this pixel
    oC = vec4(kCover * n, 0.0);
    oD = vec4(kCover * alb, 0.0);
    oE = vec4(kCover * vMove, 0.0); // w = 0: not shadow-marched as grass is
}
