// The rings that swimmers and waders leave on the water: where each began, how old it is
// and how strong. The sea's shading draws them (common_base.glsl, ringSlope).
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>

namespace vf::game {

struct WaterRings {
    static constexpr int kMost = 24;
    static constexpr float kLasts = 5.f;   // s until one has run out
    static constexpr float kRuns = 0.55f;  // m/s it widens
    std::array<glm::vec4, kMost> ring {};  // x, z, age (s), strength (0: none; over 0.5 it foams)
    int next = 0;

    void add(glm::vec2 at, float strength)
    {
        ring[size_t(next)] = glm::vec4(at, 0.f, strength); // the oldest makes room
        next = (next + 1) % kMost;
    }
    void tick(float dt)
    {
        for (glm::vec4& r : ring)
            if (r.w > 0.f && (r.z += dt) > kLasts)
                r = glm::vec4(0.f);
    }
    // A circle round them all: x, z, radius (0: none at all)
    glm::vec3 bound() const
    {
        glm::vec2 lo(1e9f), hi(-1e9f);
        for (const glm::vec4& r : ring)
            if (r.w > 0.f) {
                const float reach = 0.6f + kRuns * r.z;
                lo = glm::min(lo, glm::vec2(r) - reach);
                hi = glm::max(hi, glm::vec2(r) + reach);
            }
        return lo.x > hi.x ? glm::vec3(0.f) : glm::vec3(0.5f * (lo + hi), 0.5f * glm::distance(lo, hi));
    }
};

} // namespace vf::game
