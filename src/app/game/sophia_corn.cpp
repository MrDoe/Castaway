// The grilled cob he gives her (game.json fire.roast.give): her right hand goes out
// for it, draws it off the stick he holds, and she eats it out of both hands, on her
// feet or seated, bite by bite. He grills it and holds it out in player_work.cpp.
#include "app/app.hpp"
#include "app/game/player_work.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/quaternion.hpp>

namespace vf {
namespace app {
namespace {

// s since her hand went out: it is there, the cob is off the stick, before her mouth
constexpr float kThere = 0.75f, kOff = 1.5f, kUp = 2.4f;
constexpr float kBite = 2.6f, kDown = 1.0f; // s from bite to bite, and of putting it away
constexpr int kBites = 6;
constexpr float kEnd = kUp + kBites * kBite;
constexpr float kInPalm = 0.032f; // m from her palm to the middle of what it holds

float ease(float x)
{
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

// the cob's way up, the way into it from her palm, and what is square to both
glm::mat3 frameOf(const glm::vec3& along, const glm::vec3& into)
{
    const glm::vec3 t = glm::normalize(along), n = glm::normalize(into - t * glm::dot(into, t));
    return glm::mat3(t, n, glm::cross(t, n));
}

struct Biting {
    int bite = 0;     // the one she is at
    float t = 0.f;    // s into it
    float near = 0.f; // 0 held low .. 1 at her lips
};
Biting biting(float cob)
{
    Biting b;
    const float t = std::clamp(cob - kUp, 0.f, kBites * kBite - 1e-3f);
    b.bite = int(t / kBite);
    b.t = t - float(b.bite) * kBite;
    b.near = cob < kUp || cob >= kEnd ? 0.f : ease(b.t / 0.5f) * (1.f - ease((b.t - 0.85f) / 0.5f));
    return b;
}

} // namespace

void App::sophiaCobHands(vf::voxel::MicroBehaviour& b, float dt)
{
    GameRuntime& g = m_game;
    vf::app::SophiaMind& m = g.mind;
    const vf::game::FireDef::Roast& roast = g.data.fire.roast;
    if (m.cob < 0.f)
        return;
    glm::vec3 lips;
    if (g.staging || sophiaLying() || sophiaSwimming() || !sophiaMouthAt(lips) || m.cob >= kEnd + kDown) {
        m.cob = -1.f;
        return;
    }
    const float before = m.cob;
    // (she does not speak with her mouth full: the next bite waits)
    const bool waits = m.cob >= kUp && m.cob < kEnd && biting(m.cob).t < 0.1f && m.cobPause < 9.f &&
                       g.audio.mixer()->speakerTalks() && g.audio.mixer()->speakingLevel() >= 0.f;
    m.cobPause = waits ? m.cobPause + dt : 0.f;
    if (!waits)
        m.cob += dt;
    if (before < kCobTaken && m.cob >= kCobTaken) {
        m_sophiaSmileFor = std::max(m_sophiaSmileFor, 1.2f);
        g.audio.playOr("pickup", "click");
        if (const vf::game::SophGiveDef* given = gameGiveDef(g.roastFor))
            gameGiven(*given, g.roastFor);
    }
    const Biting now = biting(m.cob);
    if (m.cob >= kUp && m.cob < kEnd && now.t >= 0.7f && biting(before).t < 0.7f)
        g.audio.playOr("eat", "pickup");

    int head = -1;
    for (size_t k = 0; k < b.rig.bones.size(); ++k)
        if (b.rig.bones[k].name == "head")
            head = int(k);
    if (head < 0)
        return;
    const float size = sophiaSize(b.scale);
    const glm::mat3 face = b.renderRot() * b.boneRot[size_t(head)];
    const glm::vec3 left = face[0], up = face[1], ahead = face[2];

    // on his stick, then off its tip, then level before her mouth, its tip to her left
    const float off = ease((m.cob - kCobTaken) / (kOff - kCobTaken));
    const float hers = ease((m.cob - kCobTaken - 0.25f) / (kUp - kCobTaken - 0.25f));
    const glm::mat3 there = frameOf(g.cobAlong, left);
    const glm::mat3 here = frameOf(left + 0.07f * up, 0.90f * ahead - 0.42f * up);
    const glm::mat3 cob = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(there)),
                                                    glm::normalize(glm::quat_cast(here)), hers));
    // (each bite a little further in from the tip)
    const float in = (0.045f + 0.013f * float(now.bite)) * std::min(1.f, roast.length / 0.185f);
    const glm::vec3 eaten = lips + here[0] * in + ahead * glm::mix(0.080f, 0.016f, now.near) -
                            up * glm::mix(0.095f, 0.004f, now.near);
    const glm::vec3 tip = glm::mix(g.cobTip + g.cobAlong * (0.21f * off), eaten, hers);

    // her right hand round the lower end, its thumb to the tip
    const float down = 1.f - ease((m.cob - kEnd) / kDown);
    const float right = ease(m.cob / kThere) * down;
    const glm::vec3 grip = tip - cob[0] * (roast.length + 0.018f);
    sophiaHandTo(b, false, grip - cob[1] * (kInPalm * size), glm::cross(cob[1], cob[0]), cob[1], right,
                 { 0.45f, -1.f, -0.25f });
    // and the left under the other end
    const float other = ease((m.cob - kCobTaken - 0.6f) / 0.85f) * down;
    const glm::vec3 below = glm::normalize(0.92f * up - 0.38f * cob[0]);
    sophiaHandTo(b, true, tip - cob[0] * 0.014f - below * (0.022f + 0.014f * size),
                 glm::normalize(ahead * 0.72f - cob[0] * 0.62f + up * 0.25f), below, other, { 0.45f, -1.f, -0.25f });
}

// Shown where her hand really is, once nothing moves it any more.
void App::sophiaCobShow(const vf::voxel::MicroBehaviour& b)
{
    GameRuntime& g = m_game;
    const vf::game::FireDef::Roast& roast = g.data.fire.roast;
    if (roast.cob.empty())
        return;
    const float t = g.mind.cob;
    const Biting now = biting(t);
    const bool bitten = t >= kEnd || now.bite > 3 || (now.bite == 3 && now.t > 1.3f);
    for (const std::string* file : { &roast.cob, &roast.bitten })
        for (size_t i = 0; i < m_microOccluders.size(); ++i) {
            const auto box = m_glbBoxes.find(int(i));
            if (m_microOccluders[i].layerFile != *file || box == m_glbBoxes.end())
                continue;
            const glm::vec3 base = box->second.first + box->second.second * glm::vec3(0.5f, 0.f, 0.5f);
            glm::vec3 palm;
            glm::mat3 hand; // her fingers, the inside of her hand, her thumb
            if (t < kCobTaken || bitten != (file == &roast.bitten) || !sophiaPalmAt(b, false, palm, hand)) {
                m_microSvoPass.setWorldAnimation(i, glm::vec3(0.f), glm::mat3(1.f), base, false);
                continue;
            }
            const float mine = ease((t - kCobTaken) / 0.3f); // (it does not jump into her hand)
            const glm::vec3 along = glm::normalize(glm::mix(g.cobAlong, hand[2], mine));
            const glm::vec3 tip = glm::mix(g.cobTip, palm + hand[1] * (kInPalm * sophiaSize(b.scale)) +
                                                         hand[2] * (roast.length + 0.018f), mine);
            // she turns it after each bite
            const float turned = 0.9f * (float(now.bite) + ease((now.t - 1.4f) / 0.8f));
            const glm::vec3 a = glm::normalize(hand[1] - along * glm::dot(hand[1], along)), c = glm::cross(along, a);
            const glm::vec3 lead = a * std::cos(turned) + c * std::sin(turned);
            m_microSvoPass.setWorldAnimation(i, tip - along * box->second.second.y - base,
                                             glm::mat3(glm::cross(along, lead), along, lead), base, true);
        }
}

float App::sophiaCobMouth() const
{
    const float t = m_game.mind.cob;
    if (t < kUp || t >= kEnd)
        return -1.f;
    const Biting now = biting(t);
    if (now.t < 0.75f)
        return 0.95f * ease((now.t - 0.2f) / 0.25f) * (1.f - ease((now.t - 0.6f) / 0.15f));
    return now.t < 2.3f ? 0.05f + 0.05f * std::sin((now.t - 0.75f) * 11.f) : 0.f; // (she chews with it shut)
}

} // namespace app
} // namespace vf
