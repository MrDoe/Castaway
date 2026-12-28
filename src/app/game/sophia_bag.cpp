// Her shoulder bag (game.json sophia.bag). It went overboard with her and lies
// on the beach; she looks for it along the tideline, takes it up, looks through
// it and wears it from then on, putting it down before she swims and beside the
// bed she sleeps in.
//
// The bag is one model of loose bones (MicroRig::loose): the bag itself, its
// flap and the strap in short pieces. A recorded track (prop_track.hpp, made by
// tools/sophia_bag) says how they lie on the ground, in her hands and on her;
// her own motion runs on the same clock, so her hands are where the strap is.
#include "app/app.hpp"
#include "app/game/game_helpers.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace vf {
namespace app {

using namespace game_detail;

namespace {

using Behaviour = vf::voxel::MicroBehaviour;
using vf::voxel::PropPose;
using Lies = SophiaBag::Lies;

constexpr float kSees = 6.5f;      // m from which she makes it out in the sand
constexpr float kLooksRound = 3.4f; // s she stands and looks at a place
constexpr float kWaitsForHim = 16.f; // s she calls before she takes it up without him
constexpr float kEaseIn = 0.9f;    // s from where it lay to where her hands have it
constexpr float kSettles = 0.45f;  // s from her hands to its place at her hip
constexpr float kStrapUp = 0.022f; // m the strap lies over the measured ground
constexpr float kPoseFade = 0.3f;  // s from one pose into the next
constexpr float kSitDown = 0.9f;   // s from standing onto the ground

float eased(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

glm::mat3 yawed(float a)
{
    return glm::mat3(glm::vec3(std::cos(a), 0.f, -std::sin(a)), glm::vec3(0.f, 1.f, 0.f),
                     glm::vec3(std::sin(a), 0.f, std::cos(a)));
}

const vf::game::SophActionDef* actionOf(const vf::game::GameData& d, const std::string& id)
{
    for (const vf::game::SophActionDef& a : d.sophiaActions)
        if (a.id == id)
            return &a;
    return nullptr;
}

} // namespace

bool App::sophiaBagLoad()
{
    GameRuntime& g = m_game;
    SophiaBag& bag = g.mind.bag;
    if (!g.data.sophiaBag.enabled)
        return false;
    if (!bag.tried) {
        bag.tried = true;
        std::string err;
        if (!vf::voxel::readPropTrack(g.root + "/" + g.data.sophiaBag.track, bag.track, err))
            spdlog::error("game: sophia's bag: {}", err);
        if (m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size())
            bag.track.resize(sophiaSize(m_microBehaviours[size_t(m_sophiaMicro)].scale));
    }
    return bag.track.valid();
}

bool App::sophiaBagWorn() const
{
    const SophiaBag& bag = m_game.mind.bag;
    return m_game.data.sophiaBag.enabled && bag.track.valid() &&
           m_game.state.has(m_game.data.sophiaBag.flag) && !bag.down && bag.clip < 0.f;
}

// The point between her feet her bag's track counts from, in the world.
glm::vec3 App::sophiaFeet(const Behaviour& b) const
{
    const vf::voxel::PropTrack& t = m_game.mind.bag.track;
    glm::vec3 p = b.pivot;
    for (const vf::voxel::MicroBone& bone : b.rig.bones)
        if (bone.id == t.joint) {
            p = bone.a - t.jointAt;
            break;
        }
    return b.pivot + b.rot * (p - b.pivot) + b.offset;
}

// Looking for it: from place to place along the beach, then to where it lies,
// and, once he is there too, her hands take over. True: she stands before it.
bool App::sophiaBagSearch(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    SophiaBag& bag = m.bag;
    const vf::game::SophBagDef& def = g.data.sophiaBag;
    using Command = Behaviour::Command;
    const glm::vec3 feet = sophiaFeet(b);
    const glm::vec2 here(feet.x, feet.z);
    const glm::vec2 him(g.player.pos.x, g.player.pos.z);
    const float yaw = glm::radians(def.yawDeg);
    const glm::vec3 lies = yawed(yaw) * bag.track.lying;
    const glm::vec2 stand = def.pos - glm::vec2(lies.x, lies.z);
    const auto look = [&](float a) { // (her whole body: she is searching, not talking)
        b.converse({ std::sin(a), std::cos(a) });
        b.command = Command::Stop;
        b.hasHeadingTarget = false;
    };

    if (!bag.near) {
        // he has shown her where, or she sees it from here
        if ((!def.seen.empty() && g.state.has(def.seen)) || bag.look >= def.search.size() ||
            glm::distance(here, def.pos) < kSees) {
            bag.near = true;
            bag.wait = 0.f;
            m.best = 1e9f;
            m.lost = 0.f;
            sophiaForgetWay();
            if (glm::distance(here, def.pos) < 2.f * kSees && !def.found.empty())
                sophiaMeans(def.found);
            spdlog::info("game: sophia has seen her bag");
            return false;
        }
        const glm::vec2 place = def.search[bag.look];
        if (bag.lookFor < 0.f) {
            if (sophiaWalkTo(i, b, dt, place, 0.7f, true, std::numeric_limits<float>::quiet_NaN())) {
                bag.lookFor = 0.f;
                m.best = 1e9f;
                m.lost = 0.f;
            }
            return false;
        }
        // to one side, to the other, and on
        bag.lookFor += dt;
        const float ahead = std::atan2(def.pos.x - here.x, def.pos.y - here.y);
        look(ahead + (bag.lookFor < 0.5f * kLooksRound ? 1.f : -0.9f));
        if (bag.lookFor >= kLooksRound) {
            bag.lookFor = -1.f;
            // once on the way, not at every place
            if (++bag.look == (def.search.size() + 1) / 2 && !def.none.empty())
                sophiaMeans(def.none);
        }
        return false;
    }

    const bool there = glm::distance(here, stand) < 0.3f;
    if (!there && bag.wait <= 0.f) {
        sophiaWalkTo(i, b, dt, stand, 0.22f, true, std::numeric_limits<float>::quiet_NaN());
        return false;
    }
    // he should see this: she waits for him a while, calling once
    const float toHim = glm::distance(here, him);
    if (toHim > 7.f && bag.wait < kWaitsForHim) {
        if (bag.wait <= 0.f && toHim < 60.f && !def.found.empty() && toHim > 12.f)
            sophiaMeans(def.found);
        bag.wait += dt;
        look(std::atan2(him.x - here.x, him.y - here.y));
        return false;
    }
    // the last hand's breadth and the turn, while she still looks at it
    bag.wait = std::max(bag.wait, 1e-3f);
    look(yaw);
    const glm::vec2 off = stand - here;
    const float step = std::min(1.f, 4.f * dt);
    b.offset.x += off.x * step;
    b.offset.z += off.y * step;
    if (std::abs(std::remainder(yaw - b.heading, 6.2831853f)) > 0.06f || glm::length(off) > 0.02f)
        return false;
    bag.at = glm::vec3(stand.x, feet.y, stand.y);
    bag.yaw = yaw;
    bag.found = true;
    bag.said = 0;
    bag.way = 1;
    bag.clip = 0.f;
    return true;
}

// Off her shoulder and on to the ground before her: she stands where she is.
bool App::sophiaBagPutDown(Behaviour& b)
{
    if (!sophiaBagWorn())
        return false;
    SophiaBag& bag = m_game.mind.bag;
    bag.at = sophiaFeet(b);
    bag.yaw = b.heading;
    bag.found = false;
    bag.way = -1;
    bag.clip = m_game.data.sophiaBag.wear;
    return true;
}

// Back to where she put it, and on with it. True while she is at that.
bool App::sophiaBagFetch(size_t i, Behaviour& b, float dt)
{
    SophiaMind& m = m_game.mind;
    SophiaBag& bag = m.bag;
    if (!bag.down)
        return false;
    const glm::vec3 feet = sophiaFeet(b);
    const glm::vec2 here(feet.x, feet.z), stand(bag.at.x, bag.at.z);
    bag.unreached += dt;
    if (bag.unreached > 25.f) { // no way back to it: she has it all the same
        spdlog::warn("game: sophia cannot get back to her bag");
        bag.down = false;
        return false;
    }
    if (glm::distance(here, stand) >= 0.3f || std::abs(feet.y - bag.at.y) > 0.8f) {
        sophiaWalkTo(i, b, dt, stand, 0.22f, true, bag.at.y);
        return true;
    }
    b.converse({ std::sin(bag.yaw), std::cos(bag.yaw) });
    b.command = Behaviour::Command::Stop;
    b.hasHeadingTarget = false;
    const glm::vec2 off = stand - here;
    const float step = std::min(1.f, 4.f * dt);
    b.offset.x += off.x * step;
    b.offset.z += off.y * step;
    if (std::abs(std::remainder(bag.yaw - b.heading, 6.2831853f)) < 0.06f && glm::length(off) < 0.02f) {
        bag.found = false;
        bag.way = 1;
        bag.clip = 0.f;
        bag.unreached = 0.f;
    }
    return true;
}

// Her hands at the bag: her motion runs on the track's clock, forward to take it
// up, backward to put it down, and through all of it when she has just found it.
bool App::sophiaBagHands(Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    SophiaBag& bag = m.bag;
    if (bag.clip < 0.f)
        return false;
    const vf::game::SophBagDef& def = g.data.sophiaBag;
    const vf::voxel::MicroClip* clip = nullptr;
    if (m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microClips.size())
        for (const auto& c : m_microClips[size_t(m_sophiaMicro)])
            if (c->name == def.clip)
                clip = c.get();
    const float end = bag.found ? bag.track.length() : def.wear;
    bag.clip += float(bag.way) * dt;
    b.command = Behaviour::Command::Stop;
    b.hasHeadingTarget = false;
    b.talkLeft = 0.f; // (nobody turns her round now)
    if (clip && bag.clip > 0.f && bag.clip < end) {
        if (b.clip != clip || !b.clipActive)
            b.startClip(clip);
        // (her own update adds the frame's time to it)
        b.clipTime = std::max(0.f, bag.clip - dt * b.clipSpeed);
        m.working = true;
        if (bag.found && bag.said < def.say.size() && bag.clip >= def.say[bag.said].first)
            sophiaUtter(def.say[bag.said++].second, "");
        return true;
    }
    bag.clip = -1.f;
    b.startClip(nullptr);
    m.working = false;
    bag.down = bag.way < 0;
    bag.unreached = 0.f;
    if (bag.found) {
        bag.found = false;
        g.state.flags.insert(def.flag);
        if (const vf::game::SophActionDef* a = actionOf(g.data, def.action)) {
            if (!a->message.empty())
                gameMessage(a->message);
            if (m.order == a->id)
                m.phase = SophiaMind::Phase::Returning;
        }
        sophiaNoteEvent("she found her handbag on the beach, and only her hairbrush was left in it");
        spdlog::info("game: sophia has her bag back");
        gameSave();
    }
    return false;
}

// It is gone: she says so once, when he is with her and nothing else is on.
void App::sophiaBagTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophBagDef& def = g.data.sophiaBag;
    (void)dt;
    if (!def.enabled || def.missed.empty() || def.missedFlag.empty() || g.state.has(def.missedFlag) ||
        g.state.has(def.flag) || !g.state.has("done:sophia_talk") || g.inTalk() || g.staging ||
        m.order != "none" || m.idle < 14.f || !g.audio.mixer()->speaking().empty())
        return;
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    if (glm::distance(g.player.pos, b.toWorld(b.rig.center)) > 6.f)
        return;
    g.state.flags.insert(def.missedFlag);
    sophiaMeans(def.missed);
}

// Every bone of it where it is this frame.
void App::sophiaBagShow(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    SophiaBag& bag = m.bag;
    if (!sophiaBagLoad() || m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size())
        return;
    const vf::game::SophBagDef& def = g.data.sophiaBag;
    const vf::voxel::PropTrack& track = bag.track;
    if (bag.world < 0 || size_t(bag.world) >= m_microOccluders.size() ||
        m_microOccluders[size_t(bag.world)].layerFile != def.model) {
        bag.world = -1;
        for (size_t i = 0; i < m_microOccluders.size(); ++i)
            if (m_microOccluders[i].layerFile == def.model)
                bag.world = int(i);
        if (bag.world < 0 || size_t(bag.world) >= m_microBehaviours.size())
            return;
    }
    const std::vector<vf::voxel::MicroBone>& bones = m_microBehaviours[size_t(bag.world)].rig.bones;
    if (bones.size() != size_t(track.bones))
        return;
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const size_t n = bones.size();
    std::vector<PropPose> now(n);

    // on the ground, each piece of the strap on the sand under it
    const auto lying = [&](std::vector<PropPose>& out, const glm::vec3& at, float yaw) {
        track.sample(0.f, out);
        const glm::mat3 R = yawed(yaw);
        const glm::quat q = glm::quat_cast(R);
        const auto ground = [&](const glm::vec3& p) {
            const float y = terrainTopAt(p.x, p.z);
            return std::abs(y - at.y) < 0.5f ? y : at.y; // (a floor above it: flat)
        };
        for (size_t k = 0; k < n; ++k) {
            glm::vec3 p = R * out[k].pos;
            p.x += at.x;
            p.z += at.z;
            const glm::vec3 under = k < 3 ? at + R * track.lying : p;
            // (the sand is drawn a little above its measured height, and rough)
            out[k].pos = glm::vec3(p.x, p.y + ground(under) + (k < 3 ? 0.f : kStrapUp), p.z);
            out[k].turn = q * out[k].turn;
        }
    };
    // as she wears it: carried by the bones it lies against
    const auto worn = [&](std::vector<PropPose>& out) {
        const std::vector<vf::voxel::MicroBone>& hers = b.rig.bones;
        glm::vec3 shift(0.f);
        for (const vf::voxel::MicroBone& bone : hers)
            if (bone.id == track.joint)
                shift = bone.a - track.jointAt;
        for (size_t k = 0; k < n; ++k) {
            const vf::voxel::PropTrack::Held& h = track.held[k];
            const glm::vec3 p = h.rest.pos + shift;
            glm::vec3 at(0.f);
            glm::mat3 turn(0.f);
            for (int c = 0; c < 4; ++c)
                if (const size_t j = size_t(h.bone[c]) - 1; h.weight[c] > 0.f && j < b.boneRot.size()) {
                    at += h.weight[c] * (b.boneRot[j] * p + b.boneXform[j]);
                    turn += h.weight[c] * b.boneRot[j];
                }
            out[k].pos = b.toWorld(at);
            out[k].turn = glm::normalize(glm::quat_cast(b.renderRot()) *
                                         glm::normalize(glm::quat_cast(turn)) * h.rest.turn);
        }
        // Seated, it stands on what she sits on, and the strap lies slack.
        const glm::vec3 foot = out[0].pos;
        float under = supportTopAt(foot.x, foot.z, foot.y + 0.3f, m_sophiaMicro);
        if (sheSitsOnLog())
            under = std::max(under, g.data.fire.seatTop);
        const float lift = under > -1e8f ? std::clamp(under - foot.y, 0.f, 0.6f) : 0.f;
        if (lift > 0.f)
            for (size_t k = 0; k < n; ++k) {
                const float along = k < 3 ? 0.f : float(std::min(k - 3, n - 1 - k)) / float(n - 4);
                out[k].pos.y += lift * (1.f - eased(along / 0.42f));
            }
    };

    const bool hers = g.state.has(def.flag);
    Lies lies = Lies::Worn;
    if (bag.clip >= 0.f) {
        lies = Lies::Hands;
        std::vector<PropPose> before(n);
        lying(before, bag.at, bag.yaw);
        track.sample(bag.clip, now);
        const glm::vec3 feet = sophiaFeet(b);
        const glm::quat q = glm::quat_cast(b.rot);
        const float w = eased((bag.clip - def.grab) / kEaseIn);
        for (size_t k = 0; k < n; ++k) {
            now[k].pos = glm::mix(before[k].pos, feet + b.rot * now[k].pos, w);
            now[k].turn = glm::slerp(before[k].turn, q * now[k].turn, w);
        }
    } else if (sophiaLying() && hers && def.hasBed) { // beside the bed
        lies = Lies::Ground;
        const float yaw = glm::radians(def.bedYawDeg);
        bag.down = true;
        bag.yaw = yaw;
        bag.at = def.bedAt - yawed(yaw) * track.lying;
        lying(now, bag.at, yaw);
    } else if (!hers) {
        lies = Lies::Ground;
        const float yaw = glm::radians(def.yawDeg);
        glm::vec3 at = glm::vec3(def.pos.x, 0.f, def.pos.y) - yawed(yaw) * track.lying;
        at.y = terrainTopAt(def.pos.x, def.pos.y);
        lying(now, at, yaw);
    } else if (bag.down) {
        lies = Lies::Ground;
        lying(now, bag.at, bag.yaw);
    } else
        worn(now);

    // from her hands to her hip and back it takes a moment, not a frame
    if (lies != bag.lies && lies != Lies::Ground && bag.lies != Lies::Ground && bag.shown.size() == n) {
        bag.from = bag.shown;
        bag.fade = kSettles;
    } else if (lies == Lies::Ground)
        bag.fade = 0.f;
    bag.lies = lies;
    if (bag.fade > 0.f) {
        bag.fade -= dt;
        const float w = eased(1.f - bag.fade / kSettles);
        for (size_t k = 0; k < n; ++k) {
            now[k].pos = glm::mix(bag.from[k].pos, now[k].pos, w);
            now[k].turn = glm::slerp(bag.from[k].turn, now[k].turn, w);
        }
    }

    std::vector<glm::mat3> R(n);
    std::vector<glm::vec3> x(n);
    const glm::vec3 offset = now[0].pos - bones[0].a;
    for (size_t k = 0; k < n; ++k) {
        R[k] = glm::mat3_cast(now[k].turn);
        x[k] = now[k].pos - offset - R[k] * bones[k].a;
    }
    m_microSvoPass.setWorldAnimation(size_t(bag.world), offset, glm::mat3(1.f), bones[0].a, true);
    m_microSvoPass.setBoneRotations(size_t(bag.world), R, x);
    bag.shown = std::move(now);
}

// A clip begins and ends at once: over a few frames her joints go from where
// they were to where it has them. Sitting down on the ground takes her longer.
// From sitting to standing there is a clip, whose place for her body counts from
// the ground she sits on: there her body stays where it is, and what it counts
// from moves.
void App::sophiaFadePose(Behaviour& b, float dt)
{
    SophiaMind& m = m_game.mind;
    const size_t n = b.rig.bones.size();
    if (b.boneRot.size() != n || b.boneXform.size() != n)
        return;
    // (standing counts as one: from her last step her arms sink to her sides)
    const void* clip = b.clip && b.clipActive ? static_cast<const void*>(b.clip)
                       : b.poseActive         ? static_cast<const void*>(&m)
                                              : nullptr;
    if (sophiaLying() || m_game.staging || m_game.bedRise >= 0.f || sophiaSwimming() || sophiaSunning()) {
        m.poseLast.clear(); // (these place her by where her eyes are)
        m.poseFade = 0.f;
        m.poseClip = clip;
        return;
    }
    const auto isClip = [&](const void* p, const char* name) {
        for (const auto& c : m_microClips[size_t(m_sophiaMicro)])
            if (c.get() == p)
                return c->name == name;
        return false;
    };
    if (clip != m.poseClip && m.poseLast.size() == n) {
        const bool rises = isClip(clip, "stand") || isClip(m.poseClip, "stand");
        const bool sits = !rises && isClip(clip, "sit");
        if (rises)
            b.offset += b.rot * (m.poseLastOffset - b.bodyOffset);
        if (rises || sits || glm::distance(b.bodyOffset, m.poseLastOffset) < 0.12f) {
            m.poseFrom = m.poseLast;
            m.poseFromOffset = rises ? b.bodyOffset : m.poseLastOffset;
            m.poseFade = m.poseFadeLength = sits ? kSitDown : kPoseFade;
        }
    }
    m.poseClip = clip;
    std::vector<glm::mat3> local(n);
    for (size_t k = 0; k < n; ++k) {
        const int up = b.rig.bones[k].parent;
        local[k] = up >= 0 ? glm::transpose(b.boneRot[size_t(up)]) * b.boneRot[k] : b.boneRot[k];
    }
    if (m.poseFade > 0.f && m.poseFrom.size() == n) {
        const float w = eased(1.f - m.poseFade / m.poseFadeLength);
        m.poseFade -= dt;
        for (size_t k = 0; k < n; ++k)
            local[k] = glm::mat3_cast(glm::slerp(m.poseFrom[k], glm::quat_cast(local[k]), w));
        b.bodyOffset = glm::mix(m.poseFromOffset, b.bodyOffset, w);
        vf::voxel::composeBoneChain(b.rig, local, b.boneRot, b.boneXform);
    }
    m.poseLast.resize(n);
    for (size_t k = 0; k < n; ++k)
        m.poseLast[k] = glm::quat_cast(local[k]);
    m.poseLastOffset = b.bodyOffset;
}

} // namespace app
} // namespace vf
