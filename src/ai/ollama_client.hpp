#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <functional>

namespace vf::ai {

struct ChatMessage {
    std::string role; // system/user/assistant/tool
    std::string content;
};

struct ToolCall {
    std::string id;
    std::string name;
    std::string argumentsJson; // raw JSON object string
    // parsed convenience for our create_* tools:
    std::string primitive; // box/cylinder/ellipsoid/stamp inferred
};

struct ChatResult {
    bool ok = false;
    std::string content;
    std::string thinking;
    std::vector<ToolCall> toolCalls;
    std::string rawResponse;
    std::string error;
};

// Gets each new piece of an answer, and "" at least every 200 ms while there is
// none; false stops the request.
using OnText = std::function<bool(std::string_view)>;

// Minimal Ollama /api/chat client using POSIX sockets, no extra deps.
// Supports both non-streaming and streaming (callback per chunk).
class OllamaClient {
public:
    OllamaClient(std::string baseUrl = "http://127.0.0.1:11434",
                 std::string model = "gemma4:12b",
                 int timeoutMs = 120000);

    void setBaseUrl(std::string u) {
        while (!u.empty() && u.back()=='/') u.pop_back();
        if (u.size()>=3 && u.compare(u.size()-3,3,"/v1")==0){ u.erase(u.size()-3); m_chatPath="/v1/chat/completions"; } else if(m_chatPath=="/v1/chat/completions") m_chatPath="/api/chat";
        m_baseUrl = std::move(u);
    }
    void setModel(std::string m) { m_model = std::move(m); }
    // Reasoning effort for chat requests: "", "auto" (send nothing), "off",
    // "low", "medium" or "high".
    void setReasoningEffort(std::string effort) { m_reasoningEffort = std::move(effort); }
    const std::string& reasoningEffort() const { return m_reasoningEffort; }
    // A server of the game's own (voice, embeddings): this address whatever VF_LLM_URL says.
    static OllamaClient at(const std::string& url, const std::string& model, int timeoutMs)
    {
        OllamaClient c(url, model, timeoutMs);
        c.m_baseUrl = url;
        c.m_model = model;
        return c;
    }
    const std::string& model() const { return m_model; }
    const std::string& baseUrl() const { return m_baseUrl; }

    // Blocking request. Messages should NOT include system prompt; pass separately.
    ChatResult chat(const std::vector<ChatMessage>& history,
                    const std::string& systemPrompt,
                    bool enableTools = true) const;

    // Streaming: calls onToken(content/thinking/toolDelta) repeatedly.
    // Returns final ChatResult as well.
    ChatResult chatStreaming(const std::vector<ChatMessage>& history,
                             const std::string& systemPrompt,
                             bool enableTools,
                             std::function<void(const std::string& token, bool isThinking)> onToken) const;

    // The answer as it is being written. A server that does not stream, or has no
    // /v1/chat/completions, gives it in one piece. Stopped by `onText`: not ok,
    // error "stopped".
    ChatResult chatStream(const std::vector<ChatMessage>& history, const std::string& systemPrompt,
                          const OnText& onText) const;

    // Quick health check: GET /api/tags or POST /api/show
    bool ping(std::string* outError = nullptr) const;
    // Model ids from GET /v1/models (OpenAI-compatible) or /api/tags (Ollama).
    std::vector<std::string> listModels(std::string* outError = nullptr) const;

    // Raw JSON requests (e.g. llama-swap's /v1/systemone decision endpoint,
    // /v1/models status, /api/models/unload).
    void setBearer(std::string t) { m_bearer = std::move(t); }
    bool postJson(const std::string& path, const std::string& body,
                  std::string& outResponseBody, std::string& outError) const
    {
        return httpPost(path, body, outResponseBody, outError);
    }
    bool getJson(const std::string& path, std::string& outResponseBody,
                 std::string& outError) const
    {
        return httpGet(path, outResponseBody, outError);
    }

private:
    std::string m_baseUrl;
    std::string m_model;
    std::string m_bearer; // Authorization: Bearer <token> when set (llama-swap)
    std::string m_reasoningEffort; // see setReasoningEffort
    int m_timeoutMs;
    // endpoint that last worked ("/api/chat" for Ollama,
    // "/v1/chat/completions" for llama.cpp / OpenAI-compatible servers);
    // auto-detected from the URL and sticky across calls
    mutable std::string m_chatPath = "/api/chat";

    std::string buildChatBody(const std::vector<ChatMessage>& history,
                              const std::string& systemPrompt,
                              bool enableTools,
                              bool stream) const;
    ChatResult parseChatResponse(const std::string& body) const;
    std::string openAiBody(const std::vector<ChatMessage>& history, const std::string& systemPrompt,
                           bool enableTools, bool stream) const;
    // low-level HTTP
    int sendPost(const std::string& path, const std::string& body, std::string& outError) const;
    bool httpPost(const std::string& path, const std::string& body,
                  std::string& outResponseBody, std::string& outError,
                  int* outStatus = nullptr) const;
    bool httpGet(const std::string& path, std::string& outBody, std::string& outError) const;
};

// Helpers for ChatUi
std::string escapeJsonString(const std::string& s);
// The JSON string that begins at the quote `pos`; false on garbage. `pos` moves past it.
bool readJsonStringAt(const std::string& json, size_t& pos, std::string& out);
std::string buildToolDefsJson(); // returns JSON array string for our 4 tools
bool parseToolCallsFromResponse(const std::string& json, std::vector<ToolCall>& out, std::string& outContent, std::string& outThinking);
}
