#pragma once
// What he means by it: his sentence beside examples of what she can be asked, by their
// embeddings. The pure half (no model, no network); src/app/game/sophia_sense.cpp has the rest.
#include <functional>
#include <string>
#include <vector>

namespace vf::game {

struct GameData;

struct SenseExample {
    std::string action; // what he wants of her; "" = he is only talking
    std::string text;
};
// Every action's `saidAs`, and sophia.chat.onlyTalk.
std::vector<SenseExample> senseExamples(const GameData& data);

// Measured with Qwen3-Embedding-0.6B on 65 sentences that are no examples: 29 of 43 requests
// understood, 1 mistaken, the rest left alone.
constexpr float kSenseScore = 0.35f;  // so near he must be to an example,
constexpr float kSenseMargin = 0.04f; // and so much nearer than to anything else
// The action his words ask for; "none" when they are near no example, or as near to
// something else. `can`: may she be asked this now? (An action she cannot do still
// counts as what he means: she then does nothing, not the next best thing.)
std::string senseAsk(const std::vector<SenseExample>& examples, const std::vector<std::vector<float>>& vecs,
                     const std::vector<float>& said, const std::function<bool(const std::string&)>& can);

// He is only talking, that is plain: a word of a list in it asks for nothing then.
constexpr float kTalkMargin = 0.1f;
bool senseTalk(const std::vector<SenseExample>& examples, const std::vector<std::vector<float>>& vecs,
               const std::vector<float>& said);

// "Don't milk the goat": the clause that holds the letter `at` of `text` (lower case)
// says that something is not to be done. "Why don't we swim?" does not.
bool forbids(const std::string& text, size_t at);
bool forbidsAny(const std::string& said); // any clause of it does

// What she has said of late, by its meaning: she does not say it again in other words.
// Measured with Qwen3-Embedding-0.6B (tools/sophia_sense/again.py): all 16 pairs that
// mean the same lie above the bound, and two of the 22 that do not ("the red ones", "the blue ones").
constexpr float kSaidAgain = 0.8f;
constexpr size_t kSaidKept = 16; // so many sentences back
class SaidBefore {
public:
    bool again(const std::vector<float>& now) const;
    void add(std::vector<float> now);
    void clear() { m_vecs.clear(); }

private:
    std::vector<std::vector<float>> m_vecs; // the oldest first
};
// Not a mere "Yes, I would.": those may come as often as they like.
bool worthComparing(const std::string& sentence);

// Of these files the one that holds the model `id` ("qwen3-embedding-0.6b-legacy":
// Qwen3-Embedding-0.6B-Q8_0.gguf); "" when none does.
std::string embedFile(const std::string& id, const std::vector<std::string>& files);

} // namespace vf::game
