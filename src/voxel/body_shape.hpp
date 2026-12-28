#pragma once
// How thick a figure is, measured on its own mesh, and the rule that follows from it:
// an arm never goes through a body. clearArm() takes a finished pose, and where an upper
// arm, a forearm or a hand lies inside a trunk, a head or a thigh (its own, or that of
// someone close by) it swings the elbow round, and if that is not enough moves the hand
// out to the surface. Whatever made the pose (a clip, a reach, a blend) stays as it is.
#include "voxel/glb_mesh.hpp"
#include "voxel/micro_rig.hpp"

#include <glm/glm.hpp>
#include <vector>

namespace vf::voxel {

// One bone's part of the body at rest: an ellipse every few centimetres of its height.
struct BodyPart {
    struct Slice {
        glm::vec2 mid { 0.f };  // x, z (m, the rig's frame)
        glm::vec2 half { 0.f }; // half as wide and as deep as the body is there
    };
    int bone = -1;
    BoneRole role = BoneRole::Spine;
    float low = 0.f, step = 0.03f; // height of the first slice, and between them (m)
    std::vector<Slice> slices;
};
using BodyShape = std::vector<BodyPart>;

// The trunk, the head and the thighs of a two-legged figure standing upright at rest
// (`offset`: where the rig has been placed). Empty for a model without arms.
BodyShape bodyShapeOf(const GlbActor& actor, const glm::vec3& offset);

// A body in the pose it has now, seen from the frame of the arm's figure:
// a point there is `turn * p + shift` here.
struct BodyNow {
    const BodyShape* shape = nullptr;
    const std::vector<glm::mat3>* rot = nullptr;
    const std::vector<glm::vec3>* xform = nullptr;
    glm::mat3 turn { 1.f };
    glm::vec3 shift { 0.f };
};

// How deep a ball of this radius sits in the bodies (m, 0 = clear) and the way out.
float depthInBodies(const std::vector<BodyNow>& bodies, const glm::vec3& p, float radius, glm::vec3* out = nullptr,
                    int* where = nullptr); // where: that body's bone (+1000: not the first body's)

// What clearArm() did last to this arm: it moves over there and back, and does not jump.
struct ArmClear {
    float swing = 0.f, swingTo = 0.f; // rad, the elbow about the line shoulder - wrist
    glm::vec3 push { 0.f };           // m, the wrist
    float swingRate = 0.f;            // rad/s and m/s: both start and end softly
    glm::vec3 pushRate { 0.f };
    float before = 0.f, after = 0.f;  // how deep the arm was, and is now (m)
    int where = -1;                   // in which bone's part (see depthInBodies)
};

// One arm by its bones (upper arm, forearm, hand); `ok` when the rig has them all.
struct ArmBones {
    int upper = -1, fore = -1, hand = -1;
    bool ok() const { return upper >= 0 && fore >= 0 && hand >= 0; }
};
ArmBones armBonesOf(const MicroRig& rig, bool left); // left: +x of a figure facing +z

// `dt` <= 0: at once. Returns whether the pose changed.
bool clearArm(const MicroRig& rig, std::vector<glm::mat3>& rot, std::vector<glm::vec3>& xform, const ArmBones& arm,
              const std::vector<BodyNow>& bodies, ArmClear& state, float dt);

} // namespace vf::voxel
