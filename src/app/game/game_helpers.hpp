#pragma once
// Shared constants + ray helpers for the game-mode translation units
// (game_mode / game_targets / game_save / game_update), split out of
// game_mode.cpp's anonymous namespace so the groups can compile separately.
#include <algorithm>

#include <glm/glm.hpp>

#include "app/game/player_work.hpp"
#include "voxel/common.hpp"

namespace vf {
namespace app {
namespace game_detail {


constexpr float kStrokeSeconds = ::vf::app::kWorkStroke;
constexpr float kDigCooldown = 0.28f;  // seconds between spade strokes
constexpr float kSwingSeconds = 0.34f; // one blow of the tool in the hand
// Where the models of the tools wait while they are not in a hand: a corner
// of the world high over the sea (open sky, where the light is) (the game poses them in front of the camera).
const glm::vec3 kHeldParking(-49.0f, 38.0f, -49.0f);
constexpr float kSophiaToolRow = 7.0f; // her things wait this far along z,
constexpr float kSophiaSlot = 3.0f;    // one slot apart
constexpr float kSophiaBagRow = 64.0f; // and her bag past all of them
inline float sophiaSlotZ(int slot) { return kSophiaToolRow + kSophiaSlot * float(slot); }
// All the models she ever has in her hand or beside her for a work, each in its slot.
inline std::vector<const std::string*> sophiaThings(const vf::game::SophActionDef& a)
{
    std::vector<const std::string*> all { &a.tool, &a.carry, &a.load, &a.offers };
    for (const std::string& s : a.stands)
        all.push_back(&s);
    return all;
}
constexpr float kMessageTime = 7.0f;
constexpr float kAutosaveEvery = 5.0f;
constexpr float kPickPad = 0.12f;      // small items get this much aim slack (m)
constexpr float kDugOutShare = 0.15f;  // a buried item may keep this much ground over it
constexpr float kMicroMargin = 0.05f;  // empty rim of a micro object's bounds (m)
constexpr float kEdgeOfWorld = 0.5f * ::vf::voxel::WORLD - 0.8f;
constexpr float kFallenOut = -0.5f * ::vf::voxel::WORLD + 3.0f;

// Distance along the ray to a box, or a negative value for a miss.
inline float rayBox(glm::vec3 ro, glm::vec3 rd, glm::vec3 lo, glm::vec3 hi)
{
    const glm::vec3 inv = glm::vec3(1.0f) / rd;
    const glm::vec3 t0 = (lo - ro) * inv, t1 = (hi - ro) * inv;
    const glm::vec3 a = glm::min(t0, t1), b = glm::max(t0, t1);
    const float enter = std::max({ a.x, a.y, a.z });
    const float leave = std::min({ b.x, b.y, b.z });
    if (leave < std::max(enter, 0.0f))
        return -1.0f;
    return std::max(enter, 0.0f);
}

// The distance from the ray to the segment a..b; `t`: how far along the ray.
inline float rayToSegment(glm::vec3 ro, glm::vec3 rd, glm::vec3 a, glm::vec3 b, float& t)
{
    const glm::vec3 along = b - a, w = ro - a;
    const float dr = glm::dot(along, rd), det = glm::dot(along, along) - dr * dr;
    const float s = det > 1e-8f ? glm::clamp((glm::dot(along, w) - dr * glm::dot(rd, w)) / det, 0.f, 1.f)
                                : 0.f;
    t = glm::dot(a + along * s - ro, rd);
    return glm::length(ro + rd * t - (a + along * s));
}

constexpr float kKneel = 0.55f; // m his eyes go down beside an animal

// Is the sphere of `radius` about `at` under the view ray, within `reach`?
inline bool spotInView(glm::vec3 at, float radius, glm::vec3 ro, glm::vec3 rd, float reach)
{
    const glm::vec3 to = at - ro;
    const float t = glm::dot(to, rd);
    return t > 0.f && glm::length(to) <= reach && glm::length(to - rd * t) <= radius;
}


} // namespace game_detail
} // namespace app
} // namespace vf
