#include "game/walk_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <queue>

namespace vf::game {
namespace {

struct Node {
    float ground = 0.f, cost = 0.f;
    int from = -1;
    glm::ivec2 at { 0 };
    bool done = false;
};

// What was found at a lattice place and height, looked up by the hundred
// thousand in one search: an open table, not a tree.
template <class T>
class Places {
public:
    Places() : m_slots(size_t(1) << 12) {}

    T* find(int x, int z, int h)
    {
        Slot& s = slot(m_slots, key(x, z, h));
        return s.key ? &s.value : nullptr;
    }
    T& set(int x, int z, int h, T value)
    {
        if (2 * (m_used + 1) > m_slots.size()) {
            std::vector<Slot> wider(2 * m_slots.size());
            for (const Slot& s : m_slots)
                if (s.key)
                    slot(wider, s.key) = s;
            m_slots.swap(wider);
        }
        const uint64_t k = key(x, z, h);
        Slot& s = slot(m_slots, k);
        if (!s.key)
            ++m_used;
        s.key = k;
        s.value = value;
        return s.value;
    }

private:
    struct Slot {
        uint64_t key = 0; // 0: empty
        T value {};
    };
    static uint64_t key(int x, int z, int h) // 21 bits each, never 0
    {
        const auto part = [](int v) { return uint64_t(uint32_t(v + (1 << 20))) & 0x1fffffu; };
        return uint64_t(1) << 63 | part(x) << 42 | part(z) << 21 | part(h);
    }
    static Slot& slot(std::vector<Slot>& in, uint64_t k)
    {
        const size_t mask = in.size() - 1;
        size_t i = size_t((k * 0x9e3779b97f4a7c15u) >> 20) & mask;
        while (in[i].key && in[i].key != k)
            i = (i + 1) & mask;
        return in[i];
    }
    std::vector<Slot> m_slots;
    size_t m_used = 0;
};

// The ground to stand on in the column (x, z), coming from height `y`.
bool footing(const std::function<bool(const glm::vec3&)>& solid, float x, float z, float y,
             const WalkRules& r, float& ground)
{
    const float top = y + r.stepUp;
    if (solid({ x, top + 0.05f, z }))
        return false; // a wall, a trunk: higher than a step
    float g = top;
    while (g > y - r.stepDown && !solid({ x, g - 0.05f, z }))
        g -= 0.05f;
    if (!solid({ x, g - 0.05f, z }) || g < r.floorY)
        return false; // a hole, or water
    ground = g;
    return true;
}

// Is there room for a body? Asked column by column on a lattice as fine as the
// voxels, so that neither a rail nor a thin wall slips between two questions;
// each column is looked at once.
class Room {
public:
    Room(const std::function<bool(const glm::vec3&)>& solid, const WalkRules& rules)
        : m_solid(solid), m_rules(rules)
    {
    }

    // A disc of `radius` about p, over ground at height `ground`.
    bool at(glm::vec2 p, float ground, float radius)
    {
        const float f = m_rules.fine;
        const glm::ivec2 lo = glm::floor((p - radius) / f), hi = glm::floor((p + radius) / f);
        for (int ix = lo.x; ix <= hi.x; ++ix)
            for (int iz = lo.y; iz <= hi.y; ++iz) {
                const glm::vec2 c((float(ix) + 0.5f) * f, (float(iz) + 0.5f) * f);
                // every column the disc reaches into, not only those centred in it
                if (glm::distance(c, p) <= radius + 0.5f * f && !column(ix, iz, c, ground))
                    return false;
            }
        return true;
    }

    // Straight from a to b: ground to walk on and room all the way.
    bool along(glm::vec2 a, float ga, glm::vec2 b, float radius, float* gb = nullptr)
    {
        const float len = glm::distance(a, b);
        const int n = std::max(1, int(std::ceil(len / (1.5f * m_rules.fine))));
        float ground = ga;
        for (int i = 1; i <= n; ++i) {
            const glm::vec2 q = glm::mix(a, b, float(i) / float(n));
            float next = 0.f;
            if (!stand(q, ground, next) || !at(q, next, radius))
                return false;
            ground = next;
        }
        if (gb)
            *gb = ground;
        return true;
    }

    // footing(), remembered for each lattice square and height
    bool stand(glm::vec2 p, float from, float& out)
    {
        const float f = m_rules.fine;
        const int x = int(std::floor(p.x / f)), z = int(std::floor(p.y / f)),
                  h = int(std::lround(from / 0.2f));
        const float* known = m_ground.find(x, z, h);
        if (!known) {
            float g = 0.f;
            const bool ok = footing(m_solid, p.x, p.y, from, m_rules, g);
            known = &m_ground.set(x, z, h, ok ? g : -1e9f);
        }
        out = *known;
        return out > -1e8f;
    }

private:
    bool column(int ix, int iz, glm::vec2 c, float ground)
    {
        const int band = int(std::lround(ground / 0.2f));
        if (const char* known = m_seen.find(ix, iz, band))
            return *known != 0;
        bool clear = true;
        for (float h = m_rules.stepUp + 0.03f; h <= m_rules.height && clear; h += m_rules.fine)
            clear = !m_solid({ c.x, ground + h, c.y });
        m_seen.set(ix, iz, band, clear ? 1 : 0);
        return clear;
    }

    const std::function<bool(const glm::vec3&)>& m_solid;
    const WalkRules& m_rules;
    Places<char> m_seen;
    Places<float> m_ground;
};

// The search counts the way still to go a little high: it looks at far fewer
// cells, and the straightening afterwards takes out what that costs in length.
constexpr float kLean = 1.6f;

struct Route {
    std::vector<glm::vec2> cells; // grid points from the start (excluded)
    std::vector<float> ground;    // and the ground at each
    float left = 0.f;             // height-aware distance from the end to the goal
    bool reached = false;         // the end is inside reach at the goal's height
    int looked = 0;               // cells visited
    bool whole = false;           // everything within reach on this grid was visited
};

Route search(const std::function<bool(const glm::vec3&)>& solid, Room& room, glm::vec3 start,
             glm::vec2 goal, float reach, float radius, const WalkRules& r, float goalY)
{
    const bool heightAware = goalY == goalY; // not NaN
    // Distance that counts for "nearest" and for reaching: flat distance plus
    // the height miss — a cell under the goal's floor is far, not arrived.
    const auto metric = [&](glm::vec2 at, float ground) {
        float m = glm::distance(at, goal);
        if (heightAware)
            m += std::abs(ground - goalY);
        return m;
    };
    const auto reached = [&](glm::vec2 at, float ground) {
        return glm::distance(at, goal) <= reach &&
               (!heightAware || std::abs(ground - goalY) <= 0.6f);
    };
    const glm::vec2 origin(start.x, start.z);
    const auto world = [&](glm::ivec2 c) { return origin + glm::vec2(c) * r.cell; };
    // A cell is not one place: under a deck and on it share (x, z) but not the
    // ground. Keying by cell alone let the low visit claim the cell forever,
    // so no way up a stair ever reached the floor above (the loft bug).
    const auto band = [&](float ground) { return int(std::floor(ground / (2.f * r.stepUp))); };
    // footing from a given height, remembered: multi-level cells are asked
    // about from several parents, and the solid test is the expensive part.
    Places<float> footings;
    const auto footingAt = [&](glm::ivec2 c, float from) {
        const int h = int(std::lround(from / 0.2f));
        if (const float* known = footings.find(c.x, c.y, h))
            return *known;
        float ground = 0.f;
        const bool ok = footing(solid, world(c).x, world(c).y, from, r, ground);
        return footings.set(c.x, c.y, h, ok ? ground : -1e9f);
    };
    // close by the start she may brush what she is already standing against. Only
    // then: where she stands free, a first step narrower than her body is one she
    // refuses to take, and a new search from the same place found it again (she
    // stood between a tree and the cottage's wall for good).
    const bool wedged = !room.at(origin, start.y, radius);
    const auto fits = [&](glm::vec2 p, float ground) {
        return room.at(p, ground,
                       wedged && glm::distance(p, origin) < 0.6f ? r.fine : radius);
    };
    std::vector<Node> nodes { { start.y, 0.f, -1, glm::ivec2(0), false } };
    Places<int> seen;
    seen.set(0, 0, band(start.y), 0);
    using Entry = std::pair<float, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    // The priority is the same measure as "nearest": with a goal height, a
    // cell on the way UP is closer than one loitering below it, and the
    // budget is spent climbing instead of wandering the ground floor.
    const auto heur = [&](glm::vec2 at, float ground) {
        return heightAware ? metric(at, ground) : glm::distance(at, goal);
    };
    open.push({ heur(origin, start.y), 0 });
    int best = 0;
    float nearest = metric(origin, start.y);
    bool hit = false;
    int looked = 0;
    while (!open.empty() && looked < r.maxCells) {
        const int i = open.top().second;
        open.pop();
        if (nodes[size_t(i)].done)
            continue;
        nodes[size_t(i)].done = true;
        ++looked;
        const Node n = nodes[size_t(i)];
        const float left = metric(world(n.at), n.ground);
        if (left < nearest) {
            nearest = left;
            best = i;
        }
        if (reached(world(n.at), n.ground)) {
            // The goal node wins even when an earlier cell had a smaller
            // partial metric (it can, briefly, on a stair): the route is
            // complete, not merely near in plan.
            nearest = left;
            best = i;
            hit = true;
            break;
        }
        for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz) {
                if (!dx && !dz)
                    continue;
                const glm::ivec2 c = n.at + glm::ivec2(dx, dz);
                const float cost = n.cost + r.cell * (dx && dz ? 1.414f : 1.f);
                const glm::vec2 mid = 0.5f * (world(n.at) + world(c));
                const float ground = footingAt(c, n.ground);
                if (ground < -1e8f)
                    continue;
                if (const int* known = seen.find(c.x, c.y, band(ground))) {
                    const int at = *known;
                    Node& o = nodes[size_t(at)];
                    if (!o.done && cost < o.cost && std::abs(o.ground - n.ground) <= r.stepUp &&
                        fits(mid, std::max(o.ground, n.ground))) {
                        o.cost = cost;
                        o.from = i;
                        open.push({ cost + kLean * heur(world(c), o.ground), at });
                    }
                    continue;
                }
                if (!fits(world(c), ground) || !fits(mid, std::max(ground, n.ground)))
                    continue;
                seen.set(c.x, c.y, band(ground), int(nodes.size()));
                nodes.push_back({ ground, cost, i, c, false });
                open.push({ cost + kLean * heur(world(c), ground), int(nodes.size()) - 1 });
            }
    }
    Route out;
    out.looked = looked;
    out.whole = open.empty();
    out.left = nearest;
    out.reached = hit;
    for (int i = best; i > 0; i = nodes[size_t(i)].from) {
        out.cells.push_back(world(nodes[size_t(i)].at));
        out.ground.push_back(nodes[size_t(i)].ground);
    }
    std::reverse(out.cells.begin(), out.cells.end());
    std::reverse(out.ground.begin(), out.ground.end());
    return out;
}

} // namespace

float walkFloor(float fromY, const WalkRules& rules)
{
    if (fromY >= rules.floorY)
        return rules.floorY;
    const float dry = rules.waterY, wading = rules.waterY - kWalkWade;
    return std::min({ rules.floorY, fromY - 0.05f, fromY < dry + kWalkStepUp ? wading : dry });
}

WalkPlan planWalkPath(const std::function<bool(const glm::vec3&)>& solid,
                      glm::vec3 start, glm::vec2 goal, float reach, float goalY,
                      const WalkRules& rules)
{
    // someone already standing in the surf may wade out of it
    WalkRules r = rules;
    r.floorY = walkFloor(start.y, rules);
    Room room(solid, r);
    WalkPlan plan;
    // Mostly there is nothing in the way: one straight look, stopping short of
    // the goal (which may be a thing, or him).
    const glm::vec2 here(start.x, start.z);
    const float away = glm::distance(here, goal);
    const bool heightAware = goalY == goalY;
    if (away <= reach && (!heightAware || std::abs(start.y - goalY) <= 0.6f)) {
        plan.alreadyThere = true;
        plan.reached = true;
        return plan;
    }
    const glm::vec2 short_ = goal - (goal - here) / away * (0.8f * reach);
    float endGround = start.y;
    if (room.along(here, start.y, short_, r.radius, &endGround) &&
        (!heightAware || std::abs(endGround - goalY) <= 0.6f)) {
        plan.points = { short_ };
        plan.heights = { endGround };
        plan.reached = true;
        plan.metric = glm::distance(short_, goal) +
                      (heightAware ? std::abs(endGround - goalY) : 0.f);
        return plan;
    }
    // The body keeps its full width. A coarse lattice can miss a doorway or a
    // stair between its centres: the same body on a finer grid then, never a
    // thinner one. Most ways are found within a few hundred cells on one grid or
    // the other, so both get a short look before either is searched to the end.
    const float radius = r.radius;
    WalkRules fine = r;
    fine.cell = std::max(r.fine, r.cell * 0.5f);
    Route route;
    route.left = 1e9f;
    bool whole[2] = { false, false };
    for (int look = 0; look < 4 && !route.reached; ++look) {
        const int grid = look % 2;
        if (whole[grid])
            continue; // nothing more to find on it
        WalkRules at = grid ? fine : r;
        at.maxCells = look == 0   ? std::min(r.maxCells, 1500)
                      : look == 1 ? std::min(2 * r.maxCells, 4000)
                      : look == 2 ? r.maxCells
                                  : 2 * r.maxCells;
        Route found = search(solid, room, start, goal, reach, radius, at, goalY);
        plan.looked += found.looked;
        whole[grid] = found.whole;
        if (found.reached || found.left < route.left - 0.1f)
            route = std::move(found);
    }
    plan.closed = !route.reached && whole[0] && whole[1];
    // Pull the string tight: go as far down the grid route as can be walked in
    // a straight line, turn there, and so on.
    std::vector<glm::vec2> path;
    glm::vec2 from(start.x, start.z);
    float ground = start.y;
    for (size_t i = 0; i < route.cells.size();) {
        size_t far = i;
        while (far + 1 < route.cells.size() &&
               room.along(from, ground, route.cells[far + 1], radius))
            ++far;
        from = route.cells[far];
        ground = route.ground[far];
        path.push_back(from);
        plan.heights.push_back(ground);
        i = far + 1;
    }
    plan.points = std::move(path);
    plan.reached = route.reached;
    plan.metric = route.left;
    return plan;
}

bool walkRoom(const std::function<bool(const glm::vec3&)>& solid, glm::vec3 feet,
              const WalkRules& rules, float* floor)
{
    Room room(solid, rules);
    float ground = 0.f;
    const glm::vec2 at(feet.x, feet.z);
    if (!room.stand(at, feet.y, ground) || !room.at(at, ground, rules.radius))
        return false;
    if (floor)
        *floor = ground;
    return true;
}

bool walkClear(const std::function<bool(const glm::vec3&)>& solid, glm::vec3 from, glm::vec2 to,
               const WalkRules& rules)
{
    WalkRules r = rules;
    r.floorY = walkFloor(from.y, rules);
    Room room(solid, r);
    return room.along(glm::vec2(from.x, from.z), from.y, to, r.radius);
}

DoorStop doorOnWay(const std::vector<DoorLeaf>& leaves, glm::vec3 start,
                   const std::vector<glm::vec2>& points, const std::vector<float>& heights)
{
    const auto cross = [](glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; };
    DoorStop out;
    glm::vec2 from(start.x, start.z);
    float fromY = start.y;
    float t = 1.f; // where on the segment the way meets the leaf
    size_t step = 0;
    for (; step < points.size() && out.leaf < 0; ++step) {
        const glm::vec2 seg = points[step] - from;
        const float toY = step < heights.size() ? heights[step] : fromY;
        t = 2.f;
        for (size_t k = 0; k < leaves.size(); ++k) {
            // the leaf's line, a little longer at both ends: a way between two
            // leaves of one door goes through the door too
            const glm::vec2 along = leaves[k].shut - leaves[k].hinge;
            const float width = glm::length(along);
            const float den = cross(seg, along);
            if (width < 1e-3f || std::abs(den) < 1e-6f)
                continue;
            const glm::vec2 d = leaves[k].hinge - from;
            const float s = cross(d, along) / den, u = cross(d, seg) / den;
            const float y = glm::mix(fromY, toY, glm::clamp(s, 0.f, 1.f)) + 1.f;
            const float spare = kWalkBodyRadius / width;
            if (s < 0.f || s > 1.f || u < -spare || u > 1.f + spare || y < leaves[k].bottom ||
                y > leaves[k].top || s >= t)
                continue;
            t = s;
            out.leaf = int(k);
        }
        if (out.leaf >= 0)
            break;
        from = points[step];
        fromY = toY;
    }
    if (out.leaf < 0)
        return out;
    // Back along the way until the leaf can swing without touching her: past
    // its reach where it comes towards her, an arm's length where it goes away.
    const DoorLeaf& leaf = leaves[size_t(out.leaf)];
    const float width = glm::distance(leaf.hinge, leaf.shut);
    const glm::vec2 meet = glm::mix(from, points[step], t);
    const glm::vec2 before = glm::length(points[step] - from) > 1e-4f
                                 ? glm::normalize(from - points[step])
                                 : glm::vec2(0.f);
    const bool towards = glm::dot(leaf.open - leaf.shut, before) > 0.f;
    const auto clear = [&](glm::vec2 p) {
        return glm::distance(p, meet) >= 0.7f &&
               (!towards || glm::distance(p, leaf.hinge) >= width + kWalkBodyRadius + 0.1f);
    };
    glm::vec2 at = meet;
    for (;;) {
        const glm::vec2 back = step == 0 ? glm::vec2(start.x, start.z) : points[step - 1];
        const float len = glm::distance(at, back);
        const int n = std::max(1, int(std::ceil(len / 0.1f)));
        for (int i = 0; i <= n; ++i) {
            const glm::vec2 p = glm::mix(at, back, float(i) / float(n));
            if (clear(p)) {
                out.at = p;
                out.step = step;
                return out;
            }
        }
        at = back;
        if (step == 0)
            break;
        --step;
    }
    out.at = at; // she already stands closer than that: from here, then
    out.step = 0;
    return out;
}

std::vector<glm::vec2> findWalkPath(const std::function<bool(const glm::vec3&)>& solid,
                                    glm::vec3 start, glm::vec2 goal, float reach, float goalY,
                                    const WalkRules& rules)
{
    return planWalkPath(solid, start, goal, reach, goalY, rules).points;
}

size_t nextTurnPoint(const std::vector<glm::vec2>& path, size_t step, glm::vec2 here, float near)
{
    while (step < path.size()) {
        const float away = glm::distance(here, path[step]);
        const bool there = away < near;
        // (gone by it: on the next leg. In a hairpin that leg leads back past her
        // before she is round the bend.)
        bool gone = false;
        if (away < 0.8f && step + 1 < path.size()) {
            const glm::vec2 leg = path[step + 1] - path[step];
            const float along = glm::dot(here - path[step], leg);
            const float t = glm::clamp(along / std::max(glm::dot(leg, leg), 1e-6f), 0.f, 1.f);
            gone = along > 0.f && glm::distance(here, path[step] + leg * t) < 0.35f;
        }
        if (!there && !gone)
            break;
        ++step;
    }
    return step;
}

WalkFollow followWalkPath(const std::vector<glm::vec2>& path, size_t step,
                          glm::vec2 segmentStart, glm::vec2 here, float lookahead)
{
    WalkFollow out;
    if (path.empty() || step >= path.size()) {
        out.aim = path.empty() ? here : path.back();
        out.projected = out.aim;
        out.crossTrack = glm::distance(here, out.aim);
        out.lookahead = 0.f;
        return out;
    }
    const glm::vec2 segFrom = step == 0 ? segmentStart : path[step - 1];
    const glm::vec2 segTo = path[step];
    const glm::vec2 seg = segTo - segFrom;
    const float segLen = glm::length(seg);
    float t = 0.f;
    if (segLen > 1e-6f)
        t = glm::clamp(glm::dot(here - segFrom, seg) / (segLen * segLen), 0.f, 1.f);
    out.projected = segFrom + seg * t;
    out.crossTrack = glm::distance(here, out.projected);
    out.cornerDistance = glm::distance(here, segTo);
    out.done = false;
    // Pure pursuit on the CURRENT segment only: aim `lookahead` ahead from
    // the projection, never across the next waypoint. Crossing a bend cut
    // 0.2-0.4 m into obstacles the search had routed around, which put the
    // follower in a pocket its own avoidance probe could not leave.
    const float remain = segLen * (1.f - t);
    const float ahead = std::clamp(lookahead, 0.1f, std::max(0.1f, remain));
    if (segLen <= 1e-6f)
        out.aim = segTo;
    else
        out.aim = out.projected + seg * (ahead / segLen);
    out.lookahead = ahead;
    return out;
}

bool turnsBody(float angle, bool turning)
{
    return std::abs(angle) > (turning ? 0.15f : 0.8f);
}

} // namespace vf::game
