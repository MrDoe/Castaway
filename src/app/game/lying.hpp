#pragma once
// Lying on the towels: where his body is and how hers is measured (sunbathe.cpp,
// sophia_cuddle.cpp).
#include "app/app.hpp"
#include "game/sunbathe.hpp"

#include <algorithm>
#include <cmath>

namespace vf::app::lying {

inline constexpr float kHisHips = 0.84f; // m his hip joints are over his soles
inline constexpr float kHisHead = 0.22f; // m his eyes stand before his hips (micro_behaviours kBehindEyes)

inline float eased(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// The middle between the hip joints, in the model's frame.
inline glm::vec3 hipsOf(const vf::voxel::MicroBehaviour& b)
{
    glm::vec3 sum(0.f);
    int n = 0;
    for (size_t k = 0; k < b.rig.bones.size() && k < b.boneRot.size() && k < b.boneXform.size(); ++k)
        if (b.rig.bones[k].name == "thigh_l" || b.rig.bones[k].name == "thigh_r") {
            sum += b.boneRot[k] * b.rig.bones[k].a + b.boneXform[k];
            ++n;
        }
    return n ? sum / float(n) : b.rig.center;
}

struct His {
    vf::game::LiePose pose;
    glm::vec3 eyes, hips;
};

inline His hisLying(const App::BeachPlace& at, float lieAt, float eye)
{
    His h;
    h.pose = vf::game::liePose(lieAt, kHisHips);
    const glm::vec2 e = vf::game::lieEyes(h.pose, lieAt, kHisHips, eye, kHisHead);
    const float rise = std::tan(glm::radians(at.slope));
    const auto over = [&](float ahead, float y) {
        return at.pos + glm::vec3(at.feet.x * ahead, y - ahead * rise, at.feet.y * ahead);
    };
    h.eyes = over(e.x, e.y);
    h.hips = over(h.pose.ahead, h.pose.hips);
    return h;
}

} // namespace vf::app::lying
