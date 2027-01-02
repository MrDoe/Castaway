// Talking with Sophia. A model on this computer (llama-swap, GPU) answers in
// character from the persona + live game state, and the answer is spoken a
// sentence at a time, in her cloned voice (game_voice.cpp): she begins as soon
// as her first sentence is ready, its text comes with its voice, and he can cut
// in at any moment. The panel is only where he types; the talk goes on without
// it. The model and the voice run off-thread (one answer at a time); the main
// thread takes what they have ready and never waits for them.
//
// Env: VF_LIVE_CHAT=0 disables; VF_LLM_URL/VF_LLM_MODEL/VF_LLM_KEY override
// the LLM endpoint (defaults: llama-swap on 8080, qwen3-4b-instruct-2507,
// sk-llama-local). Scripted runs talk only with VF_TEST_CHAT: with a text the
// panel opens with it (and VF_TEST_CHAT_REPLY answers, else the model), empty
// the script gives both sides (`say`, `reply`).
#include "app/app.hpp"

#include "ai/chat_llm.hpp"
#include "audio/clip.hpp"
#include "audio/synth.hpp"
#include "game/sense.hpp"
#include "game/sophia_consent.hpp"
#include "game/sophia_heart.hpp"
#include "game/sophia_intent.hpp"
#include "game/sophia_regard.hpp"
#include "game/own_will.hpp"
#include "game/talk.hpp"
#include "game/timing.hpp"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

namespace vf {
namespace app {
namespace {

using Talk = SophiaTalk;
constexpr float kFadeSeconds = 0.15f;  // of a sentence he cuts short
constexpr size_t kTurnsKept = 9;       // of the talk, in a prompt
constexpr float kLettersASecond = 14.f; // how fast she speaks (canned recordings)
constexpr float kCoaxSeconds = 180.f;   // after her no, in which he may talk her round
constexpr size_t kLongScene = 700;      // letters: a scene has more to tell than an answer

std::string trimCopy(std::string s)
{
    const auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!s.empty() && ws(s.front()))
        s.erase(s.begin());
    while (!s.empty() && ws(s.back()))
        s.pop_back();
    return s;
}

const char* testChat()
{
    static const char* const e = std::getenv("VF_TEST_CHAT");
    return e;
}

// The model's answer in a check: script `chat mock JSON`, else the variable.
std::string mockReply(const GameRuntime& g)
{
    static const char* const e = std::getenv("VF_TEST_CHAT_REPLY");
    return !g.chatMock.empty() ? g.chatMock : e ? e : "";
}

// The script gives her answers itself.
bool cannedRun(const GameRuntime& g) { return g.scripted && testChat() && !*testChat(); }

// The last turns of the talk for the model. What he does (*between asterisks*)
// is told apart from his words, or she answers it as if spoken.
std::vector<std::pair<std::string, std::string>>
talkSoFar(const std::vector<std::pair<std::string, std::string>>& log)
{
    std::vector<std::pair<std::string, std::string>> turns = vf::game::chatTail(log, kTurnsKept);
    for (auto& [who, text] : turns)
        if (const vf::game::ChatWords w = vf::game::splitChatWords(text); who == "You" && !w.done.empty())
            text = "[He does this, without saying it: " + w.done + "] " + w.said;
    return turns;
}

std::string lowerCase(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

bool App::gameMayChat() const
{
    const char* e = std::getenv("VF_LIVE_CHAT");
    return !(m_game.scripted && !testChat()) && !(e && e[0] == '0');
}

void App::gameTalkLineOpen(bool walking)
{
    GameRuntime& g = m_game;
    if (g.chatting || g.talkLine || (g.staging && !g.armHold) || g.screen != GameScreen::Playing || !gameMayChat() ||
        g.data.sophiaChat.system.empty() || !g.state.has("done:sophia_talk") || g.player.inWater ||
        g.player.onTrunk)
        return;
    if (!sophiaNear(g.data.sophiaTalk.hears)) {
        gameMessage("She is too far away to hear you.");
        return;
    }
    g.talk.field[0] = '\0';
    g.talkLine = g.talkKeyHeld = true;
    g.talkWalks = walking;
}

void App::gameTalkLineClose()
{
    m_game.talkLine = m_game.talkWalks = false;
    m_game.prevUse = true; // (the Enter that sent it is no use of anything)
}

bool App::gameTalkLineSay(const std::string& text)
{
    if (!trimCopy(text).empty() && !sophiaHears(text))
        return false;
    gameTalkLineClose();
    return true;
}

void App::gameChatOpen()
{
    GameRuntime& g = m_game;
    if (g.chatting)
        return;
    // Scripted runs stay deterministic unless the VF_TEST_CHAT hook drives
    // one exchange headlessly (the whole Gemma+TTS path, like the speak hook).
    if (!gameMayChat() || gameHeadUnder())
        return;
    if (g.data.sophiaChat.system.empty()) {
        gameMessage("She has nothing to say right now.");
        return;
    }
    sophiaWoken();
    g.talkLine = false;
    g.chatting = true;
    gameMessage("Talk freely: type below. What stands between asterisks you do instead of saying it, "
                "like *Hug her*. Esc to stop.");
    spdlog::info("game: live conversation opened");
    if (testChat() && *testChat())
        sophiaHears(testChat());
}

void App::gameChatClose()
{
    m_game.chatting = false;
    m_game.prevUse = true; // (an E still held was typed)
    spdlog::info("game: live conversation closed");
}

bool App::sophiaHears(const std::string& raw)
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    const std::string text = trimCopy(raw);
    const char* off = std::getenv("VF_LIVE_CHAT");
    if (text.empty() || (off && off[0] == '0') || (g.scripted && !testChat()) ||
        g.data.sophiaChat.system.empty())
        return false;
    sophiaWoken();
    if (std::exchange(g.herWoken, false)) {
        t.woken = true;
        sophiaRegardNote("woken", "(he woke her)");
    }
    sophiaBreakOff();
    vf::game::ownVoiceHeard(g.data.sophiaTiming, g.mind.ownVoice);
    g.mind.hush = t.sinceHis = 0.f;
    g.chatLog.push_back({ "You", text });
    // *give her the carrots*: out of the bag, as from the ring
    const vf::game::ChatWords typed = vf::game::splitChatWords(text);
    if (const std::string low = lowerCase(typed.done); low.find("give") != std::string::npos)
        for (const std::string& id : std::vector<std::string>(g.state.inventory))
            if (const vf::game::ItemDef* item = g.data.item(id);
                item && (low.find(lowerCase(item->name)) != std::string::npos ||
                         (!item->icon.empty() && low.find(item->icon) != std::string::npos))) {
                gameGive(id);
                if (typed.said.empty() && !t.unanswered) // (else she still owes him an answer)
                    return true;
                break;
            }
    ++t.unanswered;
    if (t.open && t.quiet > 0.f) { // his pace, from her last word to his answer
        g.mind.hisPauses.push_back(t.quiet);
        if (g.mind.hisPauses.size() > 4)
            g.mind.hisPauses.erase(g.mind.hisPauses.begin());
    }
    t.open = t.waiting = t.hisWords = true;
    t.followed = t.timed = false;
    t.quiet = 0.f;
    t.askedAt = std::chrono::steady_clock::now();
    t.problem.clear();
    return true;
}

void App::sophiaBreakOff()
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    {
        std::lock_guard<std::mutex> lk(g.chatMtx);
        ++g.chatGen; // the worker stops at its next look
        t.mail = {};
    }
    // (each in a statement of its own: mixer() holds the lock until its end)
    if (!t.sounding.empty() && g.audio.mixer()->queued("voice:" + t.sounding)) {
        const bool now = g.audio.mixer()->speaking() == "voice:" + t.sounding;
        const float share = now ? g.audio.mixer()->speakingShare() : 0.f; // still waiting its turn
        g.audio.mixer()->hushSpeaker(kFadeSeconds); // with all she has queued
        const std::string heard = vf::game::cutShort(t.soundingText, share);
        if (t.soundingLine < g.chatLog.size() && heard != t.soundingText) {
            t.cutOff = heard;
            if (!heard.empty()) {
                g.chatLog[t.soundingLine].second = heard;
            } else { // hardly begun: as if she had not
                g.chatLog.erase(g.chatLog.begin() + long(t.soundingLine));
                for (size_t* seen : { &g.mind.chatSeen, &t.judgedTo })
                    if (*seen > t.soundingLine)
                        --*seen;
                if (!g.chatLog.empty() && g.chatLog.back().first == "You")
                    t.unanswered = std::max(t.unanswered, t.asked);
            }
        }
    } else if (t.begun && (!t.sentences.empty() || !t.whole) && !g.chatLog.empty() &&
               g.chatLog.back().first == "Sophia") {
        t.cutOff = g.chatLog.back().second; // between two sentences
    }
    t.sounding.clear();
    t.sentences.clear();
    t.action = "none";
    t.whole = true;
    t.waiting = t.wantsCanned = t.begun = t.unjudged = false;
    t.followAt = -1.f;
    t.meant.reset();
    t.startled.reset();
    t.resumes = t.holds = t.tellsHurt = false;
}

void App::sophiaTalkReset()
{
    sophiaBreakOff();
    m_game.chatting = m_game.talkLine = m_game.talkWalks = false;
    std::lock_guard<std::mutex> lk(m_game.chatMtx);
    m_game.talk = {};
}

namespace {

// Her reply named no deed, but her words did it: "yes, come here", or (in love) "hold me".
std::string consentFromWords(const std::string& consent, bool inLove,
                             const std::map<std::string, std::string>& noes, const std::string& said)
{
    if (!consent.empty() && vf::game::sophiaAgreed(said))
        return consent;
    const std::string asks = inLove ? vf::game::sophiaInvites(said) : std::string();
    return asks.empty() || noes.count(asks) ? "none" : asks;
}

} // namespace

// What he has said and done, as a task for the model; and what she says without one.
App::SophiaAsk App::sophiaAskFor(const std::string& text, const std::string& fresh)
{
    GameRuntime& g = m_game;
    SophiaMind& mind = g.mind;
    SophiaAsk ask;
    const vf::game::ChatWords typed = vf::game::splitChatWords(text);
    std::vector<vf::game::SophPhrase> words, close;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions) {
        words.push_back({ a.id, a.phrases });
        if (!a.quiet)
            ask.known.push_back(a.id);
        if (!a.stage.empty())
            close.push_back({ a.id, a.phrases });
    }
    // a plain request is understood without a model, too; what he does with her,
    // not asks for, are only the moments close together
    std::string wanted = vf::game::sophiaActionFromRequest(typed.said, words);
    const std::string deed = vf::game::sophiaActionFromRequest(typed.done, close);
    if (deed != "none")
        wanted = deed;
    // "I was an idiot, I'm sorry" is no insult, whatever words are in it, and "that
    // was stupid of me, I smoked" is none either
    for (const vf::game::SophReactionDef& r : g.data.sophiaReactions)
        if (r.id == wanted && !r.he.empty() &&
            (vf::game::regardMakesUp(g.data.sophiaChat.regard, typed.said) ||
             vf::game::regardFromWords(g.data.sophiaChat.regard, typed.said) != r.he))
            wanted = "none";

    const bool grudge = sophiaSore() || vf::game::holdsGrudge(g.data, g.state);
    for (const vf::game::SophActionDef& a : g.data.sophiaActions)
        if (a.id == wanted && deed == "none" && (a.stage == "kiss" || a.stage == "hug") && !grudge) {
            mind.consent = ask.consent = a.id;
            mind.consentAt = g.time;
            g.state.flags.insert("yes:" + a.id);
        }
    ask.inLove = g.state.has("love:inlove") && !grudge;

    // Going on about what she has just said no to, or puts off until she has seen to
    // herself, he may talk her round. A good reason is enough for that, at once, too.
    const bool reason = vf::game::givesReason(g.data.sophiaWill, typed.said);
    const std::string refused = g.time - mind.refusedAt < kCoaxSeconds ? mind.refused : std::string();
    mind.givesIn.clear();
    if (!mind.refused.empty() && g.time - mind.refusedAt < kCoaxSeconds &&
        (wanted == "none" || wanted == mind.refused))
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.id == mind.refused &&
                vf::game::sophiaPersuadable(a, g.state, vf::game::sophiaUnwilling(a, sophiaAsked()), reason)) {
                mind.givesIn = a.id;
                if (reason)
                    wanted = a.id;
                // (without a model his coaxing is read off a few words)
                const std::string low = lowerCase(text);
                if (std::any_of(a.persuadeWords.begin(), a.persuadeWords.end(),
                                [&](const std::string& w) { return low.find(w) != std::string::npos; }))
                    wanted = a.id;
            }
    bool convinced = false; // she wanted to do something else first
    if (mind.givesIn.empty() && reason) {
        const std::string first = mind.order == mind.firstDoing ? mind.first : std::string();
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.id == (wanted == "none" ? first : wanted)) {
                const std::string no = vf::game::sophiaUnwilling(a, sophiaAsked());
                if (!no.empty() && !vf::game::sophiaPersuadable(a, g.state, no, true))
                    continue;
                convinced = no.empty() && !sophiaFirstLine(a).empty();
                if (!no.empty() || convinced) // (else there is nothing to talk her into)
                    mind.givesIn = wanted = a.id;
            }
    }
    if (mind.givesIn.empty())
        mind.refused.clear();
    if (!mind.givesIn.empty() && reason)
        ask.system += " He has given you a good reason for what he wants: it convinces you. Say so in a few words, and do it at once.";

    // what she would say no to now, whoever puts it into her mouth, or do only after something else
    for (const vf::game::SophActionDef& a : g.data.sophiaActions) {
        std::string no = vf::game::sophiaNotYet(a, g.state, &g.data);
        if (no.empty()) {
            no = sophiaRefusal(a);
            if (!no.empty() && a.id == refused && a.id == wanted && !g.data.sophiaWill.stands.empty())
                no = sophiaOneOf(g.data.sophiaWill.stands); // (the same again, and no reason)
        }
        if (!no.empty())
            ask.noes[a.id] = no;
    }
    for (const vf::game::SophActionDef& a : g.data.sophiaActions)
        if (!ask.noes.count(a.id))
            if (const std::string first = sophiaFirstLine(a); !first.empty())
                ask.firsts[a.id] = first;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions)
        if (a.id == wanted && (a.stage == "kiss" || a.stage == "hug") && ask.noes.count(a.id)) {
            ask.declined = a.id;
            ask.consent.clear();
        }
    if (!ask.consent.empty())
        ask.system += " He asks you for a " + ask.consent + ". If you agree, say so and use the action " +
                      ask.consent + "; if you do not want to, say no and use none.";
    ask.plainAction = wanted;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions) {
        if (a.id != wanted)
            continue;
        const auto no = ask.noes.find(a.id);
        if (no != ask.noes.end()) {
            ask.plain = no->second;
            ask.plainAction = "none";
            const std::string why = vf::game::sophiaUnwilling(a, sophiaAsked());
            vf::game::putOff(g.data.sophiaWill, g.state, a.id, why);
            if (vf::game::sophiaPersuadable(a, g.state, why, true)) {
                mind.refused = a.id;
                mind.refusedAt = g.time;
            }
        } else if (const auto first = ask.firsts.find(a.id); first != ask.firsts.end()) {
            ask.plain = first->second;
        } else {
            ask.plain = convinced ? sophiaOneOf(g.data.sophiaWill.yields) : a.id == mind.givesIn && !a.persuaded.empty() ? a.persuaded : a.accept;
        }
        // she cannot yet, and does what it takes first (`instead`)
        if (const auto lacks = a.refuse.find("needs"); lacks != a.refuse.end())
            for (const std::string& n : a.needs)
                if (!g.state.has(n)) {
                    ask.plain = lacks->second;
                    ask.plainAction = a.id;
                    ask.noes.erase(a.id);
                    ask.firsts.erase(a.id);
                }
        if (ask.plain.empty())
            ask.plain = "All right.";
        // he is at it: what remains is whether she lets him
        if (deed != "none") {
            if (no != ask.noes.end() && (a.stage == "kiss" || a.stage == "hug") && sophiaNear(1.8f)) {
                g.pushT = kPushSeconds;
                gameMessage("She pushes you back.");
                spdlog::info("game: sophia pushes him away ('{}')", a.id);
            }
            ask.must = ask.plainAction;
            if (no != ask.noes.end())
                ask.system = " You do not let him do that. Refuse, in the sense of: \"" + no->second + "\".";
            // reaching for her before she is that fond of him does not go down well
            for (const std::string& n : a.needs)
                if (n.rfind("love:", 0) == 0 && !g.state.has(n))
                    ask.he = "pushy";
        }
        break;
    }
    // A phrase-backed action with a reaction of its own is his being unkind:
    // whatever words she finds for it, she goes. Cooldown suppresses only the
    // going, not the blunt reply; it begins when she goes (sophiaTalkTick).
    g.talk.hurt.clear();
    for (const vf::game::SophReactionDef& r : g.data.sophiaReactions) {
        if (r.id != ask.plainAction || r.fallback.empty() ||
            !std::all_of(r.needs.begin(), r.needs.end(), [&](const std::string& n) { return g.state.has(n); }))
            continue;
        const auto cd = g.sophiaReactCooldown.find(r.id);
        const bool cooling = cd != g.sophiaReactCooldown.end() && g.time - cd->second < r.cooldown;
        ask.plain = r.fallback;
        ask.must = cooling ? "none" : r.id;
        ask.plainAction = ask.must;
        // (the phrases also fit "a stupid joke": how he meant it is hers to judge,
        // unless his words leave no doubt)
        if (vf::game::regardFromWords(g.data.sophiaChat.regard, fresh) == r.he)
            ask.he = r.he;
        ask.system = " This is the moment: " + r.hint + ".";
        if (!cooling)
            g.talk.hurt = r.id;
        break;
    }
    // (a word of a list may stand in a sentence that asks for nothing)
    const vf::game::SophActionDef* named = nullptr;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions)
        if (a.id == ask.plainAction && !a.saidAs.empty() && ask.must.empty() && mind.givesIn.empty())
            named = &a;
    ask.compares = g.settings.memoryEmbeddings;
    ask.embedFrom = embedSource();
    if (g.settings.memoryEmbeddings && (named || (ask.plain.empty() && ask.plainAction == "none"))) {
        ask.said = typed.said;
        ask.embeds = true;
        ask.examples = vf::game::senseExamples(g.data);
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (!a.saidAs.empty() && (ask.noes.count(a.id) || vf::game::sophiaActionAvailable(a, g.data, g.state)))
                ask.yeses[a.id] = a.accept.empty() ? "All right." : a.accept;
    }
    return ask;
}

std::string App::sophiaTalkPrompt()
{
    const GameRuntime& g = m_game;
    const Talk& t = g.talk;
    std::string s = sophiaKnows();
    if (sophiaSunning())
        s += " You lie on your towel on the beach in your wine-red bikini" + sophiaSunWords() +
             (sophiaCuddles() ? ". You lie on your side against the player, your head on his shoulder and your arm across his chest, and you are happy there."
              : gameLies() ? ", and the player lies on his own towel right beside you." : "; the player stands by you.");
    else if (g.sitting)
        s += " The player is sitting beside you by the fire right now.";
    s += sophiaChattyWords();
    s += sophiaBrokeOffWords();
    if (!t.cutOff.empty())
        s += " He cut you short while you were saying: \"" + t.cutOff + "\". You did not finish.";
    if (!t.owed.empty() && !t.meant)
        s += " What you still have to tell him, once you have answered him: " + t.owed;
    return s;
}

void App::sophiaAnswer()
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    t.waiting = false;
    t.asked = t.unanswered;
    // his words she has not answered go last, whatever she has remarked meanwhile
    std::vector<std::pair<std::string, std::string>> log, his; // the newest first
    t.his.clear();
    for (size_t i = g.chatLog.size(); i-- > 0;) {
        const bool open = g.chatLog[i].first == "You" && his.size() < t.asked;
        (open ? his : log).push_back(g.chatLog[i]);
        if (open && i >= t.judgedTo) // (what she had begun to answer before he cut in has been judged)
            t.his = vf::game::splitChatWords(g.chatLog[i].second).said + (t.his.empty() ? "" : " ") + t.his;
    }
    log.insert(log.begin(), his.begin(), his.end());
    std::reverse(log.begin(), log.end());
    const auto said = vf::game::chatTail(log, kTurnsKept);
    if (said.empty())
        return;
    SophiaAsk ask = sophiaAskFor(said.back().second, t.his);
    ++g.mind.linesSaid;
    // something stands between them, and he is sorry: she says what it was that hurt her
    const vf::game::SophQuarrel& quarrel = g.state.quarrel;
    t.tellsHurt = !quarrel.raised && (quarrel.stage == vf::game::SophQuarrel::Sorry ||
                                      (quarrel.stage == vf::game::SophQuarrel::Open &&
                                       vf::game::regardMakesUp(g.data.sophiaChat.regard, t.his)));
    t.thinks = sophiaPaced() ? vf::game::thinkPause(g.data.sophiaTiming, t.his, sophiaRoll()) : 0.f;
    t.hesitated = false;
    ask.system = sophiaTalkPrompt() + sophiaChatNotes() + ask.system +
                 (t.tellsHurt ? vf::game::quarrelWords(g.data.sophiaWill, quarrel, true) : sophiaSlipWords()) +
                 sophiaMindPrompt(true, true);
    if (const auto tired = g.data.sophiaBody.states.find("tired");
        std::exchange(t.woken, false) && tired != g.data.sophiaBody.states.end()) {
        ask.system += " " + tired->second.woken;
        if (ask.plain.empty())
            ask.plain = tired->second.wokenSay;
    }
    ask.history = talkSoFar(log);
    t.judgesTo = g.chatLog.size();
    t.unjudged = true;
    t.he = ask.he;
    t.noes = ask.noes;
    t.firsts = ask.firsts;
    if (!t.owed.empty())
        ask.longest = kLongScene;
    t.told = ask.system;
    t.whole = t.begun = t.broke = false;
    if (const std::string mock = mockReply(g); !mock.empty() || cannedRun(g)) {
        // no model in this run: the check brings the answer
        if (!ask.must.empty()) {
            sophiaCannedAnswer({ ask.plain }, ask.plainAction, "calm", false);
        } else if (!mock.empty()) {
            const vf::game::SophReply r = vf::game::parseSophiaReply(mock, ask.known, sophiaFeelingIds());
            if (t.he.empty())
                t.he = r.he;
            if (const auto no = ask.noes.find(r.action); no != ask.noes.end())
                sophiaCannedAnswer({ no->second }, "none", r.feel, false);
            else if (const auto first = ask.firsts.find(r.action); first != ask.firsts.end())
                sophiaCannedAnswer({ first->second }, r.action, r.feel, false);
            else if (!ask.declined.empty() && vf::game::sophiaAgreed(r.say))
                sophiaCannedAnswer({ ask.noes[ask.declined] }, "none", r.feel, false);
            else
                sophiaCannedAnswer({ r.say }, r.action != "none" ? r.action
                                              : consentFromWords(ask.consent, ask.inLove, ask.noes, r.say),
                                   r.feel, false);
        } else {
            t.wantsCanned = true;
        }
        return;
    }
    sophiaAskModel(std::move(ask));
}

void App::sophiaFollowUp()
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    t.followed = true; // once for every word of his
    t.followAt = -1.f;
    t.whole = t.begun = t.broke = t.hesitated = false;
    t.thinks = 0.f;
    SophiaAsk ask;
    ask.silenceOk = true;
    ask.must = "none"; // a remark, no deed
    const bool resumes = t.resumes;
    ask.system = sophiaTalkPrompt() + sophiaChatNotes() +
                 (resumes ? "" : " He has said nothing since your last word. Add one short "
                                 "remark, ask gently, or stay quiet with \"\". Do not repeat yourself.") +
                 sophiaMindPrompt(true, false);
    ask.history = talkSoFar(g.chatLog);
    ask.history.push_back({ "You", "(He has not answered.)" });
    t.told = ask.system;
    if (cannedRun(g)) {
        t.wantsCanned = true;
        return;
    }
    sophiaAskModel(std::move(ask));
}

bool App::sophiaOwnWords() const
{
    const GameRuntime& g = m_game;
    static const bool forced = std::getenv("VF_SOPHIA_AI_FORCE") != nullptr;
    const char* off = std::getenv("VF_SOPHIA_AI");
    if ((off && off[0] == '0') || g.data.sophiaChat.system.empty())
        return false;
    return (!g.scripted && g.chatMissed.load() < 2) || forced || (cannedRun(g) && !g.talk.canned.empty());
}

void App::sophiaMeans(const std::string& line)
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    ++g.mind.linesSaid;
    // (a recording has more in it than her voice made for the moment: it goes first, once)
    const std::string id = g.data.lineOf(line);
    const bool recorded = !id.empty() && g.data.audio.voices.count(id);
    if ((g.staging && !g.armHold) || g.herTurn() || !sophiaOwnWords() ||
        (recorded && !g.mind.heard.count(id))) {
        if (recorded)
            g.mind.heard.insert(id);
        if (line.starts_with('@'))
            sophiaSaysLine(id);
        else
            sophiaUtter(line, "");
        return;
    }
    t.meant = Talk::Meant { g.data.words(line), {} };
    t.turn = Talk::Turn::Thinking;
}

void App::sophiaTells(const vf::game::SophTellDef& scene)
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    if (!sophiaOwnWords()) {
        sophiaSays(scene.message, scene.voice);
        return;
    }
    if (!scene.he.empty()) {
        g.chatLog.push_back({ "You", scene.he });
        ++t.unanswered;
    }
    t.open = true;
    t.followed = t.timed = false;
    t.askedAt = std::chrono::steady_clock::now();
    t.owed = scene.facts;
    t.owedLine = scene.message;
    t.owedVoice = scene.voice;
    t.meant = Talk::Meant { scene.message, scene.facts };
    t.turn = Talk::Turn::Thinking;
}

// Nothing of a scene is lost: its flag is set, it cannot be chosen again.
void App::sophiaTellWritten()
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    if (t.owed.empty())
        return;
    t.owed.clear();
    t.unanswered = 0;
    sophiaSays(t.owedLine, t.owedVoice);
}

// A line as it is written: with its recordings, else her voice is made for it.
// (`message` may name it: "@id" of audio/lines.json; the chat, her model and the save get the words)
void App::sophiaSays(const std::string& message, const std::vector<std::string>& recordings)
{
    GameRuntime& g = m_game;
    const std::string line = g.data.words(message);
    if (recordings.empty() && !g.scripted) {
        sophiaVoiceNew(line);
        return;
    }
    for (const std::string& v : recordings)
        gameSpeak(v);
    g.chatLog.push_back({ "Sophia", line });
    sophiaFeels({}, line);
}

// A feeling comes with her words: it is in her voice, stands in her face and
// fades after them. A recorded line carries none, but may be a cheerful one.
void App::sophiaFeels(const std::string& feel, const std::string& line)
{
    m_game.talk.feel = feel;
    m_game.talk.feltAgo = 0.f;
    if (feel.empty() && !sophiaCool() && vf::game::cheerful(line))
        m_sophiaSmileFor = std::max(m_sophiaSmileFor, 2.5f + float(line.size()) / 14.f);
}

const vf::game::SophFeelDef& App::sophiaFeeling(float& strength) const
{
    static const vf::game::SophFeelDef none;
    const auto it = m_game.data.sophiaFeelings.find(m_game.talk.feel);
    strength = it == m_game.data.sophiaFeelings.end()
        ? 0.f : vf::game::feelStrength(m_game.talk.feltAgo, m_game.data.sophiaTalk.feelSeconds);
    return strength > 0.f ? it->second : none;
}

bool App::sophiaCool() const
{
    return vf::game::regardCool(m_game.data.sophiaChat.regard, m_game.state.regard);
}

// What she means to say goes to the model; is it slow or silent, she says it
// as it was written.
void App::sophiaFindWords(float dt)
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    if (!t.meant)
        return;
    if (!t.sentences.empty()) { // she has them
        if (t.meant->facts.empty())
            sophiaTurnsToHim(t.sentences.front().text);
        t.meant.reset();
        return;
    }
    if (g.audio.mixer()->speaking().empty()) // (he may be speaking still)
        t.meant->waited += dt;
    if ((t.meant->asked && t.whole && !t.wantsCanned) || t.meant->waited > g.data.sophiaTalk.textWait) {
        const Talk::Meant m = *t.meant;
        sophiaBreakOff();
        if (m.facts.empty()) {
            sophiaUtter(m.line, "");
            return;
        }
        sophiaTellWritten();
        return;
    }
    if (t.meant->asked)
        return;
    {
        std::lock_guard<std::mutex> lk(g.chatMtx);
        if (g.chatWorkerAlive)
            return; // it ends with what she no longer says
    }
    t.meant->asked = true;
    t.whole = t.begun = t.broke = t.hesitated = false;
    t.thinks = 0.f;
    SophiaAsk ask;
    if (!t.meant->facts.empty())
        ask.longest = kLongScene;
    ask.silenceOk = true;
    ask.must = "none";
    ask.system = sophiaTalkPrompt() +
                 (t.meant->facts.empty()
                      ? " You want to say this to him now: \"" + t.meant->line +
                            "\" Say it in your own words: the same meaning and the same facts, one or two "
                            "short sentences, and nothing you have said before."
                      : " This is what you have to tell him now: " + t.meant->facts +
                            " Tell him all of it, in your own words and with your own feeling, this once in "
                            "up to four short sentences. Add no facts of your own.") +
                 sophiaMindPrompt(true, false);
    t.told = ask.system;
    if (cannedRun(g)) {
        t.wantsCanned = true;
        return;
    }
    ask.history = talkSoFar(g.chatLog);
    if (ask.history.empty() || ask.history.back().first != "You")
        ask.history.push_back({ "You", "(He is with you. It is your move.)" });
    sophiaAskModel(std::move(ask));
}

vf::ai::LlmChoice App::sophiaLlm() const
{
    const vf::game::Settings& s = m_game.settings;
    return { s.llmProvider, s.llmModel, s.llmUrl, s.llmKey, s.llmThinking };
}

void App::sophiaAskModel(SophiaAsk ask)
{
    GameRuntime& g = m_game;
    // Captured on the main thread: the worker must not read Settings racing
    // the Options menu (see the provider choice in Options -> Chat).
    ask.llm = sophiaLlm();
    ask.feelings = g.data.sophiaFeelings;
    spdlog::info("game chat: ask via {} model {} thinking {} ({} new lines)", ask.llm.provider, ask.llm.model,
                 ask.llm.thinking.empty() ? "auto" : ask.llm.thinking, g.talk.asked);
    if (g.chatThread.joinable())
        g.chatThread.join(); // it has ended (chatWorkerAlive)
    sophiaVoiceStart();
    {
        std::lock_guard<std::mutex> lk(g.chatMtx);
        ask.gen = g.chatGen;
        g.chatWorkerAlive = true;
    }
    g.chatThread = std::thread([this, ask = std::move(ask)]() mutable {
        sophiaAnswerWorker(std::move(ask));
        std::lock_guard<std::mutex> lk(m_game.chatMtx);
        m_game.chatWorkerAlive = false;
    });
}

// The answer of a run without a model; `voice`: with silent recordings as long
// as she would speak, so that she can be cut short.
void App::sophiaCannedAnswer(const std::vector<std::string>& sentences, const std::string& action,
                             const std::string& feel, bool voice)
{
    Talk& t = m_game.talk;
    for (const std::string& text : sentences) {
        if (text.empty())
            continue;
        Talk::Sentence s;
        s.text = text;
        s.feel = feel;
        s.voice = voice ? Talk::Voice::Coming : Talk::Voice::None;
        s.comesIn = t.voiceLag;
        t.sentences.push_back(std::move(s));
    }
    t.action = action;
    t.whole = true;
    t.broke = t.sentences.empty();
}

void App::sophiaAnswerWorker(SophiaAsk ask)
{
    GameRuntime& g = m_game;
    // The reply source (Options -> Chat): "openai" = the llama.cpp endpoint;
    // "opencode" = the local OpenCode service's RAW generate endpoint (no
    // session/agent/tools: the prompt is entirely ours). VF_LLM_* env still
    // wins inside OllamaClient. The transport lives in src/ai/chat_llm.cpp.
    const auto stale = [&] {
        std::lock_guard<std::mutex> lk(g.chatMtx);
        return g.chatGen != ask.gen;
    };
    const auto post = [&](const auto& fill) { // nothing of it once she is no longer wanted
        std::lock_guard<std::mutex> lk(g.chatMtx);
        if (g.chatGen == ask.gen)
            fill(g.talk.mail);
    };
    int number = 0;
    std::vector<std::string> feelings;
    for (const auto& [id, f] : ask.feelings)
        feelings.push_back(id);
    vf::game::ReplyStream reply(ask.known, feelings, ask.longest);
    std::string held; // left out, for she has said it before; said after all when there is nothing else
    const auto give = [&](const std::vector<std::string>& sentences, bool compare = false) {
        for (const std::string& text : sentences) {
            if (compare && ask.compares && sophiaSaidIt(ask.embedFrom, text)) {
                held = held.empty() ? text : held;
                continue;
            }
            Talk::Sentence s;
            s.number = number++;
            s.text = text;
            s.feel = reply.reply().feel;
            post([&](Talk::Mail& m) {
                m.sentences.push_back(s);
                m.he = reply.reply().he;
            });
            std::lock_guard<std::mutex> lk(g.voice.mtx);
            const auto how = ask.feelings.find(s.feel);
            g.voice.jobs.push_back({ ask.gen, s.number, text, how != ask.feelings.end() ? how->second : vf::game::SophFeelDef() });
            g.voice.wake.notify_one();
        }
    };
    // She does not say yes to what she will not do: the deed comes before the words.
    bool refused = false;
    std::string after = "none"; // or she will, but something else comes first
    const auto refuses = [&](const std::vector<std::string>& sentences) {
        if (sentences.empty() || number != 0 || !ask.must.empty())
            return false;
        if (const auto first = ask.firsts.find(reply.reply().action); first != ask.firsts.end()) {
            after = first->first;
            give({ first->second });
            return refused = true;
        }
        auto no = ask.noes.find(reply.reply().action);
        // her words must not say yes to what she will not do
        if (no == ask.noes.end() && !ask.declined.empty()) {
            std::string said;
            for (const std::string& s : sentences)
                said += s + " ";
            if (vf::game::sophiaAgreed(said))
                no = ask.noes.find(ask.declined);
        }
        if (no == ask.noes.end())
            return false;
        give({ no->second });
        return refused = true;
    };
    const vf::ai::ChatLlmResult llm =
        vf::ai::chatStream(ask.llm, ask.history, ask.system,
                           [&](std::string_view piece) {
                               if (stale())
                                   return false;
                               const std::vector<std::string> next = reply.add(piece);
                               if (refuses(next))
                                   return false;
                               give(next, true);
                               return true;
                           });
    std::string action = "none", problem;
    if (refused) {
        action = after; // that was all
    } else if (llm.ok) {
        if (const std::vector<std::string> rest = reply.finish(); !refuses(rest))
            give(rest, true);
        if (number == 0 && !held.empty()) // (he may have asked her to say it again)
            give({ held });
        action = refused ? after : ask.noes.count(reply.reply().action) ? "none" : reply.reply().action;
        if (number == 0 && action != "none")
            give({ "All right." });
        else if (number == 0 && !ask.silenceOk)
            problem = "Sophia drew a blank — try again.";
    } else if (const std::string meant = number == 0 && ask.must.empty() ? sophiaSense(ask) : "none";
               meant != "none" && meant != "talk" && ask.plainAction == "none") {
        const auto no = ask.noes.find(meant);
        const auto first = ask.firsts.find(meant);
        give({ no != ask.noes.end() ? no->second : first != ask.firsts.end() ? first->second : ask.yeses[meant] });
        action = no != ask.noes.end() ? "none" : meant;
    } else if (number == 0 && meant != "talk" && (!ask.plain.empty() || ask.plainAction != "none")) {
        give({ ask.plain });
        action = ask.plainAction;
    } else if (number == 0 && !ask.silenceOk) {
        problem = "Sophia could not think of a reply" + (llm.error.empty() ? std::string() : " (" + llm.error + ")");
    } // else the answer broke off: what she has said stands, without a deed
    if (!ask.must.empty())
        action = ask.must;
    else if (!refused && action == "none")
        action = consentFromWords(ask.consent, ask.inLove, ask.noes, reply.reply().say);
    post([&](Talk::Mail& m) {
        m.whole = true;
        m.broke = !refused && (!llm.ok || number == 0 || reply.torn());
        m.action = action;
        m.he = reply.reply().he;
        m.problem = problem;
    });
}

void App::sophiaVoiceWorker()
{
    GameRuntime& g = m_game;
    for (;;) {
        SophiaVoice::Job job;
        {
            std::unique_lock<std::mutex> lk(g.voice.mtx);
            g.voice.wake.wait(lk, [&] { return g.voice.over || !g.voice.jobs.empty(); });
            if (g.voice.over)
                return;
            job = std::move(g.voice.jobs.front());
            g.voice.jobs.pop_front();
        }
        const auto stale = [&] {
            std::lock_guard<std::mutex> lk(g.chatMtx);
            return g.chatGen != job.gen;
        };
        if (stale())
            continue;
        Talk::Mail::Recording made { job.number, {}, {} };
        if (!sophiaSynthesize(vf::game::quotedWords(job.text), job.feel, "live", made.wav, made.problem, stale))
            made.wav.clear();
        std::lock_guard<std::mutex> lk(g.chatMtx);
        if (g.chatGen == job.gen)
            g.talk.mail.voices.push_back(made);
    }
}

void App::sophiaVoiceStart()
{
    SophiaVoice& v = m_game.voice;
    if (v.thread.joinable())
        return;
    v.over = false;
    v.thread = std::thread([this] { sophiaVoiceWorker(); });
}

void App::sophiaVoiceNew(const std::string& say, const std::string& feel)
{
    GameRuntime& g = m_game;
    sophiaVoiceStart();
    Talk::Sentence s;
    s.number = -++g.talk.ownLines;
    s.text = say;
    s.feel = feel;
    SophiaVoice::Job job { 0, s.number, say, {} };
    if (const auto how = g.data.sophiaFeelings.find(feel); how != g.data.sophiaFeelings.end())
        job.feel = how->second;
    {
        std::lock_guard<std::mutex> lk(g.chatMtx);
        job.gen = g.chatGen;
    }
    g.talk.sentences.push_back(std::move(s));
    g.talk.turn = Talk::Turn::Speaking;
    std::lock_guard<std::mutex> lk(g.voice.mtx);
    g.voice.jobs.push_back(std::move(job));
    g.voice.wake.notify_one();
}

void App::sophiaVoiceStop()
{
    SophiaVoice& v = m_game.voice;
    {
        std::lock_guard<std::mutex> lk(v.mtx);
        v.over = true;
        v.jobs.clear();
    }
    v.wake.notify_one();
    if (v.thread.joinable())
        v.thread.join();
}

void App::sophiaShow(Talk::Sentence& s)
{
    GameRuntime& g = m_game;
    s.shown = true;
    if (s.number >= 0) {
        g.talk.begun = true;
        g.talk.unanswered = 0;
    }
    s.line = g.chatLog.size();
    g.chatLog.push_back({ "Sophia", s.text });
    g.talk.cutOff.clear();
    spdlog::info("game: sophia answers: {}", s.text);
    if (s.number >= 0) {
        sophiaJudges(s.feel);
        sophiaTopicsTold(s.text, false);
    }
}

// Once for every answer: how his words came across to her.
void App::sophiaJudges(const std::string& feel)
{
    Talk& t = m_game.talk;
    if (!std::exchange(t.unjudged, false))
        return;
    t.judgedTo = t.judgesTo;
    sophiaTalked(t.his, t.he, feel);
    if (std::exchange(t.tellsHurt, false) && m_game.state.quarrel.stage != vf::game::SophQuarrel::None)
        m_game.state.quarrel.raised = true;
    sophiaTopicsTold(t.his, true);
}

void App::sophiaSpeakOn(float dt)
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    for (Talk::Sentence& s : t.sentences) // canned recordings
        if (s.voice == Talk::Voice::Coming && s.comesIn >= 0.f && (s.comesIn -= dt) < 0.f)
            s.voice = Talk::Voice::Ready;
    const bool silent = g.audio.mixer()->speaking().empty();
    if (t.sentences.empty() || !silent)
        return;
    const auto timed = [&](const char* how) {
        if (!t.timed)
            spdlog::info("game chat: first word after {:.1f} s{}",
                         std::chrono::duration<float>(std::chrono::steady_clock::now() - t.askedAt).count(), how);
        t.timed = true;
    };
    Talk::Sentence& s = t.sentences.front();
    if (s.voice == Talk::Voice::Coming) {
        // late: its text comes without it, and so does the next one's
        const auto due = std::find_if(t.sentences.begin(), t.sentences.end(),
                                      [](const Talk::Sentence& q) { return !q.shown; });
        if (due != t.sentences.end() && (due->waited += dt) >= g.data.sophiaTalk.textWait)
            sophiaShow(*due);
        return;
    }
    if (sophiaTakesTime(s, dt))
        return;
    if (!s.shown)
        sophiaShow(s);
    sophiaFeels(s.feel, s.text);
    if (std::any_of(t.noes.begin(), t.noes.end(), [&](const auto& no) { return no.second == s.text; }))
        m_sophiaBody.shake(); // her no goes with it
    m_sophiaHands.sentence(); // (with a voice or without: a new sentence, and maybe a gesture)
    g.mind.saying = s.text;
    vf::audio::Clip clip;
    std::string err;
    if (s.voice == Talk::Voice::Ready && s.wav.empty())
        clip.pcm.assign(size_t(float(s.text.size()) / kLettersASecond * float(vf::audio::kSampleRate)), 0);
    if (s.voice == Talk::Voice::Ready && (s.wav.empty() || vf::audio::decodeClip(s.wav, 1, clip, err))) {
        t.sounding = "sophia_live_" + std::to_string(t.voiceSlot);
        t.voiceSlot = (t.voiceSlot + 1) % 8;
        t.soundingText = s.text;
        t.soundingLine = s.line;
        vf::audio::levelSpeech(clip);
        g.audio.mixer()->define("voice:" + t.sounding, { std::move(clip) });
        gameSpeak(t.sounding);
        timed("");
    } else {
        if (!err.empty())
            spdlog::warn("game chat: {}", err);
        timed(", without a voice");
        if (!g.chatting && !std::exchange(g.mind.toldToRead, true))
            gameMessage("(Sophia has no voice right now. Talk with her, and you can read what she says.)");
    }
    t.sentences.pop_front();
}

void App::sophiaTalkTick(float dt)
{
    GameRuntime& g = m_game;
    Talk& t = g.talk;
    bool alive = false;
    Talk::Mail mail;
    {
        std::lock_guard<std::mutex> lk(g.chatMtx);
        alive = g.chatWorkerAlive;
        std::swap(mail, t.mail);
    }
    if (t.he.empty())
        t.he = mail.he;
    for (Talk::Sentence& s : mail.sentences)
        t.sentences.push_back(std::move(s));
    for (Talk::Mail::Recording& v : mail.voices)
        for (Talk::Sentence& s : t.sentences)
            if (s.number == v.number && s.voice == Talk::Voice::Coming) {
                s.voice = v.wav.empty() ? Talk::Voice::None : Talk::Voice::Ready;
                s.wav = std::move(v.wav);
                if (s.voice == Talk::Voice::None)
                    t.problem = v.problem;
            }
    if (mail.whole) {
        t.whole = true;
        t.broke = mail.broke;
        t.action = mail.action;
        if (!mail.problem.empty()) {
            t.problem = mail.problem;
            spdlog::warn("game chat: {}", mail.problem);
        }
    }
    if (t.waiting && !alive)
        sophiaAnswer();
    sophiaFindWords(dt);
    if (t.wantsCanned && !t.canned.empty()) {
        std::vector<std::string> known;
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            known.push_back(a.id);
        vf::game::ReplyStream reply(known, sophiaFeelingIds());
        std::vector<std::string> said = reply.add(t.canned.front());
        for (std::string& s : reply.finish())
            said.push_back(std::move(s));
        t.canned.pop_front();
        t.wantsCanned = false;
        if (t.he.empty())
            t.he = reply.reply().he;
        std::string deed = t.followed ? "none" : reply.reply().action;
        if (const auto no = t.noes.find(deed); no != t.noes.end()) { // as the worker does with a real one
            said = { no->second };
            deed = "none";
        } else if (const auto first = t.firsts.find(deed); first != t.firsts.end())
            said = { first->second };
        sophiaCannedAnswer(said, deed, reply.reply().feel, true);
        t.broke = t.broke || reply.torn();
    }

    if (!t.sounding.empty() && !g.audio.mixer()->queued("voice:" + t.sounding))
        t.sounding.clear();
    t.feltAgo = t.sounding.empty() ? t.feltAgo + dt : 0.f;
    sophiaStartleTick(dt);
    sophiaSpeakOn(dt);
    if (t.whole && t.sentences.empty())
        sophiaJudges("calm"); // she has no words for it
    // the deed goes with her last sentence
    if (t.whole && t.action != "none" &&
        std::all_of(t.sentences.begin(), t.sentences.end(), [](const Talk::Sentence& s) { return s.shown; })) {
        const std::string deed = t.action;
        t.action = "none"; // (an order may make her speak: she is done with this one)
        if (deed == t.hurt)
            g.sophiaReactCooldown[deed] = g.time;
        else
            m_sophiaBody.nod(); // yes
        t.hurt.clear();
        if (vf::game::regardLetsHerGo(g.data, g.state.regard, deed, t.he, t.followed ? "" : t.his))
            sophiaAsked(deed);
        else // the model takes offence where he gave none
            spdlog::info("game chat: she stays, he was not unkind ('{}')", deed);
    }

    if (t.holds && t.sounding.empty()) // she has it on the tip of her tongue
        t.turn = Talk::Turn::Thinking;
    else if (!t.sentences.empty() || !t.sounding.empty() || t.startled)
        t.turn = Talk::Turn::Speaking;
    else if (t.waiting || !t.whole || t.meant)
        t.turn = Talk::Turn::Thinking;
    else
        t.turn = t.open ? Talk::Turn::Listening : Talk::Turn::Rest;
    if (g.herTurn()) {
        t.quiet = 0.f;
        return;
    }
    if (t.broke)
        sophiaTellWritten();
    t.owed.clear(); // she has told it
    if (!g.audio.mixer()->speaking().empty()) { // a recording is no silence
        t.quiet = 0.f;
        return;
    }
    // Her last word is over. He may answer now; if he does not, she sometimes
    // goes on by herself, but not while he is typing.
    if (t.open && (!t.followed || t.resumes) && t.problem.empty()) {
        const auto& last = g.chatLog.empty() ? std::pair<std::string, std::string>() : g.chatLog.back();
        if (cannedRun(g)) {
            const bool silent = g.mind.hush > 0.f || (t.quiet == 0.f && sophiaFallsSilent());
            t.followAt = t.canned.empty() || silent ? -1.f : g.data.sophiaTalk.followLo;
        } else if (t.quiet == 0.f && !g.scripted && last.first == "Sophia") {
            const vf::game::TalkPause p = vf::game::talkPause(
                g.data.sophiaTalk, last.second.find('?', last.second.size() - std::min<size_t>(last.second.size(), 3)) != std::string::npos,
                uint32_t(g.rng()), sophiaChatty());
            // (by the fire she may let it rest: that is a silence of the good kind)
            t.followAt = p.speaks && !sophiaFallsSilent() ? p.wait : -1.f;
        }
        if (const float picks = sophiaPicksUp(); picks >= 0.f && !(cannedRun(g) && t.canned.empty()))
            t.followAt = picks;
        if (t.followAt >= 0.f && t.quiet >= t.followAt && !alive &&
            !((g.chatting || g.talkLine) && t.field[0] != '\0')) {
            sophiaFollowUp();
            return;
        }
    }
    t.quiet += dt;
    if (t.open && (t.quiet > g.data.sophiaTalk.restSeconds || !sophiaNear(g.data.sophiaTalk.hears))) {
        t.open = t.hisWords = false;
        t.turn = Talk::Turn::Rest;
        spdlog::info("game: the talk rests");
    }
}

} // namespace app
} // namespace vf
