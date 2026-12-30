#include "game/sense.hpp"

#include "game/game_data.hpp"
#include "game/memory.hpp"

#include <algorithm>

namespace vf::game {

namespace {

// `word` in text[from, to), with no letter before or after it
bool hasWord(const std::string& text, size_t from, size_t to, const std::string& word)
{
    const auto letter = [&](size_t i) {
        const auto c = static_cast<unsigned char>(text[i]);
        return (c >= 'a' && c <= 'z') || c >= 0x80;
    };
    for (size_t i = text.find(word, from); i != std::string::npos && i + word.size() <= to; i = text.find(word, i + 1))
        if ((i == from || !letter(i - 1)) && (i + word.size() == to || !letter(i + word.size())))
            return true;
    return false;
}

std::string low(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return s;
}

// How near his sentence is to each example; empty while there are no vectors.
std::vector<float> nearness(const std::vector<SenseExample>& examples, const std::vector<std::vector<float>>& vecs,
                            const std::vector<float>& said)
{
    if (said.empty() || examples.empty() || vecs.size() != examples.size())
        return {};
    // what all sentences have in common is taken out: only the rest tells them apart
    std::vector<float> mean(said.size(), 0.f);
    for (const std::vector<float>& v : vecs) {
        if (v.size() != said.size())
            return {};
        for (size_t k = 0; k < v.size(); ++k)
            mean[k] += v[k] / float(vecs.size());
    }
    const auto own = [&](std::vector<float> v) {
        for (size_t k = 0; k < v.size(); ++k)
            v[k] -= mean[k];
        return v;
    };
    const std::vector<float> his = own(said);
    std::vector<float> near(examples.size());
    for (size_t i = 0; i < vecs.size(); ++i)
        near[i] = cosineSimilarity(his, own(vecs[i]));
    return near;
}

} // namespace

std::vector<SenseExample> senseExamples(const GameData& data)
{
    std::vector<SenseExample> all;
    for (const SophActionDef& a : data.sophiaActions)
        for (const std::string& s : a.saidAs)
            all.push_back({ a.id, s });
    for (const std::string& s : data.sophiaChat.onlyTalk)
        all.push_back({ "", s });
    return all;
}

std::string senseAsk(const std::vector<SenseExample>& examples, const std::vector<std::vector<float>>& vecs,
                     const std::vector<float>& said, const std::function<bool(const std::string&)>& can)
{
    const std::vector<float> near = nearness(examples, vecs, said);
    if (near.empty())
        return "none";
    const size_t best = size_t(std::max_element(near.begin(), near.end()) - near.begin());
    if (examples[best].action.empty() || near[best] < kSenseScore)
        return "none";
    // actions asked for with the same words are one to him
    std::vector<std::string> same;
    for (const SenseExample& e : examples)
        if (e.text == examples[best].text)
            same.push_back(e.action);
    for (size_t i = 0; i < examples.size(); ++i)
        if (near[i] > near[best] - kSenseMargin && std::find(same.begin(), same.end(), examples[i].action) == same.end())
            return "none";
    const auto it = std::find_if(same.begin(), same.end(), can);
    return it == same.end() ? "none" : *it;
}

bool senseTalk(const std::vector<SenseExample>& examples, const std::vector<std::vector<float>>& vecs,
               const std::vector<float>& said)
{
    const std::vector<float> near = nearness(examples, vecs, said);
    float talk = -1.f, wants = -1.f;
    for (size_t i = 0; i < near.size(); ++i) {
        float& most = examples[i].action.empty() ? talk : wants;
        most = std::max(most, near[i]);
    }
    return talk >= kSenseScore && talk >= wants + kTalkMargin;
}

bool forbids(const std::string& text, size_t at)
{
    constexpr const char* kEnds = ".,;!?";
    const size_t before = at == 0 ? std::string::npos : text.find_last_of(kEnds, at - 1);
    const size_t from = before == std::string::npos ? 0 : before + 1;
    const size_t to = std::min(text.find_first_of(kEnds, at), text.size());
    if (to < text.size() && text[to] == '?')
        return false; // "don't you want to swim?"
    const auto has = [&](const char* w) { return hasWord(text, from, to, w); };
    for (const char* w : { "why", "warum", "wieso" })
        if (has(w))
            return false;
    for (const char* w : { "don't", "dont", "do not", "not", "never", "nicht", "nie", "niemals" })
        if (has(w))
            return true;
    // ("we have no water" is no forbidding)
    const bool needless = has("musst") || has("brauchst") || has("sollst") || has("need");
    return needless && (has("kein") || has("keine") || has("keinen") || has("no"));
}

bool forbidsAny(const std::string& said)
{
    const std::string text = low(said);
    for (size_t at = 0; at < text.size(); ++at)
        if ((at == 0 || std::string(".,;!?").find(text[at - 1]) != std::string::npos) && forbids(text, at))
            return true;
    return false;
}

bool SaidBefore::again(const std::vector<float>& now) const
{
    return std::any_of(m_vecs.begin(), m_vecs.end(), [&](const auto& v) { return cosineSimilarity(v, now) >= kSaidAgain; });
}

void SaidBefore::add(std::vector<float> now)
{
    m_vecs.push_back(std::move(now));
    if (m_vecs.size() > kSaidKept)
        m_vecs.erase(m_vecs.begin());
}

bool worthComparing(const std::string& sentence)
{
    return std::count(sentence.begin(), sentence.end(), ' ') >= 4; // five words
}

std::string embedFile(const std::string& id, const std::vector<std::string>& files)
{
    const std::string want = low(id);
    std::string best;
    size_t most = 11; // letters in common, at least one more
    for (const std::string& f : files) {
        const std::string name = low(f.substr(f.find_last_of('/') + 1));
        if (name.size() < 5 || name.compare(name.size() - 5, 5, ".gguf") != 0)
            continue;
        const size_t same = size_t(std::mismatch(want.begin(), want.end(), name.begin(), name.end()).first - want.begin());
        if (same > most) {
            most = same;
            best = f;
        }
    }
    return best;
}

} // namespace vf::game
