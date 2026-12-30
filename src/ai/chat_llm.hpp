#pragma once
// One completion round for a chat surface: provider "opencode" goes through
// the local OpenCode service's RAW generate endpoint (no session/agent/tools
// — the prompt is entirely the caller's, the KonfliktCoach pattern), every
// other provider value goes through the OpenAI-compatible endpoint at `url`
// (llama.cpp/llama-swap/Ollama). Split out of game_chat.cpp so the choices
// (provider, target, wire format) stay reusable and independently testable.
#include "ai/ollama_client.hpp"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace vf::ai {

// Which model answers (Options -> Chat). VF_LLM_URL / _MODEL / _KEY /
// _THINKING win. `thinking` is the reasoning level: "", "auto" (server
// default), "off", "low", "medium" or "high".
struct LlmChoice {
    std::string provider, model, url, key, thinking;
};

// The API key to send: VF_LLM_KEY, else the chosen one, else the local setup's own.
std::string llmKey(const std::string& chosen);

// What the server at `choice.url` offers; none: `err` says why.
std::vector<std::string> listModels(const LlmChoice& choice, std::string* err);

struct ChatLlmResult {
    bool ok = false;
    std::string content;
    std::string error; // human-readable when !ok ("stale" when aborted)
};

// history: (speaker, text) pairs as the UI shows them ("You"/"Sophia").
// onText gets the answer as it is written (OpenCode: in one piece); false stops
// it (error "stopped").
// `closing` ends the prompt for OpenCode, which takes the whole talk as one text.
ChatLlmResult chatStream(const LlmChoice& choice, const std::vector<std::pair<std::string, std::string>>& history,
                         const std::string& system, const OnText& onText,
                         const std::string& closing = "Sophia (reply in character only, plain text, no tool calls):");

// What the voice server (tools/live_tts_server.py) is asked for a line. `sound`
// is spoken before it ("[chuckle]"): only for a voice that knows such marks.
std::string ttsRequest(const std::string& text, const std::string& voice, float exaggeration, float cfgWeight,
                       const std::string& sound);

} // namespace vf::ai
