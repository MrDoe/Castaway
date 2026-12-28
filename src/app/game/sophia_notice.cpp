// What Sophia notices of him: where he looks, what he takes in hand, lights and
// builds, and what he is about to do wrong; and what has happened without her,
// which she does not know until he tells her.
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"
#include "game/attention.hpp"

#include <algorithm>
#include <cctype>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {
namespace {

constexpr float kFollows = 8.f;    // m: she is with him and sees where he looks
constexpr float kSees = 25.f;      // m: she is there when something happens
constexpr float kInHand = 1.5f;    // s he must hold a thing: leafing through the tools is nothing
constexpr float kLookSeconds = 4.f;
constexpr float kRemarkAgain = 60.f; // s between two remarks on what he does

std::string unseen(const std::string& flag) { return "unseen:" + flag; }

} // namespace

// A remark on something she sees him do: seldom, and each kind only now and then.
void App::sophiaRemarks(const std::string& id)
{
    GameRuntime& g = m_game;
    if (!sophiaMaySpeak())
        return;
    std::map<std::string, float>& last = g.mind.notice.remarked;
    for (const vf::game::SophReactionDef& r : g.data.sophiaReactions) {
        if (r.id != id)
            continue;
        for (const auto& [what, at] : last)
            if (g.time - at < (what == id ? r.cooldown : kRemarkAgain))
                return;
        last[id] = g.time;
        sophiaReact(id);
        return;
    }
}

void App::sophiaNoticeTick(const glm::vec3& her, float dist, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const bool awake = !sophiaLying();
    SophiaNotice& n = m.notice;

    // what happened while she was not there she knows nothing of
    for (const vf::game::SophStoryDef& e : g.data.sophiaStory) {
        const bool now = g.state.has(e.flag);
        const bool fresh = now && n.known && !n.story.count(e.flag);
        if (now)
            n.story.insert(e.flag);
        if (fresh && !e.unseen.empty() && (dist > kSees || !awake)) {
            g.state.flags.insert(unseen(e.flag));
            spdlog::info("game: sophia has not seen '{}'", e.flag);
        }
    }

    if (n.known && awake && g.state.has("done:sophia_talk")) {
        if (g.state.equipped != n.inHand) {
            n.inHand = g.state.equipped;
            n.heldFor = 0.f;
        }
        const float before = n.heldFor;
        n.heldFor += dt;
        if (before < kInHand && n.heldFor >= kInHand && !n.inHand.empty())
            if (const vf::game::ItemDef* item = g.data.item(n.inHand))
                sophiaWitness("he took this in his hand: " + item->name, g.player.pos);
        if (g.state.fireBurns() && !n.fire && glm::distance(g.player.pos, g.data.fire.pos) < 4.f) {
            sophiaWitness("he lit the camp fire", g.data.fire.pos);
            if (dist < kFollows)
                sophiaRemarks("he_lit_fire");
        }
        if (g.state.wellRings > n.rings) {
            sophiaWitness("he laid stones in the well he is building", g.player.pos);
            if (dist < kSees)
                sophiaRemarks("he_builds");
        }
        if (g.state.wood >= n.wood + 2)
            sophiaWitness("he brought " + std::to_string(g.state.wood - n.wood) + " logs of firewood", g.player.pos);
    }
    n.known = true;
    n.fire = g.state.fireBurns();
    n.rings = g.state.wellRings;
    n.wood = g.state.wood;

    // his eyes rest on something: she looks there too
    const glm::vec3 view = m_camera.forward();
    const glm::vec3 face = her + glm::vec3(0.f, 0.7f, 0.f) - m_camera.pos;
    const bool with = awake && dist < kFollows && !g.staging && !sophiaSunning() && !sophiaSwimming() &&
                      g.screen == GameScreen::Playing && m.lookAtFresh <= 0.f;
    if (vf::game::gazeFollowed(n.gaze, view, glm::normalize(face), dt) && with) {
        const float reach = vf::game::gazeReach(view, g.data.player.eye);
        const glm::vec2 way = glm::normalize(glm::vec2(view.x, view.z) + glm::vec2(1e-5f, 0.f));
        m.lookAt = glm::vec2(m_camera.pos.x, m_camera.pos.z) + reach * way;
        m.lookAtFresh = kLookSeconds;
        spdlog::info("game: sophia looks where he looks ({:.1f} {:.1f})", m.lookAt.x, m.lookAt.y);
    }
}

// He tried what cannot be done yet, and she was there: `why` is what is missing.
void App::sophiaSawHimFail(const std::string& why)
{
    GameRuntime& g = m_game;
    if (!g.state.has("done:sophia_talk") || sophiaLying())
        return;
    const size_t before = g.mind.episodes.size();
    const std::string text = "he tried something that does not work yet (" + why + ")";
    if (!g.mind.episodes.empty() && g.mind.episodes.back().text == text)
        return; // (once is enough)
    sophiaWitness(text, g.player.pos);
    if (g.mind.episodes.size() != before && sophiaBesideHim(kFollows))
        sophiaRemarks("he_fails");
}

bool App::sophiaBesideHim(float metres) const
{
    if (m_sophiaMicro < 0 || m_sophiaMicro >= int(m_microBehaviours.size()) ||
        m_sophiaMicro >= int(m_microOccluders.size()))
        return false;
    const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
    const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) + m_microBehaviours[size_t(m_sophiaMicro)].renderOffset();
    return glm::distance(her, m_game.player.pos) < metres;
}

// He speaks of something that happened without her: now she knows it.
void App::sophiaLearns(const std::string& his)
{
    GameRuntime& g = m_game;
    std::string low = his;
    for (char& c : low)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    for (const vf::game::SophStoryDef& e : g.data.sophiaStory)
        if (g.state.has(unseen(e.flag)) && std::any_of(e.about.begin(), e.about.end(), [&](const std::string& w) {
                return low.find(w) != std::string::npos;
            })) {
            g.state.flags.erase(unseen(e.flag));
            spdlog::info("game: he tells sophia of '{}'", e.flag);
        }
}

// What has happened so far, as far as she knows it.
std::string App::sophiaStoryWords() const
{
    const GameRuntime& g = m_game;
    std::string s;
    for (const vf::game::SophStoryDef& e : g.data.sophiaStory)
        if (g.state.has(e.flag))
            s += " " + (g.state.has(unseen(e.flag)) ? e.unseen : e.text);
    return s;
}

} // namespace app
} // namespace vf
