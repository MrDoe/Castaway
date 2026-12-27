#ifndef VF_MICRO_MOTION_GLSL
#define VF_MICRO_MOTION_GLSL
// Where a mesh's vertex was one frame ago (needs micro_rig.glsl): the world
// table as it stood then, for the temporal anti-aliasing (taa_resolve.comp).

layout(std140, set = 0, binding = 16) readonly buffer WorldTableBefore {
    MicroWorld uWorldsBefore[];
};

// the frame asks for it (App: the temporal anti-aliasing is on)
bool motionWanted() { return (int(pc.misc.x + 0.5) & (1 << 15)) != 0; }

// micro_rig.glsl's microRebone and microShadeFromBaked, of that table
vec3 reboneBefore(int w, vec3 p, int bone)
{
    if (bone < 0)
        return p;
    const MicroBone mb = uWorldsBefore[w].bone[bone];
    return mat3(mb.r0.xyz, mb.r1.xyz, mb.r2.xyz) * p + mb.joint.xyz;
}

vec3 shadeFromBakedBefore(int w, vec3 p)
{
    if (uWorldsBefore[w].anim.w >= 0.5) {
        const mat3 A = mat3(uWorldsBefore[w].arot0.xyz, uWorldsBefore[w].arot1.xyz,
                            uWorldsBefore[w].arot2.xyz);
        p = uWorldsBefore[w].apivot.xyz + A * (p - uWorldsBefore[w].apivot.xyz) +
            uWorldsBefore[w].anim.xyz;
    }
    if (uWorldsBefore[w].pivot.w > 0.5) {
        const mat3 R = mat3(uWorldsBefore[w].rot0.xyz, uWorldsBefore[w].rot1.xyz,
                            uWorldsBefore[w].rot2.xyz);
        p = uWorldsBefore[w].pivot.xyz + R * (p - uWorldsBefore[w].pivot.xyz);
    }
    if (uWorldsBefore[w].preview.w > 0.5)
        p += uWorldsBefore[w].preview.xyz;
    return p;
}
#endif
