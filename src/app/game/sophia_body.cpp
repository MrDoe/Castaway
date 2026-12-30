// Sophia's body: she gets cold, tired, hungry and thirsty like the player
// (game.json sophia.body), shows it, says so, and does something about it.
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"
#include "game/sophia_intent.hpp"

#include <algorithm>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {

using Behaviour = vf::voxel::MicroBehaviour;

namespace {
constexpr float kHears = 12.f;      // m: within these she tells him what ails her
constexpr float kShowEvery = 22.f;  // s between two times it shows on her
constexpr float kShowFor = 5.f;     // s of a looping motion
constexpr float kLeavesHim = 0.4f;  // how bad it gets before she stops walking with him
} // namespace

void App::sophiaBodyTick(float dt, float dist, bool fire, bool night, bool agency)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophBodyDef& def = g.data.sophiaBody;
    if (!def.enabled)
        return;
    Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const bool clip = b.clip && b.clipActive;
    vf::game::SophAround at;
    at.fire = fire || sophiaSunning(); // (the sun warms her as well)
    at.night = night;
    at.wet = !g.state.has("sophia:dry");
    at.alone = dist > 8.f;
    at.seated = sophiaLying() || sophiaSunning() || g.sophiaFireSit || (clip && (b.clip->name == "sit" || b.clip->name == "bench"));
    at.effort = b.state == Behaviour::State::Walk ? 1.f : 0.3f;
    vf::game::advanceSophiaBody(g.state.her, def, at, dt);

    const vf::game::SophNeedInput in = sophiaNeeds();
    m.careIn = std::max(0.f, m.careIn - dt);
    m.tellIn = std::max(0.f, m.tellIn - dt);
    m.askedAgo += dt;
    for (auto& [id, wait] : m.careAgain)
        wait = std::max(0.f, wait - dt);
    // (over it by herself: should it come back, she says so again)
    std::erase_if(m.toldWithout, [&](const std::string& id) { return vf::game::sophiaState(def, in, id) <= 0.f; });
    // he has lit the fire she asked for: she comes at once
    std::erase_if(m.toldWithout, [&](const std::string& id) {
        if (!vf::game::sophiaEase(g.data, g.state, in, id))
            return false;
        m.careAgain.erase(id);
        m.careIn = 0.f;
        return true;
    });
    const bool walking = b.state == Behaviour::State::Walk || std::abs(b.yawVel) > 0.25f;
    const bool busy = g.inTalk() || g.staging || sophiaLying() || sophiaInWater() || m.dressStage >= 3 || g.bedRise >= 0.f ||
                      m.bag.clip >= 0.f || g.sophiaBrings() || !g.worldReady ||
                      !g.state.has("done:sophia_talk") || !g.state.has("stood:" + m_sophiaFile);
    const bool stands = !busy && !walking && !m.working && !at.seated && !g.sitting &&
                        (m.order == "none" || m.order == "follow" || m.order == "stay");

    // it shows on her while she stands about
    if (m.showFor > 0.f) {
        m.showFor -= dt;
        if (m.showFor <= 0.f || !stands || !clip) {
            if (clip && b.clip == m.showClip)
                b.startClip(nullptr);
            m.showFor = 0.f;
            m.showIn = kShowEvery;
        }
    } else if (stands && !clip) {
        m.showIn -= dt;
        if (const std::string need = vf::game::sophiaWorst(def, in); m.showIn <= 0.f && !need.empty())
            for (const auto& c : m_microClips[size_t(m_sophiaMicro)])
                if (c->name == def.states.at(need).clip) {
                    b.startClip(c.get());
                    m.showClip = c.get();
                    m.showEyes = def.states.at(need).eyes;
                    m.showFor = c->loop ? kShowFor : c->length;
                    spdlog::info("game: sophia shows that she is {}", need);
                }
    }

    // and she looks after herself, when nothing holds her
    if (!agency || busy || m.careIn > 0.f || g.reloadPending)
        return;
    const bool along = m.order == "follow";
    if (!(along || (m.order == "none" && m.idle > 8.f)) || g.sophiaFireSit || (g.sitting && dist < 4.5f))
        return;
    std::vector<std::pair<float, std::string>> needs;
    for (const auto& [id, s] : def.states)
        if (const float bad = vf::game::sophiaState(def, in, id);
            bad > (along ? kLeavesHim : 0.f) && !(m.careAgain.count(id) && m.careAgain[id] > 0.f))
            needs.emplace_back(-bad, id);
    std::sort(needs.begin(), needs.end());
    const bool tells = dist < kHears && g.audio.mixer()->speaking().empty();
    for (const auto& [bad, id] : needs) {
        bool wait = false;
        if (id == "thirsty" && sophiaThirsty(dist, tells, wait)) {
            m.careIn = 5.f;
            m.careAgain[id] = vf::game::kAskPatience;
            return;
        }
        if (id == "hungry" && sophiaTakesBite(dist)) {
            m.careIn = 5.f;
            return;
        }
        const vf::game::SophActionDef* a = wait ? nullptr : vf::game::sophiaEase(g.data, g.state, in, id);
        if (!a)
            continue;
        m.careIn = 5.f; // (another need may be worse by then; this one has had its turn)
        m.careAgain[id] = 90.f;
        spdlog::info("game: sophia is {} ({:.2f}) and takes up '{}'", id, -bad, a->id);
        sophiaOrder(a->id);
        if (m.order == a->id && along)
            m.careThen = "follow"; // back to him afterwards
        if (const std::string& say = def.states.at(id).say; tells && !say.empty())
            sophiaMeans(say);
        return;
    }
    // Nothing she could do herself: she tells him, once until it is over. (Only
    // then: despair or a cold night must not keep her from drinking.)
    for (const auto& [bad, id] : needs) {
        const std::string& without = def.states.at(id).without;
        if (id == "thirsty" && vf::game::sophiaThirst(g.data, g.state, m.askedAgo) != vf::game::Thirst::Nothing)
            continue; // (there is water, she only waits for the bottle)
        if (id == "cold" && !sophiaMindsFire())
            continue; // (it is the evening's fire she would ask for)
        if (!tells || m.tellIn > 0.f || without.empty() || !m.toldWithout.insert(id).second)
            continue;
        m.tellIn = 20.f;
        sophiaUtter(without, "");
        return;
    }
}

bool App::sophiaSeated() const
{
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size())
        return false;
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    // (not by clipReleased: that stays set from the first time she got up)
    return b.clip && b.clipActive && (b.clip->name == "sit" || b.clip->name == "bench");
}

void App::sophiaTires(float by)
{
    float& tired = m_game.state.her.tired;
    tired = std::clamp(tired + by, 0.f, 1.f);
}

glm::vec2 App::fireSeat(float side) const
{
    const vf::game::FireDef& fire = m_game.data.fire;
    const glm::vec2 d = fire.seatDir;
    return glm::vec2(fire.pos.x, fire.pos.z) + d * (fire.radius + 0.45f) + glm::vec2(-d.y, d.x) * (0.31f * side);
}

bool App::heSitsOnLog() const
{
    const vf::game::FireDef& fire = m_game.data.fire;
    return m_game.sitting && fire.enabled && fire.seatY > 0.f &&
           glm::distance(glm::vec2(m_game.sitPos.x, m_game.sitPos.z), fireSeat(m_game.sitSide)) < 0.2f;
}

bool App::sheSitsOnLog() const
{
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size() || m_game.data.fire.seatY <= 0.f)
        return false;
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    return b.clip && b.clipActive && b.clip->name == "bench";
}

glm::vec2 App::sophiaFireSeat() const
{
    if (heSitsOnLog())
        return fireSeat(-m_game.sitSide);
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const glm::vec3 her = b.toWorld(b.rig.center);
    const glm::vec2 one = fireSeat(1.f), other = fireSeat(-1.f), at(her.x, her.z);
    return glm::distance(at, one) < glm::distance(at, other) ? one : other;
}

// The first time she sits at the burning fire her hair dries; the flag goes
// into the save.
void App::sophiaDryAtFire(float dt)
{
    const vf::game::FireDef& fire = m_game.data.fire;
    if (fire.drySeconds <= 0.f || !m_game.state.fireBurns() || m_game.state.has("sophia:dry") ||
        (m_game.sophiaDrying += dt) < fire.drySeconds)
        return;
    m_game.state.flags.insert("sophia:dry");
    if (!fire.dryMessage.empty())
        gameMessage(fire.dryMessage);
    spdlog::info("game: sophia's hair has dried");
}

bool App::sophiaNear(float metres) const
{
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size())
        return false;
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    return glm::distance(b.toWorld(b.rig.center), m_game.player.pos) < metres;
}

// What she has just done was good for her.
void App::sophiaBodyEase(const vf::game::SophActionDef& action)
{
    vf::game::SophiaBody& her = m_game.state.her;
    if (action.eases.count("thirsty"))
        sophiaDrinksThere();
    if (action.eases.count("hungry"))
        her.fed = 1.f;
}

// He drinks beside her: she gets the bottle after him. True when she was there.
bool App::sophiaSharedDrink()
{
    GameRuntime& g = m_game;
    if (!g.data.sophiaBody.enabled || m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size() ||
        !g.state.has("done:sophia_talk") || sophiaLying() || sophiaInWater() || sophiaSunning())
        return false;
    if (!sophiaNear(4.f) || g.state.her.water > 0.9f)
        return false;
    g.state.her.water = 1.f;
    sophiaNoteEvent("he shared his water with you");
    sophiaRegardNote("gift", "(his water)");
    return true;
}

// Her states in words for the model: about her, or (`you`) to her.
std::string App::sophiaBodyWords(bool you) const
{
    std::string s;
    const vf::game::SophNeedInput in = sophiaNeeds();
    for (const auto& [id, st] : m_game.data.sophiaBody.states)
        if (vf::game::sophiaState(m_game.data.sophiaBody, in, id) > 0.f && !(you ? st.you : st.she).empty())
            s += " " + (you ? st.you : st.she);
    return s;
}

} // namespace app
} // namespace vf
