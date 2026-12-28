#include "game/hand_in_hand.hpp"

#include <algorithm>

namespace vf::game {
namespace {
constexpr float kTakes = 0.90f, kReaches = 1.10f; // m: near enough for it; as far as two arms go
constexpr float kFarFor = 0.4f;                   // s beyond that
constexpr float kGoes = 0.4f, kRuns = 3.6f;       // m/s: he walks; too fast for two
constexpr float kStands = 10.f, kFacesHim = 1.5f; // s he may stand; in a talk she turns to him
constexpr float kSameFloor = 0.85f;               // m: side by side across the slope of the beach, not two floors
constexpr float kAgain = 2.f;                     // s
} // namespace

bool HandInHand::wants(const HandWay& w) const
{
    return w.fond && w.together && w.his && w.hers && w.room && w.step <= kSameFloor && w.pace < kRuns;
}

glm::vec2 toHisSide(const glm::vec2& here, const glm::vec2& him, const glm::vec2& way, const glm::vec2& out, float beside)
{
    if (glm::dot(here - him, out) > 0.1f)
        return him + beside * out + 0.06f * way;
    const bool behind = glm::dot(here - him, way) < -0.55f;
    return behind ? him + beside * out - 0.3f * way : him - 0.85f * way - 0.45f * out;
}

float bodyInHand(float look, float way, float up)
{
    const float off = std::remainder(look - way, 6.28318531f), s = glm::smoothstep(0.f, 1.f, up);
    return look + s * (0.35f * std::sin(off) - off); // (the shoulders go along a little)
}

bool HandInHand::step(const HandWay& w, float dt)
{
    m_still = w.pace > kGoes ? 0.f : m_still + dt;
    m_far = w.apart > kReaches ? m_far + dt : 0.f;
    m_wait = std::max(0.f, m_wait - dt);
    if (!m_held) {
        m_held = wants(w) && m_wait <= 0.f && m_still <= 0.f && w.there && w.apart < kTakes;
    } else if (!wants(w) || m_far > kFarFor) {
        m_held = false;
        m_wait = kAgain; // (a doorway: not at once on the other side of it)
    } else if (m_still > (w.talk ? kFacesHim : kStands)) {
        m_held = false;
    }
    m_up = std::clamp(m_up + (m_held ? 2.5f : -3.f) * dt, 0.f, 1.f);
    return m_held;
}

} // namespace vf::game
