// Sophia's mind: what she does when asked, and what she does of her own
// accord. The local model (llama-swap) answers with a sentence and one action
// from game.json `sophia.actions`; this file turns the action into walking,
// working with her tool and bringing the result back, and lets her walk up and
// speak unprompted. Parsing lives in game/sophia_intent.
//
// Env: VF_SOPHIA_TALK=0 stops her speaking on her own. Scripted runs never do;
// VF_TEST_SOPHIA_ORDER=<action> gives one order at the start (tests, captures).
#include "app/app.hpp"
#include "game/sophia_consent.hpp"

#include "ai/chat_llm.hpp"
#include "audio/clip.hpp"
#include "game/day_plan.hpp"
#include "game/own_will.hpp"
#include "game/sophia_heart.hpp"
#include "game/sophia_intent.hpp"
#include "game/sophia_knows.hpp"
#include "game/sophia_regard.hpp"
#include "game/talk.hpp"
#include "game/walk_path.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <unistd.h>

namespace vf {
namespace app {
namespace {

using Phase = SophiaMind::Phase;

const vf::game::SophActionDef* actionDef(const vf::game::GameData& d, const std::string& id)
{
    for (const vf::game::SophActionDef& a : d.sophiaActions)
        if (a.id == id)
            return &a;
    return nullptr;
}

bool isJob(const vf::game::SophActionDef* a) { return a && a->hasSpot; }

constexpr size_t kUnreadLines = 24;  // of the talk, kept until facts are made of them
constexpr float kRecallAgain = 300.f; // s between two things from earlier she raises by herself
constexpr float kSuggests = 12.f;     // m: she comes back to what he had asked her for
constexpr int kNoAnswer = 2;          // things she said that he has not taken up
constexpr float kPlaceNear = 9.f;     // m: the two of them are at a place
constexpr float kMemoryAgain = 60.f; // s until the model is asked again when it gave none

} // namespace

std::vector<std::string> App::sophiaActionIds()
{
    std::vector<std::string> ids;
    for (const vf::game::SophActionDef& a : m_game.data.sophiaActions)
        if (!a.quiet && vf::game::sophiaActionAvailable(a, m_game.data, m_game.state))
            ids.push_back(a.id);
    return ids;
}

void App::sophiaNoteEvent(const std::string& text)
{
    SophiaMind& m = m_game.mind;
    m.lastEvent = text;
    m.lastEventAge = 0.f;
    m.episodes.push_back({text, 0.f}); // the ring she can look back over
    if (m.episodes.size() > 24)
        m.episodes.erase(m.episodes.begin());
}

// A moment happened `worldPos` away: it enters her awareness only if she
// could have noticed - near, or close enough while still on her level.
void App::sophiaWitness(const std::string& text, const glm::vec3& worldPos)
{
    if (m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size()) &&
        m_sophiaMicro < int(m_microOccluders.size())) {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
        const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
        const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
        const float d = glm::distance(her, worldPos);
        if (d > 25.f || (d > 12.f && std::abs(her.y - worldPos.y) > 4.f))
            return; // out of sight and ear: it is not something she saw
        m_game.mind.lookAt = glm::vec2(worldPos.x, worldPos.z);
        m_game.mind.lookAtFresh = 6.f;
    }
    sophiaNoteEvent(text);
}

// He eats: near him she has her share of it. True when she was there.
bool App::sophiaSharedMeal()
{
    GameRuntime& g = m_game;
    if (m_sophiaMicro < 0 || m_sophiaMicro >= int(m_microBehaviours.size()) ||
        m_sophiaMicro >= int(m_microOccluders.size()))
        return false;
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
    const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
    if (glm::distance(her, g.player.pos) > 8.f) {
        sophiaWitness("he ate a meal", g.player.pos);
        return false;
    }
    g.state.her.fed = 1.f;
    g.state.her.warmth = std::min(1.f, g.state.her.warmth + 0.15f);
    g.state.flags.insert("care:shared_meal"); // a meal shared close beside her (sophia.affinity)
    sophiaNoteEvent("you shared a meal together");
    sophiaRegardNote("gift", "(his meal)");
    for (const vf::game::RecipeDef& r : g.data.recipes)
        g.state.flags.erase(r.leaves); // (what was left for her)
    spdlog::info("game: sophia shares a meal with him");
    return true;
}

// The moment as it was written. Words of hers are heard (`speak`) and stand in
// the chat window; a moment without a recording is told, a notice like any other.
void App::sophiaReactWritten(const vf::game::SophReactionDef& r, bool speak)
{
    GameRuntime& g = m_game;
    std::string line;
    if (const auto it = g.data.audio.spoken.find(r.fallback); it != g.data.audio.spoken.end())
        line = it->second;
    if (line.empty() && r.lines.empty()) {
        if (!r.fallback.empty())
            gameMessage(r.fallback);
        return;
    }
    if (!speak)
        return;
    if (!r.lines.empty()) // in turn, then the last one again
        line = r.lines[std::min(g.reactNext[r.id]++, r.lines.size() - 1)];
    if (g.audio.mixer()->queued("voice:" + line))
        return;
    g.chatLog.push_back({ "Sophia", r.fallback });
    gameSpeak(line);
    sophiaFeels(r.feel, r.fallback);
}

void App::sophiaReact(const std::string& id)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::SophReactionDef* r = nullptr;
    for (const auto& rr : g.data.sophiaReactions)
        if (rr.id == id) { r = &rr; break; }
    if (!r)
        return;
    for (const std::string& n : r->needs)
        if (!g.state.has(n))
            return;
    m.leanNext = m.leanNext || r->leans;
    const bool forced = std::getenv("VF_SOPHIA_AI_FORCE") != nullptr;
    const char* off = std::getenv("VF_SOPHIA_AI");
    if ((g.scripted && !forced) || (off && off[0] == '0') ||
        g.data.sophiaChat.system.empty()) {
        sophiaReactWritten(*r, true);
        return;
    }
    if (g.inTalk() || g.staging) {
        sophiaReactWritten(*r, false); // she is talking already
        return;
    }
    const float now = g.time;
    auto& cd = g.sophiaReactCooldown;
    auto it = cd.find(id);
    if (it != cd.end() && now - it->second < r->cooldown) {
        sophiaReactWritten(*r, true);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        if (m.busy) {
            sophiaReactWritten(*r, false); // her own words follow
            return;
        }
        m.busy = true;
        m.ready = false;
        m.thinkMode = SophiaMind::ThinkMode::React;
        g.sophiaReactId = id;
        ++m.gen;
    }
    // deterministic mock (no LLM/TTS): VF_TEST_SOPHIA_REACT_REPLY='{"say":"..."}'
    if (const char* mock = std::getenv("VF_TEST_SOPHIA_REACT_REPLY")) {
        if (mock && *mock) {
            vf::game::SophReply mr = vf::game::parseSophiaReply(mock, {}, sophiaFeelingIds());
            std::lock_guard<std::mutex> lk(m.mtx);
            m.say = mr.say;
            m.feel = r->feel.empty() ? mr.feel : r->feel;
            m.wav.clear();
            m.ready = true;
            m.busy = false;
            return;
        }
    }
    if (m.thread.joinable())
        m.thread.join();
    const std::string system = sophiaKnows() + "\nWhat you two said last:\n" + sophiaRecentChatText() +
        sophiaWantWords() + "\n\nReact in character to this moment (" + r->hint + "). Answer ONLY with one JSON object: {" +
        (g.data.sophiaFeelings.empty() ? "" : "\"feel\": \"FEELING\", ") +
        "\"say\": \"one to three short spoken sentences\"}." + sophiaFeelWords();
    const std::string user = "(The moment is happening now. It is your move.)";
    m.thread = std::thread([this, system, user, id, fixed = r->feel, feelings = g.data.sophiaFeelings,
                            ids = sophiaFeelingIds(), gen = m.gen, llm = sophiaLlm()]() {
        SophiaMind& mm = m_game.mind;
        const vf::ai::ChatLlmResult res = vf::ai::chatStream(
            llm, { { "You", user } }, system, [&mm](std::string_view) { return !mm.quit.load(); });
        vf::game::SophReply r;
        std::string wav, err;
        if (res.ok)
            r = vf::game::parseSophiaReply(res.content, {}, ids);
        if (!fixed.empty())
            r.feel = fixed;
        const auto how = feelings.find(r.feel);
        if (!r.say.empty() && !sophiaSynthesize(r.say, how != feelings.end() ? how->second : vf::game::SophFeelDef(), id,
                                                wav, err, [this] { return m_game.mind.quit.load(); }))
            spdlog::warn("game: sophia's voice: {}", err);
        std::lock_guard<std::mutex> lk(mm.mtx);
        mm.say = r.say;
        mm.feel = r.feel;
        mm.wav = wav;
        mm.ready = gen == mm.gen;
        mm.busy = false;
    });
    cd[id] = now;
}

// What the two of them say goes into the save as it is said, all but what she
// has not said to the end: he may still cut it short.
void App::sophiaTakeDown()
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (m.chatSeen > g.chatLog.size())
        m.chatSeen = 0;
    size_t to = g.talk.sounding.empty() ? g.chatLog.size() : std::min(g.talk.soundingLine, g.chatLog.size());
    for (const SophiaTalk::Sentence& s : g.talk.sentences) // (its text can come before its voice)
        if (s.shown)
            to = std::min(to, s.line);
    for (; m.chatSeen < to; ++m.chatSeen) {
        g.state.sophiaUnread.push_back(g.chatLog[m.chatSeen]);
        if (g.state.sophiaUnread.size() > kUnreadLines) {
            g.state.sophiaUnread.erase(g.state.sophiaUnread.begin());
            m.reading -= m.reading > 0;
        }
    }
}

// Once a talk has come to rest she thinks it over; so she does with one that
// quitting cut off, when the game is loaded. A very long one is taken in parts,
// while it is his turn.
void App::sophiaMemoryTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    sophiaTakeDown();
    sophiaEmbedTick(dt);
    const bool talk = m.calm.step(dt, g.herTurn(), g.talk.open);
    bool ready = false, ok = false;
    std::string text;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        ready = std::exchange(m.memoryReady, false);
        ok = m.memoryOk;
        text.swap(m.memoryText);
        if (m.memoryBusy) {
            if (talk && !g.scripted)
                ++m.memoryGen; // the model is his again: the lines stay, for later
            return;
        }
    }
    if (ready && ok)
        sophiaRemember(text);
    else if (ready)
        m.memoryIn = kMemoryAgain;
    m.memoryIn = std::max(0.f, m.memoryIn - dt);
    const auto& unread = g.state.sophiaUnread;
    const bool full = unread.size() >= kUnreadLines - 4;
    // (a check brings its own facts and waits for nothing)
    const bool now = g.scripted ? !g.herTurn() && (!g.talk.open || (full && g.talk.quiet > 2.f)) : m.calm.due(full);
    if (m.memoryIn > 0.f || !now ||
        std::none_of(unread.begin(), unread.end(), [](const auto& l) { return l.first == "You"; }))
        return;
    sophiaMemorySummarise();
}

void App::sophiaMemorySummarise()
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (g.scripted && !g.talk.canned.empty() && g.talk.canned.front().rfind('{', 0) != 0) {
        // the check brings the facts
        m.reading = g.state.sophiaUnread.size();
        const std::string facts = g.talk.canned.front();
        g.talk.canned.pop_front();
        sophiaRemember(facts);
        return;
    }
    const bool forced = std::getenv("VF_SOPHIA_AI_FORCE") != nullptr;
    const char* off = std::getenv("VF_SOPHIA_AI");
    if ((g.scripted && !forced) || (off && off[0] == '0') || g.data.sophiaChat.system.empty() ||
        (g.chatMissed.load() >= 2 && !forced))
        return;
    uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        m.memoryBusy = true;
        gen = m.memoryGen;
    }
    if (m.memoryThread.joinable())
        m.memoryThread.join(); // it has ended (memoryBusy)
    m.reading = g.state.sophiaUnread.size();
    // Caveman style keeps the stored facts short (every later prompt pays
    // for them); He/She first keeps hisPromise() and friends working.
    std::string system =
        "From this conversation write what Sophia should still know in a week: at most 3 lines, each "
        "\"kind: caveman fragment\". Caveman style: fragments, no articles, short words, no filler. "
        "Start every fact with He or She. For example \"person: He called Mark. Fears dark. Like tea.\" "
        "He is the player" +
        (g.state.playerName.empty() ? std::string() : ", called " + g.state.playerName) +
        "; write of him as He and of her as She. Kinds: person (about him), promise, open (something he meant to "
        "tell or do), quarrel, together (something they did or shared). Nothing worth keeping: write only \"nothing\".";
    std::string open;
    for (const vf::game::SophFact& f : g.state.sophiaMemory)
        if (f.kind == "open" || f.kind == "promise" || f.kind == "broken")
            open += "\n" + f.text;
    if (!open.empty())
        system += " Still open from earlier talks:" + open + "\nFor each of these that he has told or that has been "
                  "done in this conversation, add a line \"settled: \" with the same sentence again.";
    std::string user;
    for (const auto& [who, said] : g.state.sophiaUnread)
        user += (who == "You" ? "He" : who) + ": " + said + "\n";
    // by the same way as her answers (Options -> Chat); given up once the game is another one
    m.memoryThread = std::thread([this, system, user, gen, llm = sophiaLlm()]() {
        SophiaMind& mm = m_game.mind;
        const vf::ai::ChatLlmResult res =
            vf::ai::chatStream(llm, { { "You", user } }, system, [&](std::string_view) {
                std::lock_guard<std::mutex> lk(mm.mtx);
                return gen == mm.memoryGen && !mm.quit.load();
            }, "The lines (plain text, no tool calls):");
        std::lock_guard<std::mutex> lk(mm.mtx);
        mm.memoryText = res.content;
        mm.memoryOk = res.ok;
        mm.memoryReady = gen == mm.memoryGen;
        mm.memoryBusy = false;
    });
}

// The model has made facts of the lines it was given: those are done with.
void App::sophiaRemember(const std::string& modelText)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    for (vf::game::SophFact& f : vf::game::parseFacts(modelText)) {
        spdlog::info("game: sophia remembers ({}): {}", f.kind, f.text);
        f.at = g.state.hoursLived();
        const std::string text = f.text;
        if (vf::game::rememberFact(g.state.sophiaMemory, std::move(f))) {
            g.state.sophiaMemory.push_back({ "promise", text });
            sophiaPromiseKept(int(g.state.sophiaMemory.size()) - 1);
        }
    }
    auto& unread = g.state.sophiaUnread;
    unread.erase(unread.begin(), unread.begin() + long(std::min(m.reading, unread.size())));
    m.reading = 0;
    m.memoryIn = 0.f;
    gameSave();
}

// A moment between them that she will come back to on another day.
void App::sophiaMoment(const vf::game::SophMomentDef& moment, const std::string& what)
{
    GameRuntime& g = m_game;
    vf::game::SophFact f { "together", moment.text, 0, moment.feel, g.state.hoursLived() };
    if (const size_t at = f.text.find("{what}"); at != std::string::npos)
        f.text.replace(at, 6, what);
    if (g.state.night && f.text.back() == '.')
        f.text = f.text.substr(0, f.text.size() - 1) + ", in the night.";
    spdlog::info("game: sophia keeps a moment ({}): {}", f.feel, f.text);
    vf::game::rememberFact(g.state.sophiaMemory, std::move(f));
}

// He has done what he had promised: that makes her trust him.
void App::sophiaPromiseKept(int index)
{
    GameRuntime& g = m_game;
    const std::string text = g.state.sophiaMemory[size_t(index)].text;
    spdlog::info("game: he has kept a promise: {}", text);
    vf::game::keepPromise(g.state.sophiaMemory, index, g.state.hoursLived());
    sophiaRegardNote("kept_promise", "(" + text + ")");
    sophiaNoteEvent("he kept his word, and you are glad of it (" + text + ")");
    g.state.her.spirit = std::min(1.f, g.state.her.spirit + 0.15f);
    g.mind.talkIn = std::min(g.mind.talkIn, 5.f); // (she will want to say so)
}

void App::sophiaPromiseTick(const glm::vec3& her)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (!g.state.has("done:sophia_talk"))
        return;
    for (const vf::game::SophMomentDef& moment : g.data.sophiaMoments)
        if (!moment.flag.empty() && g.state.has(moment.flag) &&
            g.state.flags.insert("moment:" + moment.flag).second)
            sophiaMoment(moment, "");
    // the two of them have come to a place: did he want to go there with her?
    std::string at;
    const vf::game::SophActionDef* place = nullptr;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions)
        if (a.gotoSpot && a.hasSpot && !a.label.empty() &&
            glm::distance(a.spot, glm::vec2(her.x, her.z)) < kPlaceNear &&
            glm::distance(a.spot, glm::vec2(g.player.pos.x, g.player.pos.z)) < kPlaceNear) {
            at = a.id;
            place = &a;
            break;
        }
    if (at != m.placeBoth && place)
        if (const int i = vf::game::promiseOfPlace(g.state.sophiaMemory, place->phrases); i >= 0)
            sophiaPromiseKept(i);
    m.placeBoth = at;
    if (const int i = vf::game::breakPromise(g.state.sophiaMemory, g.state.hoursLived()); i >= 0) {
        const std::string text = g.state.sophiaMemory[size_t(i)].text;
        spdlog::info("game: he has let a promise go: {}", text);
        sophiaRegardNote("broken_promise", "(" + text + ")");
        g.state.her.spirit = std::max(0.f, g.state.her.spirit - 0.1f);
    }
}

// The same for whatever she says, answer, remark or cry. What changes least
// stands first: the model server need not read that part again.
// In the evening, out of doors: the rest of the day the fire is for cooking.
bool App::sophiaMindsFire() const
{
    const GameRuntime& g = m_game;
    return g.data.fire.enabled && g.state.fireMatters(g.data) && g.herBed < 0.f && g.ears.room.shelter < 0.5f;
}

std::string App::sophiaKnows()
{
    GameRuntime& g = m_game;
    std::string s = g.data.sophiaChat.system;
    if (g.data.sophiaWill.enabled)
        s += " " + g.data.sophiaWill.you;
    {
        // Relevant memories only, when the embeddings are there: what is
        // still owed always, the rest by fit to his latest words. Without
        // them (off, unanswered, nothing embedded yet) all lasting facts.
        std::string facts;
        bool retrieved = false;
        if (g.settings.memoryEmbeddings) {
            std::map<std::string, std::vector<float>> cache;
            std::vector<float> topic;
            {
                std::lock_guard<std::mutex> lk(g.mind.mtx);
                cache = g.mind.factEmbeddings;
                topic = g.mind.topicEmbedding;
            }
            const std::vector<vf::game::SophFact>& mem = g.state.sophiaMemory;
            std::vector<std::vector<float>> vecs;
            vecs.reserve(mem.size());
            bool anyVec = false;
            for (const vf::game::SophFact& f : mem) {
                const auto it = cache.find(f.kind + "|" + f.text);
                if (it != cache.end()) {
                    vecs.push_back(it->second);
                    if (f.kind == "person" || f.kind == "together" || f.kind == "quarrel")
                        anyVec = true;
                } else
                    vecs.push_back({});
            }
            if (!topic.empty() && anyVec) {
                retrieved = true;
                facts = vf::game::factsInWords(vf::game::relevantFacts(mem, topic, vecs),
                                               g.state.hoursLived(), false);
            }
        }
        if (!retrieved)
            facts = vf::game::factsInWords(g.state.sophiaMemory, g.state.hoursLived(), true);
        if (!facts.empty())
            s += "\n\nMemory:\n" + facts;
    }
    if (!sophiaMindsFire() && !g.data.fire.notNow.empty())
        s += "\n\n" + g.data.fire.notNow;
    // The loaded save's undigested lines: hers from the first answer after
    // loading, until the memory tick has made facts of them (they then leave
    // sophiaUnread and this block with them). Newest kept, caveman header.
    if (!g.mind.loadedUnread.empty()) {
        std::vector<std::pair<std::string, std::string>> left = g.state.sophiaUnread;
        std::vector<std::string> rows;
        for (const auto& line : g.mind.loadedUnread) {
            const auto it = std::find(left.begin(), left.end(), line);
            if (it == left.end())
                continue;
            left.erase(it);
            std::string text = line.second;
            if (text.size() > 240) {
                size_t cut = 240;
                while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
                    --cut;
                text.resize(cut);
                text += "...";
            }
            rows.push_back(line.first + ": " + text);
        }
        size_t total = 0;
        for (const std::string& r : rows)
            total += r.size() + 1;
        while (rows.size() > 1 && total > 1600) {
            total -= rows.front().size() + 1;
            rows.erase(rows.begin());
        }
        if (!rows.empty()) {
            s += "\nLast talks (not digested yet, still true):";
            for (const std::string& r : rows)
                s += "\n" + r;
        }
    }
    if (const std::string story = vf::game::storyWords(g.data, g.state); !story.empty())
        s += "\n\nStory:" + story;
    s += "\n\nCurrent situation: " + sophiaSteerState(false) + vf::game::planWords(g.data, g.state);
    if (const std::string lately = vf::game::episodeDigest(g.mind.episodes); !lately.empty())
        s += " Lately: " + lately + ".";
    // of all they have been through only what fits: a small model loses its thread in more
    std::string talk;
    for (const auto& [who, text] : vf::game::chatTail(g.chatLog, 3))
        talk += text + " ";
    if (const std::string then = vf::game::fittingMoments(g.state.sophiaMemory, talk, g.state.hoursLived()); !then.empty())
        s += " Fits now: " + then;
    s += sophiaWillWords();
    if (const std::string heart = vf::game::heartWords(g.data, g.state, sophiaNeeds().clockHour, sophiaCool()); !heart.empty())
        s += "\n\nHow it is in you now: " + heart;
    return s + vf::game::regardWords(g.data.sophiaChat.regard, g.state.regard, &g.state.flags);
}

std::string App::sophiaRecentChatText() const
{
    std::string s;
    for (const auto& [who, text] : vf::game::chatTail(m_game.chatLog, 6))
        s += (who == "You" ? "He" : who) + ": " + text + "\n";
    return s.empty() ? "(none)" : s;
}

std::vector<std::string> App::sophiaFeelingIds() const
{
    std::vector<std::string> ids;
    for (const auto& [id, f] : m_game.data.sophiaFeelings)
        ids.push_back(id);
    return ids;
}

std::string App::sophiaFeelWords() const
{
    std::string s;
    for (const auto& [id, f] : m_game.data.sophiaFeelings)
        s += (s.empty() ? " feel is how you feel as you say it, one of: " : "; ") + id +
             (f.hint.empty() ? "" : " (" + f.hint + ")");
    return s.empty() ? s : s + ".";
}

// The instruction that makes the model answer with words and a deed.
// `heSpoke`: it answers words of his, which she also judges. What the voice and the
// game need first stands first: the answer is spoken while it is still being written.
std::string App::sophiaMindPrompt(bool placeOrders, bool heSpoke)
{
    const std::vector<vf::game::SophRegardKind>& kinds = m_game.data.sophiaChat.regard.kinds;
    const std::map<std::string, vf::game::SophFeelDef>& feelings = m_game.data.sophiaFeelings;
    const bool judges = heSpoke && !kinds.empty();
    std::string s = sophiaWantWords() + "\n\nAnswer ONLY with one JSON object, its fields in this order: {";
    if (judges)
        s += "\"he\": \"KIND\", ";
    if (!feelings.empty())
        s += "\"feel\": \"FEELING\", ";
    s += "\"action\": \"ID\", \"say\": \"one to three short spoken sentences\"}. "
         "action is what you now DO, one of: none (only talk)";
    std::string wont; // asked for one of these, she would rather not
    for (const std::string& id : sophiaActionIds())
        if (const vf::game::SophActionDef* a = actionDef(m_game.data, id)) {
            if (const std::string no = sophiaRefusal(*a); !no.empty())
                wont += " You do not want to do this now: " + a->hint + ". Asked for it, refuse, in the sense of: " + no;
            else if (placeOrders || !a->gotoSpot)
                s += "; " + a->id + " (" + a->hint + ")";
        }
    if (placeOrders) // what is out of the question as things stand
        for (const vf::game::SophActionDef& a : m_game.data.sophiaActions)
            if (const std::string no = vf::game::sophiaNotYet(a, m_game.state, &m_game.data); !a.quiet && !no.empty())
                wont += " You will not do this now: " + a.hint + ". Asked for it, refuse, in the sense of: " + no;
    s += ". Use an action only when he asks for it or you have decided to do it now, "
         "and then say so in your sentence. You may refuse, with action none. Never say that you will do "
         "or fetch something for which there is no action in this list." + wont;
    if (judges) {
        s += " What stands in square brackets he does, he does not say it: react to it as it happens.";
        s += " he is how his last words came across to you, honestly judged, one of: ";
        for (const vf::game::SophRegardKind& k : kinds)
            if (!k.means.empty())
                s += k.id + " (" + k.means + "); ";
    }
    s += sophiaFeelWords();
    const SophiaMind& m = m_game.mind;
    if (m.order != "none")
        s += " Right now you are doing: " + m.order + ".";
    return s;
}

// V: the player calls Sophia over. This is the data's `come` order — the
// same route a typed phrase takes — so a scenery whose Sophia has no `come`
// action stays silent, and the action's own needs (they have to have met)
// apply exactly as in chat. A standing `come` is not re-issued; any other
// order she carries is overruled: his wish outranks her own choosing.
void App::gameCallSophia()
{
    GameRuntime& g = m_game;
    if (!g.worldReady || g.reloadPending || g.staging || g.chatting)
        return;
    const vf::game::SophActionDef* a = actionDef(g.data, "come");
    if (!a)
        return; // this Sophia cannot be called
    for (const std::string& n : a->needs)
        if (!g.state.has(n))
            return; // not met yet: there is nobody to call
    const vf::game::GameData::Call& call = g.data.sophiaCall;
    glm::vec3 her;
    if (call.voiceFar > 0.f && sophiaMouth(her) && glm::distance(her, g.player.eyePos(g.data.player)) > call.voiceFar) {
        gameMessage("She is too far off to hear you.");
        return;
    }
    if (!call.his.empty() && !g.player.inWater)
        gameSpeak(call.his[g.calls++ % call.his.size()]);
    if (g.mind.order == a->id) {
        gameMessage("Sophia is already coming.");
        return;
    }
    sophiaOrder(a->id);
    gameMessage("You call out to Sophia.");
    spdlog::info("game: player calls sophia over");
}

void App::sophiaOrder(const std::string& id)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (const std::string wet = sophiaWetOrder(id); !wet.empty()) {
        spdlog::info("game: he calls her into the water ('{}')", id);
        return sophiaOrder(wet);
    }
    const vf::game::SophActionDef* a = actionDef(g.data, id);
    if (!a)
        return;
    for (const std::string& n : a->needs)
        if (!vf::game::needMet(g.state, a->id, n)) {
            if (!a->instead.empty() && a->instead != id)
                sophiaOrder(a->instead);
            return;
        }
    for (const std::string& n : a->unless)
        if (g.state.has(n))
            return;
    // what she already carries for him is handed over first
    if (isJob(a) && g.sophiaBrings())
        return;
    if (!a->stage.empty()) { // (he is with her: here and now, and she keeps her seat)
        const bool already = g.staging;
        if (sophiaStageNow(*a, 1.8f)) {
            g.herArms = g.herArms || (!already && (a->stage == "kiss" || a->stage == "hug"));
            return;
        }
    }
    if (const std::string no = sophiaRefusal(*a); !no.empty() && m.swim != id) {
        spdlog::info("game: sophia would rather not '{}'", id);
        sophiaMeans(no);
        return;
    }
    if (a->id == "pull_away") { // out from under his arm, and off
        if (g.staging && g.armHold) {
            g.armHold = false;
            gameMessage("She slips out from under your arm.");
        }
        const glm::vec3 c = m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microOccluders.size()
                                ? 0.5f * (m_microOccluders[size_t(m_sophiaMicro)].aabbMin +
                                          m_microOccluders[size_t(m_sophiaMicro)].aabbMax) +
                                      m_microBehaviours[size_t(m_sophiaMicro)].offset
                                : g.player.pos;
        glm::vec2 away(c.x - g.player.pos.x, c.z - g.player.pos.z);
        away = glm::length(away) > 1e-3f ? glm::normalize(away) : glm::vec2(1.f, 0.f);
        m.awayGoal = glm::vec2(c.x, c.z) + away * 8.f;
    }
    if (a->builds && m.order == a->id && m.phase != Phase::Returning && m.phase != Phase::Idle) { // she is at it
        g.building.laid = 0;
        return;
    }
    g.sophiaFireSit = false; // asked to do something: she leaves her seat,
    sophiaOutOfBed();        // and the bed
    m.careThen.clear();
    m.first.clear();
    if (g.state.sophiaLater.action == a->id) // (what she had put off)
        g.state.sophiaLater = {};
    m.asksBottle = false;
    if (const vf::game::SophActionDef* was = actionDef(g.data, m.order);
        was && was->chops() && m.split > 0) { // called away from the block: he gets what is split
        g.sophiaPendingWood = m.split * g.data.chop.perRound;
        g.sophiaPendingLine = was->line;
        g.sophiaPendingMsg = was->message;
    }
    // a dressing interrupted by the new order: towel back in his pack. (In
    // her bikini she dresses first, and then does what she is asked.)
    if (m.dressStage >= 0 && m.dressStage < 3) {
        if (const vf::game::SophActionDef* was = actionDef(g.data, m.order);
            was && !was->dressItem.empty() && m.holds == was->dressItem) {
            m.holds.clear();
            m.holdsHis = false;
        }
        m.dressStage = -1;
        m.dressT = 0.f;
        m.dressHeld = 0.f;
        m.towelUp = false;
    }
    if (a->dive) { // (asked for it and not refused: that is a yes to her course)
        g.state.flags.insert("dive:course");
        g.state.flags.erase("dive:asked");
    }
    m.intoSea = a->intoWater() && m.dressStage >= 3; // in her bikini already
    m.order = a->id;
    m.comeArrived = false; // a fresh errand to him may speak its arrival again
    sophiaErrandStart(*a);
    if (!isJob(a))
        m.phase = Phase::Idle;
    m.byHim = glm::vec3(1e9f);
    m.tour = -1;
    if (m.bag.clip < 0.f) { // a new search starts from the beginning
        m.bag.look = 0;
        m.bag.lookFor = -1.f;
        m.bag.near = false;
        m.bag.wait = 0.f;
    }
    sophiaForgetWay();
    // asked while still sitting on the beach: she gets up
    g.state.flags.insert("stood:" + m_sophiaFile);
    m.restored = true; // an order replaces any saved one before it is resumed
    sophiaNoteEvent("she set about this: " + a->id);
    spdlog::info("game: sophia order '{}'", m.order);
    gameSave(); // persist a long-lived order at once
}

vf::game::SophNeedInput App::sophiaNeeds() const
{
    const GameRuntime& g = m_game;
    const SophiaMind& m = g.mind;
    vf::game::SophNeedInput ni;
    ni.warmth = g.state.her.warmth;
    ni.fed = g.state.her.fed;
    ni.water = g.state.her.water;
    ni.spirit = g.state.her.spirit;
    ni.cool = sophiaSore();
    ni.thirst = g.state.thirst;
    ni.hunger = g.state.hunger;
    // the hour he sees is hers too, where he has chosen one (Options)
    ni.clockHour = std::fmod(std::fmod(g.settings.shownTime(g.state.clock), 24.f) + 24.f, 24.f);
    ni.tired = vf::game::sophiaTired(g.data.sophiaBody, g.state.her, ni.clockHour);
    ni.night = g.settings.timeOfDay >= 0.f ? ni.clockHour < 5.5f || ni.clockHour >= 20.f : g.state.night;
    if (m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microOccluders.size()) {
        const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
        const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) +
                              m_microBehaviours[size_t(m_sophiaMicro)].renderOffset();
        ni.her = glm::vec2(her.x, her.z);
    }
    ni.idleSeconds = m.idle;
    for (const auto& [id, left] : m.again)
        if (left > 0.f)
            ni.notYet.push_back(id);
    if (g.data.fire.enabled && g.state.fireBurns() && g.data.fire.burnMinutes > 0.f)
        ni.fireLeftFrac = float(g.state.fireLeft) / (60.f * g.data.fire.burnMinutes);
    if (g.data.chop.need > 0)
        ni.woodFrac = std::clamp(float(g.state.wood) / float(g.data.chop.need), 0.f, 1.f);
    return ni;
}

std::string App::sophiaRefusal(const vf::game::SophActionDef& action) const
{
    if (!action.id.empty() && m_game.mind.givesIn == action.id)
        return {}; // he has talked her into it
    const std::string why = vf::game::sophiaUnwilling(action, sophiaAsked());
    if (why == "hurt" && m_game.state.quarrel.stage == vf::game::SophQuarrel::None && !m_game.data.sophiaHeart.refuse.empty() && vf::game::holdsGrudge(m_game.data, m_game.state))
        return m_game.data.words(m_game.data.sophiaHeart.refuse);
    const auto it = action.refuse.find(why);
    return it != action.refuse.end() ? it->second : std::string();
}

// Her needs as he asks her for something: in love with him she says yes to it.
vf::game::SophNeedInput App::sophiaAsked() const
{
    vf::game::SophNeedInput in = sophiaNeeds();
    in.willing = m_game.state.has("love:inlove") && !sophiaSore();
    return in;
}

// Drive her body for this frame. True while an order owns her feet.
bool App::sophiaMindSteer(size_t i, vf::voxel::MicroBehaviour& b, float dt, bool dialogue)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    using Command = vf::voxel::MicroBehaviour::Command;
    if (m.baseSpeed < 0.f)
        m.baseSpeed = b.speed;
    if (g.staging && g.stagingKind == vf::game::StageKind::Straddle) {
        // The beach blend owns her body; no order, towel cycle or walker response
        // may move her underneath it.
        b.command = Command::Stop;
        b.hasHeadingTarget = false;
        b.escapeValid = false;
        b.followGround = false;
        return true;
    }
    const vf::voxel::MicroOccluder& oc = m_microOccluders[i];
    const glm::vec3 centre = 0.5f * (oc.aabbMin + oc.aabbMax) + b.offset;
    const glm::vec2 here(centre.x, centre.z);
    const glm::vec2 him(g.player.pos.x, g.player.pos.z);
    const float toHim = glm::length(him - here);
    // Plan distance alone lies across floors: under his loft she is "next to
    // him" in plan while a floor away in fact — finishing the order there
    // (and the attention freeze after it) left her parked in the doorway.
    const glm::vec3 feet(here.x, b.pivot.y + b.renderOffset().y, here.y);
    const float dyHim = std::abs(feet.y - g.player.pos.y);
    const auto clipNamed = [&](const std::string& name) {
        const vf::voxel::MicroClip* found = nullptr;
        if (i < m_microClips.size())
            for (const auto& c : m_microClips[i])
                if (c->name == name) {
                    found = c.get();
                    break;
                }
        return found;
    };
    const auto release = [&]() {
        if (m.working || m.axeReady) {
            b.startClip(nullptr);
            m.working = m.axeReady = false;
        }
    };
    const auto rest = [&](bool done) {
        release();
        b.command = done ? Command::Auto : Command::Stop;
        b.hasHeadingTarget = false;
        b.speed = m.baseSpeed;
        if (done) {
            b.homeOffset = b.offset; // she stays where the errand left her
            m.order = "none";
            m.phase = Phase::Idle;
        }
    };
    // Turn to p. To someone near, the head does it while it can (sophiaStance);
    // `square` turns the whole body, for work at a spot.
    const auto face = [&](glm::vec2 p, bool square = false) {
        const glm::vec2 to = p - here;
        if (glm::length(to) < 1e-3f || m.showFor > 0.f || sophiaSeated()) // (a yawn or a shiver is not cut short)
            return;
        m.turning = vf::game::turnsBody(
            std::remainder(std::atan2(to.x, to.y) - b.heading, 6.28318531f), m.turning);
        if (square || m.turning || m_sophiaInTalk) // (in a talk she stands squarely before him)
            b.converse(to);
    };
    const auto walk = [&](glm::vec2 p, float arrive, bool fixedSpot = false,
                          float spotY = std::numeric_limits<float>::quiet_NaN()) {
        return sophiaWalkTo(i, b, dt, p, arrive, fixedSpot, spotY);
    };

    if (sophiaWalksHand(i, b, dt))
        return true;
    if (sophiaDiving()) {
        sophiaDiveSteer(i, b, dt);
        return true;
    }
    if (sophiaSwimming()) { // whatever she is asked now: ashore first
        sophiaSwimSteer(i, b, dt);
        return true;
    }
    if (m.dressStage >= 3 && !g.staging) // on the beach in her bikini: until she is dressed again
        return sophiaDressSteer(i, b, dt);
    // her hands are at her bag, or she has left it lying: that first
    if (sophiaBagLoad()) {
        if (m.bag.clip >= 0.f && !g.staging) {
            sophiaBagHands(b, dt);
            return true;
        }
        const vf::game::SophActionDef* a = actionDef(g.data, m.order);
        const bool forSwim = a && (a->intoWater() || !a->sun.towel.empty());
        if (m.bag.down && !forSwim && !g.staging && g.herBed < 0.f && g.bedRise < 0.f && !g.sitting &&
            sophiaBagFetch(i, b, dt))
            return true;
    }
    if (m.order == "tour") {
        if (!sophiaTourSteer(i, b, dt) && m.order == "tour") {
            rest(true);
            m.attention = 8.f;
        }
        return true;
    }
    if (sophiaComesNearer(i, b, dt) || sophiaComesAlong(i, b, dt))
        return true;
    // she finishes what she is saying first (an axe in full swing does not wait for it)
    const vf::game::SophActionDef* now = actionDef(g.data, m.order);
    const bool swings = now && m.phase == Phase::Working &&
                        (now->chops() || now->id == g.data.animals.milkAction || (!now->visit.empty() && m.visit.t >= 0.f && !g.inTalk()));
    if (dialogue && m.order != "follow" && !swings) {
        if (m.order != "none" && b.command == Command::Walk) { // (not on and on, unsteered)
            b.command = Command::Stop;
            b.hasHeadingTarget = false;
            if (toHim < 8.f)
                face(him);
        }
        return m.order != "none";
    }
    // changing for a swim, or back behind the towel ashore (sophia_swim.cpp)
    if (sophiaDressSteer(i, b, dt))
        return true;

    if (m.order == "none") {
        if (m.actFor > 0.f) { // what goes with what she feels (sophia_heart.cpp)
            m.actFor -= dt;
            if (!m.working && !(b.clip && b.clipActive)) {
                if (const vf::voxel::MicroClip* c = clipNamed(m.act)) {
                    b.startClip(c);
                    m.working = true;
                }
            }
            if (m.actFor <= 0.f)
                release();
            face(m.actFace.x < 1e8f ? m.actFace : him, m.actFace.x < 1e8f);
            return true;
        }
        // calling across to him: a raised hand (only when already on her feet)
        if (m.wave > 0.f) {
            m.wave -= dt;
            if (!m.working && !(b.clip && b.clipActive)) {
                if (const vf::voxel::MicroClip* c = clipNamed("wave")) {
                    b.startClip(c);
                    m.working = true;
                }
            }
            if (m.wave <= 0.f)
                release();
            face(him);
            return true;
        }
        if (m.attention > 0.f) {
            m.attention -= dt;
            face(him);
            if (m.attention <= 0.f)
                rest(true);
            return true;
        }
        return false;
    }
    // The open sea round the voxels is his alone: she stays on the isle and looks after him.
    if ((m.order == "come" || m.order == "follow") &&
        std::max(std::abs(him.x), std::abs(him.y)) > 0.5f * vf::voxel::WORLD - 2.f) {
        rest(m.order == "come");
        face(him);
        return true;
    }
    if (m.order == "come") {
        const glm::vec3 f = m_camera.forward();
        const glm::vec2 ahead =
            glm::length(glm::vec2(f.x, f.z)) > 1e-3f ? glm::normalize(glm::vec2(f.x, f.z))
                                                     : glm::vec2(1.f, 0.f);
        // Where he looks, if there is room; not over a railing or behind a wall.
        const glm::vec3 place = sophiaPlaceByHim(ahead);
        const bool there = walk({ place.x, place.z }, 0.45f, false, place.y);
        const bool beside = toHim < 1.8f && sophiaBesideHim(feet, 1.8f);
        if (there || beside) {
            rest(true);
            m.attention = 12.f;
            if (!beside)
                spdlog::info("game: sophia gets no nearer to him than {:.1f} m", toHim);
            // she has reached him: once, the line the data says she asks
            if (!m.comeArrived && beside) {
                m.comeArrived = true;
                if (m.asksBottle)
                    sophiaAsksForBottle();
                else if (const vf::game::SophActionDef* a = actionDef(g.data, "come");
                         a && !a->arrived.empty())
                    sophiaMeans(a->arrived);
            }
        } else if (m.lost > 40.f)
            rest(true); // no way to him: she lets it be
    } else if (m.order == "follow" && g.sitting) {
        rest(false);
        return false; // he sat down: the seat by the fire takes over
    } else if (m.order == "follow") {
        if (toHim > 2.6f || (dyHim > 0.6f && !sophiaBesideHim(feet, 1.8f)) ||
            (b.command == Command::Walk && toHim > 1.9f)) {
            const glm::vec3 place =
                sophiaPlaceByHim(toHim > 1e-3f ? (here - him) / toHim : glm::vec2(1.f, 0.f));
            walk({ place.x, place.z }, 0.45f, false, place.y);
        } else {
            rest(false);
            face(him);
        }
    } else if (m.order == "pull_away") {
        // hurt: she walks off a little way and stays there by herself
        if (walk(m.awayGoal, 1.0f))
            rest(true);
    } else if (m.order == "stay") {
        rest(false);
        if (toHim < 4.f)
            face(him);
    } else if (m.order == "sit_by_fire") {
        m.order = "none"; // the fire-side seat takes over
        return false;
    } else if (const vf::game::SophActionDef* close = actionDef(g.data, m.order);
               close && !close->stage.empty()) {
        // A moment close with him, asked for in the chat or her own idea: she
        // comes to him for it. sophiaOrder gated on the needs already; an order
        // must never outlive the trust it was given under.
        const glm::vec3 place = sophiaPlaceByHim(toHim > 1e-3f ? (here - him) / toHim : glm::vec2(1.f, 0.f));
        if (!vf::game::sophiaActionAvailable(*close, g.data, g.state) || m.lost > 20.f) {
            rest(true);
        } else if (toHim < 1.8f || walk({ place.x, place.z }, 0.45f, false, place.y)) {
            face(him, true);
            const bool already = g.staging;
            if (sophiaStageNow(*close, 3.f) && !already)
                g.herArms = close->stage == "kiss" || close->stage == "hug";
            rest(true);
        }
    } else if (const vf::game::SophActionDef* a = actionDef(g.data, m.order); isJob(a)) {
        // (at the fire she sits on the log, at the place he leaves her)
        const bool onLog = a->clip == "bench" && g.data.fire.seatY > 0.f;
        glm::vec2 spot = onLog ? sophiaFireSeat() : a->spot, faceAt = a->face;
        // water: out of the rain barrel while there is some, then from the well they dug
        const bool draws = a->water || a->eases.count("thirsty");
        if (draws && g.data.rain.enabled && g.state.rainLeft(g.data) < 1 && g.state.wellReady(g.data)) {
            const glm::vec3 well = vf::game::cellCentre(g.state.wellCentre);
            faceAt = { well.x, well.z };
            const glm::vec2 side = here - faceAt;
            spot = faceAt + (glm::length(side) > 1e-3f ? glm::normalize(side) : glm::vec2(1.f, 0.f)) *
                                (g.data.well.radius + 0.6f);
        }
        const auto findsNone = [&] { // the last of it is gone
            const auto no = a->refuse.find("water:none");
            sophiaMeans(no != a->refuse.end() ? no->second : g.data.rain.empty);
            rest(true);
            m.attention = 6.f;
            return true;
        };
        // (he has asked for the bottle back meanwhile)
        if ((m.phase == Phase::Going || m.phase == Phase::Working) && g.state.hasBottle() &&
            vf::game::sophiaNeedsBottle(*a, g.data, g.state)) {
            rest(true);
            m.attention = 6.f;
            return true;
        }
        const bool milks = a->id == g.data.animals.milkAction;
        if (milks && sophiaMilks() && g.milking.animal < 0) { // (none has any now)
            rest(true);
            m.attention = 3.f;
            return true;
        }
        const bool forBag = g.data.sophiaBag.enabled && a->id == g.data.sophiaBag.action;
        if (!a->visit.empty() && (m.phase == Phase::Going || m.phase == Phase::Working)) {
            m.phase = Phase::Working;
            if (sophiaVisitSteer(*a, i, b, dt)) {
                release();
                g.state.flags.insert(a->sets);
                if (!m.visit.withHim) { // he was not there: she tells him
                    g.sophiaPendingLine = a->line;
                    g.sophiaPendingMsg = a->message;
                }
                m.phase = Phase::Returning;
                m.t = 0.f;
                m.best = 1e9f;
                spdlog::info("game: sophia finished '{}'", a->id);
                gameSave();
            }
        } else if (g.data.outhouse.enabled && a->id == g.data.outhouse.action &&
                   (m.phase == Phase::Going || m.phase == Phase::Working)) {
            m.phase = Phase::Working;
            if (sophiaOuthouse(i, b, dt)) {
                m.again[a->id] = 60.f * a->againMinutes;
                rest(true);
                m.attention = 3.f;
                return true;
            }
        } else if (forBag && m.phase == Phase::Going) {
            if (!sophiaBagLoad())
                rest(true);
            else if (sophiaBagSearch(i, b, dt)) {
                m.phase = Phase::Working;
                m.lost = 0.f;
            }
        } else if (forBag && m.phase == Phase::Working) {
            m.phase = Phase::Going; // (called away before her hands were at it)
        } else if (m.phase == Phase::Asking) {
            // the one axe is in his hands: she comes for it
            const glm::vec3 place = sophiaPlaceByHim(toHim > 1e-3f ? (here - him) / toHim : glm::vec2(1.f, 0.f));
            const bool mine = a->uses.empty() ? !g.state.hasBottle()
                                              : !g.state.has("item:" + a->uses); // (he has put it back meanwhile)
            if (mine || (toHim < 1.8f && dyHim <= 0.6f) || walk({ place.x, place.z }, 0.45f, false, place.y)) {
                face(him);
                if (!mine)
                    sophiaTakeTool(*a);
                sophiaErrandStart(*a);
            }
        } else if (m.phase == Phase::Fetching && a->builds && !sophiaKnowsLog()) { // (none lies there any more)
            const auto no = a->refuse.find("build");
            if (g.building.laid == 0 && no != a->refuse.end())
                sophiaMeans(no->second);
            rest(true);
            m.attention = 4.f;
            return true;
        } else if (m.phase == Phase::Fetching) {
            if (m.t <= 0.f && !walk(a->fetchSpot, 0.6f, true)) {
                // on her way to the pile
            } else {
                b.command = Command::Stop;
                b.hasHeadingTarget = false;
                face(a->fetchFace, true);
                if (m.t <= 0.f)
                    if (const vf::voxel::MicroClip* c = clipNamed(a->fetchClip)) {
                        b.startClip(c);
                        m.working = true;
                    }
                m.t += dt;
                if (m.t >= a->fetchSeconds) {
                    release();
                    if (a->builds && !sophiaLiftsLog())
                        return true;
                    m.logsLeft = a->trips > 0 ? 1 : a->logs;
                    m.phase = Phase::Going;
                    m.t = 0.f;
                    m.best = 1e9f;
                    m.lost = 0.f;
                    spdlog::info("game: sophia has {} {}", a->trips > 0 ? 1 : m.logsLeft, a->trips > 0 ? "load of stones" : "logs from the pile");
                }
            }
        } else if (m.phase == Phase::Going) {
            if (a->here || walk(spot, a->logs > 0 || a->trips > 0 || milks ? 0.4f : 0.9f, true)) {
                m.phase = Phase::Working;
                m.t = 0.f;
                m.best = 1e9f; // the way back is a new one
                m.lost = 0.f;
                if (draws && !g.state.waterThere(g.data))
                    return findsNone();
                if (a->chops()) { // to the block, and for that the axe out of it
                    if (m.holds != a->uses && g.state.has("item:" + a->uses)) {
                        const int block = g.data.chop.blockAt(a->face);
                        if (g.state.blockLog < 0 && m.logsLeft > 0)
                            g.state.blockLog = block;
                        if (!a->without.empty())
                            sophiaUtter(a->without, "");
                        rest(true);
                        m.attention = 6.f;
                        return true;
                    }
                    if (m.holds != a->uses) {
                        m.holds = a->uses;
                        m.holdsHis = false;
                        g.audio.play("pickup");
                    }
                    m.beat = 0.f;
                    return true;
                }
                if (a->intoWater()) {
                    if (sophiaBagPutDown(b)) { // not into the sea with it
                        m.phase = Phase::Going;
                        return true;
                    }
                    if (a->dive)
                        sophiaDiveStart(*a, here);
                    else
                        sophiaSwimStart(*a, here);
                    return true;
                }
                if (a->gotoSpot) {
                    spdlog::info("game: sophia reached '{}'", a->id);
                    sophiaNoteEvent("she reached the place of '" + a->id + "'");
                    if (!a->message.empty())
                        gameMessage(a->message);
                    if (!a->line.empty())
                        gameSpeak(a->line);
                    if (const vf::voxel::MicroClip* c = clipNamed(a->clip)) {
                        b.startClip(c);
                        m.working = true;
                    }
                } else if (const vf::voxel::MicroClip* c = clipNamed(a->clip)) {
                    b.startClip(c);
                    m.working = true;
                }
            }
        } else if (m.phase == Phase::Working) {
            if (a->gotoSpot) {
                // a place order: she waits there until the next order, facing
                // what she was told to look at (or him, once he comes close)
                b.command = Command::Stop;
                b.hasHeadingTarget = false;
                if (onLog && sheSitsOnLog()) {
                    b.converse(glm::vec2(g.data.fire.pos.x, g.data.fire.pos.z) - here);
                    const float k = std::min(1.f, dt * 4.f); // the last of the way onto it, eased
                    b.offset.x += (spot.x - here.x) * k;
                    b.offset.z += (spot.y - here.y) * k;
                    sophiaDryAtFire(dt);
                } else if (toHim < 4.f)
                    face(him);
                else if (!a->here)
                    face(faceAt, true);
                m.t += dt;
                if (a->holdSeconds > 0.f && m.t >= a->holdSeconds) {
                    release();
                    sophiaBodyEase(*a);
                    m.phase = Phase::Returning;
                    m.again[a->id] = 60.f * a->againMinutes;
                    spdlog::info("game: sophia finished waiting at '{}'", a->id);
                    if (a->here) { // she has not gone anywhere
                        rest(true);
                        m.attention = 3.f;
                        return true;
                    }
                }
            } else {
                b.command = Command::Stop;
                b.hasHeadingTarget = false;
                bool done = false;
                if (a->chops()) {
                    face(m.warned ? him : a->face, true);
                    const float k = std::min(1.f, dt * 4.f); // the last of the way, eased: the blade must meet the log
                    b.offset.x += (spot.x - here.x) * k;
                    b.offset.z += (spot.y - here.y) * k;
                    done = sophiaChop(*a, b, clipNamed(a->clip), feet, dt);
                } else {
                    face(faceAt, true);
                    if (milks) { // close to its flank, and with it
                        const float k = std::min(1.f, dt * 3.f);
                        b.offset.x += (spot.x - here.x) * k;
                        b.offset.z += (spot.y - here.y) * k;
                    }
                    m.t += dt;
                    done = milks ? g.milking.left <= 0.f : m.t >= a->seconds;
                    if (a->builds && !sophiaNails(here)) // (he stands in the way)
                        return true;
                }
                if (done && a->trips > 0 && sophiaLaidStones(*a, g.state)) { // back to the heap for more
                    release();
                    sophiaBodyEase(*a);
                    sophiaTires(a->tires / float(a->trips));
                    m.logsLeft = 0;
                    m.phase = Phase::Fetching;
                    m.t = 0.f;
                    m.best = 1e9f;
                    m.lost = 0.f;
                    gameSave();
                    return true;
                }
                if (done) {
                    release();
                    if (a->water && !g.state.drawWater(g.data))
                        return findsNone();
                    if (a->water)
                        g.state.bottleFull = true;
                    sophiaBodyEase(*a);
                    m.logsLeft = a->trips > 0 ? 0 : m.logsLeft;
                    if (!a->chops()) // (those logs tire her blow by blow)
                        sophiaTires(a->trips > 0 ? a->tires / float(a->trips) : a->tires);
                    if (a->fuel > 0.f && g.state.fireBurns())
                        g.state.fireLeft += a->fuel * 60.f * g.data.fire.burnMinutes;
                    if (!a->sets.empty())
                        g.state.flags.insert(a->sets);
                    sophiaDidWork(*a);
                    m.again[a->id] = 60.f * a->againMinutes;
                    if (milks) {
                        if (const vf::game::AnimalDef* from = animalOf(g.milking.animal))
                            g.state.animals[from->layer].milkedAt = g.state.hoursLived();
                        g.sophiaPendingMilk = true;
                    }
                    g.sophiaPendingLine = a->line;
                    g.sophiaPendingMsg = a->message;
                    g.sophiaPendingItem = a->item;
                    g.sophiaPendingWood += a->chops() ? m.split * g.data.chop.perRound : a->wood;
                    m.split = 0;
                    g.sophiaPendingWater = a->water;
                    g.sophiaPendingStones = a->stones;
                    m.phase = Phase::Returning;
                    spdlog::info("game: sophia finished '{}'", a->id);
                    if (sophiaBuildsOn(*a)) { // straight back for the next one
                        m.phase = Phase::Fetching;
                        m.t = 0.f;
                        m.best = 1e9f;
                        m.lost = 0.f;
                    }
                }
            }
        } else { // Returning: sophiaWorkTick hands it over when she is near
            walk(him, 2.2f);
            if (toHim < 2.4f && dyHim <= 0.6f) {
                rest(false);
                face(him);
            }
            // A place order that waited out `holdSeconds` comes home before
            // letting go; a job waits for its pending hand-over as before.
            const bool home = !a->gotoSpot || (toHim < 2.4f && dyHim <= 0.6f);
            if (!g.sophiaBrings() && home) {
                const std::string then = a->then.empty() ? m.careThen : a->then;
                rest(true);
                m.attention = 6.f;
                if (!then.empty() && then == m.first)
                    sophiaKeepsWord();
                else if (!then.empty())
                    sophiaOrder(then);
            }
        }
        // a way she cannot find: give it up rather than walk into a wall for good
        if (m.lost > 40.f) {
            spdlog::warn("game: sophia cannot reach the goal of '{}'", m.order);
            sophiaNoteEvent("she could not find a way to '" + m.order + "'");
            gameMessage("Sophia can't find a way there.");
            rest(true);
        }
    } else {
        rest(true);
    }
    return m.order != "none" || m.attention > 0.f;
}

// Ask the model off-thread; the answer (and her voice) lands in the mailbox.
void App::sophiaThink(const std::string& system, const std::string& user,
                      const std::string& tag, bool voice)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        if (m.busy)
            return;
        m.busy = true;
        m.ready = false;
        m.thinkMode = SophiaMind::ThinkMode::None; // (one whose answer was dropped left its own behind)
        gen = m.gen;
    }
    if (m.thread.joinable())
        m.thread.join();
    const std::vector<std::string> known = sophiaActionIds();
    m.thread = std::thread([this, system, user, known, gen, tag, voice, feelings = g.data.sophiaFeelings,
                            ids = sophiaFeelingIds(), llm = sophiaLlm(), compares = g.settings.memoryEmbeddings && tag == "own",
                            embeds = embedSource()]() {
        SophiaMind& mm = m_game.mind;
        const vf::ai::ChatLlmResult res = vf::ai::chatStream(
            llm, { { "You", user } }, system, [&mm](std::string_view) { return !mm.quit.load(); });
        vf::game::SophReply r;
        std::string wav, err;
        if (res.ok)
            r = vf::game::parseSophiaReply(res.content, known, ids);
        else
            spdlog::warn("game: sophia is lost in thought ({})", res.error);
        if (r.say.size() > 320)
            r.say.resize(r.say.find_last_of(".!? ", 320) + 1);
        if (compares && !r.say.empty() && sophiaSaidIt(embeds, r.say)) // then rather nothing
            r.say.clear();
        const auto how = feelings.find(r.feel);
        if (voice && !r.say.empty() &&
            !sophiaSynthesize(r.say, how != feelings.end() ? how->second : vf::game::SophFeelDef(), tag, wav, err, [this] { return m_game.mind.quit.load(); }))
            spdlog::warn("game: sophia's voice: {}", err);
        std::lock_guard<std::mutex> lk(mm.mtx);
        mm.say = r.say;
        mm.feel = r.feel;
        mm.action = r.action;
        mm.wav = wav;
        mm.ready = gen == mm.gen; // an answer for a game that is gone is dropped
        mm.busy = false;
    });
}

void App::sophiaTurnsToHim(const std::string& say)
{
    GameRuntime& g = m_game;
    vf::game::ownVoiceSpoke(g.data.sophiaTiming, g.mind.ownVoice);
    g.mind.hushed = false;
    g.mind.said.push_back(say);
    if (g.mind.said.size() > 6)
        g.mind.said.erase(g.mind.said.begin());
    // once: how to answer her
    if (!g.mind.toldHowToAnswer && g.state.has("done:sophia_talk")) {
        g.mind.toldHowToAnswer = true;
#ifdef VF_MOBILE
        gameMessage("(Look at her close by and press E to answer.)");
#else
        gameMessage("(Press T to answer.)");
#endif
    }
    if (m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size()) &&
        g.mind.order == "none") {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
        const float apart = glm::length(g.player.pos - b.toWorld(b.rig.center));
        if (apart > 3.f && !(b.clip && b.clipActive))
            g.mind.wave = 2.4f;
    }
}

void App::sophiaUtter(const std::string& say, const std::string& wav, const std::string& feel)
{
    GameRuntime& g = m_game;
    sophiaTurnsToHim(say);
    spdlog::info("game: sophia says of her own accord: {}", say);
    const auto it = g.data.audio.spoken.find(say); // authored lines: by their exact text
    if (wav.empty() && it == g.data.audio.spoken.end() && !g.scripted) {
        sophiaVoiceNew(say, feel);
        return;
    }
    g.chatLog.push_back({ "Sophia", say });
    g.mind.saying = say;
    sophiaFeels(feel, say);
    const auto sounds = [&](const std::string& voice) { // he can cut in here too
        if (!g.talk.sounding.empty())
            return; // (it follows a sentence of an answer, and goes with it)
        g.talk.sounding = voice;
        g.talk.soundingText = say;
        g.talk.soundingLine = g.chatLog.size() - 1;
    };
    if (wav.empty()) {
        if (it != g.data.audio.spoken.end() &&
            !g.audio.mixer()->queued("voice:" + it->second)) {
            gameSpeak(it->second);
            sounds(it->second);
        }
        return;
    }
    vf::audio::Clip clip;
    std::string err;
    if (vf::audio::decodeClip(wav, 1, clip, err)) {
        vf::audio::levelSpeech(clip);
        g.audio.mixer()->define("voice:sophia_own", { std::move(clip) });
        gameSpeak("sophia_own");
        sounds("sophia_own");
    }
}

void App::sophiaMindTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (m_sophiaMicro < 0 || m_sophiaMicro >= int(m_microBehaviours.size()) ||
        m_sophiaMicro >= int(m_microOccluders.size()))
        return;
    static const char* testOrder = std::getenv("VF_TEST_SOPHIA_ORDER");
    if (testOrder && !m.testGiven) {
        m.testGiven = true;
        sophiaOrder(testOrder);
    }
    // A long-lived order saved with the game resumes once the world is here.
    if (!m.restored && g.worldReady && !g.reloadPending) {
        m.restored = true;
        const std::string saved = g.state.sophiaOrder;
        if (!saved.empty() && saved != "none" && actionDef(g.data, saved)) {
            sophiaOrder(saved);
            sophiaNoteEvent("she is carrying on from before");
            spdlog::info("game: sophia resumes '{}'", saved);
        }
    }
    m.lastEventAge += dt;
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
    const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
    const float dist = glm::length(g.player.pos - her);
    // whether her own mind runs at all this run (gates stay deterministic)
    static const bool mute = [] {
        const char* e = std::getenv("VF_SOPHIA_TALK");
        return e && e[0] == '0';
    }();
    static const bool forced = std::getenv("VF_TEST_SOPHIA_MIND") != nullptr;
    const bool own = !mute && (!g.scripted || forced);
    // Her agency without the chatter: self-chosen work and moment reactions
    // are pure C++ and authored text, so a scripted run can gate them with
    // VF_TEST_SOPHIA_AGENCY=1 while the LLM paths stay exactly as they were.
    // An explicit VF_SOPHIA_TALK=0 mute still wins over the test hook.
    static const bool agencyForced = std::getenv("VF_TEST_SOPHIA_AGENCY") != nullptr;
    const bool agency = own || (agencyForced && !mute);
    // her memory of moments ages; so does the pull to choose something herself
    for (auto& e : m.episodes)
        e.age += dt;
    m.idle = m.order == "none" ? m.idle + dt : 0.f;
    m.selfOrderIn = std::max(0.f, m.selfOrderIn - dt);
    for (auto& [id, left] : m.again)
        left = std::max(0.f, left - dt);
    m.lookAtFresh = std::max(0.f, m.lookAtFresh - dt);

    // Her own needs run on; she shows them and looks after them.
    const bool fireNear = g.data.fire.enabled && g.state.fireBurns() &&
                          glm::distance(her, g.data.fire.pos) < 5.f;
    const bool nightNow = g.state.night ||
                          (g.data.clock.enabled && g.state.clock >= g.data.clock.nightAt - 0.5f);
    sophiaBodyTick(dt, dist, fireNear && glm::distance(her, g.data.fire.pos) < 3.f, nightNow, agency);
    // The moments she notices as they happen — not on a timer. Each is one
    // edge with a witnessed gate and its own reaction cooldown (game.json).
    const bool burnsNow = g.state.fireBurns();
    if (agency && m.sawFireBurns && !burnsNow && g.data.fire.enabled &&
        g.state.has("done:sophia_talk") && sophiaMindsFire() &&
        glm::distance(her, g.data.fire.pos) < 8.f) {
        sophiaWitness("the fire went out", g.data.fire.pos);
        if (!sophiaInterrupted("fire_out"))
            sophiaReact("fire_out");
    }
    m.sawFireBurns = burnsNow;
    if (agency && !m.sawNight && nightNow && g.state.has("done:sophia_talk")) {
        sophiaWitness("night fell", her);
        const char* const falls = fireNear ? "nightfall" : "nightfall_dark";
        if (dist < 12.f && !sophiaInterrupted(falls)) // (she comes nearer to him, and to the fire if one burns)
            sophiaReact(falls);
    }
    m.sawNight = nightNow;
    if (agency && m.sawWet && !g.player.inWater && dist < 25.f &&
        g.state.has("done:sophia_talk")) {
        sophiaWitness("he came back out of the water", g.player.pos);
        if (sophiaMaySpeak())
            sophiaReact("soaked");
    }
    if (agency && !m.sawWet && g.player.inWater && dist < 15.f && g.state.has("done:sophia_talk")) {
        sophiaWitness("he went into the water", g.player.pos);
        sophiaInterrupted("he_dives");
    }
    m.sawWet = g.player.inWater;
    // the great lamp burns: her word on it, as soon as she is with him
    if (g.state.won() && !g.state.has("told:lamp_lit") && dist < 12.f && g.state.has("done:sophia_talk") &&
        g.winDelay < 0.f && g.screen == GameScreen::Playing && !g.inTalk() && !g.staging &&
        g.audio.mixer()->speaking().empty()) {
        g.state.flags.insert("told:lamp_lit");
        sophiaReact("lamp_lit");
    }
    if (agency)
        sophiaTourTick(dt);
    sophiaDryTick(dt);
    if (agency)
        sophiaBagTick(dt);
    sophiaMemoryTick(dt);
    m.recallIn = std::max(0.f, m.recallIn - dt);
    sophiaPromiseTick(her);
    sophiaNoticeTick(her, dist, dt);
    gameOuthouseTick(her, dist, dt);
    gameStrayMissed(her, dist, dt);
    sophiaDiveAskTick(her, dist, dt);
    sophiaPlanTick(her, dist, agency);
    sophiaWillTick(dist, dt, agency);
    sophiaHeartTick(dist, dt, agency);
    sophiaTimingTick(dist, heSitsOnLog() && sheSitsOnLog(), dt);

    // She stays where she sits until he gets up: then she does too.
    if (g.state.has("done:sophia_talk") && !g.sitting && !g.state.has("stood:" + m_sophiaFile) &&
        g.audio.mixer()->speaking().empty()) {
        g.state.flags.insert("stood:" + m_sophiaFile);
        gameSave();
    }
    // The first talk changes everything between them: a call still on its way
    // ("hey, over there") is out of date once he has answered it.
    if (const bool talked = g.state.has("done:sophia_talk"); talked != m.talked) {
        m.talked = talked;
        std::lock_guard<std::mutex> lk(m.mtx);
        ++m.gen;
        m.ready = false;
        m.pendingSay.clear();
        m.talkIn = 25.f;
    }

    // an answer of her own arrived
    bool arrived = false;
    std::string say, action, wav, feel;
    SophiaMind::ThinkMode mode = SophiaMind::ThinkMode::None;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        if (m.ready) {
            m.ready = false;
            arrived = true;
            say = m.say;
            action = m.action;
            wav = m.wav;
            feel = m.feel;
            mode = m.thinkMode;
            m.thinkMode = SophiaMind::ThinkMode::None;
        }
    }
    // a reaction never becomes an order or a monologue
    if (arrived && mode == SophiaMind::ThinkMode::React) {
        if (!say.empty() && !g.inTalk()) // (they have begun to talk meanwhile)
            sophiaUtter(say, wav, feel);
        for (const vf::game::SophReactionDef& r : g.data.sophiaReactions)
            if (say.empty() && r.id == g.sophiaReactId)
                sophiaReactWritten(r, !g.inTalk());
        g.sophiaReactId.clear();
    } else if (arrived && !g.inTalk()) {
        // the same sentence twice is worse than silence
        if (!say.empty() && std::find(m.said.begin(), m.said.end(), say) != m.said.end())
            say.clear();
        // rooting herself to the spot is only ever done when asked
        if (action == "stay" || g.sitting) // seated with him, she stays put
            action = "none";
        const bool keeping = m.order == "stay" || m.order == "follow"; // his standing wish
        // in love, what she asks of him in words she also does
        if (action == "none" && g.state.has("love:inlove") && !sophiaSore())
            if (const std::string asks = vf::game::sophiaInvites(say); !asks.empty())
                action = asks;
        if (action != "none")
            sophiaOrder(action);
        if (!say.empty()) {
            for (vf::game::SophFact& f : g.state.sophiaMemory)
                if (!m.bringsUp.empty() && f.text == m.bringsUp) {
                    ++f.told;
                    m.recallIn = kRecallAgain;
                }
            m.bringsUp.clear();
            // far off and only talking: she comes to him first
            if (dist > 3.8f && g.state.has("done:sophia_talk") && !keeping &&
                (action == "none" || action == "come")) {
                sophiaOrder("come");
                m.pendingSay = say;
                m.pendingWav = wav;
                m.pendingFeel = feel;
                m.pendingAge = 0.f;
            } else
                sophiaUtter(say, wav, feel);
        }
    }
    if (!m.pendingSay.empty()) {
        m.pendingAge += dt;
        if (dist < 3.8f || m.pendingAge > 30.f) {
            sophiaUtter(m.pendingSay, m.pendingWav, m.pendingFeel);
            m.pendingSay.clear();
        }
    }

    // Once, when she loves him and the fire is burning at dusk, she leans in
    // herself (game.json sophia.kissInitiation): the action is the same kiss
    // the chat orders, and the flag keeps it to one moment.
    if (g.data.sophiaKiss.enabled && !g.state.has("kiss:initiated") && !sophiaSore() &&
        m.order == "none" && !g.staging && !g.inTalk() &&
        dist <= g.data.sophiaKiss.near &&
        (!g.data.sophiaKiss.dusk || g.state.isDusk(g.data.clock))) {
        bool ready = true;
        for (const std::string& n : g.data.sophiaKiss.needs)
            ready = ready && g.state.has(n);
        if (ready) {
            g.state.flags.insert("kiss:initiated");
            if (!g.data.sophiaKiss.message.empty())
                gameMessage(g.data.sophiaKiss.message);
            if (!g.data.sophiaKiss.voice.empty() &&
                !g.audio.mixer()->queued("voice:" + g.data.sophiaKiss.voice)) {
                g.audio.mixer()->hush();
                gameSpeak(g.data.sophiaKiss.voice);
            }
            sophiaOrder(g.data.sophiaKiss.action);
            spdlog::info("game: sophia leans in for a kiss of her own accord");
        }
    }

    // he has been gone a while: she comes to find him, then speaks
    if (own && g.state.has("done:sophia_talk") && !g.inTalk() && !g.sitting &&
        m.order == "none" && dist > g.data.sophiaTalkNear && dist < 3.f * g.data.sophiaTalkNear &&
        !g.player.inWater) {
        m.away += dt;
        if (m.away > g.data.sophiaTalkMax) {
            m.away = 0.f;
            m.talkIn = 2.f;
            spdlog::info("game: sophia goes looking for him");
            sophiaOrder("come");
        }
    } else
        m.away = 0.f;

    // Event-driven remarks: she reacts to him coming back, and to sitting
    // together at dusk, using the LLM when it is available (authored
    // fallback otherwise). Cooldowns live in sophiaReact.
    if (own && g.state.has("done:sophia_talk") && !g.inTalk() && !g.staging &&
        m.order == "none" && dist < 3.0f && g.mind.away > 8.f) {
        if (sophiaMaySpeak())
            sophiaReact("reunion");
        g.mind.away = 0.f;
    }
    if (g.sitting && g.state.isDusk(g.data.clock) && !g.staging && !g.inTalk() &&
        m.order == "none" && g.state.has("done:sophia_talk")) {
        // (once, not her written words over and over until it may come again)
        for (const vf::game::SophReactionDef& r : g.data.sophiaReactions) {
            const auto was = g.sophiaReactCooldown.find(r.id);
            if (r.id != "dusk_together" ||
                (was != g.sophiaReactCooldown.end() && g.time - was->second < r.cooldown) ||
                !std::all_of(r.needs.begin(), r.needs.end(), [&](const std::string& n) { return g.state.has(n); }))
                continue;
            sophiaReact(r.id);
            g.sophiaReactCooldown[r.id] = g.time;
        }
    }

    // Side by side by the fire, nothing said for a while: she leans on him.
    m.leansIn = std::max(0.f, m.leansIn - dt);
    m.together = !g.inTalk() && !g.staging && m.order == "none" && heSitsOnLog() && sheSitsOnLog()
                     ? m.together + dt : 0.f;
    if (std::exchange(m.leanNext, false) || (own && m.leansIn <= 0.f && m.together > g.data.sophiaLeans.after))
        sophiaLeansOn();

    // Needs that issue orders. With nothing on hand and something plainly to
    // do, she takes the work up herself — scored in C++ from the live state
    // (vf::game::scoreSophiaActions, deterministic), announced with the
    // action's own `why` line. Never over his standing wish (her order must
    // be "none" to get here at all), never while they are talking or close.
    static const bool trSelf = std::getenv("VF_TRACE_SELFORDER") != nullptr;
    if (trSelf && int(m.idle) != int(m.idle - dt)) // once a second
        spdlog::info("selforder gate: agency {} idle {:.1f} order {} idleG30 {} "
                     "chat {} sit {} stage {} ready {} talk {} tired {:.2f}",
                     agency, m.idle, m.order, m.idle > 30.f, g.inTalk(), g.sitting,
                     g.staging, g.worldReady, g.state.has("done:sophia_talk"),
                     g.state.her.tired);
    // (the one bottle, empty in her hand, does not wait: she fills it and brings it to him)
    const bool due = m.idle > 30.f && m.selfOrderIn <= 0.f;
    if (agency && (due || (m.idle > 4.f && vf::game::sophiaFillsBottle(g.data, g.state))) && m.order == "none" &&
        !g.inTalk() && !sophiaLying() && !g.staging && !g.reloadPending &&
        // she stays with a companion: her fire seat, or near him while he sits.
        // (The opening on the sand also seats him — meeting him once is enough.)
        !g.sophiaFireSit && !(g.sitting && dist < 4.5f) &&
        g.worldReady && g.state.has("done:sophia_talk") && g.state.her.tired < 0.9f) {
        const vf::game::SophNeedInput ni = sophiaNeeds();
        auto scores = vf::game::scoreSophiaActions(g.data, g.state, ni);
        // what he wanted of her the other day, and she did not: now she feels like it
        const std::string wanted = g.state.sophiaLater.action;
        if (due && dist < kSuggests && vf::game::takesUpAgain(g.data, g.state, ni))
            scores.insert(scores.begin(), { wanted, 1.f });
        if (const char* tr = std::getenv("VF_TRACE_SELFORDER")) { // temporary diagnosis
            std::string ss;
            for (const auto& [id, v] : scores)
                ss += " " + id + "=" + std::to_string(v).substr(0, 5);
            spdlog::info("selforder trace: idle {:.1f} wood {} need {} clock {:.1f} scores:{}",
                         m.idle, g.state.wood, g.data.chop.need, ni.clockHour,
                         ss.empty() ? " NONE" : ss);
        }
        if (!scores.empty() && scores.front().second >= 0.5f) {
            if (const vf::game::SophActionDef* a = actionDef(g.data, scores.front().first);
                a && (due || a->water) && !(isJob(a) && g.sophiaBrings())) { // delivery comes first
                sophiaOrder(a->id);
                if (a->id == wanted && !a->asked.empty())
                    sophiaMeans(a->asked);
                else if (!a->why.empty())
                    sophiaMeans(a->why[size_t(m.seed >> 3) % a->why.size()]);
                m.selfOrderIn = 90.f;
                m.idle = 0.f;
                m.seed = m.seed * 1664525u + 1013904223u;
                spdlog::info("game: sophia takes up '{}' of her own accord (score {:.2f})",
                             a->id, scores.front().second);
            }
        }
    }

    // the urge to say something
    if (!own || g.data.sophiaChat.system.empty())
        return;
    // side by side - on the sand or at the fire - there is more to say
    const bool together =
        dist < 4.f && (g.sitting || (g.data.fire.enabled && g.state.fireBurns() &&
                                     glm::distance(her, g.data.fire.pos) < 3.5f));
    const float chatty = sophiaChatty();
    if (together)
        m.talkIn = std::min(m.talkIn, vf::game::chattyPause(g.data.sophiaSeatedMax, chatty));
    // he has sat down with her by the fire: she begins, before long
    const bool bySide = together && g.sitting && sophiaSeated();
    if (bySide && !m.bySide)
        m.talkIn = std::min(m.talkIn, vf::game::chattyPause(4.f, chatty));
    m.bySide = bySide;
    // (waiting, sitting or walking with him is no reason to fall silent)
    const bool busyNow = m.order != "none" && m.order != "stay" && m.order != "follow" && !sophiaSeated();
    // out of earshot for talk, but not for a call
    // in want or in despair she does not wait long, cross with him or not
    const bool needsHim = g.state.has("done:sophia_talk") &&
                          (g.state.has("sophia:desperate") || g.state.her.water < kHerNeed ||
                           g.state.her.fed < kHerNeed || g.state.her.warmth < kHerNeed);
    if (needsHim)
        m.callIn = std::min(m.callIn, kNeedCallSeconds);
    if (const vf::game::GameData::Call& call = g.data.sophiaCall;
        call.far > 0.f && dist > call.near && dist < call.far && !busyNow && !g.inTalk() && !sophiaLying() &&
        (needsHim || !sophiaCool()) && !g.herTurn() && m.pendingSay.empty() && !g.sophiaBrings() &&
        g.audio.mixer()->speaking().empty()) {
        m.callIn -= dt;
        if (m.callIn <= 0.f) {
            m.seed = m.seed * 1664525u + 1013904223u;
            m.callIn = call.min + (call.max - call.min) * (float(m.seed >> 8) / 16777216.f);
            m.calling = g.data.callWords(g.state.playerName, m.seed >> 12, needsHim);
            spdlog::info("game: sophia calls him from {:.0f} m away", dist);
            sophiaUtter(m.calling, "");
            return;
        }
    }
    if (g.inTalk() || sophiaLying() || dist > g.data.sophiaTalkNear || busyNow ||
        !m.pendingSay.empty() || g.sophiaBrings() ||
        !g.audio.mixer()->speaking().empty())
        return;
    if (m.hush > 0.f)
        return; // (side by side, and it is good like this)
    m.talkIn -= dt;
    if (m.talkIn > 0.f)
        return;
    if (!sophiaMaySpeak()) { // she has said enough for now
        m.talkIn = 3.f;
        return;
    }
    if (sophiaFallsSilent())
        return;
    m.seed = m.seed * 1664525u + 1013904223u;
    const float lo = together ? g.data.sophiaSeatedMin : g.data.sophiaTalkMin;
    const float hi = together ? g.data.sophiaSeatedMax : g.data.sophiaTalkMax;
    m.talkIn = vf::game::chattyPause(lo + (hi - lo) * (float(m.seed >> 8) / 16777216.f), chatty);
    // once a tier of the love holds, its own list of thoughts replaces the
    // plain one (game.json sophia.initiative.tiers.<tier>.moods [.seated.moods])
    const char* tier = g.state.has("love:inlove") ? "inlove"
                     : g.state.has("love:close")  ? "close"
                     : g.state.has("love:warm")   ? "warm"
                                                   : "";
    const auto moodsFor = [&](const std::map<std::string, std::vector<std::string>>& tiered,
                              const std::vector<std::string>& base)
        -> const std::vector<std::string>& {
        if (const auto it = tiered.find(tier); it != tiered.end() && !it->second.empty())
            return it->second;
        return base;
    };
    const std::vector<std::string>& moods =
        together && !g.data.sophiaSeatedMoods.empty()
            ? moodsFor(g.data.sophiaSeatedTierMoods, g.data.sophiaSeatedMoods)
            : moodsFor(g.data.sophiaTierMoods, g.data.sophiaMoods);
    std::string system = sophiaKnows();
    if (!g.chatLog.empty())
        system += "\nWhat you two said last:\n" + sophiaRecentChatText();
    system += sophiaChattyWords();
    system += " You are " + std::to_string(int(dist)) + " metres from him.";
    if (gameLies())
        system += " He is lying on his towel beside yours on the beach.";
    else if (g.sitting)
        system += " He is sitting by the fire.";
    if (!g.state.has("done:sophia_talk"))
        system += " You are hurt, desperate and confused about what happened in the night, sitting on the beach, and he has not spoken with you yet: "
                  "call him over in a few words. Use action none.";
    else
        system += " He has not said anything. Decide for yourself what is on your mind: a "
                  "worry, a question, a memory, something you want to do together, or a job "
                  "that is needed (start it with its action). You want to be in contact "
                  "with him. Say \"\" if it is better to stay quiet.";
    // now and then what he still owes her, what was promised or what they have been
    // through is on her mind: seldom, or it would only tire him
    m.bringsUp.clear();
    if (const std::string plan = sophiaTellsPlan(); !plan.empty())
        system += plan;
    else if (const int back = vf::game::factToBringUp(g.state.sophiaMemory, m.seed >> 16, g.state.hoursLived());
        back >= 0 && (sophiaMindsFire() || !vf::game::aboutFire(g.data, g.state.sophiaMemory[size_t(back)].text)) &&
        m.recallIn <= 0.f && (m.seed >> 12) % 2 == 0 && !sophiaCool()) {
        const vf::game::SophFact& f = g.state.sophiaMemory[size_t(back)];
        m.bringsUp = f.text;
        const std::string on = " On your mind this time, from an earlier day: " + f.text;
        if (f.kind == "broken")
            system += on + " He never did it, and that disappoints you. Tell him so, calmly and in few words.";
        else if (f.kind == "together")
            system += on + " You felt " + f.feel + ". Tell him what it meant to you, in your own words.";
        else if (vf::game::hisPromise(f))
            system += on + (f.told > 0 ? " You have reminded him once already and begin to doubt that he will do it. Ask him straight out."
                                       : " He has not done it yet. Remind him of it.");
        else
            system += on + " Come back to it with him.";
    } else if (const vf::game::SophTasteDef* taste = vf::game::tasteToTell(g.data.sophiaWill, g.state, m.seed >> 18);
               taste && (m.seed >> 9) % 5 == 0 && g.state.has("done:sophia_talk") && !sophiaSore()) {
        g.state.flags.insert("told:taste:" + taste->id);
        system += " On your mind this time, an opinion of yours: " +
                  (!taste->until.empty() && g.state.has(taste->until) ? taste->then : taste->text) +
                  " Say it in your own words, and ask him how he sees it.";
    } else if (g.state.has("done:sophia_talk") && !moods.empty())
        system += " On your mind this time: " + moods[(m.seed >> 4) % moods.size()] + ".";
    if (together)
        system += std::string(" You two are sitting side by side and have time: talk, start no work, "
                              "stay where you are (action none") +
                  (g.state.has("love:inlove") && !sophiaSore() ? ", or kiss or hug if you feel like it)." : ").");
    if (!m.said.empty()) {
        system += " Do not repeat what you already said:";
        for (const std::string& s : m.said)
            system += " \"" + s + "\"";
    }
    if (m.hushed)
        system += " " + g.data.sophiaTiming.silenceYou;
    if (m.ownVoice.ignored >= kNoAnswer)
        system += " " + g.data.sophiaTiming.ignored;
    system += sophiaBrokeOffWords();
    system += sophiaBodyWords(true);
    if (g.state.night && !fireNear)
        system += " You feel uneasy in the dark and want company.";
    if (!m.lastEvent.empty() && m.lastEventAge < 45.f)
        system += " Just now: " + m.lastEvent + ".";
    system += sophiaMindPrompt(false, false);
    sophiaThink(system, "(Nobody has spoken. It is your move.)", "own");
}

// A new or a loaded game: whatever she was doing or about to say belongs to
// the old one.
void App::sophiaMindReset()
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        ++m.gen;
        ++m.memoryGen;
        ++m.embedGen;
        m.embedIn = 0.f;
        m.factEmbeddings.clear();
        m.topicEmbedding.clear();
        m.senseVecs.clear();
        m.saidBefore.clear();
        m.topicText.clear();
        m.ready = m.memoryReady = false;
    }
    m.order = "none";
    m.phase = Phase::Idle;
    m.dressStage = -1;
    m.dressT = m.dressHeld = 0.f;
    m.intoSea = false;
    m.diveAsks = 0.f;
    m.towelUp = false;
    m.sunAt = -1.f;
    m.sunGoal = 0.f;
    m.cuddle = {};
    // A new/loaded game cancels any staged close scene and its input lock.
    g.staging = false;
    g.stagingKind = vf::game::StageKind::Kiss;
    g.stagingBehaviour = -1;
    g.stagingLayerFile.clear();
    g.stagingT = 0.f;
    g.armHold = g.armHers = g.lapNext = g.straddleHold = false;
    g.lap = g.leansFor = g.straddle = g.straddleFor = 0.f;
    g.heldKiss = g.heldLap = g.heldStraddle = -1.f;
    g.straddleSunGoal = 0.f;
    g.shot = {};
    g.lieAt = -1.f; // (and he is on his feet)
    sophiaBeachCleared(); // a game saved during her swim: she is dressed, nothing lies about
    g.state.flags.erase("beach:his_towel");
    g.towelsSpread = false;
    g.state.flags.erase("sophia:bikini");
    m.working = false;
    m.holds.clear(); // (a tool she had is in its place again)
    m.holdsHis = m.warned = false;
    m.logsLeft = m.split = 0;
    m.warnedAt = -1e9f;
    m.attention = m.wave = 0.f;
    m.talkIn = 25.f;
    m.callIn = 20.f;
    m.calling.clear();
    m.said.clear();
    m.pendingSay.clear();
    m.refused.clear();
    m.givesIn.clear();
    m.first.clear();
    m.firstDoing.clear();
    m.mishap.clear();
    m.quarrelFor = m.hush = m.slipAgo = 0.f;
    m.hushed = false;
    m.ownVoice = {};
    m.leftAt = -1e9f;
    m.talked = false;
    sophiaForgetWay();
    m.byHim = glm::vec3(1e9f);
    m.pathBlocked = false;
    m.navDriving = false;
    m.navWantWalk = false;
    m.navOnRoute = false;
    m.tour = -1;
    m.tourIn = 0.f;
    m.swimAt = -1.f;
    m.swimLie = 0.f;
    m.diveStage = SophiaMind::DiveStage::Off;
    m.swim.clear();
    m.dryIn = 0.f;
    g.sophiaPendingLine.clear();
    g.sophiaPendingMsg.clear();
    g.sophiaPendingItem.clear();
    g.sophiaPendingWood = 0;
    g.sophiaPendingWater = false;
    g.sophiaPendingStones = 0;
    g.sophiaPendingMilk = false;
    g.milking = {};
    g.young.clear();
    sophiaTalkReset();
    g.chatLog.clear();
    m.loadedUnread = g.state.sophiaUnread; // the loaded save's undigested lines (sophiaKnows)
    m.lastEvent.clear();
    m.lastEventAge = 1e9f;
    m.chatSeen = m.reading = 0;
    m.memoryIn = 0.f;
    m.bringsUp.clear();
    m.recallIn = 60.f;
    m.notice = {};
    m.placeBoth.clear();
    m.careIn = m.tellIn = m.showFor = 0.f;
    m.careAgain.clear();
    m.showIn = 12.f;
    m.careThen.clear();
    m.toldWithout.clear();
    m.askedAgo = 1e9f;
    m.asksBottle = false;
    m.restored = false;
    m.bag.clip = -1.f;
    m.bag.down = m.bag.found = m.bag.near = false;
    m.bag.look = m.bag.said = 0;
    m.bag.lookFor = -1.f;
    m.bag.wait = m.bag.fade = 0.f;
    m.bag.world = -1;
    m.episodes.clear();
    m.idle = 0.f;
    m.selfOrderIn = 0.f;
    m.again.clear();
    m.lookAt = glm::vec2(1e9f);
    m.lookAtFresh = 0.f;
    m.comeArrived = false;
    // Edge latches start from the world as loaded: a save resumed at night or
    // with a burning fire must not fire a spurious first-tick reaction. The
    // topic stats are deliberately NOT cleared here - gameSwitchSlot assigns
    // the loaded state before this reset runs, and a new game already has a
    // fresh GameState.
    m.sawFireBurns = g.state.fireBurns();
    m.sawNight = g.state.night ||
                 (g.data.clock.enabled && g.state.clock >= g.data.clock.nightAt - 0.5f);
    m.sawWet = g.player.inWater;
}

void App::sophiaMindStop()
{
    SophiaMind& m = m_game.mind;
    m.quit = true;
    if (m.thread.joinable())
        m.thread.join();
    if (m.memoryThread.joinable())
        m.memoryThread.join();
    if (m.embedThread.joinable())
        m.embedThread.join(); // its request times out on its own (8 s)
}

} // namespace app
} // namespace vf
