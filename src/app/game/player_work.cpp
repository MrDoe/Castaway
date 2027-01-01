// The player's hands: the first-person body's own arms carry the tool low in
// view and swing it (two-bone reach to grips placed before the eyes), the chest
// bowing into a blow. The left hand takes hold for two-handed work, or carries
// the torch. And what gets chopped open - a round of wood on the block, a
// coconut on the ground - is there to be seen.
#include "app/app.hpp"
#include "game/sunbathe.hpp"

#include "app/game/player_work.hpp"

#include <glm/gtc/quaternion.hpp>

#include "game/lace.hpp"
#include "voxel/arm_reach.hpp"
#include "voxel/micro_clip.hpp"

namespace vf {
namespace app {
namespace {

const char* const kBody = "../../assets/models/player_body.glb";
constexpr float kImpact = kWorkImpact;
constexpr float kNutSplit = 1.0f + kImpact;     // the second blow opens the coconut
constexpr float kBendOver = 0.13f;              // how far the shoulders come into the work (m)

float ease(float x)
{
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

constexpr float kLeanIn = 0.33f;                // and how far to hold her head (m)

// Where the right hand is and which way the haft runs from it - as (right, up,
// ahead) of the eyes - and how far up the haft, as a share of its length, each
// hand has hold. The blade leads square to the haft, in the plane of the blow.
struct Grip {
    glm::vec3 at, haft;
    float right = 0.30f, left = 0.12f;
};

Grip blend(const Grip& a, const Grip& b, float k)
{
    return { glm::mix(a.at, b.at, k), glm::normalize(glm::mix(a.haft, b.haft, k)),
             glm::mix(a.right, b.right, k), glm::mix(a.left, b.left, k) };
}

Grip stroke(float t, const Grip& ready, const Grip& raised, const Grip& struck)
{
    if (t < 0.f || t >= 1.f)
        return ready;
    if (t < 0.35f)
        return blend(ready, raised, ease(t / 0.35f));
    if (t < 0.55f) { // the blow gathers speed
        const float k = (t - 0.35f) / 0.2f;
        return blend(raised, struck, k * k);
    }
    return blend(struck, ready, ease((t - 0.7f) / 0.3f));
}

// carried in the right hand: low at the right, the head ahead
const Grip kCarry { { 0.21f, -0.215f, 0.46f }, { -0.17f, 0.42f, 0.89f }, 0.34f, 0.10f };

// a two-handed blow down ahead; the right hand runs down the haft as it falls
Grip chopStroke(float t)
{
    return stroke(t, { { 0.12f, -0.17f, 0.47f }, { 0.05f, 0.66f, 0.75f }, 0.42f, 0.13f },
                  { { 0.17f, 0.06f, 0.40f }, { 0.30f, 0.90f, -0.30f }, 0.44f, 0.13f },
                  { { 0.05f, -0.24f, 0.53f }, { -0.06f, 0.02f, 1.00f }, 0.32f, 0.11f });
}

// the spade, blade ahead and down: drawn back, thrust in, levered up
Grip digStroke(float t)
{
    return stroke(t, { { 0.18f, -0.17f, 0.38f }, { -0.24f, -0.12f, 0.96f }, 0.16f, 0.42f },
                  { { 0.20f, -0.13f, 0.31f }, { -0.26f, -0.06f, 0.96f }, 0.16f, 0.42f },
                  { { 0.14f, -0.20f, 0.47f }, { -0.17f, -0.34f, 0.92f }, 0.16f, 0.42f });
}

// the saw, held by the bar of its grip, the blade ahead of the hand and turned in towards the
// middle, so that one sees its flat: pushed and drawn along the cut without a stop
constexpr float kSawTurn = 0.4f;
const Grip kSawCarry { { 0.25f, -0.26f, 0.46f }, { -0.05f, 0.99f, -0.12f }, 0.5f, 0.5f };
Grip sawStroke(float t)
{
    const float k = t < 0.f || t >= 1.f ? 0.f : 0.5f - 0.5f * std::cos(6.2831853f * t);
    const glm::vec3 blade(-0.39f, -0.33f, 0.86f);
    return { glm::vec3(0.23f, -0.11f, 0.38f) + blade * (0.22f * k), glm::normalize(glm::vec3(-0.06f, 0.93f, 0.36f)), 0.5f, 0.5f };
}

// the hammer, in the right hand alone, down on a nail
Grip hammerStroke(float t)
{
    return stroke(t, { { 0.20f, -0.20f, 0.47f }, { -0.06f, 0.45f, 0.89f }, 0.24f, 0.24f },
                  { { 0.24f, -0.02f, 0.40f }, { 0.02f, 0.93f, -0.36f }, 0.24f, 0.24f },
                  { { 0.17f, -0.25f, 0.52f }, { -0.10f, -0.04f, 0.99f }, 0.24f, 0.24f });
}

// one hand, from the right, onto what the other holds
Grip nutStroke(float t)
{
    const auto at = [](glm::vec3 hand, float right, float up) {
        return Grip { hand, glm::normalize(glm::vec3(right, up, 0.f)), 0.62f, 0.f };
    };
    return stroke(t, at({ 0.24f, -0.07f, 0.45f }, -0.45f, 0.9f),
                  at({ 0.28f, 0.03f, 0.40f }, -0.05f, 1.f),
                  at({ 0.24f, -0.05f, 0.46f }, -0.82f, 0.57f));
}

// the torch in the left hand
const Grip kTorch { { -0.26f, -0.27f, 0.52f }, { 0.03f, 0.95f, 0.30f }, 0.22f, 0.22f };

// The cob over the flames on its stick, as (right, up, ahead) of the eyes with ahead
// level towards the pit: the haft goes from the hand to the flames. Then before his mouth,
// the hand further up the stick.
constexpr float kRoastOut = 0.9f, kRoastEat = 3.7f; // s: until it is over them; eating it
constexpr float kOfferNear = 0.95f; // m from his eyes to her lips, level: near enough
constexpr float kOfferWait = 6.f; // s he eats slower while he could offer her a bite
constexpr float kOfferOut = 0.9f, kOfferBite = 1.35f, kOfferBack = 2.2f, kOfferEnd = 3.0f; // s of holding it out
// the cob he gives her: how near he steps, and s: out, her hand comes, back, over
constexpr float kGiveNear = 1.15f, kGiveOut = 0.9f, kGiveHers = 0.6f, kGiveBack = 2.2f, kGiveEnd = 3.0f;
constexpr float kRoastOver = 0.42f;                 // m over the pit: where the cob hangs
const Grip kRoastHold { { 0.15f, -0.30f, 0.40f }, { 0.f, -0.5f, 0.85f }, 0.20f, 0.f };
const Grip kRoastBite { { 0.17f, -0.22f, 0.33f }, { -0.52f, 0.72f, 0.40f }, 0.70f, 0.f };

// The closed hand of player_body.glb as tools/player_hands/body.py built it: where
// the middle of a haft lies from the wrist (along the straight hand, to the palm's
// side, in m) and how much the haft leans along the fingers.
constexpr glm::vec2 kFist { 0.0859f, 0.0319f };
constexpr float kHaftLean = 0.105f;
// the looks of the body (game_mode.cpp): both hands open, both closed, only the
// right, both round a head, the left one laced with hers (the right open or closed)
enum HandsLook { kHandsOpen = 0, kHandsClosed = 1, kRightClosed = 2, kHandsHold = 3, kLeftLaced = 4, kLeftLacedRightClosed = 5 };
constexpr int kSwimLooks = 6; // game_mode.cpp: the same six in swim shorts

// The kiss: where his wrist is from the middle between her eyes, the way his
// fingers go and the way his palm looks - as (out to that side of her head, up,
// the way she faces). The heel of the hand lies at her jaw, the thumb up along the
// temple, the fingers back into her hair (fitted by tools/player_hands/hold.py).
const glm::vec3 kHoldWrist { 0.1111f, -0.0950f, -0.0493f };
const glm::vec3 kHoldFingers { -0.055f, 0.846f, -0.530f };
const glm::vec3 kHoldPalm { -0.991f, 0.017f, 0.129f };
// Beach straddle: his hands come up to her ribs while she sits over him.
const glm::vec3 kStraddleWrist { 0.17f, -0.40f, 0.00f };
const glm::vec3 kStraddleFingers { 0.15f, -0.45f, 0.85f };
const glm::vec3 kStraddlePalm { -0.95f, 0.10f, 0.25f };
// The hug: round her and onto her back, below the shoulder blades, the
// fingers across it and the palms on it. The arm round her shoulders: the
// right hand on her far shoulder, the fingers over its front.
const glm::vec3 kHugWrist { 0.12f, -0.25f, -0.22f };
const glm::vec3 kHugFingers { -0.80f, 0.35f, -0.05f };
const glm::vec3 kHugPalm { 0.f, 0.f, 1.f };
// leaning back from the hug: the hands at her waist
const glm::vec3 kWaistWrist { 0.19f, -0.62f, -0.04f };
const glm::vec3 kWaistFingers { -0.35f, -0.10f, -0.93f };
const glm::vec3 kWaistPalm { -1.f, 0.f, 0.f };
const glm::vec3 kArmWrist { -0.13f, -0.15f, -0.09f };
const glm::vec3 kArmFingers { -0.35f, -0.55f, 0.75f };
const glm::vec3 kArmPalm { 0.15f, -1.f, 0.f };

} // namespace

void App::playerHands(float dt)
{
    GameRuntime& g = m_game;
    // the tool: the one in hand, or the pickaxe for a coconut
    const vf::game::ItemDef* tool = nullptr;
    for (const vf::game::ItemDef& item : g.data.items) {
        const bool picks = std::find(item.grants.begin(), item.grants.end(), "pick") !=
                           item.grants.end();
        if (g.nailing.on() ? item.id == g.data.outhouse.hammer
            : g.nutT >= 0.f ? picks
                          : (item.id == g.state.equipped && !item.tool.empty() &&
                             g.state.heldTool(g.data) == item.tool))
            tool = &item;
    }
    const bool roast = g.roastT >= 0.f;
    if (roast)
        tool = nullptr;
    for (const auto& [id, index] : g.heldWorld) { // the others wait out of sight
        const vf::game::ItemDef* item = g.data.item(id);
        if (!item || (item->tool.empty() && id != g.data.outhouse.hammer) || item == tool)
            continue;
        const vf::voxel::MicroOccluder& o = m_microOccluders[index];
        m_microSvoPass.setWorldAnimation(
            index, glm::vec3(0.f), glm::mat3(1.f),
            { 0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
              0.5f * (o.aabbMin.z + o.aabbMax.z) },
            false);
    }
    size_t body = m_microBehaviours.size();
    for (size_t i = 0; i < m_microBehaviours.size() && i < m_microOccluders.size(); ++i)
        if (m_microOccluders[i].layerFile == kBody)
            body = i;
    static const bool noBody = [] { // the body sunk out of sight takes the tool along
        const char* e = std::getenv("VF_FP_BODY");
        return e && e[0] == '0';
    }();
    const bool shows = !noBody && g.worldReady && !g.reloadPending &&
                       (g.screen == GameScreen::Playing || g.screen == GameScreen::Inventory) &&
                       !g.player.inWater && !g.player.onTrunk && !g.player.climbing;
    g.bodyWorld = shows && body < m_microBehaviours.size() ? int(body) : -1;
    if (g.heldStroke >= 0.f) { // a script holds the stroke there, for captures
        g.swing = g.heldStroke * kWorkStroke;
        g.work = 1.f;
    }
    const vf::game::ItemDef* lit = nullptr; // the burning torch
    for (const vf::game::ItemDef& item : g.data.items)
        if (g.state.torchOn && item.tool.empty() && !item.held.empty() &&
            std::find(item.grants.begin(), item.grants.end(), "torch") != item.grants.end())
            lit = &item;
    const float walking = glm::length(glm::vec2(g.player.vel.x, g.player.vel.z));
    const bool seated = g.sitting;
    const bool nut = g.nutT >= 0.f;
    const bool kiss = shows && g.staging; // both hands are for her then
    const bool working =
        !kiss &&
        shows && tool && walking < 0.4f && (nut || g.swing < kWorkStroke + 0.5f);
    const bool held1 = shows && !kiss && (roast || (tool && !seated)),
               held2 = shows && lit && !nut && !kiss;
    const auto toward = [dt](float& v, bool on, float up, float down) {
        v += std::clamp((on ? 1.f : 0.f) - v, -down * dt, up * dt);
    };
    toward(g.work, working, 7.f, 4.f);
    toward(g.carry, held1, 4.f, 6.f);
    toward(g.torchUp, held2, 4.f, 6.f);
    // (beside her on the log his other hand stays on his knee)
    const bool besideHer = kiss && seated && g.stagingKind == vf::game::StageKind::Arm;
    toward(g.sitRest, shows && seated && (!kiss || besideHer), 2.f, 6.f);
    if (g.heldStroke >= 0.f) { // a script holds the stroke there, for captures
        g.swing = g.heldStroke * kWorkStroke;
        g.work = g.carry = 1.f;
    }
    const auto worldOf = [&](const vf::game::ItemDef* item) {
        const auto at = item ? g.heldWorld.find(item->id) : g.heldWorld.end();
        return at == g.heldWorld.end() ? -1 : int(at->second);
    };
    const auto parked = [&](const std::string& file) {
        for (size_t i = 0; !file.empty() && i < m_microOccluders.size(); ++i)
            if (m_microOccluders[i].layerFile == file)
                return int(i);
        return -1;
    };
    const vf::game::FireDef::Roast& over_fire = g.data.fire.roast;
    const int cobs[3] = { parked(over_fire.raw), parked(over_fire.done), parked(over_fire.stick) };
    // (it browns over the flames; and she takes the one that is for her off the stick)
    const bool forHer = roast && g.offerT >= 0.f && !g.roastFor.empty();
    const bool taken = forHer && std::find(g.state.inventory.begin(), g.state.inventory.end(), g.roastFor) ==
                                     g.state.inventory.end();
    const int cob = !roast ? -1 : cobs[taken ? 2 : g.roastT > kRoastOut + 0.65f * over_fire.seconds ? 1 : 0];
    const int toolWorld = roast ? cob : worldOf(tool), torchWorld = worldOf(lit);
    const auto footOf = [&](int index) { // the middle of its foot, where it is parked
        if (const auto box = m_glbBoxes.find(index); box != m_glbBoxes.end())
            return box->second.first + box->second.second * glm::vec3(0.5f, 0.f, 0.5f);
        const vf::voxel::MicroOccluder& o = m_microOccluders[size_t(index)];
        return glm::vec3(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                         0.5f * (o.aabbMin.z + o.aabbMax.z));
    };
    const auto putAway = [&](int index) {
        if (index >= 0)
            m_microSvoPass.setWorldAnimation(size_t(index), glm::vec3(0.f), glm::mat3(1.f),
                                             footOf(index), false);
    };
    for (const int i : cobs)
        if (i != cob)
            putAway(i);
    // a hand for an animal (animals_care.cpp): the left, or the right one beside a torch
    const int wisp = parked(g.data.animals.hayHeld);
    putAway(wisp);
    const bool caring = g.care.t >= 0.f && shows && !kiss && !roast && !nut && !(lit && tool);
    const float care = caring ? ease((g.care.t - 0.35f) / 0.5f) * ease((g.care.seconds - g.care.t) / 0.45f) : 0.f;
    const bool hasBody = body < m_microBehaviours.size();
    // his swim shorts: the same hand looks once more, six further on
    const bool outing = g.mind.swimAt >= 0.f || sophiaDiving() || sophiaSunning();
    const float toHer = m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size()
                                && size_t(m_sophiaMicro) < m_microOccluders.size()
                            ? [&] {
                                  const vf::voxel::MicroOccluder& o = m_microOccluders[size_t(m_sophiaMicro)];
                                  const glm::vec3 at = 0.5f * (o.aabbMin + o.aabbMax)
                                                       + m_microBehaviours[size_t(m_sophiaMicro)].renderOffset();
                                  return glm::length(glm::vec2(at.x - g.player.pos.x, at.z - g.player.pos.z));
                              }()
                            : 1e9f;
    m_heSwimClothes = vf::game::heWearsSwim(g.player.inWater, g.lieAt >= 0.f, outing, toHer, m_heSwimClothes);
    const int dressed = m_heSwimClothes ? kSwimLooks : 0;
    const bool free = (toolWorld < 0 || (kiss && g.carry <= 0.f)) &&
                      (torchWorld < 0 || (kiss && g.torchUp <= 0.f));
    const float inHers = shows && !kiss ? ease(g.mind.hands.up()) : 0.f; // hand in hand with her
    if (!shows || !hasBody || (free && !kiss && g.sitRest <= 0.f && inHers <= 0.f && care <= 0.f)) {
        putAway(toolWorld);
        putAway(torchWorld);
        if (hasBody)
            m_microSvoPass.setGlbLook(body, dressed + kHandsOpen);
        return;
    }
    if (kiss && free) {
        putAway(toolWorld);
        putAway(torchWorld);
    }
    const bool laced = !lit && g.mind.handSide < 0.f && inHers > 0.5f; // her fingers are between his
    const bool rightClosed = nut || (roast && !lit) || (tool && !lit && g.work < 0.02f);
    m_microSvoPass.setGlbLook(body, dressed + (laced && (free || rightClosed) ? (free ? kLeftLaced : kLeftLacedRightClosed)
                                    : kiss && free ? kHandsHold
                                    : free ? kHandsOpen
                                    : rightClosed ? kRightClosed
                                                  : kHandsClosed));
    vf::voxel::MicroBehaviour& b = m_microBehaviours[body];
    // the arm bones, right side first (-x of a body facing +z)
    int upper[2] = { -1, -1 }, fore[2] = { -1, -1 }, palm[2] = { -1, -1 }, chest = -1;
    for (size_t k = 0; k < b.rig.bones.size(); ++k) {
        const vf::voxel::MicroBone& bone = b.rig.bones[k];
        if (bone.role != vf::voxel::BoneRole::Arm || bone.parent < 0)
            continue;
        const int side = bone.a.x < b.rig.center.x ? 0 : 1;
        if (b.rig.bones[size_t(bone.parent)].role == vf::voxel::BoneRole::Arm) {
            fore[side] = int(k);
        } else {
            upper[side] = int(k);
            chest = bone.parent;
        }
    }
    glm::vec3 wrist[2] {};
    for (size_t k = 0; k < b.rig.bones.size(); ++k)
        for (int side = 0; side < 2; ++side)
            if (b.rig.bones[k].role == vf::voxel::BoneRole::Hand &&
                b.rig.bones[k].parent == fore[side]) {
                wrist[side] = b.rig.bones[k].a;
                palm[side] = int(k);
            }
    const size_t bones = b.rig.bones.size();
    if (upper[0] < 0 || upper[1] < 0 || fore[0] < 0 || fore[1] < 0 || palm[0] < 0 || palm[1] < 0 ||
        b.boneRot.size() != bones || b.boneXform.size() != bones) {
        putAway(toolWorld);
        putAway(torchWorld);
        return;
    }
    // each hand at rest (arm hanging straight into it, palm to the body): where a
    // haft lies in the closed fist, which way it runs, and the fingers across it
    glm::vec3 fist[2], haftRest[2], acrossRest[2];
    for (int side = 0; side < 2; ++side) {
        const glm::vec3 f = glm::normalize(wrist[side] - b.rig.bones[size_t(fore[side])].a);
        const glm::vec3 t = glm::normalize(glm::vec3(0.f, 0.f, 1.f) - f * f.z);
        glm::vec3 in(side == 0 ? 1.f : -1.f, 0.f, 0.f);
        in -= f * glm::dot(in, f);
        in = glm::normalize(in - t * glm::dot(in, t));
        fist[side] = playerSize(g.data.player.eye) * (f * kFist.x + in * kFist.y);
        haftRest[side] = glm::normalize(t + f * kHaftLean);
        acrossRest[side] = glm::normalize(f - t * kHaftLean);
    }

    const glm::vec3 fwd = m_camera.forward(), right = m_camera.right();
    const glm::vec3 up = glm::normalize(glm::cross(right, fwd));
    const auto world = [&](const glm::vec3& v) { return right * v.x + up * v.y + fwd * v.z; };
    // the step goes into the hands, a little
    const float gait = std::clamp(walking / 3.f, 0.f, 1.4f);
    const float beat = g.player.walked * 3.6f;
    const glm::vec3 sway(0.007f * gait * std::sin(beat),
                         -0.008f * gait * std::abs(std::cos(beat)) +
                             0.002f * std::sin(g.time * 1.6f), 0.f);

    // the pose the body has anyway, as turns against the parent
    std::vector<glm::mat3> local(bones), rot;
    std::vector<glm::vec3> xform;
    glm::vec3 drift(0.f);
    for (size_t k = 0; k < bones; ++k) {
        const int parent = b.rig.bones[k].parent;
        local[k] = parent >= 0 ? glm::transpose(b.boneRot[size_t(parent)]) * b.boneRot[k]
                               : b.boneRot[k];
        if (parent < 0)
            drift = b.boneXform[k] - (b.rig.bones[k].a - b.boneRot[k] * b.rig.bones[k].a);
    }
    const float w = ease(g.work), c = ease(g.carry), l = ease(g.torchUp);
    const float hold = kiss && free ? g.shot.hands : 0.f;
    const float hers = m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size()
                           ? sophiaSize(m_microBehaviours[size_t(m_sophiaMicro)].scale)
                           : 1.f;
    const float sit = g.sitRest;
    for (size_t k = 0; k < bones; ++k)
        if (b.rig.bones[k].name == "spine" || b.rig.bones[k].name == "chest")
            local[k] = local[k] * vf::voxel::boneEulerMatrix({ 13.f * w, 0.f, 0.f });
    // the shoulders come forward into the work (the arms only: the chest that
    // close to the eyes would cut into the view)
    const glm::vec3 ahead(fwd.x, 0.f, fwd.z);
    const glm::vec3 over =
        b.dirToLocal(glm::dot(ahead, ahead) > 1e-6f ? glm::normalize(ahead) : right) *
        std::max(kBendOver * std::max(c, l),
                 hold * (g.stagingKind == vf::game::StageKind::Kiss  ? kLeanIn
                         : g.stagingKind == vf::game::StageKind::Hug ? 0.14f
                                                                     : 0.f));
    const auto compose = [&] {
        vf::voxel::composeBoneChain(b.rig, local, rot, xform);
        for (size_t k = 0; k < bones; ++k) {
            xform[k] += drift;
            for (int at = int(k); at >= 0; at = b.rig.bones[size_t(at)].parent)
                if (at == upper[0] || at == upper[1]) {
                    xform[k] += over;
                    break;
                }
        }
    };
    compose();
    const auto wristAt = [&](int k) {
        return b.toWorld(rot[size_t(fore[k])] * wrist[k] + xform[size_t(fore[k])]);
    };
    const auto gripAt = [&](int k) {
        return wristAt(k) + b.renderRot() * rot[size_t(palm[k])] * fist[k];
    };
    // bring one hand's fist to `at`, closed round a haft that runs `along`, as
    // far as `much` says; the rest is the arm as it hangs
    const auto reach = [&](int k, const glm::vec3& at, const glm::vec3& along, float much) {
        const float out = k == 0 ? 1.f : -1.f;
        const size_t u = size_t(upper[k]), f = size_t(fore[k]), h = size_t(palm[k]);
        const glm::mat3 rest[3] = { local[u], local[f], local[h] };
        glm::vec3 off = fwd * 0.07f; // from the wrist to the middle of the fist
        const glm::mat3 toChest = glm::transpose(rot[size_t(chest)]);
        const glm::vec3 chestAt = xform[size_t(chest)] + over;
        for (int pass = 0; pass < 4; ++pass) {
            const vf::voxel::ArmPose pose = vf::voxel::reachArm(
                b.rig.bones[u].a, b.rig.bones[f].a, wrist[k],
                toChest * (b.toLocal(at - off) - chestAt),
                toChest * b.dirToLocal(right * (0.75f * out) - up - fwd * 0.25f));
            local[u] = pose.upper;
            local[f] = pose.fore;
            local[h] = glm::mat3(1.f);
            compose();
            // the hand carries on from the forearm, its haft turned along `along`
            const glm::vec3 haft = b.dirToLocal(along);
            glm::vec3 go = rot[f] * glm::normalize(wrist[k] - b.rig.bones[f].a);
            go -= haft * glm::dot(go, haft);
            if (glm::length(go) < 0.05f)
                break;
            go = glm::normalize(go);
            const glm::mat3 from(acrossRest[k], haftRest[k],
                                 glm::cross(acrossRest[k], haftRest[k]));
            const glm::mat3 to(go, haft, glm::cross(go, haft));
            local[h] = glm::transpose(rot[f]) * to * glm::transpose(from);
            compose();
            off = gripAt(k) - wristAt(k);
        }
        if (much < 1.f) {
            const size_t ids[3] = { u, f, h };
            for (int q = 0; q < 3; ++q)
                local[ids[q]] = glm::mat3_cast(glm::slerp(
                    glm::normalize(glm::quat_cast(rest[q])),
                    glm::normalize(glm::quat_cast(local[ids[q]])), much));
            compose();
        }
    };
    // a held thing lies where the fist really got to
    const auto lay = [&](int index, const glm::vec3& foot, const glm::vec3& haft, float roll = 0.f) {
        // the edge leads: ahead with the haft upright, down with it level
        const glm::vec3 square = glm::normalize(glm::cross(haft, right));
        const glm::vec3 lead = square * std::cos(roll) + glm::cross(haft, square) * std::sin(roll);
        const glm::mat3 R(glm::cross(haft, lead), haft, lead);
        const glm::vec3 model = footOf(index);
        m_microSvoPass.setWorldAnimation(size_t(index), foot - model, R, model, true);
    };
    const auto lengthOf = [&](int index) {
        if (const auto box = m_glbBoxes.find(index); box != m_glbBoxes.end())
            return box->second.second.y;
        const vf::voxel::MicroOccluder& o = m_microOccluders[size_t(index)];
        return o.aabbMax.y - o.aabbMin.y;
    };

    // bring one hand's wrist to `at`, its fingers along `fingers` and its palm
    // looking along `facing` (both in the world), as far as `much` says
    const auto place = [&](int k, const glm::vec3& at, const glm::vec3& fingers,
                           const glm::vec3& facing, float much, const glm::vec3& pole, float foreTurns = 0.f) {
        const float out = k == 0 ? 1.f : -1.f;
        const size_t u = size_t(upper[k]), f = size_t(fore[k]), h = size_t(palm[k]);
        const size_t ids[3] = { u, f, h };
        const glm::mat3 rest[3] = { local[u], local[f], local[h] };
        const glm::mat3 toChest = glm::transpose(rot[size_t(chest)]);
        const vf::voxel::ArmPose pose = vf::voxel::reachArm(
            b.rig.bones[u].a, b.rig.bones[f].a, wrist[k],
            toChest * (b.toLocal(at) - xform[size_t(chest)] - over),
            toChest * b.dirToLocal(pole));
        local[u] = pose.upper;
        local[f] = pose.fore;
        local[h] = glm::mat3(1.f);
        compose();
        // the hand: fingers, palm, and the thumb's side square to both
        const glm::vec3 along = glm::normalize(wrist[k] - b.rig.bones[f].a);
        const glm::vec3 thumb = glm::normalize(glm::vec3(0.f, 0.f, 1.f) - along * along.z);
        const auto frame = [&](const glm::vec3& g, glm::vec3 inward) {
            inward = glm::normalize(inward - g * glm::dot(inward, g));
            return glm::mat3(g, inward, glm::cross(g, inward));
        };
        const glm::mat3 from = frame(along, glm::cross(thumb, along) * out);
        const glm::mat3 to = frame(glm::normalize(b.dirToLocal(fingers)), b.dirToLocal(facing));
        local[h] = glm::transpose(rot[f]) * to * glm::transpose(from);
        if (foreTurns > 0.f) { // the forearm turns along with the hand, that far
            const glm::quat t = glm::normalize(glm::quat_cast(local[h]));
            const float turn =
                std::remainder(2.f * std::atan2(glm::dot(glm::vec3(t.x, t.y, t.z), along), t.w), 6.28318531f);
            const glm::mat3 share = glm::mat3_cast(glm::angleAxis(foreTurns * turn, along));
            local[f] = local[f] * share;
            local[h] = glm::transpose(share) * local[h];
        }
        for (int q = 0; q < 3; ++q)
            local[ids[q]] = glm::mat3_cast(glm::slerp(
                glm::normalize(glm::quat_cast(rest[q])),
                glm::normalize(glm::quat_cast(local[ids[q]])), much));
        compose();
    };
    // where she can lay her head and her hands as she leans on him
    g.hisSeatKnown = besideHer;
    if (besideHer) {
        const int near = g.armLeft ? 1 : 0;
        const auto at = [&](size_t q) { return b.toWorld(rot[q] * b.rig.bones[q].a + xform[q]); };
        g.hisShoulder = at(size_t(upper[near]));
        glm::vec3 hip(0.f), knee(0.f);
        for (size_t q = 0; q < bones; ++q) {
            const vf::voxel::MicroBone& bone = b.rig.bones[q];
            if ((bone.a.x < b.rig.center.x ? 0 : 1) != near)
                continue;
            if (bone.name.rfind("thigh", 0) == 0)
                hip = at(q);
            else if (bone.name.rfind("shin", 0) == 0)
                knee = at(q);
        }
        static const bool trace = std::getenv("VF_TRACE_NESTLE") != nullptr;
        if (trace && m_frameIdx % 20 == 0)
            spdlog::info("nestle: his hip {:.2f} {:.2f} {:.2f} knee {:.2f} {:.2f} {:.2f} seat {:.2f} {:.2f} {:.2f}",
                         double(hip.x), double(hip.y), double(hip.z), double(knee.x), double(knee.y), double(knee.z),
                         double(g.sitPos.x), double(g.sitPos.y), double(g.sitPos.z));
        const glm::vec3 toHer(-std::cos(b.heading) * (near == 0 ? 1.f : -1.f), 0.f,
                              std::sin(b.heading) * (near == 0 ? 1.f : -1.f));
        // (over her other arm, which lies along his thigh)
        g.hisLap = glm::mix(hip, knee, 0.82f) + glm::vec3(0.f, 0.145f, 0.f) + 0.11f * toHer;
        g.hisLapHead = glm::mix(hip, knee, 0.50f) + glm::vec3(0.f, 0.165f, 0.f) - 0.01f * toHer;
        g.hisKnee = glm::mix(hip, knee, 0.92f) + glm::vec3(0.f, 0.085f, 0.f) + 0.02f * toHer;
    }
    if (hold > 0.f)
        for (int k = 0; k < 2; ++k) {
            const float out = k == 0 ? 1.f : -1.f;
            const auto ofHead = [&](const glm::vec3& v) {
                return hers * (g.kissHead * glm::vec3(v.x * out, v.y, v.z));
            };
            const vf::game::StageKind kind = g.stagingKind;
            const bool beside = kind == vf::game::StageKind::Arm && g.sitting;
            if (kind == vf::game::StageKind::Arm && k != (beside && g.armLeft ? 1 : 0))
                continue; // the other hand stays at his side
            if (beside) { // behind her back to her far arm, the hand lying on it
                const glm::vec3 back(-std::sin(b.heading), 0.f, -std::cos(b.heading)); // (behind him)
                const glm::vec3 fingers = glm::normalize(0.55f * g.armDown - back); // round it, to the front
                const glm::vec3 home = g.armOn - 0.045f * fingers;
                if (g.lap > 0.f) { // from her back over onto the shoulder she does not lie on
                    const float l2 = ease(g.lap);
                    const glm::vec3 away(g.armLeft ? std::cos(b.heading) : -std::cos(b.heading), 0.f,
                                         g.armLeft ? -std::sin(b.heading) : std::sin(b.heading));
                    const glm::vec3 along = glm::normalize(away - 0.35f * back);
                    const glm::vec3 over = g.herTop + glm::vec3(0.f, 0.055f, 0.f) - 0.075f * along;
                    place(k, glm::mix(home, over, l2) + glm::vec3(0.f, 0.12f * 4.f * l2 * (1.f - l2), 0.f),
                          glm::normalize(glm::mix(fingers, along, l2)), glm::mix(-g.armOut, glm::vec3(0.f, -1.f, 0.f), l2),
                          1.f, glm::mix(back + glm::vec3(0.f, 0.25f, 0.f), away * 0.5f + back * 0.6f, l2));
                    continue;
                }
                const glm::vec3 behind = 0.22f * back - g.armOut * 0.25f;
                place(k, home + behind * (1.f - hold), fingers, -g.armOut, ease(hold * 1.6f),
                      back + glm::vec3(0.f, 0.25f, 0.f));
                continue;
            }
            const float bk = g.shot.back;
            const glm::vec3 wristAt = kind == vf::game::StageKind::Kiss ? kHoldWrist
                                      : kind == vf::game::StageKind::Straddle ? kStraddleWrist
                                      : kind == vf::game::StageKind::Hug ? glm::mix(kHugWrist, kWaistWrist, bk)
                                                                          : kArmWrist;
            const glm::vec3 fingers = kind == vf::game::StageKind::Kiss ? kHoldFingers
                                      : kind == vf::game::StageKind::Straddle ? kStraddleFingers
                                      : kind == vf::game::StageKind::Hug ? glm::mix(kHugFingers, kWaistFingers, bk)
                                                                          : kArmFingers;
            const glm::vec3 facing = kind == vf::game::StageKind::Kiss ? kHoldPalm
                                     : kind == vf::game::StageKind::Straddle ? kStraddlePalm
                                     : kind == vf::game::StageKind::Hug ? glm::mix(kHugPalm, kWaistPalm, bk)
                                                                         : kArmPalm;
            // from below the view up to her
            place(k, g.kissEyes + ofHead(wristAt) + ofHead({ 0.06f, -0.16f, 0.05f }) * (1.f - hold),
                  ofHead(fingers), ofHead(facing), ease(hold * 1.6f),
                  // round her shoulders the elbow goes behind her neck
                  kind == vf::game::StageKind::Arm ? g.kissHead * glm::vec3(0.f, 0.45f, -1.f)
                                                   : right * (0.55f * out) - up);
        }
    // hand in hand: the one at her side goes to where the two meet (sophia_handhold.cpp)
    if (inHers > 0.f && m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size()) {
        const vf::voxel::MicroBehaviour& her = m_microBehaviours[size_t(m_sophiaMicro)];
        glm::vec3 toHer = her.toWorld(her.rig.center) - g.player.pos;
        toHer.y = 0.f;
        toHer /= std::max(glm::length(toHer), 1e-3f);
        const glm::vec3 way(g.mind.handDir.x, 0.f, g.mind.handDir.y);
        const glm::vec3 fingers = glm::normalize(glm::vec3(0.f, -1.f, 0.f) + 0.35f * way + 0.2f * toHer);
        const int hand = g.mind.handSide < 0.f ? 1 : 0;
        glm::vec3 to = sophiaHandsMeet(her) - 0.085f * fingers - 0.018f * toHer;
        if (hand == 1) { // his left: laced with her fingers
            const vf::game::HandLay his = vf::game::laceHands(sophiaHandsMeet(her), toHer, way).his;
            to = his.wrist;
            place(1, to, his.fingers, his.palm, inHers, -way, 0.5f);
        } else {
            place(0, to, fingers,
                  glm::normalize(toHer + 0.25f * way), inHers, -way);
        }
        glm::vec3& give = g.mind.handGive;
        if (inHers > 0.98f) // where his arm ends short of it she comes that far
            give += std::min(1.f, 10.f * dt) *
                    (b.toWorld(rot[size_t(palm[hand])] * wrist[hand] + xform[size_t(palm[hand])]) - to);
        give *= std::max(0.f, 1.f - 0.5f * dt);
        if (const float l = glm::length(give); l > 0.2f)
            give *= 0.2f / l;
    }
    // seated, a hand with nothing to do rests on its knee
    if (sit > 0.f)
        for (int k = 0; k < 2; ++k) {
            if ((k == 0 && toolWorld >= 0 && c > 0.f) || (k == 1 && torchWorld >= 0 && l > 0.f))
                continue;
            int thigh = -1, shin = -1;
            for (size_t q = 0; q < bones; ++q) {
                const vf::voxel::MicroBone& bone = b.rig.bones[q];
                if ((bone.a.x < b.rig.center.x ? 0 : 1) != k)
                    continue;
                if (bone.name.rfind("thigh", 0) == 0)
                    thigh = int(q);
                else if (bone.name.rfind("shin", 0) == 0)
                    shin = int(q);
            }
            if (thigh < 0 || shin < 0)
                continue;
            const auto at = [&](int q) {
                return b.toWorld(rot[size_t(q)] * b.rig.bones[size_t(q)].a + xform[size_t(q)]);
            };
            const glm::vec3 hip = at(thigh), knee = at(shin);
            const glm::vec3 lap = glm::normalize(knee - hip);
            const glm::vec3 down(0.f, -1.f, 0.f);
            const glm::vec3 side(-std::cos(b.heading), 0.f, std::sin(b.heading)); // his right, wherever he looks
            const float out = k == 0 ? 1.f : -1.f;
            const bool round = besideHer && k == (g.armLeft ? 1 : 0); // (that arm is round her)
            // his free hand goes over to hers, which lies on his near thigh
            const float over2 = besideHer && !round ? ease((hold - 0.25f) / 0.75f) * (1.f - ease(g.lap * 2.f)) : 0.f;
            const glm::vec3 across = glm::normalize(-0.85f * out * side + 0.55f * lap);
            // (on top of her near hand, where it is, not in it: her right one when she sits at his left)
            const glm::vec3 onHers = g.herPalms[g.armLeft ? 0 : 1];
            place(k, glm::mix(knee - lap * 0.03f + glm::vec3(0.f, 0.07f, 0.f),
                              onHers + glm::vec3(0.f, 0.055f, 0.f) - 0.09f * across, over2) +
                         glm::vec3(0.f, 0.10f * over2 * (1.f - over2) * 4.f, 0.f),
                  glm::normalize(glm::mix(lap + down * 0.45f, across + down * 0.12f, over2)), down,
                  ease(sit) * (round ? 1.f - ease(hold * 1.6f) : 1.f),
                  // (the elbow beside him; before him as he reaches over, or it went into his shirt)
                  side * (out * (1.f - 0.4f * over2)) + down * 0.4f + lap * (1.3f * over2));
        }
    if (roast && toolWorld >= 0) {
        const vf::game::FireDef& pit = g.data.fire;
        const float eat = ease((g.roastT - kRoastOut - over_fire.seconds) / 0.7f);
        const float out = ease(g.roastT / kRoastOut);
        glm::vec3 ahead2 = pit.pos - m_camera.pos;
        ahead2.y = 0.f;
        ahead2 = glm::length(ahead2) > 0.05f ? glm::normalize(ahead2) : fwd;
        const glm::vec3 side = glm::normalize(glm::cross(ahead2, glm::vec3(0.f, 1.f, 0.f)));
        const auto level = [&](const glm::vec3& v) {
            return side * v.x + glm::vec3(0.f, v.y, 0.f) + ahead2 * v.z;
        };
        const glm::vec3 over = m_camera.pos + level(kRoastHold.at + sway) +
                               glm::vec3(0.f, 0.004f * std::sin(g.time * 1.3f), 0.f);
        const glm::vec3 fire = pit.pos + glm::vec3(0.f, kRoastOver + 0.012f * std::sin(g.time * 0.9f), 0.f);
        // he bites into it: a little nod of the cob towards him
        const float bite = eat * 0.03f * std::max(0.f, std::sin((g.roastT - kRoastOut) * 5.2f));
        const glm::vec3 hand = glm::mix(over, m_camera.pos + world(kRoastBite.at) - fwd * bite, eat) -
                               up * (0.25f * (1.f - out));
        const glm::vec3 haft = glm::normalize(glm::mix(
            glm::normalize(glm::mix(level(kRoastHold.haft) + glm::vec3(0.f, 0.6f * (1.f - out), 0.f),
                                    glm::normalize(fire - over), out)),
            glm::normalize(world(kRoastBite.haft)), eat));
        const float held = glm::mix(kRoastHold.right, kRoastBite.right, eat);
        glm::vec3 lips;
        if (forHer && sophiaMouthAt(lips)) { // held out before her chest, where her right hand gets at it
            const float to = ease(g.offerT / kGiveOut) * (1.f - ease((g.offerT - kGiveBack) / (kGiveEnd - kGiveBack)));
            const float length = lengthOf(toolWorld);
            const glm::vec3 there = glm::vec3(lips.x - m_camera.pos.x, 0.f, lips.z - m_camera.pos.z);
            const glm::vec3 level2 = glm::length(there) > 0.05f ? glm::normalize(there) : fwd;
            const glm::vec3 aside = glm::normalize(glm::cross(level2, glm::vec3(0.f, 1.f, 0.f)));
            const glm::vec3 middle = lips - level2 * 0.30f - glm::vec3(0.f, 0.11f, 0.f) - aside * 0.07f;
            glm::vec3 from = m_camera.pos + aside * 0.17f + level2 * 0.30f; // (lower for her on the ground)
            from.y = std::clamp(middle.y + 0.10f, m_camera.pos.y - 0.85f, m_camera.pos.y - 0.36f);
            const glm::vec3 haft2 = glm::normalize(middle - from);
            const float half = 0.5f * over_fire.length;
            const float grip2 = std::clamp((length - half - glm::distance(middle, from)) / length, 0.12f, 0.70f);
            const glm::vec3 along = glm::normalize(glm::mix(haft, haft2, to));
            const float grip = glm::mix(held, grip2, to);
            const glm::vec3 at = glm::mix(hand, middle + haft2 * (half - (1.f - grip2) * length), to);
            reach(0, at, along, c);
            const glm::vec3 foot = gripAt(0) - along * (grip * length);
            lay(toolWorld, foot, along, 1.15f * g.roastT);
            if (!taken) {
                g.cobTip = foot + along * length;
                g.cobAlong = along;
            }
        } else if (g.offerT >= 0.f && sophiaMouthAt(lips)) { // the cob to her lips, held near its end
            const float to = ease(g.offerT / kOfferOut) * (1.f - ease((g.offerT - kOfferBack) / (kOfferEnd - kOfferBack)));
            const float length = lengthOf(toolWorld);
            const glm::vec3 from = m_camera.pos + world({ 0.20f, -0.30f, 0.30f });
            const glm::vec3 way = glm::normalize(lips - from);
            // its side to her mouth, not its tip: it comes slantwise from his right
            const glm::vec3 across = glm::normalize(way * 0.72f + world({ -0.62f, 0.12f, 0.f }));
            const glm::vec3 end = lips - way * 0.02f + across * 0.045f;
            const glm::vec3 along = glm::normalize(glm::mix(haft, across, to));
            const float grip = glm::mix(held, 0.18f, to);
            const glm::vec3 at = glm::mix(hand, end - along * ((1.f - grip) * length), to);
            reach(0, at, along, c);
            lay(toolWorld, gripAt(0) - along * (grip * length), along, 1.15f * g.roastT);
        } else {
        reach(0, hand, haft, c);
        lay(toolWorld, gripAt(0) - haft * (held * lengthOf(toolWorld)), haft, 1.15f * g.roastT);
        }
    } else if (toolWorld >= 0 && (tool || nut) && !(kiss && free)) {
        const float t = g.swing / kWorkStroke;
        const bool saw = !nut && !g.data.felling.saw.empty() && tool->tool == g.data.felling.saw;
        const bool hammer = !nut && !saw && tool->id == g.data.outhouse.hammer; // in one hand
        const Grip carried = saw ? kSawCarry : kCarry;
        Grip grip = carried;
        const Grip at = nut ? nutStroke(t) : saw ? sawStroke(t) : hammer ? hammerStroke(t) : tool->tool == "dig" ? digStroke(t) : chopStroke(t);
        if (w > 0.f)
            grip = blend(carried, at, w);
        // before the tool is up it comes from below
        const glm::vec3 hand = m_camera.pos + world(grip.at + sway * (1.f - w)) -
                               up * (0.25f * (1.f - c));
        const glm::vec3 haft = world(grip.haft);
        const float length = lengthOf(toolWorld);
        reach(0, hand, haft, c);
        const glm::vec3 foot = gripAt(0) - haft * (grip.right * length);
        if (nut) { // the left hand holds it up, palm to the sky, thumb ahead
            reach(1, m_camera.pos + world({ -0.06f, -0.085f, 0.40f }), fwd, w);
            g.nutPos = gripAt(1);
        } else if (!lit && !saw && !hammer && w > 0.f) { // the left takes hold of the haft too
            reach(1, foot + haft * (grip.left * length), haft, w);
        }
        lay(toolWorld, foot, haft, saw ? kSawTurn : 0.f);
    }
    if (torchWorld >= 0 && !(kiss && free)) {
        if (held2 || l > 0.f) {
            const glm::vec3 haft = glm::normalize(
                world(kTorch.haft) + right * (0.03f * std::sin(g.time * 2.1f)));
            reach(1, m_camera.pos + world(kTorch.at - sway) - up * (0.25f * (1.f - l)), haft, l);
            lay(torchWorld, gripAt(1) - haft * (kTorch.left * lengthOf(torchWorld)), haft);
        } else {
            putAway(torchWorld);
        }
    }
    if (care > 0.f && animalOf(g.care.animal)) {
        const int k = lit ? 0 : 1;
        const vf::voxel::MicroBehaviour& a = m_microBehaviours[size_t(g.care.animal)];
        const glm::vec3 level = glm::normalize(glm::vec3(fwd.x, 0.f, fwd.z) + 1e-4f * right);
        const glm::vec3 aside = right * (k == 0 ? 1.f : -1.f), sky(0.f, 1.f, 0.f);
        if (g.care.kind == GameRuntime::Care::Kind::Feed) { // the wisp held out, low
            const glm::vec3 at = m_camera.pos + level * 0.52f + aside * 0.08f - sky * 0.30f;
            const glm::vec3 haft = glm::normalize(level * 0.75f + sky * 0.55f - aside * 0.25f);
            g.care.hand = at + haft * 0.12f;
            reach(k, at, haft, care);
            if (wisp >= 0)
                lay(wisp, gripAt(k) - haft * (0.35f * lengthOf(wisp)), haft);
        } else { // along its coat, to and fro; at the udder in short pulls
            const bool milks = g.care.kind == GameRuntime::Care::Kind::Milk;
            const glm::vec3 along(std::sin(a.heading), 0.f, std::cos(a.heading));
            const float beat2 = std::sin(g.care.t * (milks ? 9.f : 4.2f));
            const glm::vec3 fingers = glm::normalize(level - sky * 0.35f);
            glm::vec3 on = a.toWorld(g.care.at) + along * (milks ? 0.f : 0.11f * beat2) + sky * (milks ? 0.03f * beat2 : 0.03f);
            const glm::vec3 far = on - m_camera.pos; // no further than his arm goes
            on = m_camera.pos + far * std::min(1.f, 0.95f / std::max(glm::length(far), 1e-3f));
            g.care.hand = on;
            place(k, on - fingers * 0.09f, fingers, -sky + 0.3f * level, care, aside * 0.7f - sky * 0.5f - level * 0.3f);
        }
    }
    if (free && care <= 0.f) // (a tool lies where the hands are)
        clearArms(1, int(body), rot, xform, m_sophiaMicro, dt);
    b.boneRot = rot;
    b.boneXform = xform;
    m_microSvoPass.setBoneRotations(body, b.boneRot, b.boneXform);
}

// The cob over the fire: he holds the stick out, turns it, and eats it when it is
// brown. A step away and he takes it back, still raw.
// The grilled cob in his hand, not yet eaten up, and her beside him, awake and free.
bool App::gameCanOffer() const
{
    const GameRuntime& g = m_game;
    const vf::game::FireDef::Roast& roast = g.data.fire.roast;
    glm::vec3 lips;
    return g.roastT >= kRoastOut + roast.seconds + 1.2f && !g.offered && !roast.offer.empty() &&
           !g.chatting && !g.staging && g.state.has("done:sophia_talk") && g.herBed < 0.f &&
           sophiaMouthAt(lips) && glm::distance(lips, m_camera.pos) < 2.4f;
}

void App::playerRoastTick(float dt, GameKeys& keys)
{
    GameRuntime& g = m_game;
    if (g.roastT < 0.f)
        return;
    const vf::game::FireDef& fire = g.data.fire;
    const float brown = kRoastOut + fire.roast.seconds;
    const float was = g.roastT;
    if (was < brown && was > 0.3f && glm::length(keys.move) > 0.1f) {
        g.roastT = -1.f;
        return;
    }
    if (!g.state.canRoast(g.data) && was < brown + 0.5f) { // the fire is out
        g.roastT = -1.f;
        return;
    }
    keys.move = glm::vec2(0.f);
    keys.jump = keys.dig = false;
    glm::vec3 lips;
    const bool forHer = !g.roastFor.empty();
    if ((g.offerT >= 0.f || forHer || gameCanOffer()) && sophiaMouthAt(lips)) // the smell turns her to him
        m_microBehaviours[size_t(m_sophiaMicro)].converse({ m_camera.pos.x - lips.x, m_camera.pos.z - lips.z }, 1.5f);
    if (g.offerT >= 0.f && sophiaMouthAt(lips)) {
        // he turns to her, goes the last step, and holds it to her mouth
        const glm::vec3 to = lips - m_camera.pos;
        const float level = std::hypot(to.x, to.z), k = 1.f - std::exp(-5.f * dt);
        m_camera.yaw += std::remainder(std::atan2(to.z, to.x) - m_camera.yaw, 6.2831853f) * k;
        m_camera.pitch += (std::atan2(to.y - (forHer ? 0.17f : 0.08f), level) - m_camera.pitch) * k;
        g.offerWalk = level > (forHer ? kGiveNear : kOfferNear) && !g.sitting && g.offerT < 0.1f && g.offerStep < 2.5f;
        if (g.offerWalk) { // (gameUpdate moves him)
            g.offerStep += dt;
            return;
        }
        const float before = g.offerT;
        g.offerT += dt;
        const auto now = [&](float at) { return before < at && g.offerT >= at; };
        if (forHer) { // she takes it, the stick is his (sophia_corn.cpp)
            if (now(kGiveHers))
                g.mind.cob = g.mind.cobPause = 0.f;
            if (g.offerT >= kGiveEnd) {
                g.offerT = g.roastT = -1.f;
                g.roastFor.clear();
            }
            return;
        }
        if (now(kOfferBite)) {
            g.audio.playOr("eat", "pickup");
            g.state.her.fed = std::min(1.f, g.state.her.fed + 0.35f);
            sophiaNoteEvent("he held his grilled corn out to you and you took a bite; it was tasty");
            sophiaRegardNote("gift", "(a bite of his grilled corn)");
        }
        if (now(kOfferBack)) {
            m_sophiaSmileFor = std::max(m_sophiaSmileFor, 5.f);
            const auto& thanks = g.data.fire.roast.thanks;
            if (!thanks.empty())
                sophiaUtter(thanks[size_t(g.thanked++) % thanks.size()], "");
        }
        if (g.offerT >= kOfferEnd)
            g.offerT = -1.f;
        return;
    }
    if (forHer && g.roastT >= brown + 0.3f) { // it is brown: he holds it out to her
        if (!g.staging && g.herBed < 0.f && sophiaMouthAt(lips) && glm::distance(lips, m_camera.pos) < 3.f) {
            g.offerT = g.offerStep = 0.f;
            g.offered = true;
            return;
        }
        g.roastFor.clear(); // (she has gone: he eats it himself)
    }
    if (gameCanOffer() && g.roastT < brown + 1.3f && g.offerStep < kOfferWait) {
        g.offerStep += dt; // he does not wolf it down while she looks on
    } else
        g.roastT += dt;
    // his eyes are on it
    const glm::vec3 pit = fire.pos + glm::vec3(0.f, kRoastOver, 0.f) - m_camera.pos;
    const float level = std::hypot(pit.x, pit.z);
    if (level > 0.05f && g.roastT < brown + 0.4f) {
        const float k = 1.f - std::exp(-4.f * dt);
        const float turn = std::remainder(std::atan2(pit.z, pit.x) - m_camera.yaw, 6.2831853f);
        m_camera.yaw += turn * k;
        m_camera.pitch += (std::atan2(pit.y, level) * 0.8f - m_camera.pitch) * k;
    } else if (g.offerStep <= 0.f) { // (then he may look round, at her)
        m_camera.pitch += (-0.12f - m_camera.pitch) * (1.f - std::exp(-3.f * dt));
    }
    if (was < brown + 0.5f && g.roastT >= brown + 0.5f) {
        std::string eaten;
        if (g.state.openMeal(g.data, true, &eaten, true)) {
            const vf::game::ItemDef* item = g.data.item(eaten);
            g.audio.playOr("eat", "pickup");
            gameMessage(item && !item->eatMessage.empty() ? item->eatMessage : "You eat it.");
            gameSay("eat_" + eaten, 20.f); // e.g. eat_corn: the grilled cob
            sophiaSharedMeal();
            gameSave();
        }
    }
    if (g.roastT >= brown + kRoastEat)
        g.roastT = -1.f;
}

void App::playerChopProps(float dt)
{
    GameRuntime& g = m_game;
    const vf::game::ChoppingDef& def = g.data.chopping;
    const std::string* files[] = { &def.round,   &def.roundHalf,   &def.roundHalf,
                                   &def.coconut, &def.coconutHalf, &def.coconutHalf };
    const auto place = [&](int slot, bool shown, glm::vec3 at, const glm::mat3& R) {
        for (size_t i = 0; i < m_microOccluders.size(); ++i) {
            const vf::voxel::MicroOccluder& o = m_microOccluders[i];
            // the box round a model is padded: its true foot is the parking height
            const glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), kParkingY,
                                 0.5f * (o.aabbMin.z + o.aabbMax.z));
            if (o.layerFile != *files[slot] || base.x > -40.f ||
                std::abs(base.z - (-49.f + chopSlotZ(slot))) > 1.4f)
                continue;
            m_microSvoPass.setWorldAnimation(i, shown ? at - base : glm::vec3(0.f),
                                             shown ? R : glm::mat3(1.f), base, shown);
        }
    };
    const glm::mat3 I(1.f);
    const auto turnY = [](float a) {
        return glm::mat3(std::cos(a), 0.f, -std::sin(a), 0.f, 1.f, 0.f, std::sin(a), 0.f,
                         std::cos(a));
    };
    const auto turnZ = [](float a) {
        return glm::mat3(std::cos(a), std::sin(a), 0.f, -std::sin(a), std::cos(a), 0.f, 0.f,
                         0.f, 1.f);
    };

    // the round someone has put on the block, and its halves once it is split
    if (g.splitT >= 0.f && (g.splitT += dt) > kImpact + 1.1f)
        g.splitT = -1.f;
    const vf::game::ChopDef& chop = g.data.chop;
    // (a block that needs no logs brought has one while he has the axe and room for wood)
    int block = g.splitT >= 0.f ? g.splitBlock : g.state.blockLog;
    if (!chop.rounds && block < 0 && g.state.can(chop.ability) && g.state.wood < chop.need)
        for (size_t i = 0; i < chop.blocks.size(); ++i)
            if (glm::distance(g.player.pos, chop.blocks[i].pos) < 6.f)
                block = int(i);
    const bool atBlock = g.worldReady && !g.reloadPending && chop.enabled && block >= 0 &&
                         size_t(block) < chop.blocks.size();
    const glm::vec3 top = atBlock ? glm::vec3(chop.blocks[size_t(block)].pos.x, def.blockTop,
                                              chop.blocks[size_t(block)].pos.z)
                                  : glm::vec3(0.f);
    const bool split = g.splitT >= kImpact; // the log parts when the axe arrives
    place(0, atBlock && !split, top, I);
    const float fall = ease((g.splitT - kImpact) / 0.4f);
    for (int k = 0; k < 2; ++k) {
        const float way = k == 0 ? 1.f : -1.f;
        place(1 + k, atBlock && split, top + glm::vec3(way * 0.13f * fall, 0.f, 0.f),
              turnZ(-way * 1.35f * fall) * turnY(k == 0 ? 0.f : 3.14159265f));
    }

    // the coconut in the left hand: whole under the strikes, then one half
    // stays in the palm and the other drops
    const bool held = g.nutT >= 0.25f && g.work > 0.6f;
    place(3, held && g.nutT < kNutSplit, g.nutPos, I);
    const float drop = std::max(0.f, g.nutT - kNutSplit);
    const glm::vec3 right = m_camera.right();
    place(4, held && g.nutT >= kNutSplit, g.nutPos - right * 0.03f, I);
    place(5, held && g.nutT >= kNutSplit && drop < 0.6f,
          g.nutPos + right * (0.05f + 0.35f * drop) - glm::vec3(0.f, 4.9f * drop * drop, 0.f),
          turnZ(-std::min(drop * 6.f, 1.8f)));
}

bool App::playerBreakNut()
{
    GameRuntime& g = m_game;
    bool nut = false, corn = false;
    for (const std::string& id : g.state.inventory)
        if (const vf::game::ItemDef* item = g.data.item(id); item && item->meal)
            (item->cook ? corn : nut) = true;
    const bool atFire = g.data.fire.enabled &&
                        glm::distance(g.player.pos, g.data.fire.pos) <=
                            g.data.fire.radius + 1.2f;
    if (!nut || !g.state.can("pick") || (corn && atFire) || g.roastT >= 0.f || g.player.inWater || g.sitting ||
        g.data.chopping.coconut.empty())
        return false;
    g.nutPitch = m_camera.pitch;
    g.nutT = 0.f;
    spdlog::info("game: breaking a coconut");
    return true;
}

void App::playerNutTick(float dt, GameKeys& keys)
{
    GameRuntime& g = m_game;
    if (g.nutT < 0.f)
        return;
    keys.move = glm::vec2(0.f);
    keys.jump = keys.dig = false;
    const float was = g.nutT;
    g.nutT += dt;
    const auto passed = [&](float at) { return was < at && g.nutT >= at; };
    for (const float blow : { 0.35f, 1.0f }) {
        if (passed(blow))
            g.swing = 0.f;
        if (passed(blow + kImpact))
            g.audio.playOr(blow < 0.5f ? "stone" : "chop", "step_stone");
    }
    if (passed(2.0f)) {
        std::string eaten;
        if (g.state.openMeal(g.data, false, &eaten)) {
            const vf::game::ItemDef* item = g.data.item(eaten);
            g.audio.playOr("eat", "pickup");
            gameMessage(item && !item->eatMessage.empty() ? item->eatMessage : "You eat it.");
            gameSay("eat_" + eaten, 20.f);
            gameSave();
        }
    }
    // the eyes go down to it and come back
    const float down = ease(g.nutT / 0.3f) * (1.f - ease((g.nutT - 2.2f) / 0.4f));
    m_camera.pitch = glm::mix(g.nutPitch, -0.6f, down);
    if (g.nutT >= 2.6f) {
        m_camera.pitch = g.nutPitch;
        g.nutT = -1.f;
    }
}

} // namespace app
} // namespace vf
