#version 460
#extension GL_GOOGLE_include_directive : require
// The depth prepass of the hair ribbons (hair_strands.glsl): depth only where a strand runs.
#include "hair_strands.glsl"
layout(location = 4) in vec2 vUV;

void main()
{
    if (!hairStrand(vUV, length(vec2(dFdx(vUV.x), dFdy(vUV.x)))).there)
        discard;
}
