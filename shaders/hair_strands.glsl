// Her dry hair's strands. The hair is ribbons (tools/sophia_face/ingame/haircards.py) over a dark
// closed shell; this cuts the strands out of a ribbon. Shared by hair_layer.frag (the ribbons'
// depth: only where a strand runs) and glb_mesh.frag, which shades them.
const int kHairCards = 8; // the instance number the ribbons are drawn with (MicroSvoPass::kHairCards)

float hairHash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }
float hairNoise(vec2 p)
{
    const vec2 i = floor(p), f = smoothstep(vec2(0.0), vec2(1.0), fract(p));
    return mix(mix(hairHash(i), hairHash(i + vec2(1.0, 0.0)), f.x),
               mix(hairHash(i + vec2(0.0, 1.0)), hairHash(i + vec2(1.0, 1.0)), f.x), f.y);
}

struct HairStrand {
    bool there;
    float across; // -0.5..0.5 over the strand
    float light;  // 0..1, its own
    float outer;  // 0 the innermost ribbon .. 1 the outermost
    float along;  // 0 its root .. 1 its tip
    float tone;   // 0..1, its ribbon's
};

// uv: the place on a ribbon (haircards.py says how it is laid out); a pixel's span of uv.x
HairStrand hairStrand(vec2 uv, float pixel)
{
    const vec2 c = vec2(uv.x * 50.0, (uv.y - 0.85) * 20.0);
    const vec2 card = floor(c);
    const float seed = card.x * 7.13 + card.y * 31.7;
    HairStrand s;
    s.outer = card.x / 49.0;
    s.tone = mix(hairHash(vec2(seed, 5.0)), hairNoise(vec2(uv.x * 50.0 * 3.0, c.y * 9.0)), 0.4);
    s.along = fract(c.y) / 0.95;
    float x = (fract(c.x) - 0.5) / 0.45; // -1..1 across the ribbon
    const float side = abs(x);
    // locks: the strands draw together towards the tips; and a light wave of their own
    const float lock = hairNoise(vec2(x * 2.2 + seed, s.along * 2.5));
    x += 0.10 * (hairNoise(vec2(x * 1.5 - seed, s.along * 6.0)) - 0.5) + 0.07 * (hairNoise(vec2(x * 9.0 + seed, s.along * 17.0)) - 0.5);
    // 72 strands side by side, from afar fewer, down to a pixel wide
    const float n = 72.0 / exp2(clamp(ceil(log2(max(pixel * (50.0 / 0.9) * 72.0 * 1.05, 1.0))), 0.0, 4.0));
    const float at = (x * 0.5 + 0.5) * n, i = floor(at);
    s.across = fract(at) - 0.5;
    s.light = hairHash(vec2(i, seed + 3.0));
    const float own = hairHash(vec2(i + 50.0, seed));
    // thinner at the ribbon's sides and tips, where each strand ends at its own length
    float share = mix(0.95, 0.62, s.outer) * (1.0 - 0.75 * side * side) * mix(0.80, 1.15, lock);
    share *= 1.0 - smoothstep(0.60, 1.0, s.along + 0.35 * (own - 0.5)) * 0.97;
    if (card.x > 48.5) // the outermost: loose hairs
        share = 0.13 * (1.0 - smoothstep(0.7, 1.0, s.along));
    s.there = hairHash(vec2(i, seed + 11.0)) < share && abs(s.across) < mix(0.34, 0.5, own);
    return s;
}
