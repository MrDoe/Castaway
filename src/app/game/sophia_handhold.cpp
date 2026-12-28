// Hand in hand: in love with him, she takes his hand as they go somewhere
// together (follow, a talk on the way, or just because he walks on beside her and she has
// nothing else to do; in a tour she shows him round and he comes to her side).
// vf::game::HandInHand decides; here she walks at his side and the arms of both reach for the place where their hands meet. His own arm
// is laid in playerHands (player_work.cpp). At his left, where she likes to be, their
// fingers are laced (game/lace.hpp); her left hand has no finger bones, so while his left
// carries the torch she just lays it in his right.
#include "app/app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <glm/gtc/quaternion.hpp>
#include <utility>

#include "app/game/game_helpers.hpp"
#include "game/lace.hpp"
#include "game/walk_path.hpp"
#include "voxel/arm_reach.hpp"
#include "voxel/micro_clip.hpp"

namespace vf {
namespace app {
namespace {

using Behaviour = vf::voxel::MicroBehaviour;

constexpr float kBeside = 0.62f;       // m from him to her, side by side
constexpr float kComesFrom = 8.f;      // m: from so far she comes to his side for it
constexpr float kJoins = 2.5f;         // m: ... and from so far without having been asked along
constexpr float kMeetHeight = 0.80f;   // m over the ground: where the two hands are
constexpr float kPaceMost = 4.6f;      // m/s: he walks at 3, so she hurries a moment to catch up

glm::vec2 rightOf(glm::vec2 way) { return { -way.y, way.x }; }

// One arm of hers: side -1 her right one (the -x side of a body facing +z), 1 her left.
struct Arm {
    int trunk = -1, upper = -1, fore = -1, hand = -1;
    Arm(const Behaviour& b, float side)
    {
        const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
        for (size_t k = 0; k < bones.size(); ++k)
            if (bones[k].name.rfind("forearm", 0) == 0 && (bones[k].a.x - b.rig.center.x) * side > 0.f)
                fore = int(k);
        upper = fore >= 0 ? bones[size_t(fore)].parent : -1;
        trunk = upper >= 0 ? bones[size_t(upper)].parent : -1;
        for (size_t k = 0; k < bones.size(); ++k)
            if (fore >= 0 && bones[k].parent == fore && bones[k].name.rfind("hand", 0) == 0)
                hand = int(k);
    }
    bool whole() const { return trunk >= 0 && hand >= 0; }
};

glm::mat3 frameOf(glm::vec3 along, glm::vec3 inward)
{
    along = glm::normalize(along);
    const glm::vec3 side = glm::normalize(inward - along * glm::dot(inward, along));
    return glm::mat3(along, side, glm::cross(along, side));
}

} // namespace

// Which hands are free, how they stand to each other: may she take his now?
// `hers`: whether she has nothing else to do with hers.
vf::game::HandWay App::sophiaHandWay(size_t i, const Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    vf::game::HandWay w;
    const glm::vec3 centre = b.toWorld(b.rig.center);
    const glm::vec2 here(centre.x, centre.z), him(g.player.pos.x, g.player.pos.z);
    const glm::vec2 went(g.player.vel.x, g.player.vel.z);
    const float feet = b.pivot.y + b.renderOffset().y;
    w.apart = glm::distance(here, him);
    w.pace = g.screen == GameScreen::Playing ? glm::length(went) : 0.f;
    w.talk = g.talk.open;
    w.fond = g.state.has("love:inlove") && !sophiaSore();
    const bool up = !(b.clip && b.clipActive) || (b.clip->name == "stand" && b.clipTime >= b.clip->length);
    // (with nothing else to do she needs no asking: he walks past close by, and she goes with him)
    const bool idle = m.order == "none" && !g.sophiaSteering && !sophiaSeated() && !sophiaCool();
    w.together = m.order == "follow" || m.order == "tour" || (idle && (m.along || m.hands.held() || w.apart < (m.handLed ? kComesFrom : kJoins)));
    w.hers = m.holds.empty() && m.armLoad <= 0.f && m.fist <= 0.f && m.bag.clip < 0.f && !m.bag.down &&
             !m.working && !g.staging && !g.sitting && !g.sophiaFireSit && !g.sophiaBrings() && m.wave <= 0.f &&
             !sophiaLying() && !sophiaSwimming() && m.dressStage < 0 && up;

    // (the ground under him, not his soles: on a slope they are up on the highest of it he touches)
    const float ground = w.fond && w.together ? supportTopAt(him.x, him.y, g.player.pos.y, int(i)) : g.player.pos.y;
    w.step = std::abs(feet - (ground > g.player.pos.y - 1.f ? ground : g.player.pos.y));

    // the way they go: his, as long as he goes
    if (w.pace > 0.4f) {
        const glm::vec2 way = went / w.pace;
        const glm::vec2 turned = m.handDir + (way - m.handDir) * (1.f - std::exp(-7.f * dt));
        m.handDir = glm::length(turned) > 1e-2f ? glm::normalize(turned) : way;
    }
    // a hand of his: the torch is in the left, a tool in the right, and both are at the work
    const bool busy = g.player.inWater || g.player.climbing || g.player.onTrunk || g.work > 0.05f || g.nutT >= 0.f;
    const bool left = !busy && !g.state.torchOn, right = !busy && g.state.heldTool(g.data).empty();
    // (she likes his left; at his right where that hand is taken, where there is no room beside
    // it, and where she is there already: he has turned round)
    const bool atRight = w.apart < 1.4f && glm::dot(here - him, rightOf(m.handDir)) > 0.2f;
    if (!m.hands.held() && m.hands.up() <= 0.f)
        m.handSide = right && (!left || (m.handRoomAt[1] && (atRight || !m.handRoomAt[0]))) ? 1.f : -1.f;
    w.there = glm::dot(here - him, rightOf(m.handDir)) * m.handSide > 0.2f;
    w.his = m.handSide > 0.f ? right : left;

    // room at that side of him and a little further on, and a free way there for her
    m.handLook -= dt;
    if (w.fond && w.together && w.his && w.hers && w.apart < kComesFrom && m.handLook <= 0.f) {
        m.handLook = 0.2f;
        const vf::voxel::SolidTest solid = sophiaSolid(int(i), false, false);
        for (const int k : { 0, 1 }) {
            const glm::vec2 at = him + rightOf(m.handDir) * ((k ? 1.f : -1.f) * kBeside);
            m.handRoomAt[k] = vf::game::walkClear(solid, { here.x, feet, here.y }, at) &&
                              vf::game::walkClear(solid, g.player.pos, at) &&
                              vf::game::walkClear(solid, { at.x, g.player.pos.y, at.y }, at + 0.7f * m.handDir);
        }
    }
    w.room = m.handRoomAt[m.handSide > 0.f];
    // VF_TRACE_HAND=1: once a second, why she takes his hand or does not
    static const bool trace = std::getenv("VF_TRACE_HAND") != nullptr;
    static float since = 0.f;
    if (trace && (since += dt) > 1.f) {
        since = 0.f;
        spdlog::info("game: hand: order {} idle {} together {} fond {} hers {} his {} room {}/{} side {:.0f} there {} "
                     "apart {:.2f} step {:.2f} pace {:.2f} held {} at {:.1f} {:.1f}",
                     m.order, idle, w.together, w.fond, w.hers, w.his, m.handRoomAt[0], m.handRoomAt[1], m.handSide,
                     w.there, w.apart, w.step, w.pace, m.hands.held(), here.x, here.y);
    }
    return w;
}

// She walks at his side, her hand in his or on the way to it. True while she does.
bool App::sophiaWalksHand(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::HandWay w = sophiaHandWay(i, b, dt);
    const bool before = m.hands.held();
    if (m.hands.step(w, dt) != before) {
        spdlog::info("game: sophia {} ({:.2f} m)", before ? "lets go of his hand" : "takes his hand", w.apart);
        if (!before && !g.state.has("told:hand")) {
            g.state.flags.insert("told:hand");
            gameMessage("Sophia takes your hand.");
            sophiaNoteEvent("she took his hand as they walked together");
        }
    }
    if (m.order == "tour" || (!m.hands.held() && !(m.hands.wants(w) && w.apart < kComesFrom && w.pace > 0.4f))) {
        b.turnHaste = 1.f;
        if (std::exchange(m.handLed, false) && m.order == "none") { // on her own again, here
            sophiaForgetWay();
            b.command = Behaviour::Command::Auto;
            b.hasHeadingTarget = false;
            b.speed = m.baseSpeed;
            b.homeOffset = b.offset;
        }
        return false;
    }
    m.handLed = m.order == "none";
    b.turnHaste = m.hands.held() ? 1.3f : 1.9f; // (he walks on: standing about to turn she would lose him)
    if (b.clip && b.clipActive) // (she has stood up)
        b.startClip(nullptr);
    if (m.nearer > 0.f) // (no half steps towards him besides)
        m.nearer = 0.f;
    const glm::vec3 centre = b.toWorld(b.rig.center);
    const glm::vec2 here(centre.x, centre.z), him(g.player.pos.x, g.player.pos.z);
    const glm::vec2 place = vf::game::toHisSide(here, him, m.handDir, m.handSide * rightOf(m.handDir), kBeside);
    const float off = glm::distance(place, here);
    sophiaForgetWay();
    m.navDriving = true;
    b.hasHeadingTarget = true;
    if (w.pace <= 0.4f && off < 0.22f) {
        b.command = Behaviour::Command::Stop;
        b.headingTarget = std::atan2(m.handDir.x, m.handDir.y);
        return true;
    }
    // to the place where she will be beside him a moment on
    // (not yet on that side she first comes over to it)
    const float over = std::clamp(glm::dot(here - him, m.handSide * rightOf(m.handDir)) / kBeside, 0.2f, 1.f);
    const glm::vec2 to = place + m.handDir * (0.45f * over * w.pace) - here;
    const float want = w.pace <= 0.4f ? std::clamp(2.f * off, 0.35f, 1.3f)
                                      : std::clamp(w.pace + 2.2f * glm::dot(place - here, m.handDir), 0.5f, kPaceMost);
    m.navWantWalk = true;
    b.command = Behaviour::Command::Walk;
    b.headingTarget = std::atan2(to.x, to.y);
    b.speed += std::clamp(want - b.speed, -8.f * dt, 6.f * dt);
    b.stride = std::clamp(b.speed / 0.9f, 0.75f, 1.8f);
    return true;
}

// Where the two hands meet: between them, a little ahead, going with the steps.
glm::vec3 App::sophiaHandsMeet(const Behaviour& b) const
{
    const GameRuntime& g = m_game;
    const glm::vec3 her = b.toWorld(b.rig.center), him = g.player.pos;
    const glm::vec2 way = g.mind.handDir;
    const float swing = 0.05f * std::min(1.f, glm::length(glm::vec2(g.player.vel.x, g.player.vel.z)) / 2.f) *
                        std::sin(g.player.walked * 3.6f);
    const float feet = 0.5f * (him.y + b.pivot.y + b.renderOffset().y);
    // (laced, it is the middle between the wrists, where his arm still reaches: his
    // shoulder is behind his eyes)
    const bool laced = g.mind.handSide < 0.f;
    const float height = laced ? 0.94f : kMeetHeight, ahead = laced ? -0.15f : 0.09f;
    return glm::vec3(0.5f * (her.x + him.x), feet + height, 0.5f * (her.z + him.z)) +
           glm::vec3(way.x, 0.f, way.y) * (ahead + swing) + g.mind.handGive;
}

// Her arm to his hand, over whatever pose she has.
void App::sophiaHandPose(Behaviour& b)
{
    const SophiaMind& m = m_game.mind;
    const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
    const size_t n = bones.size();
    if (m.hands.up() <= 0.f || b.boneRot.size() != n || b.boneXform.size() != n)
        return;
    // she is at his right: he has her left hand
    const float side = m.handSide > 0.f ? 1.f : -1.f;
    const Arm arm(b, side);
    if (!arm.whole())
        return;
    std::vector<glm::mat3> local(n);
    for (size_t k = 0; k < n; ++k) {
        const int up = bones[k].parent;
        local[k] = up >= 0 ? glm::transpose(b.boneRot[size_t(up)]) * b.boneRot[k] : b.boneRot[k];
    }
    const glm::mat3 toTrunk = glm::transpose(b.boneRot[size_t(arm.trunk)]);
    const glm::vec3 her = b.toWorld(b.rig.center);
    glm::vec3 toHim = m_game.player.pos - her;
    toHim.y = 0.f;
    toHim /= std::max(glm::length(toHim), 1e-3f);
    const glm::vec3 way(m.handDir.x, 0.f, m.handDir.y), up(0.f, 1.f, 0.f);
    const bool laced = side < 0.f;
    vf::game::HandLay lay { {}, glm::normalize(-up + 0.15f * way + 0.25f * toHim),
                            glm::normalize(toHim - 0.35f * way) };
    lay.wrist = sophiaHandsMeet(b) - 0.085f * lay.fingers - 0.018f * toHim;
    if (laced)
        lay = vf::game::laceHands(sophiaHandsMeet(b), -toHim, way).hers;
    const glm::vec3 shoulder = bones[size_t(arm.upper)].a, elbow = bones[size_t(arm.fore)].a,
                    wrist = bones[size_t(arm.hand)].a;
    glm::vec3 to = toTrunk * (b.toLocal(lay.wrist) - b.boneXform[size_t(arm.trunk)]);
    const float reach = 0.985f * (glm::distance(shoulder, elbow) + glm::distance(elbow, wrist));
    if (const float far = glm::distance(shoulder, to); far > reach)
        to = shoulder + (to - shoulder) * (reach / far);
    const vf::voxel::ArmPose pose =
        vf::voxel::reachArm(shoulder, elbow, wrist, to, glm::vec3(0.25f * side, 0.f, -1.f));
    // (at rest her fingers point down and ahead, the palm to her thigh)
    const glm::mat3 hand =
        frameOf(toTrunk * b.dirToLocal(lay.fingers), toTrunk * b.dirToLocal(lay.palm)) *
        glm::transpose(frameOf({ 0.119f * side, -0.854f, 0.505f }, { -0.97f * side, -0.21f, -0.13f }));
    const glm::vec3 axis = glm::normalize(wrist - elbow);
    const glm::quat turn = glm::normalize(glm::quat_cast(glm::transpose(pose.upper * pose.fore) * hand));
    const float twist = std::remainder(
        2.f * std::atan2(glm::dot(glm::vec3(turn.x, turn.y, turn.z), axis), turn.w), 6.28318531f);
    const glm::mat3 fore = pose.fore * glm::mat3_cast(glm::angleAxis(0.5f * twist, axis));
    const float s = m.hands.up(), much = s * s * (3.f - 2.f * s);
    const auto ease = [&](int k, const glm::mat3& pose_) {
        local[size_t(k)] = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(local[size_t(k)])),
                                                     glm::normalize(glm::quat_cast(pose_)), much));
    };
    ease(arm.upper, pose.upper);
    ease(arm.fore, fore);
    ease(arm.hand, glm::transpose(pose.upper * fore) * hand);
    // her fingers between his, closing as the hands meet
    if (laced && m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microClips.size())
        for (const auto& clip : m_microClips[size_t(m_sophiaMicro)]) {
            if (clip->name != "lace")
                continue;
            const float closed = glm::smoothstep(0.35f, 1.f, s);
            for (const vf::voxel::BoneTrack& t : clip->tracks)
                for (size_t k = 0; k < n; ++k)
                    if (bones[k].id == t.boneId && bones[k].role == vf::voxel::BoneRole::Finger)
                        local[k] = glm::mat3_cast(glm::slerp(
                            glm::normalize(glm::quat_cast(local[k])),
                            glm::quat_cast(vf::voxel::boneEulerMatrix(vf::voxel::sampleTrackEuler(t.keys, 0.f))),
                            closed));
        }
    vf::voxel::composeBoneChain(b.rig, local, b.boneRot, b.boneXform);
}

} // namespace app
} // namespace vf
