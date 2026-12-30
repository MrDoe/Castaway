// Sophia on foot: a way searched for her body (game/walk_path), the doors on it
// opened as she comes to them, and the following of it. See
// .opencode/wiki/concepts/sophia-pathfinding.md.
#include "app/app.hpp"

#include "game/walk_path.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <memory>
#include <tuple>

namespace vf {
namespace app {
namespace {
constexpr float kAlongPace = 2.7f; // m/s at his side in a talk: nearly his own walk

using Behaviour = vf::voxel::MicroBehaviour;

// VF_TRACE_NAV=1 prints route search/adoption decisions (debugging stalls).
bool navTrace()
{
    static const bool on = [] {
        const char* e = std::getenv("VF_TRACE_NAV");
        return e && e[0] != '0';
    }();
    return on;
}

// A door's swing counts as done a little early: the last degrees are slow.
bool standsOpen(const Behaviour& door) { return door.open && door.swing > 0.96f; }

} // namespace

// What is solid for her on foot, asked tile by tile along the way so that a
// search across the island and up through a house sees what stands at each
// place. `withPlayer`: he is in the way like anything else. `throughDoors`: shut
// doors she may open are left out - she opens them as she comes to them.
vf::voxel::SolidTest App::sophiaSolid(int index, bool withPlayer, bool throughDoors)
{
    using Tile = std::tuple<int, int, int>;
    auto tiles = std::make_shared<std::map<Tile, vf::voxel::SolidTest>>();
    const glm::vec3 body = m_game.player.pos;
    const float keep = vf::game::kWalkBodyRadius + m_game.data.player.radius + 0.06f;
    // (questions come in runs from one tile: the last one is at hand)
    struct Last {
        Tile tile { 1 << 30, 0, 0 };
        const vf::voxel::SolidTest* test = nullptr;
    };
    auto last = std::make_shared<Last>();
    return [this, index, withPlayer, throughDoors, tiles, last, body, keep](const glm::vec3& q) {
        const float dx = q.x - body.x, dz = q.z - body.z;
        if (withPlayer && dx * dx + dz * dz < keep * keep && q.y > body.y && q.y < body.y + 1.7f)
            return true;
        const Tile tile(int(std::floor(q.x / 2.f)), int(std::floor(q.y / 2.f)),
                        int(std::floor(q.z / 2.f)));
        if (last->test && last->tile == tile)
            return (*last->test)(q);
        auto it = tiles->find(tile);
        if (it == tiles->end()) {
            m_solidSkip = index;
            m_solidSkipDoors = throughDoors;
            it = tiles->emplace(tile, gameSolid({ 2.f * float(std::get<0>(tile)) + 1.f,
                                                  2.f * float(std::get<1>(tile)) + 0.5f,
                                                  2.f * float(std::get<2>(tile)) + 1.f }))
                     .first;
            m_solidSkip = -1;
            m_solidSkipDoors = false;
        }
        last->tile = tile;
        last->test = &it->second;
        return it->second(q);
    };
}

// The shut doors she may open, as lines on the ground plan.
std::vector<vf::game::DoorLeaf> App::sophiaDoors(std::vector<int>& index) const
{
    std::vector<vf::game::DoorLeaf> leaves;
    index.clear();
    for (size_t k = 0; k < m_microBehaviours.size() && k < m_microFields.size(); ++k) {
        const Behaviour& d = m_microBehaviours[k];
        if (!d.active || d.kind != Behaviour::Kind::Hinge || d.open || doorLocked(int(k)))
            continue;
        const vf::voxel::MicroField& f = m_microFields[k];
        if (f.solidMax.x < f.solidMin.x || f.size3() == 0)
            continue;
        const glm::vec3 grid = m_microOccluders[k].worldOffset + f.origin;
        const glm::vec3 lo = grid + glm::vec3(f.solidMin) * f.voxel;
        const glm::vec3 hi = grid + glm::vec3(f.solidMax + 1) * f.voxel;
        const glm::vec2 mid(0.5f * (lo.x + hi.x), 0.5f * (lo.z + hi.z));
        vf::game::DoorLeaf leaf;
        leaf.hinge = d.hinge;
        // the free edge: the end of the leaf's long side away from the hinge
        if (hi.x - lo.x > hi.z - lo.z)
            leaf.shut = { d.hinge.x < mid.x ? hi.x : lo.x, d.hinge.y };
        else
            leaf.shut = { d.hinge.x, d.hinge.y < mid.y ? hi.z : lo.z };
        const float c = std::cos(d.openAngle), s = std::sin(d.openAngle);
        const glm::vec2 r = leaf.shut - leaf.hinge;
        leaf.open = leaf.hinge + glm::vec2(c * r.x + s * r.y, -s * r.x + c * r.y);
        leaf.bottom = lo.y;
        leaf.top = hi.y;
        if (d.stoodTurn != glm::mat3(1.f) || d.stoodMove != glm::vec3(0.f)) { // put up elsewhere: the outhouse's
            const auto there = [&](glm::vec2 q) {
                const glm::vec3 w = d.stood({ q.x, lo.y, q.y });
                leaf.bottom = w.y;
                return glm::vec2(w.x, w.z);
            };
            leaf.hinge = there(leaf.hinge), leaf.shut = there(leaf.shut), leaf.open = there(leaf.open);
            leaf.top = leaf.bottom + (hi.y - lo.y);
        }
        leaves.push_back(leaf);
        index.push_back(int(k));
    }
    return leaves;
}

// A place to stand by him: on his floor, with room for her and nothing between
// the two of them. `prefer` is the side of him she would rather be on. When he
// has got up on something she cannot climb (a bed, a chest), it is the floor
// next to that. Kept while he stays where he is, so that his looking about does
// not send her round.
glm::vec3 App::sophiaPlaceByHim(glm::vec2 prefer)
{
    SophiaMind& m = m_game.mind;
    const glm::vec3 him = m_game.player.pos;
    if (m.byHim.x < 1e8f && glm::distance(m.byHimFor, him) < 0.8f)
        return m.byHim;
    m.byHimFor = him;
    m.byHim = him;
    const glm::vec2 at(him.x, him.z);
    const vf::voxel::SolidTest solid = sophiaSolid(m_sophiaMicro, false, false);
    const auto side = [&](float turn) {
        const float c = std::cos(turn), s = std::sin(turn);
        return glm::vec2(c * prefer.x - s * prefer.y, s * prefer.x + c * prefer.y);
    };
    const auto turns = { 0.f, 0.6f, -0.6f, 1.2f, -1.2f, 1.9f, -1.9f, 2.6f, -2.6f };
    const auto level = [&] {
        for (const float away : { 1.4f, 1.1f })
            for (const float turn : turns) {
                const glm::vec2 q = at + away * side(turn);
                if (vf::game::walkClear(solid, him, q))
                    return glm::vec3(q.x, him.y, q.y);
            }
        return him;
    };
    m.byHim = level();
    if (him.y - terrainTopAt(him.x, him.z) < 0.5f)
        return m.byHim;
    // On something with an edge all round that is higher than her step?
    vf::game::WalkRules rules;
    rules.cell = 0.25f;
    rules.stepUp = rules.stepDown = 0.55f;
    rules.maxCells = 150;
    if (!vf::game::planWalkPath(sophiaSolid(m_sophiaMicro, false, true), him, at + 5.f * side(0.f),
                                2.f, std::numeric_limits<float>::quiet_NaN(), rules)
             .closed)
        return m.byHim;
    rules = {};
    rules.stepDown = 1.f;
    int most = 0; // of eight ways off a place: no gap between two bed posts
    for (const float away : { 0.8f, 1.1f, 1.4f, 1.7f })
        for (const float turn : turns) {
            const glm::vec2 q = at + away * side(turn);
            float floor = 0.f;
            if (!vf::game::walkRoom(solid, { q.x, him.y - rules.stepUp, q.y }, rules, &floor) ||
                floor > him.y - 0.5f)
                continue;
            // and no wall between: from his chest to her face
            const glm::vec3 a = him + glm::vec3(0.f, 1.f, 0.f), b(q.x, floor + 1.45f, q.y);
            const int n = int(std::ceil(glm::distance(a, b) / 0.08f));
            bool open = true;
            for (int k = 1; k <= n && open; ++k)
                open = !solid(glm::mix(a, b, float(k) / float(n)));
            if (!open)
                continue;
            int ways = 0;
            for (int k = 0; k < 8; ++k) {
                const float w = 0.7854f * float(k);
                ways += vf::game::walkClear(solid, { q.x, floor, q.y },
                                            q + 0.4f * glm::vec2(std::cos(w), std::sin(w)));
            }
            if (ways > most) {
                most = ways;
                m.byHim = glm::vec3(q.x, floor, q.y);
            }
            if (ways >= 4)
                return m.byHim;
        }
    return m.byHim;
}

// Beside him in fact: near, on his floor, and not on the other side of a wall.
bool App::sophiaBesideHim(glm::vec3 feet, float within)
{
    const glm::vec3 him = m_game.player.pos;
    const glm::vec2 a(feet.x, feet.z), b(him.x, him.z);
    // (he is up on something and she stands at the foot of it)
    const glm::vec3 place = m_game.mind.byHim;
    if (place.y < him.y - 0.4f && glm::distance(m_game.mind.byHimFor, him) < 0.8f)
        return glm::distance(a, glm::vec2(place.x, place.z)) < 0.6f && std::abs(feet.y - place.y) <= 0.6f;
    return glm::distance(a, b) < within && std::abs(feet.y - him.y) <= 0.6f &&
           vf::game::walkClear(sophiaSolid(m_sophiaMicro, false, false), feet, b);
}

void App::sophiaForgetWay()
{
    SophiaMind& m = m_game.mind;
    m.path.clear();
    m.pathY.clear();
    m.step = 0;
    m.pathGoal = glm::vec2(1e9f);
    m.pathReached = false;
    m.pathMetric = 1e9f;
    m.searchWait = 0.f;
    m.checkIn = 0.f;
    m.doorIndex = -1;
    m.doorFor = 0.f;
    m.stuck = 0.f;
}

// Walk her to p along a way searched for her body; true within `arrive` metres,
// or as near as she can get. Errands and the seat by the fire walk the same way.
// `spotY`: the height of the floor p lies on (NaN: found out).
bool App::sophiaWalkTo(size_t i, Behaviour& b, float dt, glm::vec2 p, float arrive, bool fixedSpot,
                       float spotY)
{
    SophiaMind& m = m_game.mind;
    using Command = Behaviour::Command;
    // This function owns her heading while it runs. The generic animal
    // obstacle scan is disabled for her (it would fight this controller).
    m.navDriving = true;
    m.navWantWalk = false;
    m.navOnRoute = false;
    const bool blockedLast = m.pathBlocked;
    m.pathBlocked = false;
    const vf::voxel::MicroOccluder& oc = m_microOccluders[i];
    const glm::vec3 centre = 0.5f * (oc.aabbMin + oc.aabbMax) + b.offset;
    const glm::vec2 here(centre.x, centre.z);
    const glm::vec2 him(m_game.player.pos.x, m_game.player.pos.z);
    const float feetY = b.pivot.y + b.renderOffset().y;
    const glm::vec3 feet(here.x, feetY, here.y);
    const auto clipNamed = [&](const std::string& name) {
        const vf::voxel::MicroClip* found = nullptr;
        if (i < m_microClips.size())
            for (const auto& c : m_microClips[i])
                if (c->name == name) {
                    found = c.get();
                    break;
                }
        return found;
    };

    // The goal's floor. A target next to him (come, follow, a hand-over) borrows
    // his; a fixed spot keeps the ground it was authored on, even when he happens
    // to stand on the jetty or a loft beside it. "There" in plan view under a loft
    // floor is not there: the way up the stairs is the way there.
    const float len = glm::distance(p, here);
    const float goalY = spotY == spotY ? spotY
                        : !fixedSpot && glm::distance(p, him) < 2.f ? m_game.player.pos.y
                                                                    : terrainTopAt(p.x, p.y);
    if (len < arrive && std::abs(feetY - goalY) <= 0.6f)
        return true;

    // seated: up first, the stand clip plays through
    if (b.clip && b.clipActive && b.clip->name == "sit") {
        b.startClip(clipNamed("stand"));
        b.clipReleased = true;
    }
    if (b.clip && b.clipActive && b.clip->name == "stand" && b.clipTime < b.clip->length)
        return false;
    if (m.working) {
        b.startClip(nullptr);
        m.working = false;
    }
    if (b.clip && b.clipActive)
        b.startClip(nullptr);
    const auto stand = [&](glm::vec2 look) {
        b.command = Command::Stop;
        if (glm::distance(look, here) > 0.05f) {
            b.hasHeadingTarget = true;
            b.headingTarget = std::atan2(look.x - here.x, look.y - here.y);
        }
        return false;
    };

    // THE DOOR on her way: at its stop she opens it, waits for the leaf to come
    // round, and searches on from there with the door as it then stands.
    m.doorCooldown = std::max(0.f, m.doorCooldown - dt);
    if (m.doorIndex >= 0 && size_t(m.doorIndex) < m_microBehaviours.size()) {
        const Behaviour& door = m_microBehaviours[size_t(m.doorIndex)];
        const bool atStop = m.step >= m.path.size() ||
                            (m.step + 1 == m.path.size() &&
                             glm::distance(here, m.path.back()) < 0.3f);
        if (standsOpen(door)) {
            sophiaForgetWay(); // (he may have opened it for her)
        } else if (atStop) {
            if (!door.open) {
                toggleDoor(m.doorIndex);
                spdlog::info("game: sophia opens a door herself");
                // on an errand, with him about: she asks him along
                if (fixedSpot && m.doorCooldown <= 0.f && std::abs(feetY - m_game.player.pos.y) < 1.f &&
                    glm::distance(here, him) < 8.f)
                    sophiaMeans("Come with me — through here.");
                m.doorCooldown = 60.f;
            }
            m.doorFor += dt;
            m.lost = 0.f;
            if (m.doorFor < 4.f)
                return stand(door.hinge);
            sophiaForgetWay(); // it does not open: look again
        }
    }

    const auto left = [&]() { // metres still to walk along the way
        if (m.step >= m.path.size())
            return len;
        float s = glm::distance(here, m.path[m.step]);
        for (size_t k = m.step + 1; k < m.path.size(); ++k)
            s += glm::distance(m.path[k - 1], m.path[k]);
        return s + (m.doorIndex >= 0 ? glm::distance(m.path.back(), p) : 0.f);
    };

    // THE WAY still ahead of her, looked at again a few times a second with the
    // search's own question: a door fallen shut, an animal, he himself.
    vf::game::WalkRules rules;
    rules.stepUp = m.navStepUp;
    m.checkIn -= dt;
    bool wayBarred = false;
    if (m.step < m.path.size() && m.checkIn <= 0.f) {
        m.checkIn = 0.3f;
        const glm::vec2 to = m.path[m.step];
        const float d = glm::distance(here, to);
        const glm::vec2 q = d > 1.2f ? glm::mix(here, to, 1.2f / d) : to;
        wayBarred = d > 0.2f && !vf::game::walkClear(sophiaSolid(int(i), true, true), feet, q, rules);
        if (!wayBarred && m.doorIndex < 0) {
            std::vector<int> index;
            const std::vector<glm::vec2> ahead(m.path.begin() + long(m.step), m.path.end());
            const std::vector<float> aheadY(m.pathY.begin() + long(m.step), m.pathY.end());
            wayBarred = vf::game::doorOnWay(sophiaDoors(index), feet, ahead, aheadY).leaf >= 0;
        }
    }

    // THE SEARCH: a new goal, the way barred or walked to its end, no headway.
    m.stuck = glm::distance(here, m.last) > 0.5f ? 0.f : m.stuck + dt;
    if (m.stuck == 0.f)
        m.last = here;
    const bool spent = m.step >= m.path.size();
    const bool goalMoved = glm::distance(p, m.pathGoal) > (len > 12.f ? 3.f : 0.9f);
    m.searchWait -= dt;
    if (goalMoved)
        m.searchWait = std::min(m.searchWait, 3.f);
    if (m.searchWait <= 0.f &&
        (goalMoved || wayBarred || blockedLast || m.stuck > 2.5f ||
         (spent && std::abs(feetY - m.pathFromY) > 1.f))) {
        // The search starts at the height her feet ACTUALLY stand on. While a
        // stand clip is finishing, the body can still sit below the ground.
        glm::vec3 from = feet;
        const float under = supportTopAt(here.x, here.y, feetY, int(i));
        if (under > -1e8f && under > from.y)
            from.y = under;
        // A goal floors away needs finer footing than the default grid: the
        // barn's upper flight rises 0.25 m per 0.2 m tread, 0.625 m per default
        // 0.5 m cell - more than a step.
        vf::game::WalkRules r;
        if (std::abs(goalY - from.y) > 1.f) {
            r.cell = 0.25f;
            r.stepUp = 0.55f;
            r.maxCells = 8000;
        }
        const auto t0 = std::chrono::steady_clock::now();
        const vf::voxel::SolidTest solid = sophiaSolid(int(i), true, true);
        vf::game::WalkPlan plan =
            vf::game::planWalkPath(solid, from, p, arrive * 0.8f, goalY, r);
        // A way that ends short is taken when it brings her nearer than she is.
        const float now = len + std::abs(feetY - goalY);
        const bool take = plan.reached || plan.metric < now - 0.5f;
        const size_t points = plan.points.size();
        const int looked = plan.looked;
        sophiaForgetWay();
        m.pathGoal = p;
        m.pathFromY = from.y;
        m.pathReached = plan.reached;
        m.pathMetric = plan.metric;
        m.navStepUp = r.stepUp;
        m.stepFrom = here;
        m.checkIn = 0.3f;
        // a goal she cannot reach costs the most: not again at once, and less and
        // less often while it stays out of reach
        m.noWay = plan.reached ? 0.f : goalMoved ? 3.f : std::min(24.f, 2.f * m.noWay + 3.f);
        m.searchWait = std::max(0.5f, m.noWay);
        if (take && points > 0) {
            std::vector<int> index;
            const vf::game::DoorStop stop =
                vf::game::doorOnWay(sophiaDoors(index), from, plan.points, plan.heights);
            if (stop.leaf >= 0) {
                m.doorIndex = index[size_t(stop.leaf)];
                const float y = plan.heights[stop.step];
                plan.points.resize(stop.step);
                plan.heights.resize(stop.step);
                plan.points.push_back(stop.at);
                plan.heights.push_back(y);
            }
            m.path = std::move(plan.points);
            m.pathY = std::move(plan.heights);
        }
        if (navTrace())
            spdlog::info("nav: search at ({:.2f},{:.2f},{:.2f}) -> goal ({:.2f},{:.2f},{:.2f}) "
                         "points={} looked={} reached={} metric={:.2f} taken={} door={} barred={} "
                         "refused={} in {:.1f} ms",
                         here.x, from.y, here.y, p.x, goalY, p.y, points, looked, m.pathReached,
                         m.pathMetric, take, m.doorIndex, wayBarred, blockedLast,
                         std::chrono::duration<float, std::milli>(
                             std::chrono::steady_clock::now() - t0).count());
    }
    {
        const size_t next = vf::game::nextTurnPoint(m.path, m.step, here, 0.15f);
        if (next != m.step) {
            m.step = next;
            if (m.step > 0 && m.step <= m.path.size())
                m.stepFrom = m.path[m.step - 1];
        }
    }

    // No headway for longer than anything on the way explains.
    const float rest = left();
    if (rest < m.best - 0.5f) {
        m.best = rest;
        m.lost = 0.f;
    } else
        m.lost += dt;

    // He is standing in her way: she waits, she does not walk through him. (The
    // search goes round where he stood; one who steps in afterwards is given way.)
    const glm::vec2 aimed = m.step < m.path.size() ? m.path[m.step] : p;
    const float apart = glm::distance(here, him);
    if (apart < 0.75f && std::abs(feetY - m_game.player.pos.y) < 1.4f &&
        glm::dot(him - here, aimed - here) > 0.f)
        return stand(him);

    if (m.step >= m.path.size() && m.doorIndex < 0) {
        // The way is walked. The last step on to a seat goes straight at it;
        // anything further off, or a floor away, she cannot reach: she stops here
        // (a straight push would slide her down the next flight).
        if (m.pathReached ? len > arrive * 2.5f : m.lost > 1.5f) {
            sophiaForgetWay();
            m.pathGoal = p; // known to be out of reach
            m.searchWait = std::max(3.f, m.noWay);
            return true;
        }
        if (!m.pathReached || std::abs(feetY - goalY) > 1.f)
            return stand(p);
    }

    // FOLLOWING: aim a little ahead on the current leg only, never across a bend.
    glm::vec2 to = p - here;
    float want = rest > 4.f ? 1.8f : 1.3f;
    if (m.along && rest > 1.5f)
        want = kAlongPace; // (he sets the pace)
    if (m.doorIndex < 0 && rest < 1.5f)
        want *= 0.5f + 0.5f * (rest / 1.5f);
    if (m.step < m.path.size()) {
        const float look = glm::clamp(0.55f + 0.35f * b.speed, 0.7f, 1.35f);
        const vf::game::WalkFollow f =
            vf::game::followWalkPath(m.path, m.step, m.stepFrom, here, look);
        to = f.crossTrack > 0.25f ? f.projected - here : f.aim - here;
        // slower into a corner, the more the sharper it is
        if (m.step + 1 < m.path.size() && f.cornerDistance < 1.f) {
            const glm::vec2 in = m.path[m.step] - here, on = m.path[m.step + 1] - m.path[m.step];
            if (glm::length(in) > 0.05f && glm::length(on) > 0.05f) {
                const float bend = std::acos(glm::clamp(
                    glm::dot(glm::normalize(in), glm::normalize(on)), -1.f, 1.f));
                want = std::min(want, glm::mix(1.8f, 0.7f, glm::clamp(bend / 1.2f, 0.f, 1.f)));
            }
        }
        // On a way that was searched for this very body nothing else is asked:
        // a second, slightly different test of the same step refused what the
        // search had allowed (stairs, door frames) and she stood there for good.
        // Kept on the line instead of tested against the walls.
        if (f.crossTrack < 0.35f) {
            m.navOnRoute = true;
            const glm::vec2 off = f.projected - here;
            const float pull = std::min(1.f, 0.5f * dt / std::max(f.crossTrack, 1e-3f));
            b.offset.x += off.x * pull;
            b.offset.z += off.y * pull;
        }
    }
    const glm::vec2 dir = glm::length(to) > 1e-4f ? glm::normalize(to) : glm::vec2(0.f, 1.f);
    // stairs are taken step by step
    const float ahead = supportTopAt(here.x + 0.5f * dir.x, here.y + 0.5f * dir.y, feetY, int(i));
    const float under = supportTopAt(here.x, here.y, feetY, int(i));
    if (ahead > -1e8f && under > -1e8f && std::abs(ahead - under) > 0.18f)
        want = std::min(want, 0.85f);
    if (under > feetY + 0.2f) // her feet are not up yet: the next step waits
        want = std::min(want, 0.3f);

    b.command = Command::Walk;
    m.navWantWalk = true;
    const float dv = want - b.speed;
    const float rate = (dv > 0.f ? 2.2f : 4.0f) * dt;
    b.speed += glm::clamp(dv, -rate, rate);
    b.hasHeadingTarget = true;
    b.headingTarget = std::atan2(dir.x, dir.y);
    // A person's stride grows with the pace: about 108 steps a minute.
    b.stride = std::clamp(b.speed / 0.9f, 0.75f, 1.8f);
    return false;
}

} // namespace app
} // namespace vf
