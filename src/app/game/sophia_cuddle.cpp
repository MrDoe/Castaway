// On the towels, in love: she moves over to him, turns on her side and lies against
// him, her head on his shoulder, an arm across his chest; his arm goes round her.
// Now and then she props herself up and kisses him. When: game/cuddle.hpp. She goes
// back to her own towel before one of the two gets up.
#include "app/app.hpp"
#include "app/game/lying.hpp"
#include "app/game/player_work.hpp"
#include "game/cuddle.hpp"

#include <glm/gtc/quaternion.hpp>

#include <cstdlib>

namespace vf {
namespace app {
namespace {

using Behaviour = vf::voxel::MicroBehaviour;
using vf::game::Cuddle;
namespace LieAt = vf::game::LieAt;

constexpr float kBeside = 0.45f;     // m from the middle of his hips to hers
constexpr float kHerHips = 0.18f;   // m they are over the towel, on her side
constexpr float kUpToKiss = 0.24f;   // m she moves up along him for it
constexpr float kFaces = 0.30f;      // m between their eyes as they kiss (see player.hpp kissShotPose)

// The towels' frame: up along him to his head, across to her towel, off the sand.
struct Frame {
    glm::vec3 head, across, up;
};
Frame frameOf(const App::BeachPlace& his, const App::BeachPlace& hers)
{
    Frame f;
    f.head = glm::normalize(glm::vec3(-his.feet.x, std::tan(glm::radians(his.slope)), -his.feet.y));
    const glm::vec3 over = hers.pos - his.pos;
    f.across = glm::normalize(over - f.head * glm::dot(over, f.head));
    f.up = glm::normalize(glm::cross(f.head, f.across));
    if (f.up.y < 0.f)
        f.up = -f.up;
    f.across = glm::normalize(f.across - f.up * glm::dot(f.across, f.up));
    return f;
}

// the shortest turn from one direction to the other, a share of it, `most` radians of it
glm::mat3 turnTo(const glm::vec3& from, const glm::vec3& to, float share, float most)
{
    const glm::vec3 a = glm::normalize(from), b = glm::normalize(to), axis = glm::cross(a, b);
    const float angle = std::acos(std::clamp(glm::dot(a, b), -1.f, 1.f));
    if (glm::length(axis) < 1e-5f || angle < 1e-4f)
        return glm::mat3(1.f);
    return glm::mat3_cast(glm::angleAxis(std::min(angle * share, most), glm::normalize(axis)));
}

// A bone and all that hangs from it turn about its joint (model's frame).
void turnBelow(Behaviour& b, size_t bone, const glm::mat3& R)
{
    const glm::vec3 joint = b.boneRot[bone] * b.rig.bones[bone].a + b.boneXform[bone];
    for (size_t k = 0; k < b.rig.bones.size(); ++k)
        for (int up = int(k); up >= 0; up = b.rig.bones[size_t(up)].parent)
            if (size_t(up) == bone) {
                b.boneRot[k] = R * b.boneRot[k];
                b.boneXform[k] = joint + R * (b.boneXform[k] - joint);
                break;
            }
}

glm::mat3 lookBasis(const glm::vec3& ahead, const glm::vec3& up)
{
    const glm::vec3 f = glm::normalize(ahead), r = glm::normalize(glm::cross(f, up));
    return glm::mat3(r, glm::cross(r, f), -f);
}

} // namespace

bool App::sophiaCuddles() const { return m_game.active && m_game.mind.cuddle.near > 0.f; }

// Every step while she lies on her towel (sophiaSunSteer).
void App::sophiaCuddleTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophActionDef* a = sunAction();
    const bool both = a && gameLies() && !g.staging && g.lieGoal > 0.f && g.lieAt > LieAt::kElbows + 0.6f &&
                      m.sunGoal > 0.f && m.sunAt > LieAt::kElbows - 0.05f;
    const bool likes = a && !a->sun.besideNeeds.empty() && !sophiaSore() &&
                       std::all_of(a->sun.besideNeeds.begin(), a->sun.besideNeeds.end(),
                                   [&](const std::string& n) { return g.state.has(n); });
    const bool there = m.cuddle.near > 0.f, close = m.cuddle.near >= 1.f;
    if (vf::game::cuddleStep(m.cuddle, both, likes, m_sophiaInTalk || g.inTalk() || g.chatting || g.talkLine, dt)) {
        g.cuddleYaw = m_camera.yaw;
        g.cuddlePitch = m_camera.pitch;
        g.state.flags.insert("done:sophia_kiss");
        sophiaRegardNote("closeness", "(you kissed)");
        sophiaNoteEvent("lying against him on the beach towel you kissed him, of your own accord");
        spdlog::info("game: sophia kisses him on the towel");
    }
    if (!there && m.cuddle.near > 0.f) {
        if (!a->sun.beside.empty() && !m.cuddle.kisses)
            sophiaMeans(a->sun.beside);
        spdlog::info("game: sophia moves over to him on the towel");
    } else if (!close && m.cuddle.near >= 1.f) {
        sophiaNoteEvent("you lie against him on the beach towel, your head on his shoulder");
    }
}

// Asked for a kiss while she lies in his arm, she gives it from there.
bool App::sophiaCuddleKiss()
{
    if (m_game.mind.cuddle.near < 1.f || m_game.staging)
        return false;
    m_game.mind.cuddle.next = 0.f; // (as soon as the word is said)
    return true;
}

// Her body, over the pose and the place her towel gives her.
void App::sophiaCuddleBody(Behaviour& b)
{
    GameRuntime& g = m_game;
    const Cuddle& c = g.mind.cuddle;
    const vf::game::SophActionDef* a = sunAction();
    if (!sophiaCuddles() || g.staging || !a || !gameLies())
        return;
    const BeachPlace his = beachPlace(a->sun.hisTowel, a->face), hers = beachPlace(a->sun.towel, a->face);
    const size_t n = b.rig.bones.size();
    if (!his.on || !hers.on || b.boneRot.size() != n || b.boneXform.size() != n)
        return;
    const float share = lying::eased(c.near), kiss = c.kissShare();
    const lying::His h = lying::hisLying(his, g.lieAt, g.data.player.eye);
    const Frame f = frameOf(his, hers);
    const float size = sophiaSize(b.scale);
    // which of her sides is up, as she faces him
    const bool leftUp = glm::dot(glm::cross(f.head, -f.across), f.up) > 0.f;

    const glm::vec3 baseHips = b.toWorld(lying::hipsOf(b));
    const glm::mat3 baseRot = b.rot;
    std::vector<glm::mat3> local(n), rot;
    std::vector<glm::vec3> xform;
    size_t head = n, neck = n, chest = n, spine = n;
    for (size_t k = 0; k < n; ++k) {
        const std::string& nm = b.rig.bones[k].name;
        (nm == "head" ? head : nm == "neck" ? neck : nm == "chest" ? chest : nm == "spine" ? spine : k) = k;
        const int up = b.rig.bones[k].parent;
        const glm::mat3 from = up >= 0 ? glm::transpose(b.boneRot[size_t(up)]) * b.boneRot[k] : b.boneRot[k];
        const bool left = nm.ends_with("_l"), top = left != leftUp; // (the bones' names count from her front)
        const float side = left ? 1.f : -1.f, knee = b.rig.bones[k].role == vf::voxel::BoneRole::Knee ? 0.5f : 1.f;
        glm::vec3 deg(0.f);
        bool set = true;
        if (nm == "spine")
            deg.x = 5.f;
        else if (nm == "chest")
            deg.x = 4.f;
        else if (nm == "neck")
            deg.x = 6.f;
        else if (nm == "head")
            deg.x = 4.f;
        else if (nm.starts_with("thigh")) // (the upper knee before her, against his leg)
            deg = { top ? -44.f : -10.f, 0.f, side * (top ? 4.f : 0.f) };
        else if (nm.starts_with("shin"))
            deg.x = (top ? 66.f : 20.f) * knee;
        else if (nm.starts_with("foot"))
            deg.x = 28.f;
        else
            set = false;
        local[k] = set ? glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(from)),
                                                   glm::normalize(glm::quat_cast(vf::voxel::boneEulerMatrix(deg))), share))
                       : from;
    }
    if (head >= n || neck >= n || chest >= n || spine >= n)
        return;
    vf::voxel::composeBoneChain(b.rig, local, rot, xform);
    b.boneRot = rot;
    b.boneXform = xform;

    // on her side, facing him, her head where his shoulder is and her hips beside his
    const auto headMiddle = [&] {
        return b.boneRot[head] * (b.rig.bones[head].a + glm::vec3(0.f, 0.10f * size, 0.f)) + b.boneXform[head];
    };
    const glm::vec3 up = glm::normalize(b.rig.up), ahead = glm::normalize(b.rig.forward);
    const glm::vec3 faces = glm::normalize(-f.across - 0.22f * f.up);
    const glm::vec3 along = glm::normalize(f.head - faces * glm::dot(f.head, faces));
    const glm::mat3 onSide = glm::mat3(glm::cross(along, faces), along, faces) *
                             glm::transpose(glm::mat3(glm::cross(up, ahead), up, ahead));
    const glm::vec3 body = headMiddle() - lying::hipsOf(b);
    const glm::vec3 pillow = h.hips + 0.57f * f.head + 0.15f * f.across + 0.195f * f.up;
    glm::vec3 there = h.hips + kBeside * f.across + (kHerHips - h.pose.hips) * f.up;
    const float off = glm::length(pillow - there - f.head * glm::dot(pillow - there, f.head));
    there += f.head * (glm::dot(pillow - there, f.head) - std::sqrt(std::max(glm::dot(body, body) - off * off, 0.01f)));
    const glm::mat3 target = turnTo(onSide * body, pillow - there, 1.f, 0.7f) * onSide;
    there += kUpToKiss * kiss * f.head;
    b.rot = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(baseRot)), glm::normalize(glm::quat_cast(target)), share));
    b.bodyRot = glm::mat3(1.f);
    const glm::vec3 hips = glm::mix(baseHips, there, share) + f.up * (0.24f * share * (1.f - share));
    b.offset += hips - b.toWorld(lying::hipsOf(b));

    // she props herself up on her elbow and comes over his face
    const auto eyesIt = m_glbEyes.find(m_sophiaMicro);
    if (eyesIt == m_glbEyes.end())
        return;
    const auto eyes = [&] { return b.boneRot[head] * eyesIt->second + b.boneXform[head]; };
    const glm::vec3 over = glm::normalize(0.88f * f.up + 0.40f * f.across - 0.16f * f.head);
    if (kiss > 0.f) {
        const glm::vec3 from = b.toWorld(eyes());
        const glm::vec3 want = b.toLocal(glm::mix(from, h.eyes + kFaces * over, kiss));
        for (int pass = 0; pass < 4; ++pass)
            for (const auto& [bone, part] : { std::pair { spine, 0.7f }, std::pair { chest, 0.7f }, std::pair { neck, 0.4f } }) {
                const glm::vec3 joint = b.boneRot[bone] * b.rig.bones[bone].a + b.boneXform[bone];
                turnBelow(b, bone, turnTo(eyes() - joint, want - joint, part, 0.45f));
            }
    }
    // her face: at rest on his shoulder and a little up to him, then to his
    // (dozing she lets it lie, awake she looks up at him)
    sophiaTurnHeadTo(b, m_camera.pos, share * glm::mix(glm::mix(0.95f, 0.35f, g.mind.sunShut * (1.f - kiss)), 1.6f, kiss));

    // one arm across his chest; the other lies between them, its hand at his shoulder
    const float arms = lying::eased((c.near - 0.45f) / 0.55f);
    const glm::vec3 chestTop = h.hips + 0.125f * f.up;
    sophiaHandTo(b, leftUp, chestTop + (0.36f + 0.08f * kiss) * f.head - 0.20f * f.across,
                 glm::normalize(-f.across + 0.35f * f.head), -f.up, arms, { 0.15f, -1.f, 0.25f });
    const glm::vec3 sand = h.hips + (0.03f - h.pose.hips) * f.up + 0.66f * f.head + 0.30f * f.across; // (she props herself up on it)
    sophiaHandTo(b, !leftUp, glm::mix(chestTop + 0.46f * f.head + 0.17f * f.across, sand, kiss),
                 glm::normalize(f.head - 0.5f * f.across), -f.up, arms, { 0.3f, -0.9f, 0.4f });

    static const bool trace = std::getenv("VF_TRACE_CUDDLE") != nullptr;
    if (trace && m_frameIdx % 20 == 0) {
        const glm::vec3 e = b.toWorld(eyes()), d = e - h.eyes, m = b.toWorld(headMiddle()) - pillow;
        spdlog::info("cuddle: near {:.2f} kiss {:.2f} head off {:.2f} her eyes from his: up {:+.2f} across {:+.2f} head {:+.2f}",
                     double(c.near), double(kiss), double(glm::length(m)), double(glm::dot(d, f.up)),
                     double(glm::dot(d, f.across)), double(glm::dot(d, f.head)));
    }
}

// His arm on her side goes round her (his joints, before the step).
void App::gameCuddleArm(Behaviour& b) const
{
    const float share = lying::eased((m_game.mind.cuddle.near - 0.15f) / 0.6f);
    const vf::game::SophActionDef* a = sunAction();
    if (share <= 0.f || !a)
        return;
    const BeachPlace his = const_cast<App*>(this)->beachPlace(a->sun.hisTowel, a->face),
                     hers = const_cast<App*>(this)->beachPlace(a->sun.towel, a->face);
    if (!his.on || !hers.on)
        return;
    const Frame f = frameOf(his, hers);
    const bool left = glm::dot(glm::cross(f.head, f.up), f.across) > 0.f; // (he lies on his back)
    const float side = left ? -1.f : 1.f;
    for (size_t k = 0; k < b.rig.bones.size() && k < b.poseRot.size(); ++k) {
        const std::string& nm = b.rig.bones[k].name;
        if (nm.ends_with("_l") == left) // (their names count from his front)
            continue;
        glm::vec3 deg;
        if (nm.starts_with("upperarm"))
            deg = { 8.f, 0.f, side * 78.f };
        else if (nm.starts_with("forearm"))
            deg = { -35.f, 0.f, side * -72.f };
        else
            continue;
        b.poseRot[k] = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(b.poseRot[k])),
                                                 glm::normalize(glm::quat_cast(vf::voxel::boneEulerMatrix(deg))), share));
    }
}

// The kiss as he sees it: his face to hers, the way a head on a towel turns; and back.
void App::gameCuddleView()
{
    GameRuntime& g = m_game;
    const float k = g.mind.cuddle.kissShare();
    const vf::game::SophActionDef* a = sunAction();
    if (!g.mind.cuddle.kissing() || m_sophiaMicro < 0 || !a) {
        if (g.cuddleLooks) { // over: he looks where he looked before
            g.cuddleLooks = false;
            m_camera.yaw = g.cuddleYaw;
            m_camera.pitch = g.cuddlePitch;
            m_camera.roll = 0.f;
        }
        return;
    }
    g.cuddleLooks = true;
    const Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const auto eyes = m_glbEyes.find(m_sophiaMicro);
    const BeachPlace his = beachPlace(a->sun.hisTowel, a->face);
    glm::vec3 at = m_camera.pos + glm::vec3(0.f, 1.f, 0.f);
    for (size_t q = 0; q < b.rig.bones.size() && q < b.boneRot.size() && eyes != m_glbEyes.end(); ++q)
        if (b.rig.bones[q].name == "head")
            at = b.toWorld(b.boneRot[q] * eyes->second + b.boneXform[q]);
    const auto ahead = [](float yaw, float pitch) {
        return glm::vec3(std::cos(pitch) * std::cos(yaw), std::sin(pitch), std::cos(pitch) * std::sin(yaw));
    };
    const glm::quat from = glm::quat_cast(lookBasis(ahead(g.cuddleYaw, g.cuddlePitch), glm::vec3(0.f, 1.f, 0.f)));
    const glm::quat to = glm::quat_cast(lookBasis(at - m_camera.pos, glm::vec3(-his.feet.x, 0.f, -his.feet.y)));
    const glm::mat3 v = glm::mat3_cast(glm::slerp(from, to, std::min(1.f, 1.15f * k)));
    const glm::vec3 fwd = -v[2];
    m_camera.pitch = std::asin(std::clamp(fwd.y, -1.f, 1.f));
    m_camera.yaw = std::atan2(fwd.z, fwd.x);
    const glm::mat3 level = lookBasis(fwd, glm::vec3(0.f, 1.f, 0.f));
    m_camera.roll = std::atan2(-glm::dot(v[1], level[0]), glm::dot(v[1], level[1]));
}

} // namespace app
} // namespace vf
