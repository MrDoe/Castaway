// A jellyfish: a bell one looks through, brighter at its edges, the rings in it, frilled arms
// under its mouth and a fringe of threads. Drawn along the view ray in a hull (glb_mesh.frag;
// tools/isle_jellyfish.py). A squat hull holds a moon jelly, a slender one a sea nettle.
// Lengths are in bell radii.

float jellyHash(float n) { return fract(sin(n * 127.1) * 43758.5453); }
float jellyNoise(vec2 p)
{
    const vec2 i = floor(p), f = p - i, u = f * f * (3.0 - 2.0 * f);
    const vec4 h = fract(sin(vec4(0.0, 1.0, 57.0, 58.0) + dot(i, vec2(1.0, 57.0))) * 43758.5453);
    return mix(mix(h.x, h.y, u.x), mix(h.z, h.w, u.x), u.y);
}
// a quick squeeze and a slow letting go, 0..1
float jellyBeat(float s)
{
    s = fract(s);
    return s < 0.28 ? smoothstep(0.0, 0.28, s) : 1.0 - smoothstep(0.28, 0.95, s);
}
// what hangs under the bell sways, more the lower it is
vec2 jellySway(float down, float t, float own)
{
    return vec2(sin(down * 1.5 - t * 0.75 + own), cos(down * 1.2 - t * 0.6 + own * 1.7)) * (0.05 + 0.10 * down) * min(down, 1.0);
}

struct Jelly {
    vec4 seen; // its light, and how much of what lies behind it hides
};
void jellyLay(inout Jelly j, vec3 col, float a)
{
    a = clamp(a, 0.0, 1.0);
    j.seen.rgb += (1.0 - j.seen.a) * a * col;
    j.seen.a += (1.0 - j.seen.a) * a;
}

// One skin of the bell where the ray goes through it. q: the place, n: its normal, inner: the
// under side, which carries the rings and canals.
void jellySkin(inout Jelly j, vec3 q, vec3 n, vec3 rd, vec2 bell, float nettle, bool inner, float fine, vec3 light, vec3 sun)
{
    const float across = length(q.xz) / bell.x, a = atan(q.z, q.x);
    const float edge = 1.0 - abs(dot(n, rd));
    const float rim = smoothstep(0.80, 0.99, across);
    const float speck = jellyNoise(vec2(a * 14.0, across * 26.0)) * 0.6 + jellyNoise(vec2(a * 43.0, across * 70.0)) * 0.4;
    vec3 tint = mix(vec3(0.72, 0.82, 0.95), vec3(0.95, 0.70, 0.42), nettle);
    float much = mix(0.085, 0.18, nettle) + mix(0.66, 0.52, nettle) * pow(edge, mix(3.2, 2.2, nettle)) + 0.05 * speck;
    // fine canals out to the rim, forked on their way
    const float n16 = abs(fract(a * 16.0 / 6.2831853 + 0.10 * sin(across * 9.0 + a * 3.0)) - 0.5) * 2.0;
    const float n48 = abs(fract(a * 48.0 / 6.2831853 + 0.16 * sin(across * 13.0 + a * 5.0)) - 0.5) * 2.0;
    const float soft = clamp(fine * 16.0, 0.02, 0.9);
    const float canal = max(smoothstep(0.90 - soft, 0.99, n16) * smoothstep(0.30, 0.42, across),
                            smoothstep(0.80 - soft, 0.99, n48) * smoothstep(0.62, 0.74, across) * 0.8) * (1.0 - 0.6 * soft);
    if (inner && nettle < 0.5) {
        much += 0.22 * canal;
        // four horseshoes, open to the outside
        const float quarter = mod(a + 0.7853982, 1.5707963) - 0.7853982;
        const vec2 c = vec2(cos(quarter), sin(quarter)) * across - vec2(0.36, 0.0);
        const float round_ = abs(length(c * vec2(1.0, 0.92)) - 0.165);
        const float open_ = smoothstep(0.55, 0.95, normalize(c + 1e-4).x);
        const float ring = smoothstep(0.052, 0.022, round_ + 0.016 * speck) * (1.0 - open_);
        const float fill = smoothstep(0.17, 0.10, length(c)) * 0.22;
        tint = mix(tint, vec3(0.86, 0.60, 0.78), clamp(ring + fill, 0.0, 1.0));
        much += 0.62 * ring + fill;
    }
    if (!inner && nettle > 0.5) { // sixteen dark wedges from the crown to the rim
        const float w = abs(fract(a * 16.0 / 6.2831853) - 0.5) * 2.0;
        const float wedge = smoothstep(0.35, 0.65, w + 0.25 * (speck - 0.5) - 0.25 * (1.0 - across)) * smoothstep(0.24, 0.40, across);
        tint = mix(tint, vec3(0.50, 0.19, 0.08), 0.85 * wedge);
        much += 0.30 * wedge;
        much += 0.12 * step(0.78, speck);
    }
    much += rim * mix(0.10, 0.18, nettle) * (0.6 + 0.4 * sin(a * mix(64.0, 32.0, nettle)));
    jellyLay(j, tint * light, much);
    if (!inner) { // the wet gleam of the water's light on it
        const float gleam = pow(max(dot(reflect(rd, n), normalize(vec3(kSunDir.x * 0.75, max(kSunDir.y, 0.05), kSunDir.z * 0.75))), 0.0), 60.0);
        j.seen.rgb += (1.0 - j.seen.a) * sun * gleam * 0.35;
    }
}

// distance to the frilled arms and the long threads under the bell; `kind`: 0 an arm, 1 a thread
float jellyUnder(vec3 q, vec2 bell, float nettle, float t, float own, float beat, out float kind)
{
    const float down = max(-q.y + 0.30 * bell.y, 0.0);
    const vec2 at = q.xz - jellySway(down, t, own);
    // four arms, a wavy sheet each, close together at the mouth
    const float armLong = mix(1.35, 4.6, nettle);
    float d = 1e3;
    for (int k = 0; k < 4; ++k) {
        const float a = (float(k) + 0.5) * 1.5707963 + 0.35 * sin(down * 1.1 + float(k) * 2.0 - t * 0.35);
        const vec2 dir = vec2(cos(a), sin(a));
        const vec2 r = at - dir * mix(0.10 + 0.20 * min(down, 1.5), 0.10 + 0.05 * down, nettle);
        const float turn = a + 1.9 * down * mix(0.5, 0.8, nettle) + float(k);
        const vec2 u = vec2(cos(turn), sin(turn));
        const float s = dot(r, u);
        const float wide = 0.17 * (1.0 - smoothstep(0.55, 1.0, down / armLong)) * smoothstep(-0.1, 0.35, down) + 0.012;
        const float frill = 0.055 * sin(down * 21.0 + float(k) * 1.7 + 2.0 * sin(s * 13.0)) * smoothstep(0.1, 1.0, abs(s) / wide);
        const vec2 b = abs(vec2(s, dot(r, vec2(-u.y, u.x)) + frill)) - vec2(wide, 0.009);
        d = min(d, length(max(b, 0.0)) + min(max(b.x, b.y), 0.0));
    }
    d = max(d, max(down - armLong, q.y - 0.55 * bell.y));
    kind = 0.0;
    // the threads from the rim: short and close on a moon jelly, long and few on a nettle
    const float count = mix(72.0, 24.0, nettle);
    const float threadLong = mix(0.42, 6.0, nettle);
    const float hang = max(-q.y, 0.0);
    const vec2 to = q.xz - jellySway(hang, t - 0.4, own);
    const float ang = atan(to.y, to.x) / 6.2831853 * count, id = floor(ang);
    const float h = jellyHash(mod(id, count) + own);
    const float r = length(to);
    const float ring = bell.x * (0.97 - 0.10 * hang * (1.0 - nettle)) * (1.0 - 0.06 * hang * nettle) + (h - 0.5) * 0.30 * hang * nettle +
                       0.05 * sin(hang * 3.0 - t * 1.1 + h * 6.28) * min(hang, 1.0);
    const float side = (ang - id - 0.5 - 0.30 * sin(hang * 2.1 - t * 0.8 + h * 6.28) * min(hang * 1.3, 1.0)) * 6.2831853 / count * max(r, 0.05);
    float thread = length(vec2(r - ring, side)) - mix(0.006, 0.011, nettle) * (1.0 - 0.6 * hang / threadLong);
    thread = max(thread, max(hang - threadLong * (0.55 + 0.45 * h), q.y - 0.02));
    if (thread < d) {
        d = thread;
        kind = 1.0;
    }
    return d;
}

// rgb: its light; a: how much of what lies behind it hides. foot, height, wide: the hull's
// (glb_mesh.vert); own: a number of its own; pix: the width of a pixel a metre off.
vec4 jellyAlong(vec3 ro, vec3 rd, vec3 foot, float height, float wide, float t, float own, float pix, float solid, vec3 light, vec3 sun)
{
    const float nettle = smoothstep(5.0, 8.0, height / wide);
    const float R = wide * 1.12;
    const float beat = jellyBeat(t * mix(0.36, 0.42, nettle) + own * 0.37);
    const vec2 bell = vec2(1.0 - 0.20 * beat, mix(0.46, 0.80, nettle) + 0.16 * beat);
    // it leans a little, and rises with each beat
    const vec2 lean = 0.16 * vec2(sin(t * 0.21 + own), cos(t * 0.17 + own * 2.0));
    const vec3 up = normalize(vec3(lean.x, 1.0, lean.y));
    const vec3 side = normalize(cross(up, vec3(0.0, 0.0, 1.0)));
    const mat3 turn = transpose(mat3(side, up, cross(side, up)));
    const vec3 mid = foot + vec3(0.0, height - R * (mix(0.72, 1.06, nettle) - 0.05 * beat), 0.0);
    const vec3 o = turn * (ro - mid) / R, d = turn * rd;
    const float stop = solid / R;
    Jelly j;
    j.seen = vec4(0.0);

    // the bell: an outer and an under skin, halves of two egg shapes over the rim
    float cut[4];
    vec4 skin[4]; // normal, and which
    int cuts = 0;
    for (int s = 0; s < 2; ++s) {
        const vec3 half_ = vec3(bell.x, bell.y, bell.x) * (s == 0 ? vec3(1.0) : vec3(0.965, 0.68, 0.965));
        const vec3 oo = o / half_, dd = d / half_;
        const float a = dot(dd, dd), b = dot(oo, dd), c = dot(oo, oo) - 1.0, h = b * b - a * c;
        if (h <= 0.0)
            continue;
        for (int e = -1; e <= 1; e += 2) {
            const float at = (-b + float(e) * sqrt(h)) / a;
            const vec3 q = o + d * at;
            if (at > 0.0 && at < stop && q.y > -0.03 - 0.02 * sin(atan(q.z, q.x) * 16.0)) {
                cut[cuts] = at;
                skin[cuts++] = vec4(normalize(q / (half_ * half_)), float(s));
            }
        }
    }
    for (int i = 1; i < cuts; ++i) // nearest first
        for (int k = i; k > 0 && cut[k] < cut[k - 1]; --k) {
            const float c = cut[k]; cut[k] = cut[k - 1]; cut[k - 1] = c;
            const vec4 n = skin[k]; skin[k] = skin[k - 1]; skin[k - 1] = n;
        }

    // what hangs under it, in the round room below the bell
    const float reach = 1.35, low = -(height / R);
    float from = 1e9, to = -1e9;
    {
        const float a = dot(d.xz, d.xz), b = dot(o.xz, d.xz), c = dot(o.xz, o.xz) - reach * reach, h = b * b - a * c;
        if (h > 0.0 && a > 1e-6) {
            from = (-b - sqrt(h)) / a;
            to = (-b + sqrt(h)) / a;
            const float y0 = (low - o.y) / d.y, y1 = (0.6 * bell.y - o.y) / d.y;
            from = max(from, min(y0, y1));
            to = min(to, max(y0, y1));
        }
    }
    from = max(from, 0.0);
    to = min(to, stop);
    int next = 0;
    float at = from;
    const vec3 armTint = mix(vec3(0.80, 0.84, 0.96), vec3(0.98, 0.78, 0.58), nettle);
    const vec3 threadTint = mix(vec3(0.82, 0.88, 1.0), vec3(0.78, 0.36, 0.20), nettle);
    for (int i = 0; i < 72 && at < to && j.seen.a < 0.96; ++i) {
        while (next < cuts && cut[next] < at) {
            const vec3 q = o + d * cut[next];
            jellySkin(j, q, skin[next].xyz, d, bell, nettle, skin[next].w > 0.5, pix * cut[next], light, sun);
            ++next;
        }
        const vec3 q = o + d * at;
        float kind;
        const float gap = jellyUnder(q, bell, nettle, t, own, beat, kind);
        const float px = max(pix * at, 0.002);
        const float cover = clamp(0.5 - gap / px, 0.0, 1.0);
        if (cover > 0.0) {
            const float down = clamp(-q.y / mix(1.35, 4.6, nettle), 0.0, 1.0);
            const float thick = kind > 0.5 ? mix(0.30, 0.55, nettle) * min(1.0, 0.012 / px + 0.25) : mix(0.34, 0.42, nettle);
            jellyLay(j, (kind > 0.5 ? threadTint : armTint) * light * (1.0 - 0.25 * down), cover * thick);
        }
        at += max(abs(gap) * 0.62, max(px, 0.022));
    }
    for (; next < cuts; ++next)
        jellySkin(j, o + d * cut[next], skin[next].xyz, d, bell, nettle, skin[next].w > 0.5, pix * cut[next], light, sun);
    return j.seen;
}
