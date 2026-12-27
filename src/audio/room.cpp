#include "audio/room.hpp"

#include "audio/synth.hpp"

#include <algorithm>
#include <cmath>

namespace vf::audio {

std::vector<glm::vec3> roomDirections(int count)
{
    std::vector<glm::vec3> out;
    out.reserve(size_t(std::max(count, 0)));
    constexpr float kGolden = 2.39996323f;
    for (int i = 0; i < count; ++i) {
        const float y = 1.f - 2.f * (float(i) + 0.5f) / float(count);
        const float r = std::sqrt(std::max(0.f, 1.f - y * y));
        out.emplace_back(r * std::cos(kGolden * float(i)), y, r * std::sin(kGolden * float(i)));
    }
    return out;
}

Room roomFrom(const std::vector<RoomRay>& rays)
{
    Room room;
    float cubes = 0.f, absorb = 0.f;
    int hits = 0;
    for (const RoomRay& r : rays) {
        if (r.distance < 0.f)
            continue;
        ++hits;
        cubes += r.distance * r.distance * r.distance;
        absorb += r.absorb;
    }
    if (hits == 0)
        return room;
    const float closed = float(hits) / float(rays.size());
    const float inside = glm::smoothstep(0.7f, 0.95f, closed);
    // what goes out of a door or window does not come back
    absorb = std::clamp((absorb + float(rays.size() - size_t(hits))) / float(rays.size()),
                        0.02f, 0.98f);
    const float volume = std::max(1.f, 4.18879f * cubes / float(hits));
    const float walls = 6.3f * std::cbrt(volume * volume); // a little more than a cube's
    room.seconds = std::clamp(0.161f * volume / (walls * absorb), 0.15f, 2.4f);
    room.echo = inside * std::min(0.45f, 1.4f / std::sqrt(walls * absorb / (1.f - absorb)));
    room.bright = std::clamp(1.f - 1.8f * absorb, 0.15f, 0.9f);
    room.shelter = inside;
    return room;
}

RoomEcho::RoomEcho()
{
    constexpr std::array<size_t, kLines> kLength { 577, 677, 811, 919, 1063, 1187, 1361, 1523 };
    for (size_t i = 0; i < m_lines.size(); ++i)
        m_lines[i].ring.assign(kLength[i], 0.f);
    m_spread[0].ring.assign(142, 0.f);
    m_spread[1].ring.assign(379, 0.f);
}

void RoomEcho::process(const Room& room, const float* in, float* left, float* right, int frames)
{
    float loudest = 0.f;
    for (int i = 0; i < frames; ++i)
        loudest = std::max(loudest, std::abs(in[i]));
    const float from = m_level, to = std::max(0.f, room.echo);
    m_level = to;
    if (loudest * std::max(from, to) < 1e-6f && m_energy < 1e-9f)
        return;

    std::array<float, kLines> keep {};
    float held = 0.f;
    for (size_t i = 0; i < m_lines.size(); ++i) {
        keep[i] = std::pow(10.f, -3.f * float(m_lines[i].ring.size()) /
                                     (std::max(room.seconds, 0.05f) * float(kSampleRate)));
        held += keep[i] * keep[i] / kLines;
    }
    // the level stands for itself, however long the room rings
    const float scale = std::sqrt(std::max(1.f - held, 1e-3f));
    const float treble = std::clamp(0.25f + 0.7f * room.bright, 0.05f, 1.f);
    float energy = 0.f;
    for (int i = 0; i < frames; ++i) {
        // (the level is taken going in: what rings when he steps outside rings out)
        float x = in[i] * (from + (to - from) * float(i + 1) / float(frames)) * scale;
        for (Line& a : m_spread) {
            constexpr float g = 0.6f;
            const float old = a.ring[a.at];
            const float now = x + g * old;
            x = old - g * now;
            a.ring[a.at] = now;
            a.at = (a.at + 1) % a.ring.size();
        }
        std::array<float, kLines> v {};
        for (size_t k = 0; k < v.size(); ++k) {
            Line& l = m_lines[k];
            l.dull += treble * (l.ring[l.at] - l.dull);
            v[k] = l.dull * keep[k];
        }
        // Hadamard: every line feeds every other one, and no energy is made
        for (size_t step = 1; step < v.size(); step *= 2)
            for (size_t a = 0; a < v.size(); a += 2 * step)
                for (size_t b = a; b < a + step; ++b) {
                    const float p = v[b], q = v[b + step];
                    v[b] = (p + q) * 0.70710678f;
                    v[b + step] = (p - q) * 0.70710678f;
                }
        float l = 0.f, r = 0.f;
        for (size_t k = 0; k < v.size(); ++k) {
            Line& line = m_lines[k];
            line.ring[line.at] = v[k] + x;
            line.at = (line.at + 1) % line.ring.size();
            (k % 2 ? r : l) += v[k];
        }
        left[i] += l;
        right[i] += r;
        energy = std::max(energy, l * l + r * r);
    }
    // quiet for a whole block, and nothing on its way through the lines
    m_energy = std::max(energy, m_energy * 0.97f);
    if (m_energy < 1e-9f && loudest == 0.f)
        for (Line& l : m_lines) {
            std::fill(l.ring.begin(), l.ring.end(), 0.f);
            l.dull = 0.f;
        }
}

} // namespace vf::audio
