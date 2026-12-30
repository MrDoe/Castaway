// Sophia's voice and the machines behind it: the local speech servers
// (tools/live_tts_server.py and its siblings), a sentence made into a
// recording, and the guard that keeps embedding models out of the graphics
// memory while the game runs. The conversation itself is game_chat.cpp.
//
// Env: VF_TTS_PYTHON/VF_TTS_SERVER/VF_TTS_PORT override the speech server,
// VF_EMBED_GUARD=0 the guard.
#include "app/app.hpp"

#include "ai/chat_llm.hpp"
#include "ai/ollama_client.hpp"
#include "game/talk.hpp"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace vf {
namespace app {
namespace {

std::string envOr(const char* name, const std::string& def)
{
    const char* e = std::getenv(name);
    return e && *e ? e : def;
}

int ttsPort()
{
    const char* e = std::getenv("VF_TTS_PORT");
    return e && *e ? std::atoi(e) : 18765;
}

// Per-provider TTS ports (chatterbox keeps the historical VF_TTS_PORT base).
int ttsPortFor(const std::string& provider)
{
    const int base = ttsPort();
    if (provider == "turbo")
        return base + 1;
    if (provider == "phonon")
        return base + 2;
    if (provider == "kokoro")
        return base + 3;
    return base;
}

std::string ttsProviderOr(const std::string& p)
{
    return (p == "turbo" || p == "phonon" || p == "kokoro") ? p : "chatterbox";
}

std::string g_ttsActiveProvider; // guarded by GameRuntime::ttsMtx via ensure/stop
// Synthesized voices are cached by provider|voice|text so repeated short
// replies ("All right.") do not pay the TTS round-trip again.
std::mutex g_ttsCacheMutex;
vf::game::VoiceStore g_ttsCache(32);

void deleteFiles(const std::vector<std::string>& files)
{
    std::error_code ignored;
    for (const std::string& f : files)
        std::filesystem::remove(f, ignored);
}

// The TTS server script, found from the working directory or beside the
// executable (../tools/... from build/), so launching from elsewhere works.
std::string ttsScriptPath(const std::string& rel)
{
    if (std::filesystem::exists(rel))
        return rel;
    char exe[4096];
    const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        const std::filesystem::path cand =
            std::filesystem::path(exe).parent_path().parent_path() / rel;
        if (std::filesystem::exists(cand))
            return cand.string();
    }
    return rel;
}

} // namespace

bool ensureTtsFor(GameRuntime& g, const std::string& providerIn,
                  const std::function<bool()>& stale)
{
    const std::string provider = ttsProviderOr(providerIn);
    std::lock_guard<std::mutex> one(g.ttsMtx);
    if (g.chatTtsPid > 0 && g_ttsActiveProvider != provider) {
        ::kill(g.chatTtsPid, SIGTERM);
        g.chatTtsPid = -1;
        g_ttsActiveProvider.clear();
    }
    if (g.chatTtsPid > 0)
        return true;
    if (g.ttsStop)
        return false;
    const std::string url =
        "http://127.0.0.1:" + std::to_string(ttsPortFor(provider));
    auto healthy = [&](int timeoutMs) {
        const vf::ai::OllamaClient probe = vf::ai::OllamaClient::at(url, "", timeoutMs);
        std::string out, err;
        return probe.postJson("/health", "{}", out, err);
    };
    // Adopt a server an earlier app run left behind instead of spawning a
    // second one that dies on the busy port (and leaks the first).
    if (healthy(2000)) {
        g_ttsActiveProvider = provider;
        spdlog::info("game: TTS server ({}) adopted on port {}", provider,
                     ttsPortFor(provider));
        return true;
    }
    const std::string home = envOr("HOME", "");
    std::string python, script, envPrefix;
    if (provider == "phonon") {
        python = envOr("VF_TTS_PYTHON", home + "/.venvs/phonon/bin/python");
        script = "tools/phonon_tts_server.py";
    } else if (provider == "kokoro") {
        python = envOr("VF_TTS_PYTHON", home + "/.venvs/kokoro/bin/python");
        script = "tools/kokoro_tts_server.py";
    } else {
        python = envOr("VF_TTS_PYTHON", home + "/.venvs/chatterbox/bin/python");
        script = envOr("VF_TTS_SERVER", "tools/live_tts_server.py");
        envPrefix = "LIVE_TTS_MODEL=" +
                    std::string(provider == "turbo" ? "turbo" : "standard") + " ";
    }
    script = ttsScriptPath(script);
    if (!std::filesystem::exists(python)) {
        spdlog::warn("game: TTS python not found: '{}' (provider {})",
                     python, provider);
        return false;
    }
    const std::filesystem::path pidFile =
        std::filesystem::temp_directory_path() / ("vf-live-tts-" + provider + ".pid");
    const std::filesystem::path logFile =
        std::filesystem::temp_directory_path() / ("vf-live-tts-" + provider + ".log");
    // Env assignments must come BEFORE nohup, or nohup tries to execute
    // them as the command name and the server never starts.
    const std::string cmd = envPrefix +
                            "LIVE_TTS_PORT=" + std::to_string(ttsPortFor(provider)) +
                            " nohup " + python + " " + script + " >" + logFile.string() +
                            " 2>&1 & echo $! > " + pidFile.string();
    if (std::system(cmd.c_str()) != 0)
        return false;
    std::ifstream pf(pidFile);
    int pid = -1;
    pf >> pid;
    g.chatTtsPid = pid;
    // Wait for the model load under an overall deadline (~45 s total), and
    // abort promptly when the conversation generation moved on (Close).
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(45);
    while (std::chrono::steady_clock::now() < deadline) {
        if (stale() || g.ttsStop)
            return false;
        if (::kill(pid, 0) != 0)
            break; // it has died: no use waiting
        if (healthy(1500)) {
            g_ttsActiveProvider = provider;
            spdlog::info("game: TTS server ({}) ready on port {}", provider,
                         ttsPortFor(provider));
            return true;
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    spdlog::warn("game: TTS server ({}) did not come up; see {}", provider,
                 logFile.string());
    return false;
}

static bool isEmbeddingId(const std::string& id)
{
    std::string low = id;
    for (char& c : low)
        c = char(std::tolower((unsigned char)c));
    return low.find("embed") != std::string::npos;
}

// (id, status) pairs from llama-swap's GET /v1/models; status is the
// `status.value` string ("loaded"/"unloaded"), empty when absent.
static std::vector<std::pair<std::string, std::string>> modelStatuses(
    const std::string& json)
{
    std::vector<std::pair<std::string, std::string>> out;
    auto readStr = [&](size_t quote, std::string& s) -> size_t {
        s.clear();
        for (size_t i = quote + 1; i < json.size(); ++i) {
            if (json[i] == '\\' && i + 1 < json.size()) {
                s += json[i + 1];
                ++i;
                continue;
            }
            if (json[i] == '"')
                return i + 1;
            s += json[i];
        }
        return std::string::npos;
    };
    auto valueAfter = [&](const std::string& key, size_t from,
                          size_t limit) -> std::string {
        size_t k = json.find("\"" + key + "\"", from);
        if (k == std::string::npos || k >= limit)
            return "";
        size_t c = json.find(':', k);
        if (c == std::string::npos)
            return "";
        size_t q = json.find('"', c);
        if (q == std::string::npos || q >= limit)
            return "";
        std::string s;
        readStr(q, s);
        return s;
    };
    size_t pos = 0;
    while (true) {
        size_t idp = json.find("\"id\"", pos);
        if (idp == std::string::npos)
            break;
        size_t colon = json.find(':', idp);
        if (colon == std::string::npos)
            break;
        size_t q = json.find('"', colon);
        if (q == std::string::npos)
            break;
        std::string id;
        size_t after = readStr(q, id);
        if (after == std::string::npos)
            break;
        size_t nextId = json.find("\"id\"", after);
        const size_t limit =
            nextId == std::string::npos ? json.size() : nextId;
        std::string status;
        size_t sp = json.find("\"status\"", after);
        if (sp != std::string::npos && sp < limit)
            status = valueAfter("value", sp, limit);
        if (!id.empty())
            out.emplace_back(id, status);
        pos = after;
    }
    return out;
}

App::~App()
{
    gameRestoreEmbeddingModels();
}

void App::gameUnloadEmbeddingModels()
{
    // The embedding group is persistent in llama-swap (never TTL-unloaded)
    // and holds VRAM the game wants for itself — early contention also
    // trips the auto-resolution downstep for the whole run. Unload every
    // embedding model, then guard them: a watchdog re-unloads any embedding
    // model other clients reload during play (llama-swap has no per-model
    // disable; the global /api/models/pause would reject the game's own
    // chat too). On exit the guard stops and the models that were loaded
    // at start are reloaded (gameRestoreEmbeddingModels). VF_EMBED_GUARD=0
    // keeps the one-shot unload without the watchdog.
    GameRuntime& g = m_game;
    std::string url = g.settings.llmUrl.empty()
                          ? "http://127.0.0.1:8080/v1"
                          : g.settings.llmUrl;
    std::string key = g.settings.llmKey;
    // Her memory embeddings (sophia_mind.cpp) embed beside the talk with
    // one model: unloading it here (and the watchdog below re-unloading
    // every reload) would fight that thread for the whole game, so the
    // configured model stays loaded while the feature is on.
    std::string keep = g.settings.memoryEmbeddings ? g.settings.embedModel : "";
    if (!g.settingsFile.empty()) {
        // g.settings is only fully applied once the engine is up (see
        // gameChatPreloadTts), so read a custom llmUrl from the file.
        vf::game::Settings s = g.settings;
        vf::game::loadSettings(g.settingsFile, s);
        if (!s.llmUrl.empty())
            url = s.llmUrl;
        key = s.llmKey;
        keep = s.memoryEmbeddings ? s.embedModel : "";
    }
    key = vf::ai::llmKey(key);
    vf::ai::OllamaClient client(url, "", 3000);
    client.setBearer(key);
    std::vector<std::string> ids, wasLoaded;
    std::string err, body;
    if (client.getJson("/v1/models", body, err)) {
        for (const auto& [id, status] : modelStatuses(body)) {
            if (!isEmbeddingId(id) || id == keep)
                continue;
            ids.push_back(id);
            if (status == "loaded")
                wasLoaded.push_back(id);
        }
    }
    if (ids.empty()) {
        for (const std::string& id : client.listModels(&err))
            if (isEmbeddingId(id) && id != keep)
                ids.push_back(id);
        if (ids.empty() && !err.empty())
            spdlog::warn("game: could not list models to unload embeddings: {}",
                         err);
    }
    g.embedModels = ids;
    g.embedWasLoaded = wasLoaded;
    g.embedSupervisorUrl = url;
    g.embedSupervisorKey = key;
    g.embedKeep = keep;
    for (const std::string& id : ids) {
        std::string out, werr;
        const std::string req =
            "{\"model\":\"" + vf::ai::escapeJsonString(id) + "\"}";
        if (client.postJson("/api/models/unload", req, out, werr))
            spdlog::info("game: unloaded embedding model '{}' for VRAM", id);
        else
            spdlog::warn("game: embedding unload '{}' failed: {}", id, werr);
    }
    if (ids.empty() || g.embedGuardThread.joinable())
        return;
    if (const char* noGuard = std::getenv("VF_EMBED_GUARD"))
        if (noGuard[0] == '0') {
            spdlog::info("game: embedding guard disabled (VF_EMBED_GUARD=0)");
            return;
        }
    g.embedGuardStop.store(false);
    g.embedGuardOn = true;
    g.embedGuardThread = std::thread([this] {
        GameRuntime& gr = m_game;
        vf::ai::OllamaClient c(gr.embedSupervisorUrl, "", 3000);
        c.setBearer(gr.embedSupervisorKey);
        while (!gr.embedGuardStop.load()) {
            for (int i = 0; i < 30 && !gr.embedGuardStop.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (gr.embedGuardStop.load())
                break;
            std::string b, e;
            if (!c.getJson("/v1/models", b, e))
                continue;
            for (const auto& [id, status] : modelStatuses(b)) {
                if (status != "loaded" || !isEmbeddingId(id) || id == gr.embedKeep)
                    continue;
                std::string out, werr;
                const std::string req = "{\"model\":\"" +
                                        vf::ai::escapeJsonString(id) + "\"}";
                if (c.postJson("/api/models/unload", req, out, werr))
                    spdlog::info("game: embedding model '{}' reloaded "
                                 "externally during play; unloaded again",
                                 id);
                else
                    spdlog::warn("game: embedding re-unload '{}' failed: {}",
                                 id, werr);
            }
        }
    });
    spdlog::info("game: embedding guard on ({} model(s)); {} restore on exit",
                 ids.size(), wasLoaded.size());
}

void App::gameRestoreEmbeddingModels()
{
    GameRuntime& g = m_game;
    if (!g.embedGuardOn && !g.embedGuardThread.joinable() &&
        g.embedWasLoaded.empty())
        return; // never started, or already restored
    g.embedGuardStop.store(true);
    if (g.embedGuardThread.joinable())
        g.embedGuardThread.join();
    g.embedGuardOn = false;
    if (g.embedWasLoaded.empty())
        return;
    vf::ai::OllamaClient client(g.embedSupervisorUrl, "", 60000);
    client.setBearer(g.embedSupervisorKey);
    for (const std::string& id : g.embedWasLoaded) {
        std::string out, err;
        const std::string req = "{\"model\":\"" +
                                vf::ai::escapeJsonString(id) +
                                "\",\"input\":\"warm\"}";
        if (client.postJson("/v1/embeddings", req, out, err))
            spdlog::info("game: restored embedding model '{}' on exit", id);
        else
            spdlog::warn("game: could not restore embedding model '{}': {}",
                         id, err);
    }
    g.embedWasLoaded.clear();
}

bool App::gameChatEnsureTtsServer(const std::function<bool()>& stale)
{
    std::string provider;
    {
        std::lock_guard<std::mutex> lk(m_game.voiceSettingsMtx);
        provider = m_game.settings.ttsProvider;
    }
    return ensureTtsFor(m_game, provider, stale);
}

void App::gameChatStopTtsServer()
{
    GameRuntime& g = m_game;
    std::lock_guard<std::mutex> one(g.ttsMtx); // a worker may just be starting it
    if (g.chatTtsPid > 0) {
        ::kill(g.chatTtsPid, SIGTERM);
        g.chatTtsPid = -1;
    }
    g_ttsActiveProvider.clear();
}

void App::sophiaForgetVoices()
{
    std::lock_guard<std::mutex> lk(g_ttsCacheMutex);
    deleteFiles(g_ttsCache.clear());
}

void App::gameChatPreloadTts()
{
    // Eager TTS load (game start / provider switch in Options): spawn the
    // selected provider's server on a detached thread so the first spoken
    // reply does not pay the model-load stall. Scripted runs skip it
    // unless the chat test hook is driving (determinism).
    if (std::getenv("VF_TEST_CHAT_REPLY"))
        return; // mocked chat: text only, no voice server
    if (m_game.scripted) {
        static const char* testChat = std::getenv("VF_TEST_CHAT");
        if (!testChat || !*testChat)
            return;
    }
    std::thread([this] {
        // Settings reach g.settings only once the engine is up (after
        // gameLoadAudio triggered this), so read the file directly.
        vf::game::Settings s = m_game.settings;
        vf::game::loadSettings(m_game.settingsFile, s);
        if (ensureTtsFor(m_game, s.ttsProvider, [] { return false; }))
            spdlog::info("game: TTS preload ready ({})", ttsProviderOr(s.ttsProvider));
    }).detach();
}

bool App::sophiaSynthesize(const std::string& text, const vf::game::SophFeelDef& feel, const std::string& tag,
                           std::string& wavPath, std::string& err,
                           const std::function<bool()>& stale)
{
    // Voice: the TTS provider+voice from Options -> Chat. A failed
    // provider falls back to standard Chatterbox with the Clio reference
    // (the reply text is already shown either way).
    std::string provider, voice;
    {
        std::lock_guard<std::mutex> lk(m_game.voiceSettingsMtx);
        provider = ttsProviderOr(m_game.settings.ttsProvider);
        voice = m_game.settings.ttsVoice.empty() ? "clio" : m_game.settings.ttsVoice;
    }
    const auto asked = [&](const std::string& prov, const std::string& vce) {
        // (only Turbo knows sounds like "[chuckle]": the others would read them out)
        return vf::ai::ttsRequest(text, vce, feel.voice, feel.pace, prov == "turbo" ? feel.sound : std::string());
    };
    const std::string cacheKey = provider + "|" + asked(provider, voice);
    {
        std::lock_guard<std::mutex> lk(g_ttsCacheMutex);
        const std::string made = g_ttsCache.find(cacheKey);
        if (!made.empty() && std::filesystem::exists(made)) {
            wavPath = made;
            return true;
        }
    }
    auto remember = [&]() {
        std::lock_guard<std::mutex> lk(g_ttsCacheMutex);
        deleteFiles(g_ttsCache.add(cacheKey, wavPath));
    };
    auto synthOnce = [&](const std::string& prov, const std::string& vce,
                         std::string& why) {
        if (!ensureTtsFor(m_game, prov, stale)) {
            why = "TTS server did not start";
            return false;
        }
        const vf::ai::OllamaClient tts = vf::ai::OllamaClient::at(
            "http://127.0.0.1:" + std::to_string(ttsPortFor(prov)), "", 60000);
        std::string wav, w2;
        if (!tts.postJson("/tts", asked(prov, vce), wav, w2) || wav.empty() || wav.front() == '{') {
            why = w2;
            return false;
        }
        const std::filesystem::path out =
            std::filesystem::temp_directory_path() /
            // (its own words in the name: a later line never lands in this file)
            ("vf_sophia_" + tag + "_" + std::to_string((long long)::getpid()) + "_" +
             std::to_string(std::hash<std::string> {}(cacheKey)) + ".wav");
        std::ofstream f(out, std::ios::binary);
        f.write(wav.data(), std::streamsize(wav.size()));
        if (!f) {
            why = "Could not stage her voice";
            return false;
        }
        wavPath = out.string();
        return true;
    };
    std::string why;
    if (synthOnce(provider, voice, why)) {
        remember();
        return true;
    }
    if (provider != "chatterbox" || voice != "clio") {
        std::string why2;
        if (synthOnce("chatterbox", "clio", why2)) {
            spdlog::info("game: TTS fallback to chatterbox/clio after {}: {}",
                         provider, why);
            remember();
            return true;
        }
        why = why2;
    }
    err = "Her voice faltered — but you can read her reply above." +
          (why.empty() ? std::string() : " (" + why + ")");
    return false;
}

} // namespace app
} // namespace vf
