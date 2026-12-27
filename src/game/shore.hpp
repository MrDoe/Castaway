#pragma once
// Where the sea is heard from: the nearest shore round a place.
#include <glm/glm.hpp>

#include <cmath>

namespace vf::game {

// The nearest point of the waterline round `at`, no further than `reach`
// metres; false when there is none. `ground(x, z)` is the height of the land.
// (a pool or a ditch is no sea: the water has to go on for a while)
template <class Ground>
bool nearestShore(glm::vec2 at, Ground&& ground, float waterLevel, float reach, glm::vec2& out)
{
    constexpr int kWays = 48, kGoesOn = 5;
    constexpr float kStep = 1.f;
    const auto wet = [&](glm::vec2 p) { return ground(p.x, p.y) < waterLevel; };
    float best = reach;
    bool found = false;
    for (int w = 0; w < kWays; ++w) {
        const float a = 6.28318531f * float(w) / float(kWays);
        const glm::vec2 way(std::cos(a), std::sin(a));
        for (float d = 0.f; d <= best; d += kStep) {
            int wets = 0;
            while (wets < kGoesOn && wet(at + way * (d + float(wets) * kStep)))
                ++wets;
            if (wets == kGoesOn) {
                if (!found || d < best) {
                    best = d;
                    out = at + way * d;
                    found = true;
                }
                break;
            }
        }
    }
    return found;
}

} // namespace vf::game
