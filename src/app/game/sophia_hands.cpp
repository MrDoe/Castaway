// Sophia's hands in a talk, and how near she stands to him: what the moment is
// (vf::game::Hands chooses the gesture), and her arms, laid over whatever pose
// she has. A gesture with a clip brings the tracks of her arms; an open palm, a
// hand towards him or on his arm is reached for as it comes.
// Data: game.json sophia.gestures and sophia.gaze ("soft", "near", "flirtHand").
#include "app/app.hpp"
#include "app/game/player_work.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <map>

#include "voxel/arm_reach.hpp"
#include "voxel/micro_clip.hpp"

namespace vf {
namespace app {
namespace {

using vf::game::Attention;

constexpr float kBackFar = 12.f, kBackFor = 60.f, kBackNear = 4.f; // m, s, m: he was away for long
// (a scripted run stands still unless it brings the talk itself)
bool takesPart(const GameRuntime& g)
{
    static const char* const script = std::getenv("VF_TEST_CHAT");
    return !g.scripted || (script && !*script);
}

const glm::vec3 kLips(0.f, -0.138f, 0.207f); // from the head bone to her lips (measured on the model at 1.15)
constexpr float kBelowFace = 0.30f;                                 // m: where his view rests in a talk
constexpr float kPalm = 0.11f;                                     // m from her wrist to the middle of her palm

float soft(float x)
{
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

// Her right arm: the one on the -x side of a body facing +z; or her left one.
struct Arm {
    int trunk = -1, upper = -1, fore = -1, hand = -1;
    float out = -1.f; // the way from her middle to it, along x
    explicit Arm(const vf::voxel::MicroBehaviour& b, bool left = false) : out(left ? 1.f : -1.f)
    {
        const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
        for (size_t k = 0; k < bones.size(); ++k)
            if (bones[k].name.rfind("forearm", 0) == 0 && (bones[k].a.x - b.rig.center.x) * out > 0.f)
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

// (at rest her fingers point down and ahead, the palm to her thigh)
glm::mat3 handAtRest(float out)
{
    return frameOf({ 0.119f * out, -0.854f, 0.505f }, { -0.97f * out, -0.21f, -0.13f });
}

// The arm's bones with the wrist at `to`, the fingers and the inside of the hand that
// way, the elbow towards `pole`: all in the frame of her trunk.
std::map<size_t, glm::mat3> reachTo(const vf::voxel::MicroBehaviour& b, const Arm& arm, const glm::vec3& to,
                                    const glm::vec3& fingers, const glm::vec3& inward, const glm::vec3& pole)
{
    const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
    const glm::vec3 elbow = bones[size_t(arm.fore)].a, wrist = bones[size_t(arm.hand)].a;
    const vf::voxel::ArmPose pose = vf::voxel::reachArm(bones[size_t(arm.upper)].a, elbow, wrist, to, pole);
    const glm::mat3 hand = frameOf(fingers, inward) * glm::transpose(handAtRest(arm.out));
    const glm::vec3 axis = glm::normalize(wrist - elbow);
    const glm::quat turn = glm::normalize(glm::quat_cast(glm::transpose(pose.upper * pose.fore) * hand));
    const float twist = std::remainder(
        2.f * std::atan2(glm::dot(glm::vec3(turn.x, turn.y, turn.z), axis), turn.w), 6.28318531f);
    const glm::mat3 fore = pose.fore * glm::mat3_cast(glm::angleAxis(0.5f * twist, axis));
    return { { size_t(arm.upper), pose.upper },
             { size_t(arm.fore), fore },
             { size_t(arm.hand), glm::transpose(pose.upper * fore) * hand } };
}

// one of these words stands in the sentence
bool names(const std::string& text, const std::vector<std::string>& words)
{
    std::string word;
    for (size_t i = 0; i <= text.size(); ++i) {
        const unsigned char c = i < text.size() ? static_cast<unsigned char>(text[i]) : ' ';
        if (std::isalpha(c)) {
            word += char(std::tolower(c));
            continue;
        }
        if (!word.empty() && std::find(words.begin(), words.end(), word) != words.end())
            return true;
        word.clear();
    }
    return false;
}

bool asks(const std::string& text)
{
    const size_t end = text.find_last_not_of(" \"')*");
    return end != std::string::npos && text[end] == '?';
}

} // namespace

void App::sophiaHands(vf::voxel::MicroBehaviour& b, float loudness, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophGazeDef& gaze = vf::game::sophiaGazeNow(g.data, g.state);
    const float apart = glm::length(glm::vec2(g.player.pos.x, g.player.pos.z) -
                                    glm::vec2(b.toWorld(b.rig.center).x, b.toWorld(b.rig.center).z));
    m.awayFor = apart > kBackFar ? m.awayFor + dt : apart > kBackNear ? m.awayFor : 0.f;
    if (m.backFor > 0.f)
        m.backFor -= dt;
    if (apart <= kBackNear && m.wasAway) {
        m.backFor = 6.f; // so long her hands know it
        m.wasAway = false;
    }
    m.wasAway = m.wasAway || m.awayFor >= kBackFor;

    vf::game::HandScene s;
    const bool own = g.staging || sophiaLying() || sophiaSwimming() || sophiaSunning() || (b.clip && b.clipActive && b.clip->ownHead);
    s.attention = own ? Attention::None : m_sophiaAttention;
    float strength = 0.f;
    sophiaFeeling(strength);
    if (strength > 0.3f && !g.talk.feel.empty())
        s.feel = g.talk.feel;
    s.apart = apart;
    s.loudness = loudness;
    s.rhythm = vf::game::talkRhythm(m.hisPauses, !gaze.flag.empty());
    s.cool = sophiaCool();
    s.seated = g.sophiaFireSit;
    s.pose = b.clip && b.clipActive ? b.clip->name : "";
    s.full = m.fist > 0.f || m.armLoad > 0.f || g.sophiaBrings() || !m.holds.empty() ||
             (b.command == vf::voxel::MicroBehaviour::Command::Walk && m.nearer <= 0.f);
    s.asked = asks(m.saying);
    s.aboutHim = !g.talk.sounding.empty() && names(m.saying, g.data.sophiaTalk.himWords);
    s.back = m.backFor > 0.f;
    s.flirting = m_sophiaBody.flirting();
    vf::game::HandNow now = m_sophiaHands.step(g.data.sophiaGestures, g.state, gaze, s, dt);

    // `gesture ID` in the test console or a script: this one again and again
    if (!m.gestureOnly.empty()) {
        m.gestureClock += dt;
        for (const vf::game::SophGestureDef& d : g.data.sophiaGestures)
            if (d.id == m.gestureOnly) {
                const float t = d.when == "closed" ? m.gestureClock : std::fmod(m.gestureClock, d.seconds + 0.8f);
                const bool shows = (t < d.seconds || d.when == "closed") &&
                                   std::find(d.notOver.begin(), d.notOver.end(), s.pose) == d.notOver.end();
                now = { shows ? d.id : "", t, gaze.soft, 1.f };
            }
    }

    // a touch: did he draw back from it?
    const vf::game::SophGestureDef* def = nullptr;
    for (const vf::game::SophGestureDef& d : g.data.sophiaGestures)
        if (d.id == now.id)
            def = &d;
    if (now.id != m.gesture) {
        if (!now.id.empty())
            spdlog::info("game: sophia's hands: {}", now.id);
        m.gesture = now.id;
        if (def && def->within > 0.f) {
            m.touchFrom = g.player.pos;
            m.touchAgo = 0.f;
            m.nearer = 0.65f; // half a step to him
            m.nearerFor = 0.f;
            m.nearerHim = { g.player.pos.x, g.player.pos.z };
        }
    }
    if (m.touchAgo >= 0.f) {
        m.touchAgo += dt;
        const glm::vec3 went = g.player.pos - m.touchFrom;
        if (glm::length(glm::vec2(went.x, went.z)) > 0.5f && apart > 0.9f) {
            spdlog::info("game: he draws back from her hand");
            m_sophiaHands.drewBack();
            m.touchAgo = -1.f;
        } else if (m.touchAgo > 2.f) {
            m.touchAgo = -1.f;
        }
    }
    sophiaArms(b, now, dt);
}

// The arms of `now` over the pose she has, eased in and out.
void App::sophiaArms(vf::voxel::MicroBehaviour& b, const vf::game::HandNow& now, float dt)
{
    const vf::game::GameData& data = m_game.data;
    // the one before goes first, and closed arms come down slowly
    if (now.id == m_armsNow.id && !now.id.empty()) {
        m_armsNow = now;
        m_armsUp = std::min(1.f, m_armsUp + dt / 0.35f);
    } else if (m_armsUp > 0.f) {
        const auto was = std::find_if(data.sophiaGestures.begin(), data.sophiaGestures.end(),
                                      [&](const vf::game::SophGestureDef& d) { return d.id == m_armsNow.id; });
        const bool closed = was != data.sophiaGestures.end() && was->when == "closed";
        m_armsNow.t += dt * m_armsNow.speed;
        m_armsUp = std::max(0.f, m_armsUp - dt / (closed ? 1.1f : now.id.empty() ? 0.4f : 0.2f));
    } else {
        m_armsNow = now;
    }
    const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
    const size_t n = bones.size();
    if (m_armsUp <= 0.f || m_armsNow.id.empty() || b.boneRot.size() != n || b.boneXform.size() != n)
        return;
    const auto def = std::find_if(data.sophiaGestures.begin(), data.sophiaGestures.end(),
                                  [&](const vf::game::SophGestureDef& d) { return d.id == m_armsNow.id; });
    if (def == data.sophiaGestures.end())
        return;
    std::vector<glm::mat3> local(n);
    for (size_t k = 0; k < n; ++k) {
        const int up = bones[k].parent;
        local[k] = up >= 0 ? glm::transpose(b.boneRot[size_t(up)]) * b.boneRot[k] : b.boneRot[k];
    }
    float w = soft(m_armsUp);
    const auto ease = [&](size_t k, const glm::mat3& pose) {
        local[k] = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(local[k])),
                                             glm::normalize(glm::quat_cast(pose)), w));
    };
    if (!def->clip.empty()) {
        if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microClips.size())
            return;
        std::map<size_t, glm::mat3> pose;
        for (const auto& c : m_microClips[size_t(m_sophiaMicro)]) {
            if (c->name != def->clip)
                continue;
            const float at = c->loop && c->length > 0.f ? std::fmod(m_armsNow.t, c->length)
                                                        : std::min(m_armsNow.t, c->length);
            for (const vf::voxel::BoneTrack& track : c->tracks)
                for (size_t k = 0; k < n; ++k)
                    if (bones[k].id == track.boneId)
                        pose[k] = vf::voxel::boneEulerMatrix(vf::voxel::sampleTrackEuler(track.keys, at));
        }
        // the clip was made with her head straight: a hand near it goes with it as it turns
        int head = -1;
        for (size_t k = 0; k < n; ++k)
            if (bones[k].name == "head")
                head = int(k);
        const Arm arm(b);
        if (head >= 0 && arm.whole() && pose.count(size_t(arm.upper)) && pose.count(size_t(arm.fore)) &&
            pose.count(size_t(arm.hand))) {
            glm::mat3 &u = pose[size_t(arm.upper)], &f = pose[size_t(arm.fore)], &h = pose[size_t(arm.hand)];
            const glm::vec3 shoulder = bones[size_t(arm.upper)].a, elbow = bones[size_t(arm.fore)].a,
                            wrist = bones[size_t(arm.hand)].a;
            const glm::vec3 at1 = shoulder + u * (elbow - shoulder), at2 = at1 + u * f * (wrist - elbow);
            const glm::vec3 face = bones[size_t(head)].a + glm::vec3(0.f, 0.08f, 0.f);
            const float byHead = 1.f - soft((glm::distance(at2, face) - 0.24f) / 0.20f);
            if (byHead > 0.f) {
                const glm::mat3 back = glm::transpose(b.boneRot[size_t(arm.trunk)]);
                const glm::mat3 turned = back * b.boneRot[size_t(head)];
                const glm::vec3 there =
                    turned * at2 + back * (b.boneXform[size_t(head)] - b.boneXform[size_t(arm.trunk)]);
                const glm::mat3 with = glm::mat3_cast(
                    glm::slerp(glm::quat(1.f, 0.f, 0.f, 0.f), glm::normalize(glm::quat_cast(turned)), byHead));
                const glm::mat3 hand = with * u * f * h;
                const vf::voxel::ArmPose arms = vf::voxel::reachArm(
                    shoulder, elbow, wrist, glm::mix(at2, there, byHead), at1 - 0.5f * (shoulder + at2));
                u = arms.upper;
                f = arms.fore;
                h = glm::transpose(u * f) * hand;
            }
        }
        for (const auto& [k, r] : pose)
            ease(k, r);
    } else {
        const Arm arm(b);
        if (!arm.whole())
            return;
        const glm::vec3 shoulder = bones[size_t(arm.upper)].a, elbow = bones[size_t(arm.fore)].a,
                        wrist = bones[size_t(arm.hand)].a;
        glm::vec3 to, fingers, inward; // her wrist, the way of her fingers, and of the inside of her hand
        if (def->within > 0.f) {
            // his arm above the elbow, on her right as he stands before her
            const glm::vec3 right = glm::normalize(b.toWorld(b.rig.center - glm::vec3(0.1f, 0.f, 0.f)) -
                                                   b.toWorld(b.rig.center));
            glm::vec3 sleeve = m_game.player.pos +
                               glm::vec3(0.f, 0.70f * m_game.data.player.height, 0.f) + 0.23f * playerSize(m_game.data.player.eye) * right;
            if (m_game.sitting) { // side by side on the log: the arm next to her, under his lower eyes
                glm::vec3 toHer = b.toWorld(b.rig.center) - m_camera.pos;
                toHer.y = 0.f;
                sleeve = m_camera.pos - glm::vec3(0.f, 0.40f, 0.f) +
                         0.21f * toHer / std::max(glm::length(toHer), 1e-3f);
            }
            const glm::mat3& trunk = b.boneRot[size_t(arm.trunk)];
            const glm::vec3 p = glm::transpose(trunk) * (b.toLocal(sleeve) - b.boneXform[size_t(arm.trunk)]);
            fingers = glm::normalize(glm::vec3(0.12f, 0.40f, 0.90f));
            inward = { 0.92f, -0.15f, 0.15f };
            to = p - fingers * (kPalm * sophiaSize(b.scale));
            const float reach = 0.96f * (glm::distance(shoulder, elbow) + glm::distance(elbow, wrist));
            const float far = glm::distance(shoulder, to);
            const float step = dt / 0.35f; // (not yet, or no longer: she is too far off)
            m_armsReach = std::clamp(m_armsReach + (far > 1.35f * reach ? -step : step), 0.f, 1.f);
            if (far > reach)
                to = shoulder + (to - shoulder) * (reach / far);
            w *= soft(m_armsReach);
        } else {
            // an open palm before her chest, or further out to him; higher where the panel would hide it
            const bool high = m_game.chatting;
            const float size = 0.5f + 0.5f * m_armsNow.size;
            to = glm::vec3(0.02f, -0.26f + (high ? 0.19f : 0.f), (high ? 0.27f : 0.33f) * size);
            if (def->when == "you")
                to.z += 0.13f * size;
            to = shoulder + sophiaSize(b.scale) * to;
            to.y += 0.025f * std::sin(3.14159265f * std::min(1.f, m_armsNow.t / def->seconds));
            fingers = { 0.10f, 0.25f, 0.95f };
            inward = { 0.30f, 0.95f, -0.10f };
            m_armsReach = 0.f;
        }
        for (const auto& [k, r] : reachTo(b, arm, to, fingers, inward, glm::vec3(-0.7f, -0.6f, -0.5f)))
            ease(k, r);
    }
    vf::voxel::composeBoneChain(b.rig, local, b.boneRot, b.boneXform);
}

// The palm of one hand of hers lies at `at`, its fingers and its inside that way (all in
// the world), as far as `much` says. `pole`: where her elbow goes, in the frame of her
// trunk (x: outward).
void App::sophiaHandTo(vf::voxel::MicroBehaviour& b, bool left, const glm::vec3& at, const glm::vec3& fingers,
                       const glm::vec3& inward, float much, const glm::vec3& pole)
{
    const Arm arm(b, left);
    const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
    const size_t n = bones.size();
    if (!arm.whole() || much <= 0.f || b.boneRot.size() != n || b.boneXform.size() != n)
        return;
    std::vector<glm::mat3> local(n);
    glm::vec3 drift(0.f);
    for (size_t k = 0; k < n; ++k) {
        const int up = bones[k].parent;
        local[k] = up >= 0 ? glm::transpose(b.boneRot[size_t(up)]) * b.boneRot[k] : b.boneRot[k];
        if (up < 0)
            drift = b.boneXform[k] - (bones[k].a - b.boneRot[k] * bones[k].a);
    }
    const glm::mat3 toTrunk = glm::transpose(b.boneRot[size_t(arm.trunk)]);
    const glm::vec3 way = glm::normalize(toTrunk * b.dirToLocal(fingers));
    const glm::vec3 shoulder = bones[size_t(arm.upper)].a;
    glm::vec3 to = toTrunk * (b.toLocal(at) - b.boneXform[size_t(arm.trunk)]) - kPalm * sophiaSize(b.scale) * way;
    const float reach = 0.97f * (glm::distance(shoulder, bones[size_t(arm.fore)].a) +
                                 glm::distance(bones[size_t(arm.fore)].a, bones[size_t(arm.hand)].a));
    if (const float far = glm::distance(shoulder, to); far > reach)
        to = shoulder + (to - shoulder) * (reach / far);
    for (const auto& [k, r] : reachTo(b, arm, to, way, toTrunk * b.dirToLocal(inward),
                                      { pole.x * arm.out, pole.y, pole.z }))
        local[k] = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(local[k])),
                                             glm::normalize(glm::quat_cast(r)), much));
    vf::voxel::composeBoneChain(b.rig, local, b.boneRot, b.boneXform);
    for (glm::vec3& x : b.boneXform)
        x += drift;
}

bool App::sophiaPalmAt(const vf::voxel::MicroBehaviour& b, bool left, glm::vec3& palm, glm::mat3& hand) const
{
    const Arm arm(b, left);
    if (!arm.whole() || b.boneRot.size() != b.rig.bones.size() || b.boneXform.size() != b.boneRot.size())
        return false;
    const size_t k = size_t(arm.hand);
    hand = b.renderRot() * b.boneRot[k] * handAtRest(arm.out);
    palm = b.toWorld(b.boneRot[k] * b.rig.bones[k].a + b.boneXform[k]) + kPalm * sophiaSize(b.scale) * hand[0];
    return true;
}

// Seated on the log her hands lie on her thighs. (Her clip props them on the wood beside
// her, which bent one wrist into the air and put the other through her hip.) A gesture
// takes them from there.
void App::sophiaHandsOnLap(vf::voxel::MicroBehaviour& b, float dt)
{
    m_lapHands = std::clamp(m_lapHands + (sheSitsOnLog() ? dt : -dt) / 0.6f, 0.f, 1.f);
    const size_t n = b.rig.bones.size();
    if (m_lapHands <= 0.f || b.boneRot.size() != n || b.boneXform.size() != n)
        return;
    // (by where they are: the rig's `_l` leg is her right one, and the arms crossed)
    const auto at = [&](const char* name, bool left) {
        for (size_t k = 0; k < n; ++k)
            if (b.rig.bones[k].name.rfind(name, 0) == 0 && (b.rig.bones[k].a.x > b.rig.center.x) == left)
                return b.toWorld(b.boneRot[k] * b.rig.bones[k].a + b.boneXform[k]);
        return glm::vec3(0.f);
    };
    const float w = soft(m_lapHands) * (1.f - soft(m_armsUp));
    const glm::vec3 down(0.f, -1.f, 0.f);
    const glm::vec3 hips[2] = { at("thigh", false), at("thigh", true) },
                    knees[2] = { at("shin", false), at("shin", true) };
    for (int k = 0; k < 2; ++k) {
        const glm::vec3 along = glm::normalize(knees[k] - hips[k]);
        const glm::vec3 in = glm::normalize(hips[1 - k] - hips[k]);
        // on top of the thigh, square to it
        const glm::vec3 over = glm::normalize(-down + along * glm::dot(down, along));
        sophiaHandTo(b, k == 1, glm::mix(hips[k], knees[k], k == 1 ? 0.78f : 0.84f) + 0.095f * sophiaSize(b.scale) * over,
                     glm::normalize(along + 0.25f * in), -over, w, { 1.f, -0.3f, -0.15f }); // (elbows out, clear of her waist)
    }
}

// As a talk begins she comes a step or two nearer, and for a touch half a step
// more. True while she does, or stands there to go on talking.
bool App::sophiaComesNearer(size_t i, vf::voxel::MicroBehaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const glm::vec3 centre = b.toWorld(b.rig.center);
    const glm::vec2 here(centre.x, centre.z), him(g.player.pos.x, g.player.pos.z);
    const float apart = glm::distance(here, him), feet = b.pivot.y + b.renderOffset().y;
    const bool live = takesPart(g);
    const bool seated = g.sitting || g.sophiaFireSit;
    const bool free = live && m.order == "none" && !g.staging && !seated && m.bag.clip < 0.f && !m.bag.down &&
                      !(b.clip && b.clipActive) && std::abs(feet - g.player.pos.y) < 1.5f;
    // (his first words of his own are a beginning, too: the talk may still be open
    // from a scene she has just told, or a recording that is still to be heard)
    if (g.talk.open && (!m.talkOpen || (g.talk.hisWords && !m.heSpoke)))
        m.nearerDue = 6.f; // (as soon as she is on her feet)
    m.nearerDue = g.talk.open ? std::max(0.f, m.nearerDue - dt) : 0.f;
    const auto wayTo = [&](float metres) {
        const glm::vec2 to = him - (him - here) / std::max(apart, 1e-3f) * metres;
        return vf::game::walkClear(sophiaSolid(int(i), false, false), { here.x, feet, here.y }, to);
    };
    // (four times a second: while she is still getting up her feet are too low for any way)
    if (m.nearerDue > 0.f && free && int(4.f * m.nearerDue) != int(4.f * (m.nearerDue + dt))) {
        const vf::game::SophGazeDef& gaze = vf::game::sophiaGazeNow(g.data, g.state);
        if (!vf::game::stepsNearer(apart, gaze, sophiaCool(), seated) || apart >= 4.f) {
            m.nearerDue = 0.f;
        } else if (wayTo(gaze.nearTo)) {
            m.nearerDue = 0.f;
            m.nearer = gaze.nearTo;
            m.nearerFor = 0.f;
            m.nearerHim = him;
            spdlog::info("game: sophia comes nearer: {:.1f} m to {:.1f} m", apart, m.nearer);
        }
    }
    if (!g.talk.open && m.talkOpen)
        m_sophiaHands.talkOver();
    m.talkOpen = g.talk.open;
    m.heSpoke = g.talk.open && g.talk.hisWords;
    if (m.nearer <= 0.f)
        return false;
    m.nearerFor += dt;
    if (!free || apart <= m.nearer + 0.06f || m.nearerFor > 5.f || glm::distance(him, m.nearerHim) > 0.4f) {
        spdlog::info("game: sophia stands {:.1f} m before him", apart);
        m.nearer = 0.f;
        b.command = vf::voxel::MicroBehaviour::Command::Stop;
        b.hasHeadingTarget = false;
        b.speed = m.baseSpeed;
        b.homeOffset = b.offset;
        return false;
    }
    // Straight to him, slower and slower: too short a way to search for one (the
    // search would lead her round him).
    const glm::vec2 dir = (him - here) / std::max(apart, 1e-3f);
    if (!wayTo(m.nearer)) {
        spdlog::info("game: sophia finds no free way nearer to him than {:.1f} m", apart);
        m.nearer = 0.f;
        return false;
    }
    sophiaForgetWay();
    m.navDriving = m.navWantWalk = true;
    b.command = vf::voxel::MicroBehaviour::Command::Walk;
    b.hasHeadingTarget = true;
    b.headingTarget = std::atan2(dir.x, dir.y);
    const float want = std::clamp(1.4f * (apart - m.nearer), 0.35f, 1.1f);
    b.speed += std::clamp(want - b.speed, -4.f * dt, 2.2f * dt);
    b.stride = std::clamp(b.speed / 0.9f, 0.75f, 1.8f);
    return true;
}

// They talk and he walks on: with nothing else to do she comes along, until the
// talk rests. It is no order: nothing is said, shown or saved of it.
bool App::sophiaComesAlong(size_t i, vf::voxel::MicroBehaviour& b, float dt)
{
    using Command = vf::voxel::MicroBehaviour::Command;
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const bool may = takesPart(g) && g.talk.open && m.order == "none" && !g.staging && !g.sitting &&
                     !g.sophiaFireSit && !g.sophiaSteering && !sophiaSeated() && !sophiaLying() && m.dressStage < 0 && !sophiaCool();
    const auto stop = [&](Command then) {
        sophiaForgetWay();
        b.command = then;
        b.hasHeadingTarget = false;
        b.speed = m.baseSpeed;
        b.homeOffset = b.offset; // she stays where the talk has brought her
    };
    if (!may) {
        if (std::exchange(m.along, false) && m.order == "none")
            stop(Command::Auto);
        return false;
    }
    const glm::vec3 centre = b.toWorld(b.rig.center);
    const glm::vec2 here(centre.x, centre.z), him(g.player.pos.x, g.player.pos.z);
    const glm::vec3 feet(here.x, b.pivot.y + b.renderOffset().y, here.y);
    const float apart = glm::distance(here, him);
    const bool floors = std::abs(feet.y - g.player.pos.y) > 0.6f && !sophiaBesideHim(feet, 1.8f);
    if (floors || vf::game::comesAlong(apart, m.along && b.command == Command::Walk)) {
        if (!std::exchange(m.along, true))
            spdlog::info("game: sophia comes along as they talk");
        const glm::vec3 place = sophiaPlaceByHim(apart > 1e-3f ? (here - him) / apart : glm::vec2(1.f, 0.f));
        sophiaWalkTo(i, b, dt, { place.x, place.z }, 0.45f, false, place.y);
        return true;
    }
    if (!m.along)
        return false;
    stop(Command::Stop);
    b.converse(him - here);
    return true;
}

// Where her face is, in the world; false while she has none.
bool App::sophiaFaceAt(glm::vec3& face) const
{
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size())
        return false;
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    if (b.boneRot.size() != b.rig.bones.size() || b.boneXform.size() != b.boneRot.size())
        return false;
    for (size_t k = 0; k < b.rig.bones.size(); ++k)
        if (b.rig.bones[k].name == "head") {
            face = b.toWorld(b.boneRot[k] * b.rig.bones[k].a + b.boneXform[k]);
            return true;
        }
    return false;
}

// Where her lips are, in the world.
bool App::sophiaMouthAt(glm::vec3& mouth) const
{
    glm::vec3 head;
    if (!sophiaFaceAt(head))
        return false;
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    for (size_t k = 0; k < b.rig.bones.size(); ++k)
        if (b.rig.bones[k].name == "head")
            mouth = b.toWorld(b.boneRot[k] * (b.rig.bones[k].a + sophiaSize(b.scale) * kLips) + b.boneXform[k]);
    return true;
}

// rad between the middle of his view and her face
float App::sophiaViewOff() const
{
    glm::vec3 face;
    if (!sophiaFaceAt(face) || glm::distance(face, m_camera.pos) < 1e-3f)
        return 3.14159265f;
    return std::acos(std::clamp(glm::dot(m_camera.forward(), glm::normalize(face - m_camera.pos)), -1.f, 1.f));
}

// While the panel is open his eyes rest on her: below her face, so that her face
// stands high in the picture and her hands are to be seen over the panel.
void App::sophiaTalkView(float dt)
{
    GameRuntime& g = m_game;
    glm::vec3 face;
    if (!g.chatting || g.staging || !sophiaFaceAt(face))
        return;
    const glm::vec3 d = face - glm::vec3(0.f, kBelowFace, 0.f) - m_camera.pos; // (seated his eyes are lower)
    const float away = glm::length(glm::vec2(d.x, d.z));
    if (away < 0.2f || away > 6.f)
        return;
    const float w = 1.f - std::exp(-3.f * dt);
    m_camera.yaw += w * std::remainder(std::atan2(d.z, d.x) - m_camera.yaw, 6.28318531f);
    m_camera.pitch += w * (std::clamp(std::atan2(d.y, away), -0.8f, 0.6f) - m_camera.pitch);
}

} // namespace app
} // namespace vf
