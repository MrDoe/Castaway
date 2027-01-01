#pragma once
// Getting down on to a towel on the beach and lying there, on one's back: her pose
// and the player's. One number says how far along a body is (LieAt); between the
// numbers the joints pass smoothly from one stance to the next, and the same way
// back when it gets up.
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace vf::game {

namespace LieAt {
inline constexpr float kStands = 0.f, kSquats = 1.f, kSits = 2.f, kElbows = 3.f, kBack = 4.f;
}

// Degrees about the body's own axes, as in the clips: a limb's x forward is
// negative, the back bends forward with x positive. Left side; the right mirrors y and z.
struct LiePose {
    float hips = 0.f;    // m of the hip joints over the ground (of the standing height, at kStands)
    float ahead = 0.f;   // m they are toward the feet from where they lie
    float pitch = 0.f;   // the whole body: 0 upright .. -90 on its back
    float spine = 0.f, chest = 0.f, neck = 0.f, head = 0.f;
    float thighL = 0.f, thighR = 0.f, shinL = 0.f, shinR = 0.f, footL = 0.f, footR = 0.f;
    float splay = 0.f;   // the thighs apart
    float armX = 0.f, armY = 0.f, armZ = 0.f, foreX = 0.f, foreZ = 0.f;
};

inline constexpr int kLieNumbers = int(sizeof(LiePose) / sizeof(float));

inline const std::array<LiePose, 5>& lieStances()
{
    static const std::array<LiePose, 5> k = [] {
        std::array<LiePose, 5> s {};
        s[0] = { .hips = 1.f, .ahead = 0.26f, .armX = 2.f, .armZ = 8.f, .foreX = -7.f };
        s[1] = { .hips = 0.42f, .ahead = 0.12f, .pitch = 14.f, .spine = 14.f, .chest = 8.f, .neck = -6.f, .head = -8.f,
                 .thighL = -118.f, .thighR = -112.f, .shinL = 124.f, .shinR = 122.f, .footL = -20.f, .footR = -20.f,
                 .splay = 8.f, .armX = -38.f, .armZ = 4.f, .foreX = -30.f };
        s[2] = { .hips = 0.13f, .ahead = 0.f, .pitch = -14.f, .spine = 12.f, .chest = 8.f, .neck = 2.f, .head = 0.f,
                 .thighL = -112.f, .thighR = -96.f, .shinL = 92.f, .shinR = 58.f, .footL = 30.f, .footR = 14.f,
                 .splay = 5.f, .armX = 26.f, .armZ = 2.f, .foreX = -12.f };
        s[3] = { .hips = 0.12f, .ahead = 0.f, .pitch = -74.f, .spine = 16.f, .chest = 12.f, .neck = 24.f, .head = 18.f,
                 .thighL = -59.f, .thighR = -15.f, .shinL = 86.f, .shinR = 4.f, .footL = 43.f, .footR = 28.f,
                 .splay = 3.f, .armX = 35.5f, .armZ = 6.f, .foreX = -40.f };
        s[4] = { .hips = 0.115f, .ahead = 0.f, .pitch = -90.f, .spine = 0.f, .chest = 0.f, .neck = 16.f, .head = 12.f,
                 .thighL = -43.f, .thighR = 1.f, .shinL = 86.f, .shinR = 4.f, .footL = 43.f, .footR = 30.f,
                 .splay = 2.f, .armX = 10.f, .armZ = 2.f, .foreX = 27.f };
        return s;
    }();
    return k;
}

// The pose at `at` (LieAt): a smooth curve through the stances. `standing`: how high
// the hip joints are when this body stands.
inline LiePose liePose(float at, float standing)
{
    std::array<LiePose, 5> k = lieStances();
    k[0].hips = standing;
    at = std::clamp(at, 0.f, float(k.size() - 1));
    const int i = std::min(int(at), int(k.size()) - 2);
    const float t = at - float(i), t2 = t * t, t3 = t2 * t;
    LiePose out;
    const auto num = [](LiePose& p) { return reinterpret_cast<float*>(&p); };
    for (int n = 0; n < kLieNumbers; ++n) {
        const auto v = [&](int q) { return num(k[size_t(q)])[n]; };
        // the slope at a stance: none where the way turns back there, or at an end
        const auto slope = [&](int q) {
            if (q <= 0 || q >= int(k.size()) - 1)
                return 0.f;
            const float a = v(q) - v(q - 1), b = v(q + 1) - v(q);
            return a * b <= 0.f ? 0.f : 2.f * a * b / (a + b);
        };
        num(out)[n] = (2.f * t3 - 3.f * t2 + 1.f) * v(i) + (t3 - 2.f * t2 + t) * slope(i) +
                      (3.f * t2 - 2.f * t3) * v(i + 1) + (t3 - t2) * slope(i + 1);
    }
    return out;
}

// One step of the way to `goal`, unhurried, and gently into it.
inline float lieStep(float at, float goal, float dt)
{
    const float left = goal - at, pace = std::clamp(2.4f * std::abs(left), 0.12f, 1.05f);
    return std::abs(left) <= pace * dt ? goal : at + std::copysign(pace * dt, left);
}

// While she lies there: propped up on her elbows for a moment, looking at the sea,
// then long flat on her back, and so on by turns. `since`: seconds she has lain.
inline float lieGoal(float since)
{
    constexpr float kLooks = 7.f, kDozes = 65.f;
    return std::fmod(std::max(since, 0.f), kLooks + kDozes) < kLooks ? LieAt::kElbows : LieAt::kBack;
}

// The eyes over the ground and along the feet's way from where the hips lie, for one
// whose eyes are `eye` m over the ground as he stands (`forward` m before his hips).
inline glm::vec2 lieEyes(const LiePose& p, float at, float standing, float eye, float forward)
{
    const float a = glm::radians(p.pitch + 0.7f * (p.spine + p.chest) + 0.4f * p.neck);
    const float up = eye - standing, front = glm::mix(forward, 0.15f, std::clamp(at / LieAt::kSits, 0.f, 1.f));
    return { p.ahead + up * std::sin(a) + front * std::cos(a), p.hips + up * std::cos(a) - front * std::sin(a) };
}

// Is he in his swim shorts? In the water, lying on his towel, or by her while
// she is out for a swim, a dive or the sun (`metres` to her); `worn`: as he was.
inline bool heWearsSwim(bool inWater, bool onTowel, bool herOuting, float metres, bool worn)
{
    return inWater || onTowel || (herOuting && metres < (worn ? 45.f : 15.f));
}

} // namespace vf::game
