#version 460
#extension GL_GOOGLE_include_directive : require
// Corals, rocks, sea grass and fish, many of each at once (render/sea_pass.cpp).
#include "micro_rig.glsl"
#include "sea_place.glsl"

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aNormal;
layout(location = 2) in float aPart;
layout(location = 3) in vec2 aMore;
// per instance (voxel::SeaInstance)
layout(location = 4) in vec4 iPos;   // w: size
layout(location = 5) in vec4 iTurn;
layout(location = 6) in uint iInfo;
layout(location = 7) in float iBeat;
layout(location = 8) in vec4 iBefore;

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vRest;
layout(location = 3) out vec3 vPart;
layout(location = 4) flat out uint vInfo;
layout(location = 5) out vec3 vBefore;
layout(location = 6) flat out float vSize;
invariant gl_Position;

vec3 turned(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }

void main()
{
    const uint kind = iInfo >> 16;
    const vec4 q = normalize(iTurn);
    vec3 p = aPos, n = aNormal.xyz;
    if (kind == 1u) { // the stroke runs from its head to its tail (tools/film/reef.py: School.swim)
        const float back = 0.5 + p.z;
        const float phase = iBeat - 3.4 * back;
        p.x += 0.075 * back * back * sin(phase);
        const float bend = 0.15 * back * sin(phase) - 0.075 * 3.4 * back * back * cos(phase);
        n = normalize(n - vec3(0.0, 0.0, bend * n.x));
    }
    vec3 at = iPos.xyz + turned(q, p) * iPos.w;
    const float t = pc.misc.y;
    // the swell moves what is soft: grass most, fans and the anemone's arms a little
    const float own = float((iInfo >> 8) & 255u) * 0.0246;
    float soft = kind == 3u ? 0.20 * aPart * aPart : 0.0;
    if (kind == 0u && uint(iInfo & 255u) == kAnemone)
        soft = 0.05 * smoothstep(0.02, 0.2, aPos.y) * (0.6 + 0.4 * sin(own * 40.0 + aPos.x * 23.0));
    else if (kind == 0u && uint(iInfo & 255u) >= kFan0 && uint(iInfo & 255u) < kFan0 + 2u)
        soft = 0.030 * aPos.y * aPos.y * 4.0;
    if (soft > 0.0) {
        const float swell = dot(at.xz, vec2(0.55, 0.33));
        at.xz += soft * iPos.w * (vec2(0.9, 0.45) * sin(0.95 * t + swell) + 0.35 * vec2(sin(2.3 * t + own + at.z * 5.0), cos(1.9 * t + own + at.x * 5.0)));
    }
    vWorld = at;
    vNormal = turned(q, n);
    vRest = aPos;
    vPart = vec3(aPart, aMore * 2.0);
    vInfo = iInfo;
    vBefore = iBefore.xyz;
    vSize = iPos.w;
    gl_Position = seaPlace(at);
}
