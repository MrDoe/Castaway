// Sophia's own will in the game (the rules: src/game/own_will.*): asked for something
// while she is hungry or cold she sees to that first and then keeps her word, what she
// put off she comes back to by herself, and a quarrel stands between them until they
// have talked it out.
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"
#include "game/own_will.hpp"
#include "game/sophia_regard.hpp"
#include "game/talk.hpp"

#include <algorithm>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {
namespace {

constexpr float kTogether = 8.f;   // m: she is with him
constexpr float kRestsFirst = 25.f; // s by the fire at least, before she is ready to go
constexpr float kMishapNear = 6.f; // m

const vf::game::SophActionDef* actionDef(const vf::game::GameData& d, const std::string& id)
{
    for (const vf::game::SophActionDef& a : d.sophiaActions)
        if (a.id == id)
            return &a;
    return nullptr;
}

std::string thing(const vf::game::SophActionDef* a) { return !a ? "" : a->plan.empty() ? a->hint : a->plan; }

} // namespace

const std::string& App::sophiaOneOf(const std::vector<std::string>& lines) const
{
    static const std::string none;
    return lines.empty() ? none : lines[m_game.mind.linesSaid % lines.size()];
}

// Something stands between them: he has hurt her, or they have not talked it out yet.
bool App::sophiaSore() const
{
    return sophiaCool() || m_game.state.quarrel.stage != vf::game::SophQuarrel::None;
}

// He asks her for this: what she says when she does something else first; "" when she
// does it at once. (`givesIn`: he has given her a good reason.)
std::string App::sophiaFirstLine(const vf::game::SophActionDef& asked) const
{
    const GameRuntime& g = m_game;
    const vf::game::SophWillDef& will = g.data.sophiaWill;
    if (!will.enabled || g.mind.givesIn == asked.id)
        return {};
    if (g.mind.first == asked.id && !g.mind.first.empty() && g.mind.order == g.mind.firstDoing)
        return sophiaOneOf(will.stands); // she is at it
    const vf::game::SophFirst f = vf::game::sophiaFirst(g.data, g.state, sophiaNeeds(), asked);
    if (!f.act || g.sophiaBrings())
        return {};
    return sophiaOneOf(asked.gotoSpot || asked.id == "follow" ? f.def->go : f.def->work);
}

// She does what he has asked her for in the talk; first, perhaps, something for herself.
void App::sophiaAsked(const std::string& deed)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophActionDef* a = actionDef(g.data, deed);
    if (a && m.givesIn != deed) {
        if (!m.first.empty() && m.first == deed && m.order == m.firstDoing) {
            spdlog::info("game: sophia stays with it: first '{}'", m.firstDoing);
            return;
        }
        const vf::game::SophFirst f = vf::game::sophiaFirst(g.data, g.state, sophiaNeeds(), *a);
        if (f.act && !g.sophiaBrings() && vf::game::sophiaActionAvailable(*a, g.data, g.state) && sophiaRefusal(*a).empty()) {
            const std::string need = f.def->state, act = f.act->id;
            sophiaOrder(act);
            if (m.order == act) {
                m.careThen = m.first = deed;
                m.firstDoing = act;
                m.firstNeed = need;
                spdlog::info("game: sophia is {}: first '{}', then '{}'", need, act, deed);
                return;
            }
        }
    }
    sophiaOrder(deed);
}

// She has seen to herself, now she does what he asked.
void App::sophiaKeepsWord()
{
    SophiaMind& m = m_game.mind;
    const std::string then = m.first;
    sophiaOrder(then);
    if (m.order != then)
        return;
    spdlog::info("game: sophia keeps her word: '{}'", then);
    sophiaMeans(sophiaOneOf(m_game.data.sophiaWill.now));
}

void App::sophiaWillTick(float dist, float dt, bool own)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophWillDef& will = g.data.sophiaWill;
    if (!will.enabled)
        return;
    // warm or rested again before her time by the fire is over: that was what she wanted
    if (!m.first.empty() && m.order == m.firstDoing && m.phase == SophiaMind::Phase::Working && m.t > kRestsFirst &&
        !g.inTalk() && vf::game::sophiaState(g.data.sophiaBody, sophiaNeeds(), m.firstNeed) <= 0.f) {
        const vf::game::SophActionDef* doing = actionDef(g.data, m.firstDoing);
        if (doing && doing->holdSeconds > 2.f * kRestsFirst)
            sophiaKeepsWord();
    }
    if (vf::game::quarrelSlept(g.state)) {
        g.state.regard.levels[g.data.sophiaChat.regard.coolMeasure] = 0.f;
        spdlog::info("game: sophia has slept on it, the quarrel is over");
    }
    const bool quiet = own && !g.inTalk() && !g.herTurn() && !g.staging && !sophiaLying() && !sophiaSwimming() &&
                       m.dressStage < 0 && g.state.has("done:sophia_talk") && g.audio.mixer()->speaking().empty();
    // it stands between them, and he says nothing: she does
    vf::game::SophQuarrel& q = g.state.quarrel;
    if (q.stage == vf::game::SophQuarrel::None || q.raised) {
        m.quarrelFor = 0.f;
    } else if (dist < kTogether && (m.quarrelFor += dt) > 60.f * will.quarrel.raiseMinutes && quiet && m.order != "pull_away") {
        q.raised = true;
        spdlog::info("game: sophia brings up the quarrel");
        sophiaMeans(sophiaOneOf(q.stage == vf::game::SophQuarrel::Open ? will.quarrel.raises : will.quarrel.after));
        gameSave();
        return;
    }
    // what went wrong at her work she tells him, back with him, and laughs
    if (!m.mishap.empty() && quiet && dist < kMishapNear && !g.sophiaBrings()) {
        spdlog::info("game: sophia laughs at herself");
        sophiaMeans(std::exchange(m.mishap, {}));
    }
}

// What `kind` has done to a quarrel between them.
void App::sophiaQuarrelHears(const std::string& kind, const std::string& his)
{
    GameRuntime& g = m_game;
    const std::string words = g.state.quarrel.words;
    switch (vf::game::quarrelHears(g.data, g.state, kind, his)) {
    case vf::game::QuarrelTurn::Begins:
        spdlog::info("game: a quarrel stands between them ('{}')", g.state.quarrel.words);
        g.mind.quarrelFor = 0.f;
        break;
    case vf::game::QuarrelTurn::Sorry:
        spdlog::info("game: he is sorry, but it is not talked out");
        g.mind.quarrelFor = 0.f;
        break;
    case vf::game::QuarrelTurn::Over:
        spdlog::info("game: they have talked it out");
        g.state.regard.levels[g.data.sophiaChat.regard.coolMeasure] = 0.f;
        g.state.her.spirit = std::min(1.f, g.state.her.spirit + 0.1f);
        sophiaNoteEvent("the two of you talked it out, and it is over");
        sophiaRegardNote(g.data.sophiaWill.quarrel.made, "(" + words + ")");
        break;
    case vf::game::QuarrelTurn::None:
        break;
    }
}

// Her own mind, for every prompt: her opinion on what the talk is of, what she still
// means to do for him, and what stands between them.
std::string App::sophiaWillWords() const
{
    const GameRuntime& g = m_game;
    const vf::game::SophWillDef& will = g.data.sophiaWill;
    if (!will.enabled)
        return {};
    std::string talk;
    for (const auto& [who, text] : vf::game::chatTail(g.chatLog, 3))
        talk += text + " ";
    std::string s = vf::game::tasteWords(will, g.state, talk) + vf::game::quarrelWords(will, g.state.quarrel, false);
    if (const vf::game::SophActionDef* later = actionDef(g.data, g.state.sophiaLater.action))
        s += " He asked you for this and you told him another time: " + later->hint + ". You will come back to it by yourself.";
    return s;
}

// One sentence on what she wants now, for the end of every prompt.
std::string App::sophiaWantWords() const
{
    const GameRuntime& g = m_game;
    const SophiaMind& m = g.mind;
    if (!g.data.sophiaWill.enabled || !g.state.has("done:sophia_talk"))
        return {};
    vf::game::SophMoment now;
    if (!m.first.empty() && m.order == m.firstDoing) {
        now.first = thing(actionDef(g.data, m.firstDoing));
        now.then = thing(actionDef(g.data, m.first));
    } else if (const vf::game::SophActionDef* a = actionDef(g.data, m.order); a && a->hasSpot && !a->gotoSpot)
        now.doing = thing(a);
    now.worst = vf::game::sophiaWorst(g.data.sophiaBody, sophiaNeeds());
    now.fire = heSitsOnLog() && sheSitsOnLog();
    now.talks = g.inTalk();
    now.hearts = g.state.has("love:inlove") ? 3 : g.state.has("love:close") ? 2 : g.state.has("love:warm") ? 1 : 0;
    return vf::game::momentWant(g.state, now);
}

} // namespace app
} // namespace vf
