#pragma once
// Shared attention: what he looks at for a while, she looks at too. Only the rule;
// the app gives the view and turns her head (src/app/game/sophia_notice.cpp).
#include <glm/glm.hpp>

namespace vf::game {

struct GazeWatch {
    glm::vec3 at { 0.f };  // the way he has been looking
    float held = 0.f;      // s
    float again = 0.f;     // s until she follows his eyes again
    glm::vec3 last { 0.f }; // where they looked together last
};

constexpr float kGazeSteady = 0.996f; // cos: his eyes rest (5 degrees)
constexpr float kGazeHeld = 1.4f;     // s until she wonders what is there
constexpr float kGazeAgain = 14.f;    // s between two such looks: she is no shadow of his
constexpr float kGazeNew = 0.9f;      // cos: not the thing they have just looked at
constexpr float kGazeAtHer = 0.8f;    // cos: he looks at her, or nearly

// `view`: the way he looks, `toHer`: from his eyes to her face (both of length 1).
// True in the moment in which she follows his eyes.
inline bool gazeFollowed(GazeWatch& w, const glm::vec3& view, const glm::vec3& toHer, float dt)
{
    w.again = w.again > dt ? w.again - dt : 0.f;
    if (glm::dot(w.at, view) < kGazeSteady) {
        w.at = view;
        w.held = 0.f;
        return false;
    }
    const bool before = w.held < kGazeHeld;
    w.held += dt;
    if (!before || w.held < kGazeHeld || w.again > 0.f || glm::dot(view, toHer) > kGazeAtHer ||
        glm::dot(view, w.last) > kGazeNew)
        return false;
    w.last = view;
    w.again = kGazeAgain;
    return true;
}

// How far off the thing is that he looks at, over level ground (m).
inline float gazeReach(const glm::vec3& view, float eyeHeight)
{
    constexpr float kFar = 30.f;
    if (view.y > -0.02f)
        return kFar;
    const float flat = glm::length(glm::vec2(view.x, view.z)) / -view.y * eyeHeight;
    return flat < 1.f ? 1.f : flat > kFar ? kFar : flat;
}

} // namespace vf::game
