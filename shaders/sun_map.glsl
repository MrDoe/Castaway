// The sun map (render/micro_sun_map.cpp): how much of the sun the meshes - figures,
// animals, things - let through to a place. Two pictures side by side along the
// sunlight, lights.sunMap[k] = centre and half width of each (w = 0: none this frame).
// Include after common_base.glsl.
layout(set = 0, binding = 46) uniform sampler2D uSunMap;

const float kSunMapDepth = 48.0; // m to each side of the centre (micro_svo_pass.hpp)

// `skip`: what stands nearer than this towards the sun casts nothing here (m); a
// figure leaves itself out so.
float sunMapVis(vec3 p, vec3 n, float skip)
{
    if (lights.sunMap[0].w <= 0.0 || kSunDir.y <= 0.0 || (p.y < kWaterLevel && !gUnderwater))
        return 1.0;
    // seen by a diver: the waves throw the light about, so its edge is far softer
    const bool sea = p.y < kWaterLevel;
    const float most = sea ? 0.30 : 0.11; // m
    const vec3 f = -normalize(kSunDir);
    const vec3 r = normalize(cross(abs(f.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), f));
    const vec3 u = cross(f, r);
    const float size = float(textureSize(uSunMap, 0).y);
    int k = 0;
    vec3 q;
    float half_ = 0.0, edge = 0.0, texel = 0.0;
    for (; k < 2; ++k) {
        half_ = lights.sunMap[k].w;
        texel = 2.0 * half_ / size;
        // off the surface by its texels, or a slanting one shades itself
        q = p + n * (0.006 + 1.5 * texel) - lights.sunMap[k].xyz;
        q = vec3(dot(q, r), dot(q, u), dot(q, f));
        edge = max(abs(q.x), abs(q.y)) + 0.25;
        if (edge < half_)
            break;
    }
    if (k == 2)
        return 1.0;
    const float d = 0.5 + 0.5 * (q.z - 0.008 - texel - skip) / kSunMapDepth;
    const vec2 at = vec2((q.x / half_ * 0.5 + 0.5 + float(k)) * 0.5, q.y / half_ * 0.5 + 0.5);
    const vec2 perMetre = vec2(0.25, 0.5) / half_;

    // what stands before the sun, and how far off: nothing for nearly every pixel
    const vec2 dirs[8] = vec2[8](vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(-1.0, 0.0), vec2(0.0, -1.0),
                                 vec2(0.354, 0.354), vec2(-0.354, 0.354), vec2(-0.354, -0.354), vec2(0.354, -0.354));
    float sum = 0.0, count = 0.0;
    for (int i = -1; i < 8; ++i) {
        const vec4 z = textureGather(uSunMap, at + (i < 0 ? vec2(0.0) : dirs[i] * max(most, 2.0 * texel) * perMetre));
        const vec4 before = vec4(lessThan(z, vec4(d)));
        sum += dot(before, z);
        count += dot(before, vec4(1.0));
    }
    if (count < 0.5)
        return 1.0;
    // the farther off, the softer its edge
    const float gap = (d - sum / count) * 2.0 * kSunMapDepth + skip;
    const float wide = clamp(0.006 + (sea ? 0.16 : 0.035) * gap, 1.2 * texel, max(most, 2.0 * texel));
    float lit = 0.0;
    for (int i = 0; i < 20; ++i) {
        const float a = float(i) * 2.399963;
        const vec2 uv = at + vec2(cos(a), sin(a)) * sqrt((float(i) + 0.5) / 20.0) * wide * perMetre;
        const vec4 z = vec4(greaterThanEqual(textureGather(uSunMap, uv), vec4(d)));
        const vec2 fr = fract(uv * vec2(2.0 * size, size) - 0.5);
        lit += mix(mix(z.w, z.z, fr.x), mix(z.x, z.y, fr.x), fr.y);
    }
    lit /= 20.0;
    if (sea)
        lit = mix(1.0, lit, 0.75 * exp(-0.12 * gap));
    return k == 1 ? mix(lit, 1.0, smoothstep(0.85, 1.0, edge / half_)) : lit;
}
