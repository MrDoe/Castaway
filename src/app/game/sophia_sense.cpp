// Vectors for what is said: her memories and his words by their meaning
// (game/memory, game/sense). They come from the chat endpoint's embedding model, or,
// where nobody answers there, from a llama.cpp server the game starts for itself on
// the graphics card and ends with itself.
//
// Env: VF_EMBED_PORT, VF_EMBED_FILE (the .gguf), VF_LLAMA_SERVER (the program).
#include "app/app.hpp"

#include "ai/chat_llm.hpp"
#include "game/sense.hpp"
#include "game/sophia_intent.hpp"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <sys/wait.h>
#include <unistd.h>

namespace vf {
namespace app {
namespace {

constexpr float kEmbedAgain = 30.f; // s until it is asked again, when it gave no answer
constexpr size_t kAtOnce = 32;      // texts in one request
constexpr int kPatience = 8000;     // ms for an answer,
constexpr int kNoTime = 300;        // and while she is speaking

// An embeddings response -> one vector per "embedding" array, in order.
std::vector<std::vector<float>> parseEmbeddings(const std::string& json)
{
    std::vector<std::vector<float>> out;
    size_t at = 0;
    while ((at = json.find("\"embedding\"", at)) != std::string::npos) {
        at = json.find('[', at);
        if (at == std::string::npos)
            break;
        std::vector<float> v;
        const char* p = json.c_str() + at + 1;
        char* end = nullptr;
        while (*p && *p != ']') {
            const float f = std::strtof(p, &end);
            if (end == p)
                break;
            v.push_back(f);
            p = end;
            while (*p == ',' || *p == ' ' || *p == '\n' || *p == '\t' || *p == '\r')
                ++p;
        }
        if (v.empty())
            break;
        out.push_back(std::move(v));
        at = size_t(p - json.c_str()) + 1;
    }
    return out;
}

std::string envText(const char* name, const std::string& otherwise)
{
    const char* v = std::getenv(name);
    return v && *v ? v : otherwise;
}

std::string ownUrl() { return "http://127.0.0.1:" + envText("VF_EMBED_PORT", "8797"); }

bool healthy(const std::string& url)
{
    std::string body, err;
    return vf::ai::OllamaClient::at(url, "", 1000).getJson("/health", body, err);
}

std::string modelFile(const std::string& id)
{
    if (const std::string f = envText("VF_EMBED_FILE", ""); !f.empty())
        return f;
    const std::string home = envText("HOME", "");
    std::vector<std::string> files;
    for (const char* dir : { "/.local/share/castaway/models", "/models", "/.cache/llama.cpp" }) {
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(home + dir, ec))
            files.push_back(e.path().string());
    }
    return vf::game::embedFile(id, files);
}

bool ask(const std::string& url, const std::string& key, const std::string& model, const std::vector<std::string>& texts,
         std::vector<std::vector<float>>& out, std::string& err, int patience)
{
    out.clear();
    vf::ai::OllamaClient client = url == ownUrl() ? vf::ai::OllamaClient::at(url, model, patience)
                                                  : vf::ai::OllamaClient(url, model, patience);
    client.setBearer(key);
    for (size_t from = 0; from < texts.size(); from += kAtOnce) {
        const size_t to = std::min(from + kAtOnce, texts.size());
        std::string body = "{\"model\":\"" + vf::ai::escapeJsonString(model) + "\",\"input\":[";
        for (size_t i = from; i < to; ++i)
            body += std::string(i > from ? "," : "") + "\"" + vf::ai::escapeJsonString(texts[i]) + "\"";
        std::string resp;
        if (!client.postJson("/v1/embeddings", body + "]}", resp, err))
            return false;
        for (std::vector<float>& v : parseEmbeddings(resp))
            out.push_back(std::move(v));
        if (out.size() != to) {
            err = "unexpected answer";
            return false;
        }
    }
    return true;
}

} // namespace

EmbedSource App::embedSource() const
{
    const vf::game::Settings& s = m_game.settings;
    EmbedSource from;
    from.url = s.llmProvider == "opencode" ? envText("VF_LLM_URL", "http://127.0.0.1:8080/v1")
                                           : (s.llmUrl.empty() ? "http://127.0.0.1:8080/v1" : s.llmUrl);
    from.model = s.embedModel;
    from.key = vf::ai::llmKey(s.llmKey);
    from.mayStart = gameMayChat();
    return from;
}

// On a worker thread. The server of its own is asked first, once there is one.
bool App::embedTexts(const EmbedSource& from, const std::vector<std::string>& texts, std::vector<std::vector<float>>& out,
                     std::string& err, bool now)
{
    const int patience = now ? kNoTime : kPatience;
    EmbedServer& own = m_game.embedServer;
    std::lock_guard<std::mutex> one(own.mtx);
    if (own.up && ask(ownUrl(), "", from.model, texts, out, err, patience))
        return true;
    if (ask(from.url, from.key, from.model, texts, out, err, patience))
        return true;
    if (now || !from.mayStart || own.over || own.pid > 0 || own.failed)
        return false;
    const std::string file = modelFile(from.model), program = envText("VF_LLAMA_SERVER", "llama-server");
    own.failed = true; // (one try)
    if (!healthy(ownUrl())) { // (an earlier game may have left one)
        if (file.empty()) {
            err += "; no file of this model found to start llama.cpp with";
            return false;
        }
        const std::string port = envText("VF_EMBED_PORT", "8797");
        const std::string log = (std::filesystem::temp_directory_path() / "vf-embed-server.log").string();
        // (it takes as much of the graphics card as is free and leaves the rest to the game)
        const char* const args[] = { program.c_str(), "-m", file.c_str(), "--embeddings", "--pooling", "last", "-c", "2048",
                                     "-ub", "2048", "-np", "1", "--host", "127.0.0.1", "--port", port.c_str(), nullptr };
        const pid_t pid = ::fork();
        if (pid < 0)
            return false;
        if (pid == 0) {
            const int fd = ::open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd >= 0) {
                ::dup2(fd, 1);
                ::dup2(fd, 2);
            }
            for (int k = 3; k < 1024; ++k) // nothing of the game's is its
                ::close(k);
            ::execvp(program.c_str(), const_cast<char* const*>(args));
            ::_exit(127);
        }
        own.pid = pid;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!healthy(ownUrl())) {
            int status = 0;
            if (::waitpid(pid, &status, WNOHANG) == pid) {
                own.pid = -1;
                err += "; llama.cpp did not start, see " + log;
                return false;
            }
            if (own.over || std::chrono::steady_clock::now() > until)
                return false; // (ended by embedStop)
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        spdlog::info("game: llama.cpp serves {} on port {}", file, port);
    }
    own.up = true;
    own.failed = false;
    return ask(ownUrl(), "", from.model, texts, out, err, patience);
}

void App::embedStop()
{
    EmbedServer& own = m_game.embedServer;
    own.over = true;
    std::lock_guard<std::mutex> one(own.mtx);
    if (own.pid > 0) {
        ::kill(own.pid, SIGTERM);
        int status = 0;
        ::waitpid(own.pid, &status, 0);
    }
    own.pid = -1;
    own.up = own.failed = false;
}

// Beside the talk: the vectors of her facts and of the newest of his lines, so that
// sophiaKnows can show only the memories that fit, and once those of the examples his
// requests are understood by. Without an answer the cache stays short (all her
// memories go into the prompt, and only the word lists know a request); it is asked
// again after kEmbedAgain (this runs every frame).
void App::sophiaEmbedTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (!g.settings.memoryEmbeddings || g.data.sophiaChat.system.empty())
        return;
    std::string topic;
    for (size_t i = g.chatLog.size(); i-- > 0 && topic.empty();)
        if (g.chatLog[i].first == "You")
            topic = g.chatLog[i].second;
    for (size_t i = m.loadedUnread.size(); topic.empty() && i-- > 0;)
        if (m.loadedUnread[i].first == "You")
            topic = m.loadedUnread[i].second;
    std::vector<std::string> keys, texts; // of the facts; and all that is asked for
    uint64_t gen = 0;
    size_t examples = 0;
    bool wantTopic = false;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        m.embedIn = std::max(0.f, m.embedIn - dt);
        if (m.embedBusy || m.embedIn > 0.f)
            return;
        gen = m.embedGen;
        for (const vf::game::SophFact& f : g.state.sophiaMemory) {
            const std::string key = f.kind + "|" + f.text;
            if (!m.factEmbeddings.count(key)) {
                keys.push_back(key);
                texts.push_back(f.text);
            }
        }
        if (m.senseVecs.empty() && gameMayChat())
            for (const vf::game::SenseExample& e : vf::game::senseExamples(g.data)) {
                texts.push_back(e.text);
                ++examples;
            }
        wantTopic = !topic.empty() && topic != m.topicText;
        if (texts.empty() && !wantTopic)
            return;
        m.embedBusy = true;
    }
    if (wantTopic)
        texts.push_back(topic);
    if (m.embedThread.joinable())
        m.embedThread.join(); // ended when embedBusy cleared
    m.embedThread = std::thread([this, gen, keys, texts, examples, topic, wantTopic, from = embedSource()]() {
        SophiaMind& mm = m_game.mind;
        std::string err;
        std::vector<std::vector<float>> vecs;
        const bool answered = embedTexts(from, texts, vecs, err);
        std::lock_guard<std::mutex> lk(mm.mtx);
        if (gen == mm.embedGen && !answered) {
            mm.embedIn = kEmbedAgain;
            spdlog::warn("game: no embeddings from {} ({}); all her memories go into the prompt", from.model, err);
        }
        if (gen == mm.embedGen && answered) {
            for (size_t i = 0; i < keys.size(); ++i)
                mm.factEmbeddings[keys[i]] = vecs[i];
            if (examples > 0) {
                mm.senseVecs.assign(vecs.begin() + long(keys.size()), vecs.begin() + long(keys.size() + examples));
                spdlog::info("game: {} example sentences known by their meaning", examples);
            }
            if (wantTopic) {
                mm.topicEmbedding = vecs.back();
                mm.topicText = topic;
            }
        }
        mm.embedBusy = false;
    });
}

// On the answer's worker, when no language model has answered: what he wants of her, by
// the meaning of his words.
std::string App::sophiaSense(const SophiaAsk& asked)
{
    if (!asked.embeds || asked.said.empty() || vf::game::forbidsAny(asked.said))
        return "none";
    std::vector<std::vector<float>> examples, his;
    {
        std::lock_guard<std::mutex> lk(m_game.mind.mtx);
        examples = m_game.mind.senseVecs;
    }
    std::string err;
    if (examples.size() != asked.examples.size() || !embedTexts(asked.embedFrom, { asked.said }, his, err)) {
        spdlog::info("game chat: the meaning of his words is not to be had ({})", err.empty() ? "the examples are not there yet" : err);
        return "none";
    }
    const std::string action = vf::game::senseTalk(asked.examples, examples, his.front())
                                   ? "talk"
                                   : vf::game::senseAsk(asked.examples, examples, his.front(),
                                                        [&](const std::string& a) { return asked.yeses.count(a) > 0; });
    spdlog::info("game chat: his words mean '{}'", action);
    return action;
}

// On a worker, before she says it: has she said as much of late, in these words or others?
// What she has not is remembered. Without an answer in kNoTime ms it is as if she had not.
bool App::sophiaSaidIt(const EmbedSource& from, const std::string& sentence)
{
    SophiaMind& m = m_game.mind;
    if (!vf::game::worthComparing(sentence))
        return false;
    uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lk(m.mtx);
        if (m.senseVecs.empty()) // (no model there yet: she does not wait for it)
            return false;
        gen = m.embedGen;
    }
    std::string err;
    std::vector<std::vector<float>> vecs;
    if (!embedTexts(from, { sentence }, vecs, err, true))
        return false;
    std::lock_guard<std::mutex> lk(m.mtx);
    if (gen != m.embedGen)
        return false;
    if (m.saidBefore.again(vecs.front())) {
        spdlog::info("game chat: she has said so before: {}", sentence);
        return true;
    }
    m.saidBefore.add(std::move(vecs.front()));
    return false;
}

} // namespace app
} // namespace vf
