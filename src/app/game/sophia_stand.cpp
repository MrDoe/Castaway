// How Sophia stands about: like a person, not a grazing animal and not a
// doll. Her weight rests on one leg and now and then goes over to the other,
// her arms are never both alike, and when he keeps her waiting she crosses one
// (game.json sophia.stands; the loops are made by tools/sophia_stands).
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {

namespace {
constexpr float kSettle = 1.1f; // s from her last step into the pose; her left foot comes in meanwhile
constexpr float kShift = 1.5f;  // s from one way of standing into another
constexpr float kFootUp = 13.f; // degrees her left knee lifts for that

float eased(float u)
{
    u = std::clamp(u, 0.f, 1.f);
    return u * u * (3.f - 2.f * u);
}

glm::mat3 between(const glm::mat3& a, const glm::mat3& b, float w)
{
    return glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(a)), glm::normalize(glm::quat_cast(b)), w));
}
} // namespace

const vf::voxel::MicroClip* App::sophiaStandNext()
{
    const vf::game::SophStandsDef& def = m_game.data.sophiaStands;
    SophiaMind::Stand& st = m_game.mind.stand;
    const float spirit = m_game.state.her.spirit;
    std::vector<const vf::voxel::MicroClip*> ways;
    const auto clipOf = [&](const std::string& name) -> const vf::voxel::MicroClip* {
        for (const auto& c : m_microClips[size_t(m_sophiaMicro)])
            if (c->name == name)
                return c.get();
        return nullptr;
    };
    if (!st.only.empty())
        return clipOf(st.only);
    const bool waits = !def.waiting.clip.empty() && st.waits > def.waitSeconds && spirit >= def.waiting.spirit;
    const vf::voxel::MicroClip* waiting = waits ? clipOf(def.waiting.clip) : nullptr;
    if (waiting && waiting != st.now)
        return waiting;
    for (const vf::game::SophStandDef& w : def.ways)
        if (const vf::voxel::MicroClip* c = clipOf(w.clip); c && c != st.now && spirit >= w.spirit)
            ways.push_back(c);
    if (ways.empty())
        return st.now;
    m_game.mind.seed = m_game.mind.seed * 1664525u + 1013904223u;
    return ways[(m_game.mind.seed >> 16) % ways.size()];
}

void App::sophiaStance(vf::voxel::MicroBehaviour& b, float dt)
{
    const bool clip = b.clip && b.clipActive;
    // turning on the spot she steps round: a held pose would slide her feet
    const bool walking = (b.command != vf::voxel::MicroBehaviour::Command::Stop &&
                          b.state == vf::voxel::MicroBehaviour::State::Walk) ||
                         std::abs(b.yawVel) > 0.25f ||
                         // and until her feet are home again, or she drops into the pose
                         b.turnStep > 0.02f || b.legMotion > 0.02f;
    SophiaMind& m = m_game.mind;
    SophiaMind::Stand& st = m.stand;
    b.poseActive = !clip && !walking;
    b.poseOffset = glm::vec3(0.f);
    // he keeps her waiting: nothing is said, nothing done, and he is not even walking with her
    st.waits = walking || m_game.inTalk() || m_game.staging || !m_game.audio.mixer()->speaking().empty()
                   ? 0.f
                   : st.waits + dt;
    if (!b.poseActive) {
        st.into = 0.f;
        return;
    }
    m.breath += dt;
    const size_t n = b.rig.bones.size();
    b.poseRot.assign(n, glm::mat3(1.f));
    // the way to him in her own frame: how far the head turns
    const glm::vec3 to = b.dirToLocal(m_game.player.pos - b.toWorld(b.rig.center));
    float look = 0.f;
    if (glm::length(glm::vec2(to.x, to.z)) < 6.f)
        look = std::clamp(glm::degrees(std::atan2(to.x, to.z)), -46.f, 46.f);
    // a witnessed moment pulls her eyes first, then they find their way back
    if (m.lookAtFresh > 0.f && m.lookAt.x < 1e8f) {
        const glm::vec3 ev = b.dirToLocal(
            glm::vec3(m.lookAt.x, 0.f, m.lookAt.y) - b.toWorld(b.rig.center));
        if (glm::length(glm::vec2(ev.x, ev.z)) > 0.5f) {
            const float evLook =
                std::clamp(glm::degrees(std::atan2(ev.x, ev.z)), -46.f, 46.f);
            const float w = std::min(1.f, m.lookAtFresh / 2.f); // 4 s held, 2 s back
            look = look * (1.f - w) + evLook * w;
        }
    }
    m.look += (look - m.look) * std::min(1.f, dt * 2.5f);

    // the way she stands now, and the one before while she shifts
    const vf::game::SophStandsDef& def = m_game.data.sophiaStands;
    st.t += dt;
    st.left -= dt;
    st.mix = std::min(1.f, st.mix + dt / kShift);
    const bool impatient = !def.waiting.clip.empty() && st.waits > def.waitSeconds && !st.impatient &&
                           m_game.state.her.spirit >= def.waiting.spirit;
    st.impatient = st.waits > def.waitSeconds && (st.impatient || impatient);
    if (st.mix >= 1.f && (!st.now || st.left <= 0.f || impatient) && m_sophiaMicro >= 0 &&
        size_t(m_sophiaMicro) < m_microClips.size()) {
        if (const vf::voxel::MicroClip* next = sophiaStandNext(); next && next != st.now) {
            st.was = st.now;
            st.now = next;
            st.mix = st.was ? 0.f : 1.f;
            spdlog::info("game: sophia stands: {}", next->name);
        }
        m.seed = m.seed * 1664525u + 1013904223u;
        st.left = glm::mix(def.every.x, def.every.y, float((m.seed >> 16) & 1023u) / 1023.f);
    }
    // (someone holds her, or she lies: those place her by the plain pose)
    const bool plain = !st.now || m_game.staging || sophiaLying() || m_game.bedRise >= 0.f || m_game.herBed >= 0.f;
    st.into = plain ? std::max(0.f, st.into - dt / 0.3f) : std::min(1.f, st.into + dt / kSettle);

    for (size_t k = 0; k < n; ++k) {
        const std::string& name = b.rig.bones[k].name;
        const float side = b.rig.bones[k].a.x < b.rig.center.x ? -1.f : 1.f; // -1: her right
        glm::vec3 deg(0.f);
        if (name.rfind("upperarm", 0) == 0)
            deg = { 1.2f * std::sin(m.breath * 1.7f), 0.f, -17.f * side };
        else if (name.rfind("forearm", 0) == 0)
            deg = { -7.f, 0.f, -3.f * side };
        else if (name == "chest")
            deg = { 1.3f * std::sin(m.breath * 1.7f), 0.f, 0.f };
        else if (name == "spine")
            deg = { 0.f, 0.f, 1.6f * std::sin(m.breath * 0.37f) };
        else if (name == "head")
            deg = { 2.f * std::sin(m.breath * 0.53f), 0.f, -1.6f * std::sin(m.breath * 0.37f) };
        else
            continue;
        b.poseRot[k] = vf::voxel::boneEulerMatrix(deg);
    }
    if (st.now && st.into > 0.f) {
        const auto pose = [&](const vf::voxel::MicroClip& c, std::vector<glm::mat3>& rot, glm::vec3& at) {
            float heading = 0.f;
            c.sample(c.length > 0.f ? std::fmod(st.t, c.length) : 0.f, b.rig, rot, at, heading);
            if (c.madeAt > 0.f)
                at *= b.scale / c.madeAt;
        };
        std::vector<glm::mat3> now, was;
        glm::vec3 at(0.f), atWas(0.f);
        pose(*st.now, now, at);
        if (st.was && st.mix < 1.f) {
            pose(*st.was, was, atWas);
            const float w = eased(st.mix);
            for (size_t k = 0; k < n; ++k)
                now[k] = between(was[k], now[k], w);
            at = glm::mix(atWas, at, w);
        }
        const float w = eased(st.into);
        const float up = kFootUp * std::sin(3.14159265f * w); // (0 at both ends)
        for (size_t k = 0; k < n; ++k) {
            b.poseRot[k] = between(b.poseRot[k], now[k], w);
            // her left foot steps in beside the right one instead of sliding there
            const vf::voxel::MicroBone& bone = b.rig.bones[k];
            if (up < 0.01f || bone.a.x < b.rig.center.x)
                continue;
            const float bend = bone.name.rfind("thigh_", 0) == 0           ? -up
                               : bone.name.rfind("shin_", 0) == 0          ? (bone.name.ends_with("_knee") ? up : 2.f * up)
                               : bone.name.rfind("foot_", 0) == 0          ? -up
                                                                           : 0.f;
            if (bend != 0.f)
                b.poseRot[k] = b.poseRot[k] * vf::voxel::boneEulerMatrix({ bend, 0.f, 0.f });
        }
        b.poseOffset = at * w;
    }
    for (size_t k = 0; k < n; ++k) {
        const std::string& name = b.rig.bones[k].name;
        const float share = name == "neck" ? 0.4f : name == "head" ? 0.6f : 0.f;
        if (share > 0.f)
            b.poseRot[k] = vf::voxel::boneEulerMatrix({ 0.f, m.look * share, 0.f }) * b.poseRot[k];
    }
}

} // namespace app
} // namespace vf
