// Her round from door to door (SophActionDef::visit): she wonders who lives here, goes
// up to a door, knocks, calls, listens. A door that stands open she does not knock at;
// one that is locked she shakes. What she does at a stop comes by its clock, a line
// waits until nobody speaks. Which stop is next: src/game/sophia_heart.hpp.
#include "app/app.hpp"
#include "app/game/game_helpers.hpp"
#include "game/sophia_heart.hpp"

#include <algorithm>
#include <cmath>

namespace vf {
namespace app {

using namespace game_detail;

namespace {

using Behaviour = vf::voxel::MicroBehaviour;

constexpr float kNearStop = 0.35f;  // m from her place at the door: the rest she eases into
constexpr float kNoWay = 25.f;      // s without getting nearer: that door she leaves
constexpr float kComesRound = 2.f;  // s at most to turn to it
constexpr float kWithHer = 14.f;    // m: he is there and sees it
constexpr float kAjar = 0.05f;      // of a door's swing: it stands open

} // namespace

bool App::sophiaVisitSteer(const vf::game::SophActionDef& a, size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    SophiaMind::Visit& v = m.visit;
    const float hour = sophiaNeeds().clockHour;
    const auto leaves = [&](const std::string& group, auto&& each) {
        for (Behaviour& d : m_microBehaviours)
            if (d.active && d.kind == Behaviour::Kind::Hinge && d.group == group)
                each(d);
    };
    const auto isOpen = [&](const std::string& group) {
        bool open = false;
        leaves(group, [&](const Behaviour& d) { open = open || d.open || d.swing > kAjar; });
        return open;
    };
    const auto still = [&] { // her arms down
        if (m.working)
            b.startClip(nullptr);
        m.working = false;
        v.clipLeft = 0.f;
        v.hand.clear();
    };
    const auto next = [&] {
        still();
        v.stop = vf::game::visitNext(a.visit, v.been, isOpen, g.state, hour, sophiaCool());
        v.beat = 0;
        v.t = -1.f;
        v.turnFor = 0.f;
        m.best = 1e9f;
        m.lost = 0.f;
        sophiaForgetWay();
    };
    if (v.order != a.id) {
        v = {};
        v.order = a.id;
        next();
    }
    if (v.stop >= a.visit.size()) {
        still();
        return true;
    }
    const vf::game::SophStopDef& stop = a.visit[v.stop];
    if (isOpen(stop.door) != stop.open) { // it has moved meanwhile: then the other thing to do there
        next();
        return false;
    }
    glm::vec3 feet;
    if (sophiaBagLoad())
        feet = sophiaFeet(b);
    else {
        const vf::voxel::MicroOccluder& oc = m_microOccluders[i];
        feet = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
        feet.y = b.pivot.y + b.renderOffset().y;
    }
    const glm::vec2 here(feet.x, feet.z), spot(stop.spot.x, stop.spot.z);
    if (v.t < 0.f) { // on her way, then the last hand's breadth and the turn
        const bool near = glm::distance(here, spot) < kNearStop;
        if (!near && v.turnFor <= 0.f) {
            sophiaWalkTo(i, b, dt, spot, 0.25f, true, stop.spot.y);
            if (m.lost > kNoWay) {
                spdlog::warn("game: sophia cannot get to the door '{}'", stop.door);
                v.been.insert(stop.door);
                next();
            }
            return false;
        }
        v.turnFor += dt;
    }
    m.lost = 0.f;
    const glm::vec2 to = stop.face - spot;
    b.converse(to);
    b.command = Behaviour::Command::Stop;
    b.hasHeadingTarget = false;
    const float ease = std::min(1.f, 5.f * dt);
    b.offset.x += (spot.x - here.x) * ease;
    b.offset.z += (spot.y - here.y) * ease;
    if (v.t < 0.f) {
        const float off = std::remainder(std::atan2(to.x, to.y) - b.heading, 6.2831853f);
        if ((std::abs(off) > 0.05f || glm::distance(here, spot) > 0.02f) && v.turnFor < kComesRound)
            return false;
        v.t = 0.f;
        v.door = { spot.x + 2.f * to.x, stop.spot.y + 1.45f, spot.y + 2.f * to.y };
        spdlog::info("game: sophia is at the door '{}' ({})", stop.door, stop.open ? "open" : "shut");
        sophiaNoteEvent("she stands at a door and calls for somebody");
    }

    const float toHim = glm::distance(g.player.pos, feet);
    v.withHim = v.withHim || toHim < kWithHer;
    const bool quiet = g.audio.mixer()->speaking().empty();
    if (v.clipLeft > 0.f && (v.clipLeft -= dt) <= 0.f)
        still();
    if (v.t > 0.f || quiet) // (she begins when nobody speaks: her knocks go with her hand)
        v.t += dt;
    while (v.beat < stop.beats.size() && stop.beats[v.beat].at <= v.t) {
        const vf::game::SophStopDef::Beat& q = stop.beats[v.beat];
        if (!q.line.empty() && !g.audio.mixer()->speaking().empty()) {
            v.t = q.at; // one after the other
            break;
        }
        ++v.beat;
        if (!vf::game::sophiaWhen(q.when, g.state, hour, sophiaCool()) || (q.near > 0.f && toHim > q.near))
            continue;
        if (!q.clip.empty())
            for (const auto& c : m_microClips[i])
                if (c->name == q.clip) {
                    b.startClip(c.get());
                    m.working = true;
                    v.clipLeft = c->length;
                    v.hand = q.hand;
                    m.fistLeft = q.left;
                }
        if (!q.sound.empty())
            g.audio.mixer()->playAt(q.sound, { glm::vec3(stop.face.x, stop.spot.y + 1.3f, stop.face.y), 2.f, 45.f });
        if (q.shake > 0.f)
            leaves(stop.door, [&](Behaviour& d) { d.shake = q.shake; });
        if (!q.line.empty()) {
            sophiaSaysLine(q.line);
            break;
        }
    }
    if (v.beat >= stop.beats.size() && v.t >= stop.seconds && quiet && v.clipLeft <= 0.f) {
        v.been.insert(stop.door);
        next();
    }
    return false;
}

} // namespace app
} // namespace vf
