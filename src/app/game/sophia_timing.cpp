// The time Sophia takes (the rules: src/game/timing.*): pauses before and in what she
// says, silence at the fire, a sentence broken off because something happens, and how
// much she says without being spoken to.
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"
#include "game/timing.hpp"

#include <algorithm>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {
namespace {

constexpr float kCatchesBreath = 0.35f; // s from the word she breaks off at to the next
constexpr float kPicksUp = 1.2f;        // s of quiet, then she takes up what she was saying
constexpr float kWalksOff = 3.f;        // m further from her than when she began
constexpr float kLeftAgain = 120.f;     // s

} // namespace

// A scripted run goes without, unless the script wants it (`pauses on`): its own
// times are to the tenth of a second.
bool App::sophiaPaced() const { return m_game.data.sophiaTiming.enabled && (!m_game.scripted || m_game.paced); }

float App::sophiaRoll() { return float(uint32_t(m_game.rng()) >> 8) / 16777216.f; }

bool App::sophiaMaySpeak() const
{
    if (sophiaLesson()) // (the lesson has its own words)
        return false;
    return !sophiaPaced() || vf::game::ownVoiceMay(m_game.data.sophiaTiming, m_game.mind.ownVoice);
}

// The next sentence waits its time. True while it does.
bool App::sophiaTakesTime(SophiaTalk::Sentence& s, float dt)
{
    GameRuntime& g = m_game;
    SophiaTalk& t = g.talk;
    t.holds = false;
    if (!sophiaPaced() || s.number < 0 || s.shown)
        return false;
    if (s.pause < 0.f) {
        const vf::game::SophTimingDef& def = g.data.sophiaTiming;
        const float personal = t.hesitated ? 0.f : vf::game::hesitates(def, s.text, s.feel, sophiaRoll());
        t.hesitated = t.hesitated || personal > 0.f;
        // (what the model took to think counts)
        s.pause = personal + (t.begun ? vf::game::breath(def, sophiaRoll()) : std::max(0.f, t.thinks - t.sinceHis));
        if (personal > 0.f)
            spdlog::info("game: sophia hesitates ({:.1f} s)", personal);
    }
    s.pause -= dt;
    return t.holds = s.pause > 0.f;
}

// Something happens while she speaks: she breaks off, says `line` instead, and takes
// up what she was saying afterwards, or lets it go. False when she was silent.
bool App::sophiaBreaksOff(const std::string& line, const std::string& why, bool leaves)
{
    GameRuntime& g = m_game;
    SophiaTalk& t = g.talk;
    if (line.empty() || !g.data.sophiaTiming.enabled || g.staging || t.startled || (t.sounding.empty() && t.sentences.empty()))
        return false;
    ++g.mind.linesSaid;
    sophiaBreakOff();
    t.brokeOff = std::exchange(t.cutOff, {});
    t.brokeWhy = why;
    t.startled = SophiaTalk::Startle { line, kCatchesBreath, leaves };
    t.turn = SophiaTalk::Turn::Speaking;
    spdlog::info("game: sophia breaks off ({}): {}", why, t.brokeOff);
    return true;
}

// A reaction with something to say at once (`breaks`), only while she speaks.
bool App::sophiaInterrupted(const std::string& id)
{
    GameRuntime& g = m_game;
    for (const vf::game::SophReactionDef& r : g.data.sophiaReactions) {
        if (r.id != id || r.breaks.empty())
            continue;
        const auto was = g.sophiaReactCooldown.find(id);
        if ((was != g.sophiaReactCooldown.end() && g.time - was->second < r.cooldown) ||
            !std::all_of(r.needs.begin(), r.needs.end(), [&](const std::string& n) { return g.state.has(n); }) ||
            !sophiaBreaksOff(r.breaks, g.mind.lastEvent, false))
            return false;
        g.sophiaReactCooldown[id] = g.time;
        return true;
    }
    return false;
}

// After her breath: the word that broke in.
void App::sophiaStartleTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaTalk& t = g.talk;
    t.sinceHis += dt;
    if (!t.startled || (t.startled->in -= dt) > 0.f)
        return;
    const SophiaTalk::Startle s = *t.startled;
    t.startled.reset();
    sophiaUtter(s.line, "", s.leaves ? "calm" : "worried");
    if (s.leaves) { // he has walked away from her: that was that
        t.brokeOff.clear();
        t.unanswered = 0;
        t.open = t.hisWords = false;
        return;
    }
    t.waiting = t.unanswered > 0; // she had not got to his words at all: they are still open
    t.resumes = t.open && !t.waiting && !t.brokeOff.empty();
}

// Seconds of quiet after which she takes up her broken sentence, < 0: she does not.
float App::sophiaPicksUp() const { return m_game.talk.resumes ? kPicksUp : -1.f; }

// For a prompt, once: what she was saying when she broke off.
std::string App::sophiaBrokeOffWords()
{
    SophiaTalk& t = m_game.talk;
    t.resumes = false;
    if (t.brokeOff.empty())
        return {};
    return " You broke off in the middle of a sentence" + (t.brokeWhy.empty() ? "" : ", because " + t.brokeWhy) +
           ". You were saying: \"" + std::exchange(t.brokeOff, {}) + "\". Take it up again in a few words, or let it go.";
}

void App::sophiaTimingTick(float dist, bool together, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    SophiaTalk& t = g.talk;
    const vf::game::SophTimingDef& def = g.data.sophiaTiming;
    if (!def.enabled)
        return;
    vf::game::ownVoiceTick(def, m.ownVoice, together, dt);
    m.slipAgo += dt;
    if (m.hush > 0.f) {
        m.hush = !together || g.herTurn() ? 0.f : std::max(0.f, m.hush - dt);
        if (m.hush <= 0.f) {
            spdlog::info("game: the silence at the fire is over");
            m.talkIn = std::min(m.talkIn, 2.f);
        }
    }
    // he walks away from her in the middle of it
    if (t.sounding.empty()) {
        t.apartAt = dist;
        return;
    }
    const bool comes = m.order == "follow" || m.order == "come" || m.hands.held();
    if (def.leaves > 0.f && dist > def.leaves && dist > t.apartAt + kWalksOff && !comes && !g.player.inWater &&
        sophiaPaced() && g.time - m.leftAt > kLeftAgain) {
        m.leftAt = g.time;
        sophiaBreaksOff(sophiaOneOf(def.left), "he walked away", true);
    }
}

// Side by side by the fire: rather than say something, she says nothing for a while.
bool App::sophiaFallsSilent()
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (!sophiaPaced() || m.hushed || !heSitsOnLog() || !sheSitsOnLog() || sophiaSore())
        return false;
    const float roll = g.scripted ? 0.f : sophiaRoll(); // (a script counts on it)
    m.hush = vf::game::silence(g.data.sophiaTiming, g.state, sophiaChatty(), roll, sophiaRoll());
    if (m.hush <= 0.f)
        return false;
    m.hushed = true; // (the next time she says something)
    m.lookAt = glm::vec2(g.data.fire.pos.x, g.data.fire.pos.z);
    m.lookAtFresh = m.hush;
    m_sophiaSmileFor = std::max(m_sophiaSmileFor, 4.f);
    spdlog::info("game: sophia is silent by the fire, and likes it ({:.0f} s)", m.hush);
    return true;
}

// The slip of this answer, told to the model; "" for none.
std::string App::sophiaSlipWords()
{
    GameRuntime& g = m_game;
    if (!sophiaPaced() || sophiaSore())
        return {};
    const float roll = sophiaRoll(), which = sophiaRoll();
    const vf::game::SophSlipDef* slip = vf::game::slipNow(g.data.sophiaTiming, g.state, g.mind.slipAgo, roll, which);
    if (!slip)
        return {};
    g.mind.slipAgo = 0.f;
    spdlog::info("game: sophia makes a slip ({})", slip->id);
    return " " + slip->you;
}

} // namespace app
} // namespace vf
