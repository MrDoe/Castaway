#pragma once
// One row of the micro worlds' table, as the shaders read it (micro_svo_pass.cpp
// fills it, micro_sun_map.cpp reads it too).
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include "voxel/micro_rig.hpp"

namespace vf {

// Mirrors the std140 MicroWorld struct in micro_overlay.comp: geo, base, lo, hi
// - four 16-byte slots per world. kMicroMaxWorlds is the shader's table size.
// 320 rows are ~1 MB, past the 64 KB a uniform buffer may be limited to, so
// the table is a storage buffer; init() checks the device limit.
inline constexpr int kMicroMaxWorlds = 320;
// One bone: the segment it occupies, and its CHAINED transform - a rigid
// one (R*p + t), because the composition of two pivot-rotations is not a
// pivot-rotation, and a child that turns about a rest joint while the parent
// moves tears at the seam.
struct alignas(16) MicroBoneRow {
    float a[4];       // the segment's start
    float b[4];       // the segment's end
    float xform[4];   // the chained transform's translation (xyz)
    float r0[4];      // the chained transform's rotation (row-major)
    float r1[4];
    float r2[4];
};

struct alignas(16) MicroWorldRow {
    // geo  = voxel, gridN, chunkM, dimY
    // base = gridBase, chunkInfoBase, dimX, dimZ   <- authored cell dims
    // lo/hi = world AABB min/max. lo.w carries the world's OFFSET into the
    // dense field buffer (in cells); hi.w is unused.
    // The cell dims matter: a chunk spans 16 cells, so the outermost chunks of
    // a small object reach past the authored grid. Those cells exist in the
    // brick but have no record behind them, and the shader must clamp its cell
    // index to the grid or it samples a filler cell - which reads as grass
    // material and turns a pale ceramic vase green.
    // preview = the live preview offset (xyz) + an active flag (w): a staged
    // Move delta for the selected micro object. The field stays where it was
    // baked and the RENDERED position is offset, so a drag is instant and
    // costs no re-bake.
    // rot0/rot1/rot2 = the live ROTATION preview's matrix (row-major) and
    // pivot = the pivot (xyz, world m) + an active flag (w). Same idea: the
    // field, the material lookup and the octree stay in the BAKED frame and
    // the RENDERED position is rotated out of it. A micro object has no world
    // owner id, so the splat pass's rotate preview cannot show it - this is
    // its only live rotation.
    // anim = the AUTONOMOUS BEHAVIOUR's offset (xyz) + an active flag (w);
    // arot0..2 = its rotation matrix (row-major) and apivot = its pivot
    // (xyz, world m). Same contract as the rotation preview: the field stays
    // in the baked frame and the transform is applied when it is sampled, so
    // a walk costs no re-bake.
    float geo[4];
    uint32_t base[4];
    float lo[4];
    float hi[4];
    float preview[4];
    float rot0[4];
    float rot1[4];
    float rot2[4];
    float pivot[4];
    float anim[4];
    float arot0[4];
    float arot1[4];
    float arot2[4];
    float apivot[4];
    // bones = the SKELETON: x = the bone count (y = the bones the rig has, z = 1: a lamp without power, nothing on it glows). The bones follow: their
    // SEGMENT and JOINT never change, and the gait rewrites only their
    // rotations.
    float bones[4];
    // 40 slots (kMicroMaxBones): a quadruped rig is spine, 4 legs, a
    // neck CHAIN of three links, the tail and a lower leg (knee or hock)
    // per leg = 13 bones; a biped GLB adds arms, feet, knee helpers, hands and
    // ten finger joints a hand. A short table silently drops the bones above the cut - and every
    // bone index above it, including the parents the shader composes, would
    // name the wrong bone.
    MicroBoneRow bone[vf::voxel::kMicroMaxBones];
    // Studio reference projection (studio_reference.cpp): the rest position
    // (aPos) -> homogeneous picture pixel rows and info = (mix, camera xyz).
    // Mirrors the tail of MicroWorld in shaders/micro_rig.glsl.
    float refRow0[4];
    float refRow1[4];
    float refRow2[4];
    float refInfo[4];
};
static_assert(sizeof(MicroWorldRow) == 240 + 96 * vf::voxel::kMicroMaxBones + 64, "std140 slot size");

// The middle of a world's box where it stands now: turned, moved, carried along.
inline glm::vec3 posedCentre(const MicroWorldRow& r)
{
    const auto turned = [](const float* a, const float* b, const float* c, glm::vec3 v) {
        return glm::vec3(a[0], a[1], a[2]) * v.x + glm::vec3(b[0], b[1], b[2]) * v.y +
               glm::vec3(c[0], c[1], c[2]) * v.z;
    };
    glm::vec3 c(0.5f * (r.lo[0] + r.hi[0]), 0.5f * (r.lo[1] + r.hi[1]), 0.5f * (r.lo[2] + r.hi[2]));
    if (r.pivot[3] > 0.5f) {
        const glm::vec3 pv(r.pivot[0], r.pivot[1], r.pivot[2]);
        c = pv + turned(r.rot0, r.rot1, r.rot2, c - pv);
    }
    if (r.anim[3] > 0.5f) {
        const glm::vec3 pv(r.apivot[0], r.apivot[1], r.apivot[2]);
        c = pv + turned(r.arot0, r.arot1, r.arot2, c - pv) + glm::vec3(r.anim[0], r.anim[1], r.anim[2]);
    }
    if (r.preview[3] > 0.5f)
        c += glm::vec3(r.preview[0], r.preview[1], r.preview[2]);
    return c;
}


using WorldBits = std::array<uint32_t, (kMicroMaxWorlds + 31) / 32>; // one bit a world

// The worlds a short ray from anywhere on world `self` can meet.
inline WorldBits worldsNear(const MicroWorldRow* rows, size_t count, size_t self, float reach)
{
    WorldBits bits {};
    const auto half = [](const MicroWorldRow& r) {
        return 0.5f * glm::length(glm::vec3(r.hi[0] - r.lo[0], r.hi[1] - r.lo[1], r.hi[2] - r.lo[2]));
    };
    // (the whole diagonal and a limb's swing: a posed figure leaves its rest box)
    const glm::vec3 from = posedCentre(rows[self]);
    const float far = 2.f * half(rows[self]) + 0.45f + reach;
    for (size_t j = 0; j < count && j < size_t(kMicroMaxWorlds); ++j) {
        const MicroWorldRow& r = rows[j];
        if (r.arot0[3] > 0.5f)
            continue; // static and baked: microSelectRay skips it too
        const float grow = (r.bones[0] > 0.5f ? 0.45f : 0.f) + 2.f * r.geo[0]; // as there
        bool near;
        if (r.hi[3] > 0.5f) { // a mesh is tested against its box as it lies
            const glm::vec3 lo = glm::vec3(r.lo[0], r.lo[1], r.lo[2]) - grow;
            const glm::vec3 hi = glm::vec3(r.hi[0], r.hi[1], r.hi[2]) + grow;
            near = glm::distance(from, glm::clamp(from, lo, hi)) <= far;
        } else
            near = glm::distance(from, posedCentre(r)) <= far + half(r) + grow * 1.733f;
        if (near || j == self)
            bits[j / 32] |= 1u << (j % 32);
    }
    return bits;
}

} // namespace vf
