#include "game/dive_along.hpp"

#include <algorithm>
#include <cmath>

namespace vf::game {

namespace {

constexpr float kAhead = 0.75f, kBehind = 0.85f; // m from her middle to her head and her feet
constexpr float kPart = 0.05f;                   // m she moves at most between two looks
constexpr float kFromHim = 0.55f;                // m, no nearer to the middle of him
constexpr float kTrailStep = 0.25f, kTrailLong = 30.f, kTrailBehind = 1.6f;
constexpr float kHomePace = 0.72f; // m/s, as she swims (sophia_swim.cpp)
constexpr float kPi = 3.14159265f;

glm::vec3 headingOf(float yaw, float pitch)
{
    return { std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch) };
}
glm::vec3 rightOf(float yaw) { return { -std::cos(yaw), 0.f, std::sin(yaw) }; }
glm::vec2 flat(glm::vec3 v) { return { v.x, v.z }; }

// How many of the places looked at round her are solid.
int solidRound(const vf::voxel::SolidTest& solid, glm::vec3 middle, float yaw, float pitch, float room)
{
    if (!solid)
        return 0;
    const glm::vec3 way = headingOf(yaw, pitch);
    const float c = room / std::sqrt(3.f);
    int n = 0;
    for (const float a : { kAhead, 0.f, -kBehind }) {
        const glm::vec3 at = middle + a * way;
        for (int k = 0; k < 3; ++k)
            for (const float s : { -room, room }) {
                glm::vec3 p = at;
                p[k] += s;
                n += solid(p);
            }
        for (int k = 0; k < 8; ++k)
            n += solid(at + c * glm::vec3(k & 1 ? 1.f : -1.f, k & 2 ? 1.f : -1.f, k & 4 ? 1.f : -1.f));
    }
    return n;
}

float turned(float from, float to, float most)
{
    const float d = std::remainder(to - from, 2.f * kPi);
    return from + std::clamp(d, -most, most);
}

void enter(DiveBuddy& her, DivePhase phase)
{
    her.phase = phase;
    her.t = her.stuck = 0.f;
}

// One part of a step.
struct Part {
    const SophDiveDef& def;
    DiveBuddy& her;
    const DiveScene& s;
    glm::vec3 him; // at this moment
    float airSeconds, h;

    float top() const { return s.water - kDiveSurface; }
    bool isUp() const { return her.pos.y > top() - 0.1f; }
    bool heIsUp() const { return him.y > s.water - 0.85f; }
    bool roomAt(glm::vec3 p, float yaw, float room) const { return solidRound(s.solid, p, yaw, 0.f, room) == 0; }

    glm::vec3 beside(float side) const
    {
        glm::vec3 p = him - headingOf(her.line, 0.f) * def.behind + rightOf(her.line) * (side * def.side);
        p.y = heIsUp() ? top() : std::min(him.y, top());
        return p;
    }
    bool sideFree(float side) const
    {
        const glm::vec3 p = beside(side);
        return roomAt(p, her.line, def.room) && roomAt(0.5f * (p + her.pos), her.line, def.trailRoom);
    }

    // The next point of his line towards the place behind him.
    glm::vec3 onLine() const
    {
        const auto& trail = her.trail;
        if (trail.empty())
            return her.pos;
        const int last = std::max(int(trail.size()) - 1 - int(kTrailBehind / kTrailStep), 0);
        int nearest = 0;
        for (int k = 1; k < int(trail.size()); ++k)
            if (glm::distance(trail[size_t(k)], her.pos) < glm::distance(trail[size_t(nearest)], her.pos))
                nearest = k;
        glm::vec3 p = trail[size_t(nearest < last ? std::min(nearest + 2, last) : std::max(nearest - 1, last))];
        p.y = std::min(p.y, top());
        return p;
    }

    void follow()
    {
        const auto& last = her.trail;
        if (last.empty() || glm::distance(last.back(), him) >= kTrailStep) {
            her.trail.push_back(him);
            if (her.trail.size() > size_t(kTrailLong / kTrailStep))
                her.trail.erase(her.trail.begin());
        }
        if (glm::length(flat(s.himVel)) > 0.4f)
            her.line = turned(her.line, std::atan2(s.himVel.x, s.himVel.z), 2.5f * h);
    }

    void remember()
    {
        auto& way = her.wayHome;
        const glm::vec2 at = flat(her.pos);
        if (glm::distance(way.back(), at) < 1.f)
            return;
        for (size_t k = 0; k + 2 < way.size(); ++k)
            if (glm::distance(way[k], at) < 1.f) { // been here before: the loop is left out
                way.resize(k + 1);
                return;
            }
        way.push_back(at);
    }

    // Goes for `want` (m/s), turns to `face` when she hardly moves.
    void move(glm::vec3 want, float pace, float face)
    {
        const float fast = glm::length(flat(want));
        if (fast > pace) {
            want.x *= pace / fast;
            want.z *= pace / fast;
        }
        want.y = std::clamp(want.y, -def.rise, def.rise);
        her.vel += (want - her.vel) * std::min(1.f, 5.f * h);

        // turns towards where she goes, as far as there is room to
        const float going = glm::length(flat(her.vel));
        const float yaw = turned(her.yaw, going > 0.35f ? std::atan2(her.vel.x, her.vel.z) : face, 3.f * h);
        const float pitch = her.pitch + (std::clamp(std::atan2(her.vel.y, std::max(going, 0.3f)), -1.2f, 1.2f) *
                                             std::clamp(glm::length(her.vel) / 0.5f, 0.f, 1.f) -
                                         her.pitch) * std::min(1.f, 4.f * h);
        const auto tight = [&](glm::vec3 p, float y, float u) { return solidRound(s.solid, p, y, u, def.trailRoom); };
        if (tight(her.pos, yaw, pitch) <= tight(her.pos, her.yaw, her.pitch)) {
            her.yaw = yaw;
            her.pitch = pitch;
        }

        // where there is room for it she keeps all of it; out of a narrow place she may go as it is
        const float room = her.onHisLine || her.phase == DivePhase::Home ||
                                   solidRound(s.solid, her.pos, her.yaw, her.pitch, def.room) > 0
                               ? def.trailRoom
                               : def.room;
        const glm::vec3 was = her.pos;
        const float most = s.edge + def.beyond;
        for (const int axis : { 0, 2, 1 }) {
            glm::vec3 p = her.pos;
            p[axis] += her.vel[axis] * h;
            if (axis != 1)
                p[axis] = std::clamp(p[axis], -most, most);
            else
                p.y = std::min(p.y, std::max(top(), her.pos.y));
            const bool ok = solidRound(s.solid, p, her.yaw, her.pitch, room) <=
                                solidRound(s.solid, her.pos, her.yaw, her.pitch, room) &&
                            tight(p, her.yaw, her.pitch) <= tight(her.pos, her.yaw, her.pitch);
            if (ok)
                her.pos = p;
            else
                her.vel[axis] = 0.f;
        }
        // he comes at her: she makes way
        for (const float a : { kAhead, 0.f, -kBehind }) {
            const glm::vec3 off = her.pos + a * headingOf(her.yaw, her.pitch) - him;
            const float d = glm::length(off);
            if (d >= kFromHim)
                continue;
            const glm::vec3 p = her.pos + (d > 1e-3f ? off / d : rightOf(her.line)) * (kFromHim - d);
            if (tight(p, her.yaw, her.pitch) <= tight(her.pos, her.yaw, her.pitch))
                her.pos = p;
        }
        const float meant = glm::length(want) * h;
        her.stuck = meant > 0.2f * h && glm::distance(was, her.pos) < 0.3f * meant ? her.stuck + h : 0.f;
    }

    void along()
    {
        if (s.place) {
            const glm::vec3 goal(s.place->x, std::min(s.place->y, top()), s.place->z), look = him - her.pos;
            her.onHisLine = false;
            her.noRoom = her.free = 0.f;
            move(2.5f * (goal - her.pos), def.pace, std::atan2(look.x, look.z));
            return;
        }
        const bool here = roomAt(beside(her.side), her.line, def.room);
        her.noRoom = here ? 0.f : her.noRoom + h;
        if (!her.onHisLine && (her.noRoom > 0.5f || her.stuck > 0.5f)) {
            if (her.noRoom > 0.5f && sideFree(-her.side))
                her.side = -her.side;
            else
                her.onHisLine = true;
            her.noRoom = her.free = her.stuck = 0.f;
        }
        glm::vec3 goal;
        if (her.onHisLine) {
            const float free = sideFree(her.side) ? her.side : sideFree(-her.side) ? -her.side : 0.f;
            her.free = free != 0.f ? her.free + h : 0.f;
            if (her.free > 0.5f) {
                her.side = free;
                her.onHisLine = false;
                her.stuck = her.noRoom = 0.f;
            }
        }
        if (her.onHisLine)
            goal = onLine();
        else {
            goal = beside(her.side);
            // from his other side she goes round behind him, never through him
            const glm::vec3 off = her.pos - him;
            const float ahead = glm::dot(off, headingOf(her.line, 0.f)), out = glm::dot(off, rightOf(her.line)) * her.side;
            if (out < 0.9f && ahead > -1.45f && std::abs(off.y) < 1.2f) {
                goal = him - headingOf(her.line, 0.f) * 1.7f + rightOf(her.line) * (out < 0.f ? -0.9f * her.side : her.side);
                goal.y = beside(her.side).y;
            }
        }
        const glm::vec3 to = goal - her.pos;
        glm::vec3 want = 2.5f * to;
        if (her.onHisLine) // along the line itself, no faster than it needs
            want = glm::length(to) > 1e-3f ? to / glm::length(to) * std::min(def.pace, 4.f * glm::length(to)) : glm::vec3(0.f);
        else if (glm::length(s.himVel) < 4.f)
            want += s.himVel;
        const glm::vec3 look = him - her.pos;
        move(want, def.pace, std::atan2(look.x, look.z));
    }

    // Straight up; under a rock back the way she came until it is open.
    void up()
    {
        glm::vec3 want { 0.f, 4.f * (top() - her.pos.y), 0.f };
        if (her.stuck > 0.3f || her.free > 0.f) {
            her.free = her.stuck > 0.3f ? 2.f : her.free - h;
            while (her.wayHome.size() > 1 && glm::distance(her.wayHome.back(), flat(her.pos)) < 0.5f)
                her.wayHome.pop_back();
            const glm::vec2 to = her.wayHome.back() - flat(her.pos);
            if (glm::length(to) > 0.1f) {
                want.x = to.x / glm::length(to) * def.pace;
                want.z = to.y / glm::length(to) * def.pace;
            }
        }
        move(want, def.pace, her.yaw);
    }

    void rest() // at the surface, on the spot, turned to him
    {
        const glm::vec3 look = him - her.pos;
        move({ 0.f, 4.f * (top() - her.pos.y), 0.f }, def.pace, std::atan2(look.x, look.z));
    }

    // Can she swim there in a line, at the surface?
    bool openTo(glm::vec2 to) const
    {
        const glm::vec2 off = to - flat(her.pos);
        const float far = glm::length(off), yaw = std::atan2(off.x, off.y);
        for (float a = 0.f; a < far; a += 0.2f) {
            const glm::vec2 at = flat(her.pos) + off * (a / far);
            if (solidRound(s.solid, { at.x, top(), at.y }, yaw, 0.f, def.trailRoom) > 0)
                return false;
        }
        return true;
    }

    void home()
    {
        auto& way = her.wayHome;
        bool look = her.t <= h;
        while (way.size() > 1 && (glm::distance(way.back(), flat(her.pos)) < 0.4f || her.stuck > 2.f)) {
            way.pop_back();
            her.stuck = 0.f;
            look = true;
        }
        for (size_t k = 0; look && k + 1 < way.size(); ++k) // straight to the furthest she can
            if (openTo(way[k])) {
                way.resize(k + 1);
                break;
            }
        const glm::vec2 to = way.front() - flat(her.pos);
        if (way.size() == 1 && (glm::length(to) < 0.3f || her.stuck > 2.f))
            return enter(her, DivePhase::Ashore);
        const glm::vec2 next = way.back() - flat(her.pos);
        const glm::vec2 v = next / std::max(glm::length(next), 1e-3f) * kHomePace;
        move({ v.x, 4.f * (top() - her.pos.y), v.y }, kHomePace, her.yaw);
    }

    void run()
    {
        her.t += h;
        her.hisLand = s.himInWater ? 0.f : her.hisLand + h;
        const float off = glm::distance(her.pos, him);
        if (her.phase != DivePhase::Home && her.phase != DivePhase::Ashore) {
            follow();
            remember();
            her.goesHome = her.goesHome || s.mustGo || her.hisLand > 3.f;
        }
        her.air = isUp() ? std::min(1.f, her.air + h / def.breathes) : std::max(0.f, her.air - h / airSeconds);

        switch (her.phase) {
        case DivePhase::Along:
            along();
            if (her.goesHome || ((s.comesUp || her.air <= def.upAt) && !isUp()))
                enter(her, DivePhase::Up);
            else if (off > def.losesAt)
                enter(her, DivePhase::Waits);
            break;
        case DivePhase::Up:
            up();
            if (isUp()) {
                her.free = 0.f;
                enter(her, her.goesHome ? DivePhase::Home : DivePhase::Breathes);
            }
            break;
        case DivePhase::Breathes:
            rest();
            if (her.goesHome)
                enter(her, DivePhase::Home);
            else if (her.t >= def.breathes) {
                her.air = 1.f;
                her.onHisLine = false;
                enter(her, DivePhase::Along);
            }
            break;
        case DivePhase::Waits:
            if (!isUp()) {
                up();
                her.t = 0.f;
            } else
                rest();
            her.leftAlone = her.leftAlone || (!her.goesHome && her.t >= def.waits);
            if (her.goesHome || her.t >= def.waits)
                enter(her, isUp() ? DivePhase::Home : DivePhase::Up);
            else if (off < def.losesAt * 2.f / 3.f)
                enter(her, DivePhase::Along);
            break;
        case DivePhase::Home:
            home();
            break;
        case DivePhase::Ashore:
            her.vel = glm::vec3(0.f);
            break;
        }
    }
};

} // namespace

bool diveRoom(const vf::voxel::SolidTest& solid, glm::vec3 middle, float yaw, float pitch, float room)
{
    return solidRound(solid, middle, yaw, pitch, room) == 0;
}

bool diveGoneTells(DiveBuddy& her, float apart, bool heIsUnder)
{
    if (!her.leftAlone || (her.phase != DivePhase::Home && her.phase != DivePhase::Ashore) || apart > 6.f || heIsUnder)
        return false;
    her.leftAlone = false;
    return true;
}

float diveAirSeconds(const SophDiveDef& def, int lessonsDone)
{
    if (def.air.empty())
        return 25.f;
    return def.air[size_t(std::clamp(lessonsDone, 0, int(def.air.size()) - 1))];
}

void diveBegin(DiveBuddy& her, glm::vec3 at, float yaw)
{
    her = DiveBuddy {};
    her.pos = at;
    her.yaw = her.line = yaw;
    her.wayHome = { flat(at) };
}

void diveStep(const SophDiveDef& def, DiveBuddy& her, const DiveScene& s, float airSeconds, float dt)
{
    if (dt <= 0.f)
        return;
    const float fastest = std::max(std::hypot(def.pace, def.rise), 0.1f);
    const int parts = std::clamp(int(std::ceil(dt * fastest / kPart)), 1, 200);
    const float h = dt / float(parts);
    for (int k = 1; k <= parts; ++k)
        Part { def, her, s, s.him - s.himVel * (dt - h * float(k)), std::max(airSeconds, 0.1f), h }.run();
}

} // namespace vf::game
