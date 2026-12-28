// The towels on the beach. She changes for her swim behind the one he holds up,
// leaves her clothes on the sand and spreads the towel beside them; ashore again
// by day she lies on it in the sun until her hair is dry, propped on her elbows or
// flat on her back, and he may lie down on his own beside her. In a talk she turns
// her head to him; does she not care for him, she speaks with her eyes shut.
// The poses: game/sunbathe.hpp. The changing itself: sophia_swim.cpp.
#include "app/app.hpp"
#include "game/sunbathe.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vf {
namespace app {
namespace {

using Behaviour = vf::voxel::MicroBehaviour;
using vf::game::LiePose;
namespace LieAt = vf::game::LieAt;

constexpr float kTowelThick = 0.012f; // m of cloth between her and the sand
constexpr float kHisHips = 0.84f;     // m his hip joints are over his soles
constexpr float kHisHead = 0.22f;     // m his eyes stand before his hips (micro_behaviours kBehindEyes)
constexpr float kMostTurn = 1.3f;     // rad her face turns to him, lying
constexpr float kStays = 240.f;       // s longer she lies there while he lies beside her
constexpr float kAtLeast = 20.f;      // s she lies there at any rate
constexpr const char* kClothes = "beach:clothes";
constexpr const char* kTowel = "beach:towel";
constexpr const char* kHisTowel = "beach:his_towel";
constexpr float kSpreads = 15.f; // m from their place: near enough to spread the towels

float eased(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// test hook: she lies so where she is (LieAt), for captures without the game
float heldAt()
{
    static const float at = [] {
        const char* e = std::getenv("VF_TEST_SOPHIA_LIE");
        return e ? float(std::atof(e)) : -1.f;
    }();
    return at;
}

// The middle between the hip joints, in the model's frame.
glm::vec3 hipsOf(const Behaviour& b)
{
    glm::vec3 sum(0.f);
    int n = 0;
    for (size_t k = 0; k < b.rig.bones.size() && k < b.boneRot.size() && k < b.boneXform.size(); ++k)
        if (b.rig.bones[k].name == "thigh_l" || b.rig.bones[k].name == "thigh_r") {
            sum += b.boneRot[k] * b.rig.bones[k].a + b.boneXform[k];
            ++n;
        }
    return n ? sum / float(n) : b.rig.center;
}

float yawOf(glm::vec2 way) { return std::atan2(way.x, way.y); }

float turned(float from, float to, float share)
{
    return from + std::remainder(to - from, 6.28318531f) * share;
}

} // namespace

const vf::game::SophActionDef* App::sunAction() const
{
    for (const vf::game::SophActionDef& a : m_game.data.sophiaActions)
        if (!a.sun.towel.empty())
            return &a;
    return nullptr;
}

App::BeachPlace App::beachPlace(const std::string& prop, glm::vec2 sea)
{
    BeachPlace at;
    const vf::game::PropDef* p = m_game.data.prop(prop);
    if (!p)
        return at;
    glm::vec3 way = vf::voxel::worldfile::placementRotation(p->yawDeg, p->tiltDeg, 0.f)[2]; // its long side
    if (way.x * (sea.x - p->pos.x) + way.z * (sea.y - p->pos.z) < 0.f)
        way = -way;
    float length = 0.f;
    for (const vf::voxel::MicroOccluder& o : m_microOccluders)
        if (o.layerFile == p->file) {
            const glm::vec3 ext = o.aabbMax - o.aabbMin;
            length = std::abs(way.x) * ext.x + std::abs(way.z) * ext.z;
            break;
        }
    at.on = length > 0.f;
    at.feet = glm::normalize(glm::vec2(way.x, way.z));
    at.slope = glm::degrees(std::asin(std::clamp(-way.y, -1.f, 1.f)));
    // (a prop stands on the lowest point of its box; the towel's middle is half its rise higher)
    at.pos = p->pos + glm::vec3(0.f, 0.5f * length * std::abs(way.y) + kTowelThick, 0.f);
    // (it hangs into the hollows of the sand, but who lies on it lies on the sand's height)
    float sand = 0.f;
    int n = 0;
    for (float k = -0.4f; k < 0.45f; k += 0.2f)
        if (const float top = terrainTopAt(at.pos.x + k * length * at.feet.x, at.pos.z + k * length * at.feet.y); top > -1e8f) {
            sand += top;
            ++n;
        }
    if (n)
        at.pos.y = std::max(at.pos.y, sand / float(n) + kTowelThick);
    return at;
}

bool App::sophiaSunning() const { return heldAt() >= 0.f || (m_game.active && m_game.mind.sunAt >= 0.f); }

bool App::sophiaMindsHim() const
{
    const vf::game::GameState& s = m_game.state;
    return !sophiaSore() && (s.has("love:warm") || s.has("love:close") || s.has("love:inlove"));
}

void App::sophiaBeachCleared()
{
    m_game.state.flags.erase(kClothes);
    m_game.state.flags.erase(kTowel);
}

// He asks her to lie down on her towel (an action with `sun` and no `swim`) while
// she wears her bikini already: from wherever she is in her time on the beach on to it.
void App::sophiaSunAsked(Behaviour& b)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (m.order == m.swim || !g.state.has("sophia:bikini"))
        return;
    const vf::game::SophActionDef *asked = nullptr, *was = nullptr;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions) {
        if (a.id == m.order && a.swim.empty() && !a.sun.towel.empty())
            asked = &a;
        if (a.id == m.swim)
            was = &a;
    }
    if (!asked)
        return;
    if (was && m.swimDipped) { // the swim is over with it
        sophiaTires(was->tires);
        m.again[was->id] = 60.f * was->againMinutes;
        m.swimDipped = false;
    }
    m.swim = asked->id;
    m.towelUp = false;
    m.sunFor = 0.f;
    spdlog::info("game: sophia is asked on to her towel");
    if (m.dressStage == 6) { // she lies there, or is just getting up
        m.sunGoal = std::max(m.sunGoal, LieAt::kElbows);
        return;
    }
    if (m.dressStage == 4) // she is about to spread it
        return;
    if (b.clip && b.clipActive && b.clip->name == "gather")
        b.startClip(nullptr);
    m.dressStage = g.state.has(kTowel) ? 5 : 4;
    m.dressT = m.dressHeld = 0.f;
    sophiaForgetWay();
    m.best = 1e9f;
    m.lost = 0.f;
}

std::string App::sophiaSunWords() const
{
    for (const vf::game::SophActionDef& a : m_game.data.sophiaActions)
        if (a.id == m_game.mind.swim && !a.swim.empty())
            return " after the swim, drying in the sun";
    return m_game.state.night ? " under the night sky" : "";
}

// Dress stages 4 to 7 (GameRuntime.mind.dressStage). True while she is at it.
bool App::sophiaSunSteer(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    using Command = Behaviour::Command;
    const vf::game::SophActionDef* a = nullptr;
    for (const vf::game::SophActionDef& d : g.data.sophiaActions)
        if (d.id == m.swim && !d.sun.towel.empty())
            a = &d;
    const auto stage = [&](int s) {
        m.dressStage = s;
        m.dressT = m.dressHeld = 0.f;
        sophiaForgetWay();
        m.best = 1e9f;
        m.lost = 0.f;
    };
    const auto takesTowel = [&] {
        g.state.flags.erase(kTowel);
        m.holds = a ? a->dressItem : std::string();
        m.holdsHis = !m.holds.empty();
    };
    const BeachPlace place = a ? beachPlace(a->sun.towel, a->face) : BeachPlace {};
    if (!a || !place.on) { // (no such towel: dressed again and done)
        m.sunAt = -1.f;
        takesTowel();
        stage(3);
        return true;
    }
    const bool called = m.order != m.swim;
    const glm::vec2 at(place.pos.x, place.pos.z);
    const glm::vec3 middle = 0.5f * (m_microOccluders[i].aabbMin + m_microOccluders[i].aabbMax) + b.offset;
    const glm::vec2 here(middle.x, middle.z), him(g.player.pos.x, g.player.pos.z);
    m.dressT += dt;

    // spoken to on the way she stands and listens
    if (m.dressStage != 6 && g.inTalk() && !called && glm::distance(here, him) < 4.f) {
        b.command = Command::Stop;
        b.hasHeadingTarget = false;
        if (!(b.clip && b.clipActive))
            b.converse(him - here);
        m.dressT -= dt;
        return true;
    }
    // at the towel's head end she bends down to it, to spread it or to take it up
    const auto atHeadEnd = [&](bool spread) {
        const bool lies = g.state.has(kTowel);
        const bool bends = b.clip && b.clipActive && b.clip->name == "gather";
        if (lies != spread && !bends) {
            if (!sophiaWalkTo(i, b, dt, at - 1.1f * place.feet, 0.35f, true) && m.dressT < 25.f)
                return false;
            b.command = Command::Stop;
            b.hasHeadingTarget = false;
            b.converse(place.feet);
            m.dressHeld += dt;
            const float off = std::remainder(yawOf(place.feet) - b.heading, 6.28318531f);
            if (std::abs(off) > 0.35f && m.dressHeld < 4.f)
                return false;
            const vf::voxel::MicroClip* bend = nullptr;
            if (i < m_microClips.size())
                for (const auto& c : m_microClips[i])
                    if (c->name == "gather")
                        bend = c.get();
            if (bend) {
                b.startClip(bend);
                m.dressHeld = 0.f;
                return false;
            }
        }
        b.command = Command::Stop;
        b.hasHeadingTarget = false;
        m.dressHeld += dt;
        if (lies != spread && (!bends || m.dressHeld > 1.6f)) {
            if (spread) {
                g.state.flags.insert(kTowel);
                m.holds.clear();
                m.holdsHis = false;
            } else
                takesTowel();
            g.audio.play("pickup");
            spdlog::info("game: sophia {} her towel", spread ? "spreads" : "takes up");
        }
        if (g.state.has(kTowel) != spread || m.dressHeld < 2.6f)
            return false;
        if (b.clip && b.clipActive)
            b.startClip(nullptr);
        return true;
    };

    if (m.dressStage == 4) { // in her bikini: the towel on the sand, then into the sea
        if (called && !g.state.has(kTowel)) {
            stage(3);
            return true;
        }
        if (g.state.has(kTowel) && m.holds == a->dressItem) { // (it lies there already)
            m.holds.clear();
            m.holdsHis = false;
        }
        if (atHeadEnd(true)) {
            if (a->swim.empty()) { // (asked only to lie down)
                stage(5);
                gameSave();
                return true;
            }
            m.dressStage = -1;
            m.dressT = m.dressHeld = 0.f;
            sophiaSwimStart(*a, here);
            gameSave();
        }
        return true;
    }
    // (by herself only while there is sun; asked for it, or where he has spread the towels, in the evening, too)
    const bool dark = !a->swim.empty() && !g.towelsSpread && (g.state.night || g.state.isDusk(g.data.clock));
    if (m.dressStage == 5) { // ashore: to the towel
        if (called || dark) {
            stage(7);
            return true;
        }
        const glm::vec2 stand = at + vf::game::lieStances()[0].ahead * place.feet;
        if (m.dressHeld <= 0.f && !sophiaWalkTo(i, b, dt, stand, 0.2f, true) && m.dressT < 40.f)
            return true;
        m.dressHeld += dt; // there: her back to the head end
        b.command = Command::Stop;
        b.hasHeadingTarget = false;
        b.converse(place.feet);
        const float off = std::remainder(yawOf(place.feet) - b.heading, 6.28318531f);
        if (std::abs(off) > 0.2f && m.dressHeld < 5.f)
            return true;
        stage(6);
        m.sunAt = 0.f;
        m.sunGoal = LieAt::kElbows;
        m.sunFor = m.sunShut = m.sunLook = 0.f;
        m.sunFrom = b.toWorld(hipsOf(b));
        m.sunYaw = b.heading;
        m.sunStand = m.sunFrom.y - terrainTopAt(m.sunFrom.x, m.sunFrom.z);
        if (!g.state.has("sophia:dry"))
            m.dryIn = std::min(m.dryIn > 0.f ? m.dryIn : 1e9f, 60.f * a->sun.minutes);
        if (!a->sun.lies.empty())
            sophiaMeans(a->sun.lies);
        spdlog::info("game: sophia lies down in the sun");
        return true;
    }
    if (m.dressStage == 6) {
        m.navDriving = m.navWantWalk = m.navOnRoute = true; // (as in the water: no second opinion)
        b.escapeValid = false;
        b.command = Command::Stop;
        b.hasHeadingTarget = false;
        b.followGround = false;
        if (m.sunAt >= LieAt::kElbows - 0.01f)
            m.sunFor += dt;
        const bool dry = a->swim.empty() ? m.sunFor > 60.f * a->sun.minutes : g.state.has("sophia:dry");
        const bool withHim = gameLies() && g.lieGoal > 0.f;
        const bool enough = dry && !g.inTalk() && m.sunFor > kAtLeast &&
                            !(withHim && m.sunFor < 60.f * a->sun.minutes + kStays);
        if (m.sunGoal > 0.f && (called || dark || enough)) {
            m.sunGoal = 0.f;
            if (enough && !called && !a->sun.dry.empty())
                sophiaMeans(a->sun.dry);
            spdlog::info("game: sophia gets up from her towel ({:.0f} s)", m.sunFor);
        } else if (m.sunGoal > 0.f && !m_sophiaInTalk && !g.inTalk()) // (she does not turn over in a talk)
            m.sunGoal = vf::game::lieGoal(m.sunFor);
        m.sunAt = vf::game::lieStep(m.sunAt, m.sunGoal, dt);
        if (m.sunGoal <= 0.f && m.sunAt <= 0.f) {
            m.sunAt = -1.f;
            b.followGround = true;
            b.homeOffset = b.offset;
            stage(7);
        }
        return true;
    }
    // 7: the towel off the sand, and with it to the spot
    if (g.state.has(kTowel) || (b.clip && b.clipActive && b.clip->name == "gather")) {
        atHeadEnd(false);
        return true;
    }
    if (sophiaWalkTo(i, b, dt, a->spot, 0.9f, true) || m.dressT > 60.f)
        stage(3);
    return true;
}

void App::posedLying(Behaviour& b, const LiePose& p) const
{
    if (b.clip && b.clipActive) // a clip would win over the pose
        b.startClip(nullptr);
    b.poseRot.assign(b.rig.bones.size(), glm::mat3(1.f));
    for (size_t k = 0; k < b.rig.bones.size(); ++k) {
        const std::string& nm = b.rig.bones[k].name;
        const bool left = nm.ends_with("_l");
        const float side = left ? 1.f : -1.f;
        glm::vec3 deg(0.f);
        if (nm == "spine")
            deg.x = p.spine;
        else if (nm == "chest")
            deg.x = p.chest;
        else if (nm == "neck")
            deg.x = p.neck;
        else if (nm == "head")
            deg.x = p.head;
        else if (nm.starts_with("thigh"))
            deg = { left ? p.thighL : p.thighR, 0.f, side * p.splay };
        else if (nm.starts_with("shin")) // (the helper behind the knee takes half)
            deg.x = (left ? p.shinL : p.shinR) *
                    (b.rig.bones[k].role == vf::voxel::BoneRole::Knee ? 0.5f : 1.f);
        else if (nm.starts_with("foot"))
            deg.x = left ? p.footL : p.footR;
        else if (nm.starts_with("upperarm"))
            deg = { p.armX, side * p.armY, side * p.armZ };
        else if (nm.starts_with("forearm"))
            deg = { p.foreX, 0.f, side * p.foreZ };
        else
            continue;
        b.poseRot[k] = vf::voxel::boneEulerMatrix(deg);
    }
    b.poseActive = true;
    b.hasLook = false;
}

// The body facing `faces` (heading), leant by `pitch` degrees, its hip joints at `hips`.
void App::placedLying(Behaviour& b, float faces, float pitch, const glm::vec3& hips) const
{
    const glm::vec3 up = glm::normalize(b.rig.up), ahead = glm::normalize(b.rig.forward);
    b.heading = faces;
    b.hasHeadingTarget = false;
    b.bodyRot = glm::mat3(1.f);
    const glm::mat3 yaw(glm::vec3(std::cos(faces), 0.f, -std::sin(faces)), glm::vec3(0.f, 1.f, 0.f),
                        glm::vec3(std::sin(faces), 0.f, std::cos(faces)));
    b.rot = yaw * glm::mat3_cast(glm::angleAxis(glm::radians(pitch), glm::normalize(glm::cross(up, ahead))));
    b.offset += hips - b.toWorld(hipsOf(b));
}

void App::sophiaSunPose(Behaviour& b)
{
    const float at = heldAt() >= 0.f ? heldAt() : m_game.mind.sunAt;
    posedLying(b, vf::game::liePose(at, m_game.mind.sunStand));
}

void App::sophiaSunPlace(Behaviour& b)
{
    SophiaMind& m = m_game.mind;
    if (heldAt() >= 0.f) {
        const glm::vec3 now = b.toWorld(b.rig.center);
        const LiePose p = vf::game::liePose(heldAt(), m.sunStand);
        m.sunFloor = terrainTopAt(now.x, now.z);
        placedLying(b, b.heading, p.pitch, { now.x, terrainTopAt(now.x, now.z) + p.hips, now.z });
        return;
    }
    const vf::game::SophActionDef* a = sunAction();
    const BeachPlace place = a ? beachPlace(a->sun.towel, a->face) : BeachPlace {};
    if (!place.on)
        return;
    const LiePose p = vf::game::liePose(m.sunAt, m.sunStand);
    const float share = eased(m.sunAt), rise = std::tan(glm::radians(place.slope));
    glm::vec3 hips = place.pos + glm::vec3(place.feet.x * p.ahead, p.hips - p.ahead * rise, place.feet.y * p.ahead);
    hips = glm::mix(glm::vec3(m.sunFrom.x, m.sunFrom.y + p.hips - m.sunStand, m.sunFrom.z), hips, share);
    m.sunFloor = hips.y - p.hips + 0.85f * rise * share; // (her head lies up the slope)
    // (lying, her back follows the slope of the sand)
    placedLying(b, turned(m.sunYaw, yawOf(place.feet), share), p.pitch * (1.f - place.slope / 90.f), hips);
}

// Her head to him while they talk or as he lies down beside her, unless she does
// not care for him; and her eyes: open so, shut else while she lies flat.
void App::sophiaSunFace(Behaviour& b, float dt)
{
    SophiaMind& m = m_game.mind;
    const bool talks = m_game.active && (m_sophiaInTalk || m_game.inTalk());
    const bool comes = gameLies() && m_game.lieGoal > 0.f && m_game.lieAt < LieAt::kBack;
    const bool lies = m.sunAt > LieAt::kSits + 0.5f && m.sunGoal > 0.f;
    const bool looks = lies && (talks || comes) && sophiaMindsHim();
    const bool shut = lies && !looks && (talks || m.sunAt > LieAt::kElbows + 0.6f);
    m.sunLook += ((looks ? 1.f : 0.f) - m.sunLook) * (1.f - std::exp(-3.f * dt));
    m.sunShut += ((shut ? 1.f : 0.f) - m.sunShut) * (1.f - std::exp(-4.f * dt));
    if (m.sunLook < 0.005f)
        return;
    const size_t n = b.rig.bones.size();
    const auto eyesIt = m_glbEyes.find(m_sophiaMicro);
    size_t neck = n, head = n;
    for (size_t k = 0; k < n; ++k)
        (b.rig.bones[k].name == "head" ? head : b.rig.bones[k].name == "neck" ? neck : k) = k;
    if (head >= n || neck >= n || b.boneRot.size() != n || b.boneXform.size() != n || eyesIt == m_glbEyes.end())
        return;
    // the neck takes a part of it, the head the rest
    for (const auto& [bone, part] : { std::pair { neck, 0.4f }, std::pair { head, 1.f } }) {
        const glm::vec3 eyes = b.boneRot[head] * eyesIt->second + b.boneXform[head];
        const glm::vec3 face = glm::normalize(b.boneRot[head] * b.rig.forward);
        const glm::vec3 want = glm::normalize(b.toLocal(m_camera.pos) - eyes);
        const glm::vec3 axis = glm::cross(face, want);
        const float angle = std::acos(std::clamp(glm::dot(face, want), -1.f, 1.f));
        if (glm::length(axis) < 1e-4f || angle < 1e-3f)
            break;
        const float most = bone == neck ? kMostTurn : 0.6f * kMostTurn;
        const glm::mat3 R = glm::mat3_cast(
            glm::angleAxis(part * std::min(angle, most) * m.sunLook, glm::normalize(axis)));
        const glm::vec3 joint = b.boneRot[bone] * b.rig.bones[bone].a + b.boneXform[bone];
        for (size_t k = 0; k < n; ++k)
            for (int up = int(k); up >= 0; up = b.rig.bones[size_t(up)].parent)
                if (size_t(up) == bone) {
                    b.boneRot[k] = R * b.boneRot[k];
                    b.boneXform[k] = joint + R * (b.boneXform[k] - joint);
                    break;
                }
    }
}

// ---- the player on his own towel ------------------------------------------------

bool App::gameLies() const { return m_game.active && m_game.sitting && m_game.lieAt >= 0.f; }

namespace {
struct HisLying {
    LiePose pose;
    glm::vec3 eyes, hips;
};
HisLying hisLying(const App::BeachPlace& at, float lieAt, float eye)
{
    HisLying h;
    h.pose = vf::game::liePose(lieAt, kHisHips);
    const glm::vec2 e = vf::game::lieEyes(h.pose, lieAt, kHisHips, eye, kHisHead);
    const float rise = std::tan(glm::radians(at.slope));
    const auto over = [&](float ahead, float y) {
        return at.pos + glm::vec3(at.feet.x * ahead, y - ahead * rise, at.feet.y * ahead);
    };
    h.eyes = over(e.x, e.y);
    h.hips = over(h.pose.ahead, h.pose.hips);
    return h;
}
} // namespace

void App::gameLieDown()
{
    GameRuntime& g = m_game;
    const vf::game::SophActionDef* a = sunAction();
    const BeachPlace place = a ? beachPlace(a->sun.hisTowel, a->face) : BeachPlace {};
    if (!place.on || g.sitting)
        return;
    g.state.flags.insert(kHisTowel);
    g.lieAt = 0.f;
    g.lieGoal = LieAt::kBack;
    g.lieFrom = m_camera.pos;
    g.lieYaw = yawOf({ m_camera.forward().x, m_camera.forward().z });
    const float ahead = vf::game::lieStances()[0].ahead + kHisHead;
    g.sitPos = glm::vec3(place.pos.x + ahead * place.feet.x, place.pos.y, place.pos.z + ahead * place.feet.y);
    g.sitPos.y = std::max(terrainTopAt(g.sitPos.x, g.sitPos.z), place.pos.y - 0.1f);
    g.sitYaw = std::atan2(place.feet.y, place.feet.x);
    g.sitting = true;
    g.player.settleView();
    g.audio.play("pickup");
    gameMessage(g.towelsSpread   ? "You lie down on your towel."
                : sophiaSunning() ? "You spread your towel and lie down beside Sophia."
                                : "You spread your towel beside hers and lie down.");
    spdlog::info("game: player lies down on his towel");
}

// The towels used out of his bag: both on to their places on the beach, where the
// two lie down, or up again.
bool App::gameTowels()
{
    GameRuntime& g = m_game;
    const vf::game::SophActionDef* a = sunAction();
    if (!a || !g.state.has("item:" + a->dressItem))
        return false;
    const BeachPlace his = beachPlace(a->sun.hisTowel, a->face);
    if (!his.on)
        return false;
    const float off = glm::length(glm::vec2(his.pos.x - g.player.pos.x, his.pos.z - g.player.pos.z));
    if (off > kSpreads) {
        gameMessage(!a->sun.away.empty() ? a->sun.away : "Not here. The towels belong on the beach.");
        return true;
    }
    const int stage = g.mind.dressStage;
    if (g.sitting || stage == 5 || stage == 6) { // one of them lies there, or is about to
        gameMessage("Not while somebody is lying on them.");
        return true;
    }
    if (g.towelsSpread) {
        g.towelsSpread = false;
        g.state.flags.erase(kHisTowel);
        if (stage < 4)
            g.state.flags.erase(kTowel);
        gameMessage("You shake out the sand and put the towels away.");
    } else {
        g.towelsSpread = true;
        g.state.flags.insert(kHisTowel);
        g.state.flags.insert(kTowel);
        if (g.mind.holds == a->dressItem) { // (out of her hands, on to the sand)
            g.mind.holds.clear();
            g.mind.holdsHis = false;
        }
        gameMessage("You spread the towels side by side on the sand, one for Sophia and one for you.");
    }
    g.audio.play("pickup");
    spdlog::info("game: player {} the towels", g.towelsSpread ? "spreads" : "takes up");
    return true;
}

void App::gameLieTick(float dt)
{
    GameRuntime& g = m_game;
    if (g.lieAt < 0.f)
        return;
    if (g.sitting)
        g.lieAt = vf::game::lieStep(g.lieAt, g.lieGoal, 1.25f * dt);
    if (!g.sitting || (g.lieGoal <= 0.f && g.lieAt <= 0.f)) { // up, or put somewhere else
        if (g.sitting)
            gameMessage(g.towelsSpread ? "You get up." : "You get up and take your towel.");
        g.sitting = false;
        g.lieAt = -1.f;
        if (!g.towelsSpread)
            g.state.flags.erase(kHisTowel);
        spdlog::info("game: player gets up from his towel");
    }
}

void App::gameLieView(float dt)
{
    GameRuntime& g = m_game;
    const vf::game::SophActionDef* a = sunAction();
    const BeachPlace place = a ? beachPlace(a->sun.hisTowel, a->face) : BeachPlace {};
    if (!place.on)
        return;
    const glm::vec3 eyes = hisLying(place, g.lieAt, g.data.player.eye).eyes;
    if (g.lieGoal <= 0.f && g.lieAt > 1.f)
        g.lieFrom = hisLying(place, 0.f, g.data.player.eye).eyes; // up again he stands before the towel
    m_camera.pos = glm::mix(g.lieFrom, eyes, eased(g.lieAt));
    const float rel = std::remainder(m_camera.yaw - g.sitYaw, 6.28318531f);
    if (g.lieGoal > 0.f && g.lieAt < 2.6f) { // going down he looks out to sea; then where he likes
        const float ease = 1.f - std::exp(-2.6f * dt);
        m_camera.yaw = g.sitYaw + rel * (1.f - ease);
        m_camera.pitch += (0.10f - m_camera.pitch) * ease;
    } else {
        m_camera.yaw = g.sitYaw + std::clamp(rel, -2.3f, 2.3f);
        m_camera.pitch = std::clamp(m_camera.pitch, -0.8f, 1.45f);
    }
}

// His body: the joints before the behaviour's step, its place after it.
void App::gameLieBody(Behaviour& b, bool placed)
{
    const GameRuntime& g = m_game;
    const vf::game::SophActionDef* a = sunAction();
    const BeachPlace place = a ? beachPlace(a->sun.hisTowel, a->face) : BeachPlace {};
    if (!place.on)
        return;
    const HisLying h = hisLying(place, g.lieAt, g.data.player.eye);
    if (!placed) {
        b.command = Behaviour::Command::Stop;
        posedLying(b, h.pose);
        return;
    }
    const float share = eased(g.lieAt);
    const float faces = turned(g.lieGoal > 0.f ? g.lieYaw : yawOf(place.feet), yawOf(place.feet), share);
    placedLying(b, faces, h.pose.pitch * (1.f - place.slope / 90.f), h.hips + (m_camera.pos - h.eyes));
}

} // namespace app
} // namespace vf
