// What passes between him and Sophia: how his words come across to her, the
// moments close together (asked for in the AI chat), and what he gives her.
#include "app/app.hpp"
#include "game/sophia_consent.hpp"

#include "ai/ollama_client.hpp"
#include "game/sophia_intent.hpp"
#include "game/sophia_knows.hpp"
#include "game/sophia_regard.hpp"

#include <algorithm>
#include <cstdlib>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {
namespace {

constexpr float kAskEvery = 20.f;  // s between two looks whether the chat is there
constexpr float kFireSide = 3.5f;  // m from the fire: they are both by it
constexpr float kGiveOver = 0.85f; // of a need: she wants no more
constexpr float kSoreChatty = 0.3f; // a quarrel is not talked out: she says no more than this mood would
constexpr float kBeside = 4.f;     // m from him: she is there with him

} // namespace

// Is the AI chat there? Until something says otherwise, yes.
bool App::sophiaChatOnline() const
{
    const GameRuntime& g = m_game;
    if (g.chatForced >= 0)
        return g.chatForced > 0;
    static const char* live = std::getenv("VF_LIVE_CHAT");
    static const bool testChat = std::getenv("VF_TEST_CHAT") != nullptr;
    if ((live && live[0] == '0') || g.data.sophiaChat.system.empty())
        return false;
    if (g.scripted && !testChat)
        return false;
    return g.chatMissed.load() < 2;
}

// Ask the chat's server now and then, off the main thread. Twice without an
// answer and her own written lines are offered again.
void App::sophiaOnlineTick(float dt)
{
    GameRuntime& g = m_game;
    if (g.scripted || g.data.sophiaChat.system.empty() || g.settings.llmProvider == "opencode")
        return;
    if ((g.chatAskIn -= dt) > 0.f || g.chatAsking.load())
        return;
    g.chatAskIn = kAskEvery;
    if (g.chatAskThread.joinable())
        g.chatAskThread.join();
    g.chatAsking = true;
    const std::string url = g.settings.llmUrl.empty() ? "http://127.0.0.1:8080/v1" : g.settings.llmUrl;
    g.chatAskThread = std::thread([this, url, key = vf::ai::llmKey(g.settings.llmKey)] {
        vf::ai::OllamaClient client(url, "", 1500);
        client.setBearer(key);
        std::string out, err;
        const bool there = client.getJson("/v1/models", out, err);
        const int before = m_game.chatMissed.load();
        m_game.chatMissed = there ? 0 : std::min(before + 1, 2);
        if (there != (before < 2) && (there || before + 1 >= 2))
            spdlog::info("game: the AI chat is {}", there ? "there" : "not there: her written lines are offered");
        m_game.chatAsking = false;
    });
}

// The states of the moment that her deeds may wait for (game.json needs).
void App::sophiaCloseTick()
{
    GameRuntime& g = m_game;
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size())
        return;
    const auto hold = [&](const char* flag, bool on) {
        if (on)
            g.state.flags.insert(flag);
        else
            g.state.flags.erase(flag);
    };
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const glm::vec3 her = b.toWorld(b.rig.center);
    const vf::game::FireDef& fire = g.data.fire;
    hold("together:fire", fire.enabled && g.state.fireBurns() &&
                              glm::distance(her, fire.pos) < kFireSide &&
                              glm::distance(g.player.pos, fire.pos) < kFireSide);
    // with him: near enough for her hand, and on the same floor
    const bool beside = g.state.has("done:sophia_talk") && !sophiaLying() && g.mind.dressStage < 0 &&
                        glm::distance(her, g.player.pos + glm::vec3(0.f, 0.9f, 0.f)) < kBeside;
    hold("sophia:beside", beside);
    hold("love:beside", beside && g.state.has("love:inlove"));
    hold("clock:dusk", g.data.clock.enabled && g.state.isDusk(g.data.clock));
    const vf::game::SophLeanDef& leans = g.data.sophiaLeans;
    hold("trust:high", g.state.has("love:inlove") || (!leans.measure.empty() &&
                           vf::game::regardLevel(g.data.sophiaChat.regard, g.state.regard, leans.measure) >= leans.at));
    const bool desperate = vf::game::sophiaState(g.data.sophiaBody, sophiaNeeds(), "desperate") > 0.f;
    hold("sophia:desperate", desperate);
    hold("sophia:asks_bottle", g.state.hasBottle() && g.mind.askedAgo < vf::game::kAskPatience);
    // After the wreck she takes his arms as they are; once over that first despair,
    // for good, it wants a heart.
    if (!desperate && g.state.has("done:sophia_talk"))
        g.state.flags.insert("sophia:calmed");
    hold("love:hug", g.state.has("love:warm") || !g.state.has("sophia:calmed"));
    // (held when she is in despair, and any time once she loves him)
    hold("love:embrace", desperate || g.state.has("love:inlove"));
    // (he has asked her: her yes stands in for the hearts, for a little while)
    for (const char* id : { "kiss", "hug" })
        hold((std::string("yes:") + id).c_str(), g.mind.consent == id && !sophiaSore() &&
                                           g.time - g.mind.consentAt < vf::game::kConsentSeconds);
}

float App::sophiaChatty() const
{
    const float mood = vf::game::regardChatty(m_game.data.sophiaChat.regard, m_game.state.regard, m_game.state.her.spirit);
    return sophiaSore() ? std::min(mood, kSoreChatty) : mood;
}

std::string App::sophiaChattyWords() const
{
    const vf::game::SophTalkDef& t = m_game.data.sophiaTalk;
    const float chatty = sophiaChatty();
    const std::string& s = chatty > 0.65f ? t.chatty : t.quiet;
    // (hurt or in despair, other words say how she is)
    return s.empty() || (chatty > 0.35f && chatty <= 0.65f) || sophiaSore() || m_game.state.has("sophia:desperate")
               ? std::string()
               : " " + s;
}

// A moment close with her: the camera and both bodies go over to it.
void App::gameStageStart(vf::game::StageKind kind, const std::string& layerFile, int behaviour)
{
    GameRuntime& g = m_game;
    // A kiss asked for while he lies flat on the beach towel is the straddle
    // scene, not the standing close-up. Both routes (E prompt and chat) meet here.
    const bool lyingFlat = gameLies() && g.lieAt >= vf::game::LieAt::kBack - 0.01f;
    const bool beachReady = lyingFlat && sophiaNear(3.f);
    if (kind == vf::game::StageKind::Kiss && behaviour == m_sophiaMicro && sophiaCuddleKiss())
        return; // (in his arm already)
    if (kind == vf::game::StageKind::Kiss && gameLies())
        kind = vf::game::StageKind::Straddle;
    if (kind == vf::game::StageKind::Straddle &&
        (!beachReady || !sophiaSunning() || g.mind.sunAt <= vf::game::LieAt::kSits ||
         !g.state.has("sophia:bikini") || behaviour != m_sophiaMicro)) {
        gameMessage("Not like this — get into the sun together first, with her bikini on.");
        return;
    }
    g.staging = true;
    g.stagingKind = kind;
    g.stagingLen = vf::game::stageSeconds(kind);
    g.armHold = kind == vf::game::StageKind::Arm;
    g.armHers = g.lapNext = false;
    g.lap = g.leansFor = 0.f;
    g.armLookYaw = g.armLookPitch = 0.f;
    g.stagingT = g.stagingLen;
    g.stagingFromPos = m_camera.pos;
    g.stagingFromYaw = m_camera.yaw;
    g.stagingFromPitch = m_camera.pitch;
    g.stagingLayerFile = layerFile;
    g.stagingBehaviour = behaviour;
    g.straddle = 0.f;
    g.straddleFor = 0.f;
    g.straddleHold = kind == vf::game::StageKind::Straddle;
    g.heldStraddle = -1.f;
    g.sexWanted = false;
    g.sexPhase = 0.f;
    g.sexTime = 0.f;
    g.heldSex = -1.f;
    g.sexNaked = false;
    g.shot = {};
    g.herArms = false; // (her own coming sets it, after this)
    if (kind == vf::game::StageKind::Straddle) {
        g.straddleSunGoal = g.mind.sunGoal;
        g.mind.sunGoal = 0.f; // freeze her towel cycle; the blend owns her pose
    }
    if (behaviour != m_sophiaMicro)
        return;
    if (kind == vf::game::StageKind::Hug) { // it is what she needed: comforted, not merry
        const bool low = g.state.has("sophia:desperate");
        g.state.her.spirit = std::max(g.state.her.spirit, 0.5f);
        sophiaNoteEvent(low ? "he held you in his arms when you were desperate, and it helped"
                            : "the two of you held each other");
        sophiaRegardNote(low ? "comfort" : "closeness", "(he held her)");
    } else if (kind == vf::game::StageKind::Kiss || kind == vf::game::StageKind::Straddle) {
        g.state.flags.insert("done:sophia_kiss");
        sophiaRegardNote("closeness", "(you kissed)");
        sophiaNoteEvent(kind == vf::game::StageKind::Straddle
                            ? "the two of you kissed on the beach towel"
                            : "the two of you kissed");
    } else if (kind == vf::game::StageKind::Arm) {
        sophiaNoteEvent("he put his arm around you by the fire");
    }
}

// Side by side on the log she leans on him, and his arm goes round her: nothing
// is asked, and she lets it be. False when they do not sit there.
bool App::sophiaLeansOn()
{
    GameRuntime& g = m_game;
    if (g.staging || !sheSitsOnLog() || !heSitsOnLog() || !g.data.sophiaLeans.enabled)
        return false;
    for (const std::string& n : g.data.sophiaLeans.needs)
        if (!g.state.has(n))
            return false;
    if (sophiaSore())
        return false;
    gameStageStart(vf::game::StageKind::Arm, m_sophiaFile, m_sophiaMicro);
    g.armHers = true;
    g.mind.leansIn = 60.f * g.data.sophiaLeans.againMinutes;
    g.mind.lastEvent = g.data.sophiaLeans.noticed;
    g.mind.lastEventAge = 0.f;
    spdlog::info("game: sophia leans on his shoulder");
    return true;
}

// In love, she lies down on the log with her head on his lap.
bool App::sophiaMayLie() const
{
    const std::vector<std::string>& needs = m_game.data.sophiaLeans.lapNeeds;
    return !needs.empty() && !sophiaSore() &&
           std::all_of(needs.begin(), needs.end(), [&](const std::string& n) { return m_game.state.has(n); });
}

// Asked for one, she does it here and now if he stands with her; else she comes.
bool App::sophiaStageNow(const vf::game::SophActionDef& action, float metres)
{
    GameRuntime& g = m_game;
    if (action.stage == "lap") { // from his shoulder on; if she does not lean on him yet, that comes first
        if (!sophiaMayLie() || (!(g.staging && g.armHold && g.sitting) && !sophiaLeansOn()))
            return g.staging;
        g.lapNext = true;
        spdlog::info("game: sophia lies down with her head on his lap");
        return true;
    }
    if (g.staging)
        return true;
    if (!sophiaNear(metres))
        return false;
    if (action.stage == "lean")
        return sophiaLeansOn();
    gameStageStart(vf::game::stageKindOf(action.stage), m_sophiaFile, m_sophiaMicro);
    spdlog::info("game: {} staging {} s via chat", action.stage, g.stagingLen);
    return true;
}

void App::sophiaRegardNote(const std::string& kind, const std::string& words)
{
    GameRuntime& g = m_game;
    const vf::game::SophRegardDef& def = g.data.sophiaChat.regard;
    if (!def.kind(kind))
        return;
    const float worth = vf::game::regardNote(def, g.state.regard, kind, words, g.state.clock);
    for (const vf::game::SophMomentDef& m : g.data.sophiaMoments)
        if (m.regard == kind && words.size() > 2) // (the words stand in brackets)
            sophiaMoment(m, words.substr(1, words.size() - 2));
    std::string all;
    for (const vf::game::SophMeasureDef& m : def.measures)
        all += " " + m.id + " " + std::to_string(int(vf::game::regardLevel(def, g.state.regard, m.id) + 0.5f)) + "%";
    spdlog::info("game: sophia's view: {} ({:+.1f}):{}", kind, worth, all);
    if (kind != g.data.sophiaWill.quarrel.made)
        sophiaQuarrelHears(kind, words);
}

// She answers him: what he said has come across to her as `verdict`.
void App::sophiaTalked(const std::string& his, const std::string& verdict, const std::string& feel)
{
    GameRuntime& g = m_game;
    const vf::game::SophRegardDef& def = g.data.sophiaChat.regard;
    const std::string kind = vf::game::regardKind(def, verdict, his, &g.state.flags);
    sophiaRegardNote(kind, his);
    sophiaLearns(his);
    float& spirit = g.state.her.spirit;
    if (const vf::game::SophRegardKind* k = def.kind(kind)) {
        const float worth = k->points.front();
        spirit = std::clamp(spirit + (worth < 0.f ? -0.15f : worth > 0.f ? 0.04f : 0.f), 0.f, 1.f);
        // taking up warmly what she has just raised keeps it off her cold list
        if (worth > 0.f && g.sophiaSteerAge < 60.f && !g.sophiaSteerId.empty())
            g.state.sophiaTopics[g.sophiaSteerId].second++;
        if (const auto hurts = k->moves.find(def.coolMeasure); hurts != k->moves.end() && hurts->second > 0.f)
            sophiaWitness("he was unkind to her", g.player.pos);
    }
    if (feel == "desperate")
        spirit = std::min(spirit, 0.2f);
    gameSave();
}

// The things worth telling that have come up now count as told.
void App::sophiaTopicsTold(const std::string& said, bool his)
{
    GameRuntime& g = m_game;
    std::vector<std::string> told; // (first all, then the flags: one topic opens the next)
    for (const vf::game::SophTopicDef& t : g.data.sophiaTopics)
        if (vf::game::topicOpen(g.data, g.state, t) && vf::game::topicTold(t, said, his))
            told.push_back(t.id);
    for (const std::string& id : told) {
        g.state.flags.insert("done:" + id);
        spdlog::info("game: talked about '{}'", id);
    }
    if (!told.empty())
        gameSave();
}

// Told to the model with every sentence of his: what she could bring up, and what
// she may be talked into.
std::string App::sophiaChatNotes() const
{
    const GameRuntime& g = m_game;
    std::string s = vf::game::topicNotes(g.data, g.state);
    const std::string& no = g.mind.refused;
    if (!no.empty() && g.time - g.mind.refusedAt < 180.f)
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.id == no)
                s += " A moment ago you said no when he asked you to do this: " + a.hint +
                     (!vf::game::sophiaPersuadable(a, g.state, vf::game::sophiaUnwilling(a, sophiaAsked()))
                          ? std::string(". A good reason would change your mind; that he only asks again does not.")
                          : ". If he coaxes you nicely or makes you laugh you may give in and do it (action " + a.id +
                                "); if he only pushes, stay with your no.");
    return s;
}

const vf::game::SophGiveDef* App::gameGiveDef(const std::string& id) const
{
    const vf::game::GameData& d = m_game.data;
    const vf::game::ItemDef* item = d.item(id);
    if (!item)
        return nullptr;
    for (const vf::game::SophGiveDef& v : d.sophiaGive)
        if ((v.item.empty() && v.ingredient.empty() && !v.meal) || (!v.item.empty() && v.item == id) ||
            (!v.ingredient.empty() && v.ingredient == item->ingredient) || (v.meal && item->meal))
            return &v;
    return nullptr;
}

// He holds something out to her.
void App::gameGive(const std::string& id)
{
    GameRuntime& g = m_game;
    const vf::game::ItemDef* item = g.data.item(id);
    if (!item || std::find(g.state.inventory.begin(), g.state.inventory.end(), id) == g.state.inventory.end())
        return;
    const vf::game::SophGiveDef* v = gameGiveDef(id);
    if (!v)
        return;
    if (id == "bottle") { // the one there is
        gameGiveBottle(*v);
        return;
    }
    const vf::game::SophiaBody& her = g.state.her;
    const float* level = v->eases == "hungry"    ? &her.fed
                         : v->eases == "thirsty" ? &her.water
                         : v->eases == "cold"    ? &her.warmth
                                                 : nullptr;
    const vf::game::FireDef& fire = g.data.fire;
    const bool atFire = fire.enabled && g.state.fireBurns() &&
                        glm::distance(g.player.pos, fire.pos) <= fire.radius + 1.2f;
    const bool ready = !item->meal || (item->cook ? atFire && g.state.canRoast(g.data) : g.state.can("pick"));
    if (!ready && !v->unready.empty()) {
        if (item->meal && item->cook && atFire && !fire.roast.missing.empty())
            gameMessage(fire.roast.missing); // (no stick to hold it with)
        sophiaUtter(v->unready, "");
        return;
    }
    if (level && *level > kGiveOver && !v->full.empty()) {
        sophiaUtter(v->full, "");
        return;
    }
    // a cob is grilled first; then she takes it off the stick (playerRoastTick)
    if (item->meal && item->cook && !fire.roast.cob.empty()) {
        if (g.roastT < 0.f && g.nutT < 0.f && !g.player.onTrunk && !g.player.inWater)
            gameHoldCob(id);
        return;
    }
    gameGiven(*v, id);
}

bool App::sophiaTakesBite(float dist)
{
    GameRuntime& g = m_game;
    if (dist > 2.6f || g.player.inWater || g.player.onTrunk)
        return false;
    const auto& states = g.data.sophiaBody.states;
    const auto hungry = states.find("hungry");
    for (const std::string& id : g.state.inventory) {
        const vf::game::ItemDef* item = g.data.item(id);
        const vf::game::SophGiveDef* v = item && item->bite > 0.f ? gameGiveDef(id) : nullptr;
        if (!v || v->eases != "hungry")
            continue;
        const std::string name = item->name, act = v->action;
        if (!g.state.giveAway(g.data, std::string(id)))
            return false;
        spdlog::info("game: sophia eats out of his pack: {}", name);
        g.state.her.fed = 1.f;
        if (hungry != states.end() && !hungry->second.his.empty())
            sophiaUtter(hungry->second.his, "");
        g.audio.play("pickup");
        sophiaDoesNow(act);
        gameSyncProps();
        gameSave();
        return true;
    }
    return false;
}

void App::gameGiven(const vf::game::SophGiveDef& given, const std::string& id)
{
    GameRuntime& g = m_game;
    const vf::game::SophGiveDef* v = &given;
    const vf::game::ItemDef* item = g.data.item(id);
    if (!item)
        return;
    vf::game::SophiaBody& her = g.state.her;
    float* level = v->eases == "hungry"    ? &her.fed
                   : v->eases == "thirsty" ? &her.water
                   : v->eases == "cold"    ? &her.warmth
                                           : nullptr;
    sophiaUtter(v->lines[size_t(g.gaveCount++) % v->lines.size()], "");
    if (!level && !v->takes)
        return; // nothing for her: he keeps it
    if (!v->keep && !g.state.giveAway(g.data, id))
        return;
    spdlog::info("game: gave sophia '{}'", id);
    if (level)
        *level = 1.f;
    her.spirit = std::min(1.f, her.spirit + 0.1f);
    if (!v->flag.empty())
        g.state.flags.insert(v->flag);
    sophiaNoteEvent("he gave you this: " + item->name);
    sophiaRegardNote("gift", "(" + item->name + ")");
    g.audio.play("pickup");
    // on her feet and free she has it there and then
    sophiaDoesNow(v->action);
    gameSyncProps();
    gameSave();
}

} // namespace app
} // namespace vf
