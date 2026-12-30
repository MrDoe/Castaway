// Sophia lends a hand with the outhouse: she fetches a sawn log out of the wood, carries it to
// the pit under her arm and builds it in, asked or of her own accord (game.json
// "sophia.actions", the one whose "fetch" says "wood"). What a log adds is outhouse_build.cpp.
#include "app/app.hpp"

#include "app/game/game_helpers.hpp"
#include "game/outhouse.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace vf {
namespace app {

using namespace game_detail;
using Phase = SophiaMind::Phase;

namespace {

constexpr float kBesideLog = 0.55f;  // m from the middle of the log to where she bends down to it
constexpr float kBesideHut = 0.52f;  // m from its wall to where she works
constexpr int kInARow = 3;           // logs before she comes back to him
constexpr float kPuts = 1.2f;        // s until the log is in its place, and she nails it
constexpr float kBlow = 0.70f;       // s from one blow of hers to the next, and the part of it until it strikes
constexpr float kStrikes = 0.8f;     // (sophia_hammer.anim)
constexpr float kEnough = 0.75f;     // tiredness at which she stops

} // namespace

// Every frame: where the next log lies and where she goes with it.
void App::sophiaBuildTick()
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    auto a = std::find_if(g.data.sophiaActions.begin(), g.data.sophiaActions.end(), [](const vf::game::SophActionDef& o) { return o.builds; });
    if (a == g.data.sophiaActions.end() || m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size())
        return;
    const bool on = m.order == a->id && (m.phase == Phase::Fetching || m.phase == Phase::Going || m.phase == Phase::Working);
    if (g.state.herTree >= 0 && (!on || m.phase == Phase::Fetching)) { // called away with it: it is where it was
        gameMoveLog(g.state.herTree, g.state.herLog, false);
        g.state.herTree = g.state.herLog = -1;
    }
    if (!on) {
        g.building.tree = g.building.log = -1;
        g.building.laid = 0;
        return;
    }
    const glm::vec3 feet = sophiaFeet(m_microBehaviours[size_t(m_sophiaMicro)]);
    const glm::vec2 her(feet.x, feet.z);
    if (m.phase != Phase::Working)
        g.building.put = false;
    if (m.phase == Phase::Fetching) {
        glm::vec3 mid, along;
        if (!gameLogAt(g.building.tree, g.building.log, mid, along)) { // the nearest one
            g.building.tree = g.building.log = -1;
            float best = 1e9f;
            for (const vf::game::FelledTree& f : g.state.felled)
                for (int k = 0; k < g.data.felling.logs; ++k)
                    if (glm::vec3 at, way; gameLogAt(f.tree, k, at, way) && glm::distance(at, feet) < best) {
                        best = glm::distance(at, feet);
                        g.building.tree = f.tree, g.building.log = k;
                        mid = at, along = way;
                    }
            if (g.building.tree < 0)
                return;
        }
        const glm::vec2 log(mid.x, mid.z), across = glm::normalize(glm::vec2(along.z, -along.x) + glm::vec2(1e-4f, 0.f));
        if (m.t <= 0.f) // (she stays on the side she has come to)
            a->fetchSpot = log + across * (glm::dot(her - log, across) >= 0.f ? kBesideLog : -kBesideLog);
        a->fetchFace = log;
        return;
    }
    const glm::vec3 hut = vf::game::outhouseAt(g.state.pit, g.data.outhouse);
    a->face = { hut.x, hut.z };
    if (m.phase == Phase::Going) { // to the side she comes from
        const glm::vec2 out = her - a->face;
        const glm::vec3 p = vf::game::worldToHouse(g.state.pit, g.data.outhouse, feet);
        const float wall = std::max(std::abs(p.x), std::abs(p.z)), far = glm::length(out);
        if (far > 1e-3f && wall > 1e-3f)
            a->spot = a->face + out / far * ((g.data.outhouse.half + kBesideHut) * far / wall);
    }
}

// Has she one to go for? (When she sets out by herself, none is chosen yet in that frame.)
bool App::sophiaKnowsLog()
{
    if (m_game.building.tree < 0)
        sophiaBuildTick();
    return m_game.building.tree >= 0;
}

// She has it on her arm. False: he was quicker.
bool App::sophiaLiftsLog()
{
    GameRuntime& g = m_game;
    glm::vec3 mid, along;
    if (!gameLogAt(g.building.tree, g.building.log, mid, along)) {
        g.mind.t = 0.f; // to the next one
        return false;
    }
    gameMoveLog(g.building.tree, g.building.log, true);
    g.state.herTree = g.building.tree, g.state.herLog = g.building.log;
    g.audio.mixer()->playAt("log", vf::audio::Place { mid, 1.5f, 20.f }, 0.8f);
    return true;
}

bool App::sophiaBuildsLog(glm::vec2 from)
{
    GameRuntime& g = m_game;
    if (g.state.herTree < 0 || outhouseStands())
        return true; // (he has finished it meanwhile: the log goes back)
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const int tree = g.state.herTree, log = g.state.herLog;
    g.state.herTree = g.state.herLog = -1; // (the game is saved with it in its place)
    if (!gameRaiseHouse({ from.x, sophiaFeet(b).y, from.y }, true)) {
        g.state.herTree = tree, g.state.herLog = log;
        return false;
    }
    ++g.building.laid;
    return true;
}

// At the hut: the log goes to its place, then the hammer. False: not yet, he stands in the way.
bool App::sophiaNails(glm::vec2 from)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (m.t < kPuts)
        return true;
    if (!g.building.put) {
        m.t = kPuts;
        if (!sophiaBuildsLog(from))
            return false;
        g.building.put = true;
        m.logsLeft = 0;
        g.building.struck = 0;
    }
    if (const int n = int(std::floor(m.t / kBlow + 1.f - kStrikes)); n > g.building.struck) {
        if (g.building.struck > 0)
            g.audio.mixer()->playAt("nail", vf::audio::Place { sophiaFeet(m_microBehaviours[size_t(m_sophiaMicro)]) + glm::vec3(0.f, 0.4f, 0.f), 1.5f, 30.f }, 0.9f);
        g.building.struck = n;
    }
    return true;
}

// Is there another one for her, before she comes back?
bool App::sophiaBuildsOn(const vf::game::SophActionDef& a)
{
    const GameRuntime& g = m_game;
    return a.builds && g.building.laid > 0 && g.building.laid < kInARow && g.state.her.tired < kEnough &&
           vf::game::sophiaActionAvailable(a, g.data, g.state);
}

} // namespace app
} // namespace vf
