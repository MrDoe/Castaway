#pragma once
// Which surfels have their sun shadow retested this frame.
//
// The shadows are baked for one sun direction. Once the sun has turned far
// enough from it, a sweep retests every surfel slot, `budget` slots a frame,
// all of them for the one direction the sweep started with. Surfels that were
// rewritten (an edit, a reload, a grown buffer) carry the bake's sun again, so
// the sweep starts over.
//
// A clock that is set on (sleep, a rest, a loaded game) turns the sun by a jump.
// The slots not yet swept then still show the old hour's shadows beside the new
// ones, as patches. Such a sweep is done within a few frames, and one that was
// running for the old hour is dropped.
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vf::voxel {

struct SweepRange {
    uint32_t first = 0, count = 0;
};

class SunSweep {
public:
    // Shadows move by less than a voxel for a turn this small.
    static constexpr float kTurnDegrees = 0.5f;
    // More than the sun goes by itself while a sweep runs, at any frame rate.
    static constexpr float kJumpDegrees = 10.f;
    static constexpr uint32_t kHurry = 16; // times the budget, after a jump

    // `slots` surfels, shaded for the sun at `bakedSun` (unit, toward the sun).
    void reset(glm::vec3 bakedSun, uint32_t slots)
    {
        m_done = m_sweep = bakedSun;
        m_slots = slots;
        m_cursor = 0;
        m_running = m_dirty = m_hurry = false;
    }
    void resize(uint32_t slots)
    {
        if (slots != m_slots) {
            m_slots = slots;
            invalidate();
        }
    }
    void invalidate()
    {
        m_dirty = true;
        m_running = false;
    }
    SweepRange next(glm::vec3 sun, uint32_t budget)
    {
        if (!budget || !m_slots)
            return {};
        const float jumped = std::cos(glm::radians(kJumpDegrees));
        if (m_running && glm::dot(sun, m_sweep) < jumped) {
            m_running = false;
            m_dirty = m_hurry = true;
        }
        if (!m_running) {
            const float turned = std::cos(glm::radians(kTurnDegrees));
            if (!m_dirty && glm::dot(sun, m_done) >= turned)
                return {};
            m_hurry = m_hurry || glm::dot(sun, m_done) < jumped;
            m_sweep = sun;
            m_cursor = 0;
            m_running = true;
            m_dirty = false;
        }
        const SweepRange r { m_cursor, std::min(m_hurry ? budget * kHurry : budget, m_slots - m_cursor) };
        m_cursor += r.count;
        if (m_cursor >= m_slots) {
            m_running = m_hurry = false;
            m_done = m_sweep;
        }
        return r;
    }
    // The direction the last returned range is to be tested against.
    glm::vec3 sweepSun() const { return m_sweep; }

private:
    glm::vec3 m_done { 0.f, 1.f, 0.f }, m_sweep { 0.f, 1.f, 0.f };
    uint32_t m_slots = 0, m_cursor = 0;
    bool m_running = false, m_dirty = false, m_hurry = false;
};

} // namespace vf::voxel
