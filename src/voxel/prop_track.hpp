#pragma once
// The recorded motion of a thing made of loose bones (MicroRig::loose), a
// shoulder bag and its strap, say: how every bone lies while a person handles
// it, frame by frame, and by which of their bones it is held once worn. Made
// offline (tools/sophia_bag/export.py), read once, sampled by time.
//
// The frame is the person's own: origin between the feet, y up, z ahead, x to
// their left, metres. One joint of theirs is named with its place there at rest,
// which is how the frame is laid over a skeleton.
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace vf {
namespace voxel {

struct PropPose {
    glm::vec3 pos { 0.f };                 // where the bone's joint is
    glm::quat turn { 1.f, 0.f, 0.f, 0.f }; // its turn from the model's rest
};

struct PropTrack {
    struct Held {
        PropPose rest;           // on the person at rest
        uint32_t bone[4] = {};   // their bones (MicroBone::id) that carry it
        float weight[4] = {};
    };
    int bones = 0, frames = 0;
    float size = 1.f;            // of the person, against the one it was made for (resize)
    float fps = 30.f;
    uint32_t joint = 0;          // the person's bone (MicroBone::id) whose joint
    glm::vec3 jointAt { 0.f };   // is here at rest
    glm::vec3 lying { 0.f };     // the foot point of the thing in frame 0
    std::vector<Held> held;      // one per bone
    std::vector<int16_t> data;   // frames x bones x 7: pos (0.1 mm), turn xyzw

    bool valid() const { return bones > 0 && frames > 0; }
    float length() const { return fps > 0.f ? float(frames - 1) / fps : 0.f; }
    // For a person `k` times the size: every place in it goes with them.
    void resize(float k);
    // Every bone at `t` seconds, held at both ends.
    void sample(float t, std::vector<PropPose>& out) const;
};

bool readPropTrack(const std::string& path, PropTrack& out, std::string& err);

} // namespace voxel
} // namespace vf
