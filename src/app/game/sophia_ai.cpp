// Sophia's dialogue steering: a small decision model (Clef-Flash via
// llama-swap's /v1/systemone) picks which of her available topics to offer
// from the live game state. Authored lines only - the model routes, it
// never writes dialogue. Async single-flight with a cached result; any
// failure (or VF_SOPHIA_AI=0, or a scripted run) falls back to the
// deterministic prompt order. See [[concepts/sophia-arc-plan]] Track C.
#include "app/app.hpp"

#include "ai/ollama_client.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace vf {
namespace app {
namespace {

std::string fnvHex(const std::string& s)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
    return buf;
}

std::string extractChoice(const std::string& json)
{
    // Anchor on the KEY ("choice":"..."), not the bare word - the response
    // also carries "type":"choice", which a naive search matches first and
    // returns the literal string "choice".
    const size_t k = json.find("\"choice\":\"");
    if (k == std::string::npos)
        return {};
    const size_t q1 = k + 10;
    const size_t q2 = json.find('"', q1);
    if (q2 == std::string::npos)
        return {};
    return json.substr(q1, q2 - q1);
}

} // namespace

std::string App::sophiaSteerState(bool forChoice)
{
    GameRuntime& g = m_game;
    auto band = [](float v) {
        return v > 0.6f ? "fine" : v > 0.25f ? "low" : "desperate";
    };
    std::string s = "Sophia is with the player on a desert island. ";
    if (!g.state.has("done:sophia_talk"))
        s += "She is injured, desperate and confused about what happened in the night. ";
    if (!g.state.playerName.empty())
        s += "The player's name is " + g.state.playerName +
             ". She calls him by it now and then, as people do, not in every sentence. ";
    const int mins = int(std::lround(g.state.clock * 60.f)) % (24 * 60);
    char timeBuf[16];
    std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", mins / 60, mins % 60);
    s += std::string("Time of day ") + timeBuf + ". ";
    s += "Player thirst " + std::string(band(g.state.thirst)) + ", hunger " +
         band(g.state.hunger) + ". ";
    s += !g.state.has("item:bottle") && g.data.rain.enabled ? "He has no bottle. "
        : std::string("There is one bottle for the two of them. ") + (g.state.bottleHers() ? "She has it now, " : "He has it now, ") +
              (g.state.bottleFull ? "full. " : "empty. ");
    if (g.data.rain.enabled)
        s += (g.state.rainLeft(g.data) > 0 ? g.data.rain.holds
              : g.state.waterThere(g.data) ? g.data.rain.well : g.data.rain.dry) + " ";
    if (g.state.fireBurns()) {
        const bool low = g.data.fire.enabled && g.data.fire.burnMinutes > 0.f &&
                         g.state.fireLeft < 0.5f * 60.f * g.data.fire.burnMinutes;
        s += low ? "The fire is burning low. " : "The fire is burning. ";
    } else
        s += "The fire is out. ";
    s += "He carries " + std::to_string(g.state.wood) + " logs. ";
    s += "Inventory:";
    for (const std::string& id : g.state.inventory)
        s += " " + id;
    s += ". ";
    if (forChoice) {
        s += "Story so far:";
        for (const char* f : { "done:sophia_talk", "done:sophia_plan", "done:sophia_water",
                               "done:sophia_keeper", "done:sophia_lamp", "done:cooked",
                               "done:radio", "done:windmill", "done:generator" })
            if (g.state.has(f))
                s += " " + std::string(f);
        s += ". ";
    }
    if (const vf::game::SophBagDef& bag = g.data.sophiaBag; bag.enabled)
        s += (g.state.has(bag.flag) ? bag.with : bag.without) + " ";
    if (const auto t = g.data.sophiaBody.states.find("tired"); g.herBed >= 0.f && t != g.data.sophiaBody.states.end())
        s += t->second.inBed + " ";
    s += g.state.has("love:inlove")   ? "She is in love with him."
         : g.state.has("love:close") ? "She is close to him."
         : g.state.has("love:warm")  ? "She is warming to him."
                                     : "They know each other only slightly: he was to teach her to dive.";
    if (forChoice && !g.state.sophiaMemory.empty())
        s += " She remembers: " + vf::game::factsInWords(g.state.sophiaMemory);
    const SophiaMind& m = g.mind;
    if (m.order == "none")
        s += " She has no current order.";
    else {
        const vf::game::SophActionDef* a = nullptr;
        for (const vf::game::SophActionDef& d : g.data.sophiaActions)
            if (d.id == m.order)
                a = &d;
        const char* ph = m.phase == SophiaMind::Phase::Asking       ? "coming to him for the tool he has"
                         : m.phase == SophiaMind::Phase::Fetching   ? (a && a->trips > 0 ? "gathering stones from the heap" : "fetching logs from the pile")
                         : m.phase == SophiaMind::Phase::Going      ? "walking there"
                         : m.phase == SophiaMind::Phase::Working
                             ? ((a && a->gotoSpot) ? "waiting there" : "working")
                         : m.phase == SophiaMind::Phase::Returning   ? "coming back"
                                                                    : "idle";
        s += " She is on the order '" + m.order + "' (" + ph + ").";
    }
    if (m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size()) &&
        m_sophiaMicro < int(m_microOccluders.size())) {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
        const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
        const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
        const float apart =
            glm::length(glm::vec2(g.player.pos.x - her.x, g.player.pos.z - her.z));
        const float dy = std::abs((b.pivot.y + b.renderOffset().y) - g.player.pos.y);
        char buf[96];
        std::snprintf(buf, sizeof(buf), " She is %.1f m from him", apart);
        s += buf;
        if (dy > 1.0f)
            s += " and on another level";
        s += ".";
        if (sophiaSunning())
            s += " She lies on her towel on the beach in her bikini" + sophiaSunWords() + ".";
        else if (g.towelsSpread && g.state.has("beach:towel"))
            s += " He has spread their two towels side by side on the beach, one for her and one for himself.";
        if (g.sophiaFireSit || sheSitsOnLog())
            s += heSitsOnLog() ? " She is sitting on the log by the fire beside him."
                               : " She is sitting on the log by the fire.";
    }
    if (!m.lastEvent.empty() && m.lastEventAge < 60.f)
        s += " A moment ago: " + m.lastEvent + ".";
    s += sophiaBodyWords(false);
    if (g.state.night && !g.state.fireBurns())
        s += " She is uneasy in the dark.";
    // What he is doing, as she sees it: the same body, the same view.
    if (m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size()) &&
        m_sophiaMicro < int(m_microOccluders.size())) {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
        const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
        const glm::vec3 her = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
        const float apart = glm::length(g.player.pos - her);
        const float speed = glm::length(glm::vec2(g.player.vel.x, g.player.vel.z));
        s += " He is ";
        if (g.staging)
            s += g.armHold && g.sitting && g.lap > 0.5f
                     ? "sitting by the fire; she lies on the log with her head on his lap, his hand on her shoulder, and is happy there"
                 : g.armHold && g.sitting ? "sitting by the fire with his arm round her; she leans on his shoulder and likes it there"
                                        : "close with her, in the moment";
        else if (gameLies())
            s += sophiaCuddles() ? "lying on his towel with his arm round her; her head is on his shoulder and her arm across his chest"
                                 : "lying on his own towel on the beach, close beside hers";
        else if (g.sitting)
            s += (g.sophiaFireSit || (sheSitsOnLog() && heSitsOnLog())) ? "sitting close with her by the fire"
                                 : "sitting by the fire, apart from her";
        else if (g.player.inWater)
            s += "in the water";
        else if (g.running || speed > 4.f)
            s += "moving quickly";
        else if (speed > 0.6f)
            s += "walking about";
        else
            s += "standing still";
        const glm::vec3 toHer = her + glm::vec3(0.f, 1.4f, 0.f) - m_camera.pos;
        if (apart < 12.f && glm::length(toHer) > 0.1f &&
            glm::dot(m_camera.forward(), glm::normalize(toHer)) > 0.96f)
            s += ", looking at her";
        s += ". ";
        // Where she is: the nearest place she knows, how far she has wandered
        // from the spot she woke at, and which way he is.
        float placeDist = 0.f;
        const std::string place =
            vf::game::sophiaNearestPlace(g.data, glm::vec2(her.x, her.z), placeDist);
        if (!place.empty())
            s += " She is near the " + place + " (" +
                 std::to_string(int(placeDist + 0.5f)) + " m away). ";
        const glm::vec2 fromHome(b.offset.x - b.homeOffset.x, b.offset.z - b.homeOffset.z);
        const float homeDist = glm::length(fromHome);
        if (homeDist > 2.f)
            s += " She is " + std::to_string(int(homeDist + 0.5f)) +
                 " m from the spot she woke at. ";
        const char* nearBand = apart < 6.f ? "close by" : apart < 20.f ? "a few metres off"
                                                                       : "far off";
        const std::string compass =
            vf::game::sophiaCompass(glm::vec2(her.x, her.z),
                                    glm::vec2(g.player.pos.x, g.player.pos.z));
        if (compass == "right beside")
            s += " He is right beside her. ";
        else
            s += " He is to the " + compass + ", " + nearBand + ". ";
    }
    return s;
}

std::string App::sophiaSteerChoice()
{
    GameRuntime& g = m_game;
    static const bool forced = getenv("VF_SOPHIA_AI_FORCE") != nullptr;
    if ((g.scripted && !forced) || g.data.sophiaTopics.empty())
        return {};
    std::lock_guard<std::mutex> lk(g.sophiaSteerMtx);
    // The worker stashed a chosen topic: count it as offered here, on the
    // main thread, so the stats map is never touched from the worker.
    if (!g.sophiaSteerPendingOffer.empty()) {
        g.state.sophiaTopics[g.sophiaSteerPendingOffer].first++;
        g.sophiaSteerPendingOffer.clear();
    }
    return g.sophiaSteerAge < 60.f ? g.sophiaSteerId : std::string();
}

void App::sophiaSteerKick()
{
    GameRuntime& g = m_game;
    // Scripted runs stay deterministic unless a test forces steering on.
    static const bool forced = getenv("VF_SOPHIA_AI_FORCE") != nullptr;
    if ((g.scripted && !forced) || g.data.sophiaTopics.empty())
        return;
    if (const char* e = getenv("VF_SOPHIA_AI"))
        if (e[0] == '0')
            return;
    const std::string model = g.settings.decisionModel;
    if (model.empty())
        return;
    const std::string state = sophiaSteerState(true);
    const std::string hash = fnvHex(state);
    {
        std::lock_guard<std::mutex> lk(g.sophiaSteerMtx);
        if (g.sophiaSteerBusy || (g.sophiaSteerFailed && g.sophiaSteerAge < 300.f))
            return;
        if (hash == g.sophiaSteerHash && g.sophiaSteerAge < 30.f)
            return;
        g.sophiaSteerBusy = true;
        g.sophiaSteerHash = hash;
    }
    if (g.sophiaSteerThread.joinable())
        g.sophiaSteerThread.join();
    // the chat's own server (its address without the "/v1"), unless the environment says other
    const char* env = getenv("VF_CLEF_URL");
    std::string url = env && *env ? env : g.settings.llmUrl;
    while (!url.empty() && url.back() == '/')
        url.pop_back();
    if (url.ends_with("/v1"))
        url.resize(url.size() - 3);
    const char* key = getenv("VF_CLEF_KEY");
    const std::string bearer = key && *key ? key : vf::ai::llmKey(g.settings.llmKey);
    const std::string server = url + "\n" + model + "\n" + bearer;
    if (!g.sophiaClient || g.sophiaSteerServer != server) {
        // (a model not yet loaded takes some seconds; nobody waits on this thread)
        g.sophiaClient = std::make_shared<vf::ai::OllamaClient>(url, model, 15000);
        g.sophiaClient->setBearer(bearer);
        g.sophiaSteerServer = server;
    }
    vf::ai::OllamaClient* client = g.sophiaClient.get();
    std::string body = "{\"model\":\"" + vf::ai::escapeJsonString(model) + "\",\"state\":\"" + vf::ai::escapeJsonString(state) +
                       "\",\"questions\":{\"topic\":{\"type\":\"choice\","
                       "\"instructions\":\"Which topic should Sophia bring up with "
                       "the player right now?\",\"criteria\":{";
    // Cold topics - offered often, never taken up - leave the choice list.
    // If every topic has gone cold, the slate is wiped and they are all back.
    const auto cold = [&](const std::string& id) {
        const auto it = g.state.sophiaTopics.find(id);
        return it != g.state.sophiaTopics.end() && it->second.first >= 3 &&
               it->second.second == 0;
    };
    std::vector<const vf::game::SophTopicDef*> live;
    for (const vf::game::SophTopicDef& t : g.data.sophiaTopics)
        if (!cold(t.id))
            live.push_back(&t);
    if (live.empty()) {
        // Every topic has gone cold: wipe the stats for a genuinely fresh
        // slate, otherwise the list would flip between "all cold" and "all
        // back" on every round without anything changing.
        g.state.sophiaTopics.clear();
        for (const vf::game::SophTopicDef& t : g.data.sophiaTopics)
            live.push_back(&t);
    }
    bool first = true;
    for (const vf::game::SophTopicDef* tp : live) {
        if (!first)
            body += ",";
        first = false;
        std::string when = tp->when;
        if (const auto it = g.state.sophiaTopics.find(tp->id);
            it != g.state.sophiaTopics.end() && it->second.first > 0)
            when += " (you have brought it up " + std::to_string(it->second.first) +
                    " time" + (it->second.first > 1 ? "s" : "") +
                    (it->second.second > 0 ? ", he answered gladly" : ", he never took it up") +
                    ")";
        body += "\"" + vf::ai::escapeJsonString(tp->id) + "\":\"" +
                vf::ai::escapeJsonString(when) + "\"";
    }
    body += "}}}}";
    g.sophiaSteerThread = std::thread([this, client, body]() {
        std::string out, err;
        const bool ok = client->postJson("/v1/systemone", body, out, err);
        std::string choice = ok ? extractChoice(out) : std::string();
        if (!choice.empty()) {
            bool known = false;
            for (const vf::game::SophTopicDef& t : m_game.data.sophiaTopics)
                if (t.id == choice)
                    known = true;
            if (!known)
                choice.clear();
        }
        GameRuntime& gg = m_game;
        std::lock_guard<std::mutex> lk(gg.sophiaSteerMtx);
        if (ok && !choice.empty()) {
            gg.sophiaSteerId = choice;
            // The topic stats live on the main thread: the worker only stashes
            // the chosen id under the mutex (a map write here would race
            // gameSave()/sophiaMindReset on the main thread).
            gg.sophiaSteerPendingOffer = choice;
            spdlog::info("game: sophia steering -> {}", choice);
        } else if (!err.empty()) {
            spdlog::warn("game: sophia steering unavailable ({}) - deterministic fallback",
                         err);
        }
        gg.sophiaSteerFailed = !ok;
        gg.sophiaSteerBusy = false;
        gg.sophiaSteerAge = 0.f;
    });
}

} // namespace app
} // namespace vf
