#pragma once
// What the surroundings do to a sound: a room answers with its echo, and walls
// keep out what is behind them. Pure, like the mixer.
#include <array>
#include <glm/glm.hpp>
#include <vector>

namespace vf::audio {

struct Room {
    float echo = 0.f;     // level of the reverberation, 0 = open air
    float seconds = 0.4f; // the time it takes to die away (by 60 dB)
    float bright = 0.6f;  // how much of the treble the walls give back, 0..1
    float shelter = 0.f;  // how far walls and roof keep the weather out, 0..1
};

// One look from the listener's ear: how far to the first surface, and how much
// of a sound that surface swallows (0..1).
struct RoomRay {
    float distance = -1.f; // < 0: nothing there, the sound leaves
    float absorb = 0.2f;
};

// Directions spread evenly over the sphere, to cast those rays along.
std::vector<glm::vec3> roomDirections(int count);

// The room such rays describe: the larger and the harder, the longer it rings
// (Sabine's formula); with too much open to the sky there is none.
Room roomFrom(const std::vector<RoomRay>& rays);

// The echo itself: eight delay lines that feed each other.
class RoomEcho {
public:
    RoomEcho();
    // Adds the echo of `in` (one block of `frames`) to left and right.
    void process(const Room& room, const float* in, float* left, float* right, int frames);

private:
    static constexpr int kLines = 8;
    struct Line {
        std::vector<float> ring;
        size_t at = 0;
        float dull = 0.f;
    };
    std::array<Line, kLines> m_lines;
    std::array<Line, 2> m_spread; // all-passes: one clap, many faint ones
    float m_level = 0.f;
    float m_energy = 0.f; // what still rings
};

} // namespace vf::audio
