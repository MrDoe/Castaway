#pragma once
// Hand in hand with the fingers laced: how his left hand and her right one lie to each
// other. Measured by tools/player_hands/lace.py, which also made the shapes of the
// two hands (the part `left_lace` of his body, her finger clip `lace`).
#include <glm/glm.hpp>

#include <cmath>

namespace vf::game {

struct HandLay {
    glm::vec3 wrist { 0.f }, fingers { 0.f }, palm { 0.f }; // the way of the fingers, and the way the palm looks
};
struct LacedHands {
    HandLay his, hers;
};

// Her wrist and the ways of her hand, seen from his hand (along his fingers, out of his palm, across).
inline const glm::vec3 kLaceWrist { 0.0268f, 0.1119f, 0.0123f };
inline const glm::vec3 kLaceFingers { 0.7939f, -0.6074f, -0.0280f };
inline const glm::vec3 kLacePalm { -0.6045f, -0.7836f, -0.1430f };

// The two hands with the middle between the wrists at `mid`: his before hers, his palm
// back and a little to her, both hanging, the fingers of each leaning to the other.
// `toHer` and `way` (the way they go) are level.
inline LacedHands laceHands(const glm::vec3& mid, const glm::vec3& toHer, const glm::vec3& way)
{
    const glm::vec3 down(0.f, -1.f, 0.f), across = glm::normalize(0.45f * toHer - way);
    constexpr float kLean = 0.33f;
    HandLay his;
    his.fingers = std::cos(kLean) * down + std::sin(kLean) * across;
    his.palm = std::cos(kLean) * across - std::sin(kLean) * down;
    const glm::mat3 hand(his.fingers, his.palm, glm::cross(his.fingers, his.palm));
    his.wrist = mid - 0.5f * (hand * kLaceWrist);
    return { his, { mid + 0.5f * (hand * kLaceWrist), hand * kLaceFingers, hand * kLacePalm } };
}

} // namespace vf::game
