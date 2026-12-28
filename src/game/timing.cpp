#include "game/timing.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace vf::game {
namespace {

constexpr int kFewWords = 3;   // "Hello.", "Yes, please.": no need to think
constexpr int kManyWords = 25; // so much wants to be taken in
constexpr int kPressed = 3;    // things he has not taken up, from which on she waits longest

float in(glm::vec2 span, float roll) { return span.x + (span.y - span.x) * std::clamp(roll, 0.f, 1.f); }

std::vector<std::string> wordsOf(const std::string& s)
{
    std::vector<std::string> out;
    std::string word;
    for (size_t i = 0; i <= s.size(); ++i) {
        const unsigned char c = i < s.size() ? static_cast<unsigned char>(s[i]) : ' ';
        if (std::isalnum(c) || c >= 0x80 || (c == '\'' && !word.empty())) {
            word += char(std::tolower(c));
            continue;
        }
        while (!word.empty() && word.back() == '\'')
            word.pop_back();
        if (!word.empty())
            out.push_back(std::exchange(word, {}));
    }
    return out;
}

bool any(const std::vector<std::string>& words, const std::vector<std::string>& of)
{
    return std::any_of(words.begin(), words.end(),
                       [&](const std::string& w) { return std::find(of.begin(), of.end(), w) != of.end(); });
}

} // namespace

float thinkPause(const SophTimingDef& t, const std::string& his, float roll)
{
    const std::vector<std::string> words = wordsOf(his);
    if (!t.enabled || words.empty())
        return 0.f;
    if (any(words, t.deepWords) || int(words.size()) > kManyWords)
        return in(t.deep, roll);
    return in(int(words.size()) <= kFewWords ? t.brief : t.plain, roll);
}

float hesitates(const SophTimingDef& t, const std::string& sentence, const std::string& feel, float roll)
{
    static const std::vector<std::string> self { "i", "i'm", "i've", "i'd", "i'll", "me", "my", "mine", "myself" };
    const std::vector<std::string> words = wordsOf(sentence);
    if (!t.enabled || !any(words, self))
        return 0.f;
    const bool felt = std::find(t.personalFeels.begin(), t.personalFeels.end(), feel) != t.personalFeels.end();
    return felt || any(words, t.personal) ? in(t.hesitate, roll) : 0.f;
}

float breath(const SophTimingDef& t, float roll) { return t.enabled ? in(t.between, roll) : 0.f; }

float silence(const SophTimingDef& t, const GameState& state, float chatty, float roll, float length)
{
    const bool may = t.enabled && chatty > 0.2f && !state.has("sophia:desperate") &&
                     std::all_of(t.silenceNeeds.begin(), t.silenceNeeds.end(),
                                 [&](const std::string& f) { return state.has(f); });
    return may && roll < t.silenceChance ? in(t.silence, length) : 0.f;
}

const SophSlipDef* slipNow(const SophTimingDef& t, const GameState& state, float since, float roll, float which)
{
    if (!t.enabled || since < 60.f * t.slipMinutes || roll >= t.slipChance || state.has("sophia:desperate") ||
        state.quarrel.stage != SophQuarrel::None)
        return nullptr;
    std::vector<const SophSlipDef*> now;
    for (const SophSlipDef& s : t.slips)
        if (s.from.empty() || state.has(s.from))
            now.push_back(&s);
    return now.empty() ? nullptr : now[std::min(size_t(which * float(now.size())), now.size() - 1)];
}

void ownVoiceTick(const SophTimingDef& t, OwnVoice& v, bool seated, float dt)
{
    const float most = float(t.ownMost);
    if (v.left < 0.f)
        v.left = most;
    const float every = (seated ? t.ownSeated : t.ownSeconds) * (1.f + float(std::min(v.ignored, kPressed)));
    v.left = std::min(most, v.left + dt / std::max(every, 1.f));
}

bool ownVoiceMay(const SophTimingDef& t, const OwnVoice& v) { return !t.enabled || v.left < 0.f || v.left >= 1.f; }

void ownVoiceSpoke(const SophTimingDef& t, OwnVoice& v)
{
    v.left = std::max(0.f, (v.left < 0.f ? float(t.ownMost) : v.left) - 1.f);
    ++v.ignored;
}

void ownVoiceHeard(const SophTimingDef& t, OwnVoice& v)
{
    v.ignored = 0;
    if (v.left >= 0.f)
        v.left = std::min(float(t.ownMost), v.left + 1.f);
}

} // namespace vf::game
