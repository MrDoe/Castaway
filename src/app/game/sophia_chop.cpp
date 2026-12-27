// Sophia splits firewood: logs from the pile, one after the other on the
// chopping block, three blows each. There is one axe on the island: she takes
// it from the block, or out of his hands, and while she has it he has none.
// Does he step into her swing, she stops, says so and waits until he is clear.
// Data: game.json sophia.actions "uses", "fetch" and "warn"; "chop".
#include "app/app.hpp"

#include "app/game/player_work.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <glm/gtc/quaternion.hpp>

#include "voxel/arm_reach.hpp"

namespace vf {
namespace app {
namespace {

using Phase = SophiaMind::Phase;

constexpr float kStroke = 0.78f; // s into her swing (sophia_chop.anim): the blade arrives
constexpr float kPutLog = 0.7f;  // s she takes to set the next log up,
constexpr float kAim = 0.5f;     // and until she raises the axe
constexpr float kLogHeight = 0.3f; // m, of chopping.round
constexpr float kEdgeAhead = 0.37f; // rad: the axe's edge off its haft, seen from the grip

const vf::game::SophActionDef* orderDef(const vf::game::GameData& d, const std::string& id)
{
    for (const vf::game::SophActionDef& a : d.sophiaActions)
        if (a.id == id)
            return &a;
    return nullptr;
}

// a tool's name in the middle of a sentence
std::string spoken(const vf::game::GameData& d, const std::string& id)
{
    const vf::game::ItemDef* item = d.item(id);
    std::string name = item && !item->toolName.empty() ? item->toolName : id;
    name[0] = char(std::tolower(static_cast<unsigned char>(name[0])));
    return name;
}

// how far p is from the way between a and b
float fromSegment(glm::vec2 p, glm::vec2 a, glm::vec2 b)
{
    const glm::vec2 way = b - a;
    const float t = std::clamp(glm::dot(p - a, way) / std::max(1e-6f, glm::dot(way, way)), 0.f, 1.f);
    return glm::distance(p, a + way * t);
}

} // namespace

// Not to be had from its place: he has it, it is eaten, or it is in her hands.
bool App::gameItemGone(const vf::game::ItemDef& item) const
{
    return m_game.state.taken(item) || m_game.mind.holds == item.id;
}

std::string App::gameChopItem() const
{
    for (const std::string& id : m_game.state.inventory)
        if (const vf::game::ItemDef* item = m_game.data.item(id); item && item->tool == m_game.data.chop.ability)
            return id;
    return {};
}

// She is at work at this chopping block.
bool App::sophiaAtBlock(int block) const
{
    const SophiaMind& m = m_game.mind;
    const vf::game::SophActionDef* a = orderDef(m_game.data, m.order);
    return a && a->logs > 0 && m.phase == Phase::Working && m_game.data.chop.blockAt(a->face) == block;
}

// Where an errand begins: he has the tool, or there is something to fetch first.
void App::sophiaErrandStart(const vf::game::SophActionDef& a)
{
    SophiaMind& m = m_game.mind;
    const bool his = !a.uses.empty() && m.holds != a.uses && m_game.state.has("item:" + a.uses);
    m.phase = his ? Phase::Asking : a.logs > 0 ? Phase::Fetching : Phase::Going;
    m.t = 0.f;
    m.best = 1e9f;
    m.lost = 0.f;
    m.logsLeft = m.split = 0;
    m.beat = 0.f;
    m.warned = false;
}

// Out of his hands into hers.
void App::sophiaTakeTool(const vf::game::SophActionDef& a)
{
    GameRuntime& g = m_game;
    if (!g.state.putBack(g.data, a.uses))
        return;
    g.mind.holds = a.uses;
    g.mind.holdsHis = true;
    g.audio.play("pickup");
    gameMessage("You hand Sophia the " + spoken(g.data, a.uses) + ".");
    if (!a.asks.empty())
        sophiaUtter(a.asks, "");
    spdlog::info("game: sophia takes his '{}'", a.uses);
    gameSave();
}

// Every frame: once the work it was for is over or left, the tool goes back,
// into his hands if it came from there and he is near, else to its place.
void App::sophiaToolBack()
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (m.holds.empty())
        return;
    if (const vf::game::SophActionDef* a = orderDef(g.data, m.order);
        a && ((a->uses == m.holds && m.phase != Phase::Idle &&
               (m.phase != Phase::Returning || m.holdsHis)) ||
              (a->dressItem == m.holds && m.dressStage >= 0))) // changing for a swim: hers until dressed
        return;
    const std::string id = m.holds;
    float apart = 1e9f;
    if (m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size()) {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
        apart = glm::distance(b.toWorld(b.rig.center), g.player.pos + glm::vec3(0.f, 0.9f, 0.f));
    }
    if (m.holdsHis && apart >= 4.f && (m.order == "come" || m.order == "follow"))
        return; // she is on her way to him and brings it
    m.holds.clear();
    const vf::game::ItemDef* item = g.data.item(id);
    if (item && m.holdsHis && apart < 4.f) {
        const std::string inHand = g.state.equipped;
        std::vector<vf::game::Effect> quiet;
        g.state.collect(g.data, id, quiet);
        if (!inHand.empty())
            g.state.equipped = inHand;
        gameMessage("Sophia gives you the " + spoken(g.data, id) + " back.");
    } else if (item && m.holdsHis)
        gameMessage("Sophia puts the " + spoken(g.data, id) + " back where you found it.");
    m.holdsHis = false;
    spdlog::info("game: '{}' is {}", id, g.state.has("item:" + id) ? "his again" : "back in its place");
    gameSave();
}

namespace {

// The log under her arm, from that shoulder in her rest pose (m; +x her left,
// +z ahead): its middle line, and where its hind end is. It touches her waist;
// the arm goes over it on the outside and the hand holds it from below.
const glm::vec3 kUnderArm(0.105f, -0.28f, -0.10f);

struct CarryArm {
    int trunk = -1, upper = -1, fore = -1, hand = -1;
    explicit CarryArm(const vf::voxel::MicroBehaviour& b)
    {
        const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
        for (size_t k = 0; k < bones.size(); ++k)
            if (bones[k].name.rfind("forearm", 0) == 0 && bones[k].a.x >= b.rig.center.x)
                fore = int(k);
        upper = fore >= 0 ? bones[size_t(fore)].parent : -1;
        trunk = upper >= 0 ? bones[size_t(upper)].parent : -1;
        for (size_t k = 0; k < bones.size(); ++k)
            if (fore >= 0 && bones[k].parent == fore && bones[k].name.rfind("hand", 0) == 0)
                hand = int(k);
    }
    bool whole() const { return trunk >= 0 && hand >= 0; }
};

// a frame from the way something points and the side it shows
glm::mat3 frameOf(glm::vec3 along, glm::vec3 side)
{
    along = glm::normalize(along);
    side = glm::normalize(side - along * glm::dot(side, along));
    return glm::mat3(along, side, glm::cross(along, side));
}

} // namespace

// She carries a log under her left arm: the arm is bent for it on top of
// whatever pose she has, eased in and out.
void App::sophiaCarryArm(vf::voxel::MicroBehaviour& b, float dt)
{
    SophiaMind& m = m_game.mind;
    const vf::game::SophActionDef* a = orderDef(m_game.data, m.order);
    const bool loaded = a && !a->load.empty() && m.phase == Phase::Going && m.logsLeft > 0;
    m.armLoad = std::clamp(m.armLoad + (loaded ? 3.f : -4.f) * dt, 0.f, 1.f);
    const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
    const size_t n = bones.size();
    if (m.armLoad <= 0.f || b.boneRot.size() != n || b.boneXform.size() != n)
        return;
    const CarryArm arm(b);
    if (!arm.whole())
        return;
    std::vector<glm::mat3> local(n);
    for (size_t k = 0; k < n; ++k) {
        const int up = bones[k].parent;
        local[k] = up >= 0 ? glm::transpose(b.boneRot[size_t(up)]) * b.boneRot[k] : b.boneRot[k];
    }
    const glm::vec3 shoulder = bones[size_t(arm.upper)].a, elbow = bones[size_t(arm.fore)].a,
                    wrist = bones[size_t(arm.hand)].a; // (the forearm's own segment ends in the hand)
    const float size = sophiaSize(b.scale);
    const glm::vec3 to = size * glm::vec3(0.265f, -0.395f, 0.11f), log = size * kUnderArm;
    const vf::voxel::ArmPose pose =
        vf::voxel::reachArm(shoulder, elbow, wrist, shoulder + to, glm::vec3(1.f, 0.f, -0.6f));
    // the hand: under the log, its palm against it; half of its turn is the forearm's
    const glm::vec3 fingers = glm::normalize(glm::vec3(-0.8f, 0.05f, 0.55f));
    const glm::vec3 knuckles = to + 0.09f * size * fingers;
    const glm::vec3 inward(log.x - knuckles.x, log.y - knuckles.y, 0.f);
    // (at rest her fingers point down and ahead, the palm to her thigh)
    const glm::mat3 hand = frameOf(fingers, inward) *
                           glm::transpose(frameOf({ 0.119f, -0.854f, 0.505f }, { -0.97f, -0.21f, -0.13f }));
    const glm::vec3 axis = glm::normalize(wrist - elbow);
    const glm::quat turn = glm::normalize(glm::quat_cast(glm::transpose(pose.upper * pose.fore) * hand));
    const float twist = std::remainder(
        2.f * std::atan2(glm::dot(glm::vec3(turn.x, turn.y, turn.z), axis), turn.w), 6.28318531f);
    const glm::mat3 fore = pose.fore * glm::mat3_cast(glm::angleAxis(0.5f * twist, axis));
    const float w = m.armLoad * m.armLoad * (3.f - 2.f * m.armLoad);
    const auto ease = [&](int k, const glm::mat3& pose_) {
        local[size_t(k)] = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(local[size_t(k)])),
                                                     glm::normalize(glm::quat_cast(pose_)), w));
    };
    ease(arm.upper, pose.upper);
    ease(arm.fore, fore);
    ease(arm.hand, glm::transpose(pose.upper * fore) * hand);
    vf::voxel::composeBoneChain(b.rig, local, b.boneRot, b.boneXform);
}

// Where a log (its foot, its length up +y) lies under that arm: it goes with her trunk.
glm::mat4 App::sophiaLoadAt(const vf::voxel::MicroBehaviour& b) const
{
    const CarryArm arm(b);
    if (!arm.whole())
        return glm::mat4(1.f);
    const size_t t = size_t(arm.trunk);
    const auto at = [&](const glm::vec3& p) { return b.toWorld(b.boneRot[t] * p + b.boneXform[t]); };
    const glm::vec3 foot = b.rig.bones[size_t(arm.upper)].a + sophiaSize(b.scale) * kUnderArm;
    const glm::vec3 o = at(foot);
    glm::mat4 M(1.f);
    M[1] = glm::vec4(glm::normalize(at(foot + glm::vec3(0.f, 0.f, 0.1f)) - o), 0.f);
    M[0] = glm::vec4(glm::normalize(at(foot + glm::vec3(0.1f, 0.f, 0.f)) - o), 0.f);
    M[2] = glm::vec4(glm::cross(glm::vec3(M[0]), glm::vec3(M[1])), 0.f);
    M[3] = glm::vec4(o, 1.f);
    return M;
}

// Her wrists let the axe go down on the log: the haft and the way across it, as
// her arms alone would hold them, turned so that the edge arrives there.
void App::sophiaAimBlow(const vf::game::SophActionDef& a, const glm::vec3& hand, glm::vec3& haft,
                        glm::vec3& side) const
{
    const SophiaMind& m = m_game.mind;
    const int block = a.logs > 0 ? m_game.data.chop.blockAt(a.face) : -1;
    if (block < 0 || !m.working || m.phase != Phase::Working)
        return;
    const float t = std::fmod(std::max(0.f, m.beat), 1.5f);
    const auto ease = [](float x) { x = std::clamp(x, 0.f, 1.f); return x * x * (3.f - 2.f * x); };
    const float w = ease((t - 0.58f) / (kStroke - 0.58f)) * (1.f - ease((t - 0.98f) / 0.4f));
    if (w <= 0.f)
        return;
    const glm::vec3 at = m_game.data.chop.blocks[size_t(block)].pos;
    const glm::vec3 edge(at.x, m_game.data.chopping.blockTop + kLogHeight - 0.03f, at.z);
    const glm::vec3 to = glm::normalize(edge - hand);
    const glm::vec3 across = glm::normalize(glm::cross(glm::vec3(0.f, 1.f, 0.f), to));
    // (the edge is ahead of the haft's end, by this angle seen from her hands)
    const glm::vec3 level = glm::mat3_cast(glm::angleAxis(-kEdgeAhead, across)) * to;
    const glm::vec3 flat = glm::dot(across, side) < 0.f ? -across : across;
    haft = glm::normalize(glm::mix(haft, level, w));
    side = glm::mix(side, flat, w);
    side = glm::normalize(side - haft * glm::dot(side, haft));
}

// Her work at the block, this frame. True when all she brought is split.
bool App::sophiaChop(const vf::game::SophActionDef& a, vf::voxel::MicroBehaviour& b,
                     const vf::voxel::MicroClip* swing, const glm::vec3& feet, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::ChopDef& chop = g.data.chop;
    const int block = chop.blockAt(a.face);
    if (block < 0 || !swing)
        return true;
    const glm::vec3 at = chop.blocks[size_t(block)].pos;
    const auto lower = [&](float wait) {
        if (m.working)
            b.startClip(nullptr);
        m.working = false;
        m.beat = -wait;
    };
    const auto heard = [&](const char* sound) {
        g.audio.mixer()->playAt(sound, { at, 2.f, 30.f });
    };

    // nobody near the axe while it flies
    const glm::vec2 him(g.player.pos.x, g.player.pos.z);
    const float clear = fromSegment(him, { feet.x, feet.z }, { at.x, at.z });
    if (std::abs(g.player.pos.y - feet.y) < 1.8f && clear < a.warnNear + (m.warned ? 0.5f : 0.f)) {
        if (!m.warned) {
            m.warned = true;
            lower(0.f);
            if (!a.warns.empty() && g.time - m.warnedAt > 6.f)
                sophiaUtter(a.warns[m.warnSaid++ % a.warns.size()], "");
            m.warnedAt = g.time;
            spdlog::info("game: sophia stops, he is {:.1f} m from her axe", clear);
        }
        return false;
    }
    if (m.warned) {
        m.warned = false;
        lower(kAim);
        spdlog::info("game: sophia goes on");
    }

    const float length = std::max(0.1f, swing->length);
    const float was = m.beat;
    m.beat += dt;
    if (g.state.blockLog != block) {
        if (m.working) { // the last stroke is carried through
            if (std::floor(m.beat / length) > std::floor(was / length))
                lower(0.f);
            return false;
        }
        if (g.splitT >= 0.f) { // the halves lie there for a moment
            m.beat = 0.f;
            return false;
        }
        if (m.logsLeft <= 0)
            return true;
        if (m.beat < kPutLog)
            return false;
        --m.logsLeft;
        g.state.blockLog = block;
        g.state.chops = 0;
        heard("step_wood");
        m.beat = -kAim;
        return false;
    }
    if (!m.working) {
        if (m.beat < 0.f)
            return false;
        b.startClip(swing);
        m.working = true;
        m.beat = 0.f;
        return false;
    }
    const float phase = std::fmod(was, length);
    if (phase < kStroke && phase + dt >= kStroke) {
        heard("chop");
        sophiaTires(a.tires / float(std::max(1, a.logs * chop.strikes)));
        if (++g.state.chops >= chop.strikes) {
            g.state.chops = 0;
            g.state.blockLog = -1;
            g.splitT = kWorkImpact; // it parts now
            g.splitBlock = block;
            ++m.split;
        }
    }
    return false;
}

} // namespace app
} // namespace vf
