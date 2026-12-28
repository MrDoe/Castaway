// The projection of the sea's meshes (as in glb_mesh.vert, without a mirror).
const float kSeaNear = 0.02;
vec4 seaPlace(vec3 world)
{
    const vec3 d = world - pc.camPos.xyz;
    const float zc = dot(d, pc.camFwd.xyz);
    return vec4(dot(d, pc.camRight.xyz) / (pc.a.x * pc.a.y), -dot(d, pc.camUp.xyz) / pc.a.x, zc - kSeaNear, zc);
}

// rows of the skins in models.bin (tools/sea/models.py: SKINS)
const uint kAnemone = 15u;
const uint kFan0 = 11u; // and the one after it
