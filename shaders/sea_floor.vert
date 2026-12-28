#version 460
#extension GL_GOOGLE_include_directive : require
// The floor of the open sea (render/sea_pass.cpp, voxel/sea_world.hpp).
#include "micro_rig.glsl"
#include "sea_place.glsl"

layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aNormal; // w: how much of it is rock

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec3 vRest;
layout(location = 3) out vec3 vPart;
layout(location = 4) flat out uint vInfo; // skin | own chance << 8 | kind << 16 (4: floor)
layout(location = 5) out vec3 vBefore;
layout(location = 6) flat out float vSize;
invariant gl_Position;

void main()
{
    vWorld = vRest = aPos;
    vNormal = aNormal.xyz;
    vPart = vec3(clamp(aNormal.w, 0.0, 1.0), 0.0, 0.0);
    vInfo = 4u << 16;
    vBefore = vec3(0.0);
    vSize = 1.0;
    gl_Position = seaPlace(aPos);
}
