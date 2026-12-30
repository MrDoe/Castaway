#include "voxel/swim_pose.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vf::voxel {
namespace {
constexpr float kTau = 6.28318531f;
constexpr float kBack = 0.75f, kWing = 0.42f, kFlip = 0.34f; // beats a second

glm::mat3 about(int axis, float angle)
{
    glm::vec3 a(0.f);
    a[axis] = 1.f;
    return glm::mat3(glm::rotate(glm::mat4(1.f), angle, a));
}
} // namespace

bool swimJoint(const std::string& name) { return name == "swim"; }

void swimPose(const MicroRig& rig, float t, std::vector<glm::mat3>& local)
{
    local.assign(rig.bones.size(), glm::mat3(1.f));
    for (size_t k = 0; k < rig.bones.size(); ++k) {
        const std::string& name = rig.bones[k].name;
        const auto is = [&](const char* kind) { return name.rfind(kind, 0) == 0; };
        const size_t dot = name.find_last_of('.');
        const float link = dot == std::string::npos ? 1.f : std::max(1.f, float(std::atof(name.c_str() + dot + 1)));
        const float side = name.find(".R") != std::string::npos ? -1.f : 1.f;
        if (is("swim")) { // the whole of it gives way a little to the beat of its tail
            local[k] = about(1, 0.035f * std::sin(kTau * kBack * t + 0.9f));
        } else if (is("back.")) { // a wave that runs to the tail and grows on its way
            local[k] = about(1, (0.04f + 0.040f * link) * std::sin(kTau * kBack * t - 0.85f * link));
        } else if (is("wing.")) { // down with force, up more slowly, the tips behind
            const float w = kTau * kWing * t - 0.75f * link;
            local[k] = about(2, side * (0.20f * std::sin(w + 0.25f * std::sin(w)) + (link < 1.5f ? 0.04f : 0.f)));
        } else if (is("flip.")) { // rows like a wing: down with its front edge low, up with it high, then a glide
            const float w = kTau * kFlip * t - 0.7f * (link - 1.f);
            const float beat = std::sin(w + 0.35f * std::cos(w));
            local[k] = link < 1.5f ? about(2, side * (0.42f * beat - 0.05f)) * about(0, 0.38f * std::cos(w)) *
                                         about(1, side * 0.16f * std::cos(w))
                                   : about(2, side * 0.24f * beat);
        } else if (is("hind.")) {
            local[k] = about(1, side * 0.10f * std::sin(kTau * 0.5f * kFlip * t + 0.6f * side)) *
                       about(2, side * 0.10f * std::sin(kTau * kFlip * t + 1.8f));
        } else if (is("tail.")) { // trails after, weaving
            local[k] = about(1, 0.07f * std::sin(kTau * 0.23f * t - 0.9f * link)) *
                       about(0, 0.05f * std::sin(kTau * kWing * t - 0.8f * link));
        } else if (is("head")) {
            local[k] = about(1, 0.10f * std::sin(kTau * 0.09f * t)) * about(0, 0.06f * std::sin(kTau * 0.13f * t + 1.f));
        }
    }
}

float swimLift(float lift, float y, float half, float top, float dt)
{
    constexpr float kClear = 0.25f, kSurface = -0.55f; // (the sea lies at -0.4)
    const float most = std::max(kSurface - half - y, 0.f);
    const float want = std::clamp(top + kClear + half - y, 0.f, most);
    return lift + std::clamp((want - lift) * std::min(1.8f * dt, 1.f), -0.30f * dt, 0.70f * dt);
}

} // namespace vf::voxel
