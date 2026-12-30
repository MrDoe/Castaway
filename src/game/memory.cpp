#include "game/memory.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <set>
#include <sstream>

namespace vf::game {
namespace {

struct Kind {
    const char* id; // also the prompt label: caveman style, kind only, no prose header
};
// What matters least comes first: it is the first to be forgotten.
constexpr std::array<Kind, 6> kKinds { { { "together" }, { "quarrel" }, { "broken" },
                                         { "open" },     { "promise" }, { "person" } } };
constexpr size_t kLongest = 200;
const char* const kSettled = "settled"; // no fact: what was open or promised is over
constexpr float kDay = 24.f;
constexpr float kSoonest = 2.f;    // hours until she comes back to something open
constexpr float kOverdue = 18.f;   // a promise has waited until the next day
constexpr float kGivenUp = 42.f;   // ... and until the one after
constexpr size_t kMomentWords = 2; // words a moment must share with the talk to come to mind
constexpr float kSame = 0.6f; // share of words two facts have in common to be the same one

bool known(const std::string& kind)
{
    return std::any_of(kKinds.begin(), kKinds.end(), [&](const Kind& k) { return kind == k.id; });
}

bool letter(char c) { return std::isalnum(static_cast<unsigned char>(c)) || (static_cast<unsigned char>(c) & 0x80); }

std::set<std::string> wordsOf(const std::string& text)
{
    std::set<std::string> words;
    std::string w;
    for (const char c : text + " ") {
        if (letter(c)) {
            w += char(std::tolower(static_cast<unsigned char>(c)));
            continue;
        }
        if (w.size() >= 3)
            words.insert(w);
        w.clear();
    }
    return words;
}

bool same(const SophFact& a, const SophFact& b)
{
    if (a.kind != b.kind)
        return false;
    if (a.text == b.text)
        return true;
    const std::set<std::string> x = wordsOf(a.text), y = wordsOf(b.text);
    const auto both = std::count_if(x.begin(), x.end(), [&](const std::string& w) { return y.count(w) != 0; });
    const size_t most = std::max(x.size(), y.size());
    return most > 0 && float(both) / float(most) >= kSame;
}

bool startsWithHe(const std::string& text) { return text.rfind("He ", 0) == 0 || text.rfind("he ", 0) == 0; }

// " (yesterday)": how long ago, for a prompt; "" for today and for what has no date.
std::string agoWords(const SophFact& f, float now)
{
    const int days = now >= 0.f && f.at >= 0.f ? int(now / kDay) - int(f.at / kDay) : 0;
    return days <= 0 ? "" : days == 1 ? " (yesterday)" : " (" + std::to_string(days) + " days ago)";
}

std::string sentence(const SophFact& f, float now)
{
    std::string s = f.text;
    const std::string ago = agoWords(f, now);
    while (!ago.empty() && !s.empty() && s.back() == '.')
        s.pop_back();
    s += ago;
    return s + (letter(s.back()) || s.back() == ')' ? "." : "");
}

std::string stripped(const std::string& s, const char* what)
{
    const size_t a = s.find_first_not_of(what), b = s.find_last_not_of(what);
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

} // namespace

bool factKindKnown(const std::string& kind) { return known(kind); }

std::vector<std::string> memoryLines(const std::vector<SophFact>& memory, float now)
{
    std::vector<std::string> lines;
    for (size_t i = 0; i < memory.size(); ++i)
        lines.push_back(std::to_string(i + 1) + " " + memory[i].kind + ": " + sentence(memory[i], now) +
                        (memory[i].feel.empty() ? "" : " [" + memory[i].feel + "]"));
    if (lines.empty())
        lines.push_back("she remembers nothing yet");
    return lines;
}

std::string addMemory(std::vector<SophFact>& memory, const std::string& words, float now)
{
    std::string text = stripped(words, " \t");
    SophFact fact;
    fact.kind = "person";
    fact.at = now;
    if (const std::string first = text.substr(0, text.find(' ')); known(first)) {
        fact.kind = first;
        text = stripped(text.substr(first.size()), " \t");
    }
    if (text.empty()) {
        std::string kinds;
        for (const Kind& k : kKinds)
            kinds += std::string(kinds.empty() ? "" : ", ") + k.id;
        return "memory add [KIND] WORDS, KIND one of " + kinds;
    }
    fact.text = text;
    rememberFact(memory, std::move(fact));
    return {};
}

bool forgetMemory(std::vector<SophFact>& memory, int n)
{
    if (n < 1 || n > int(memory.size()))
        return false;
    memory.erase(memory.begin() + (n - 1));
    return true;
}

bool rememberFact(std::vector<SophFact>& memory, SophFact fact, size_t cap)
{
    if (fact.kind == kSettled) {
        bool his = false;
        for (const char* kind : { "open", "promise", "broken" }) {
            fact.kind = kind;
            his = his || std::any_of(memory.begin(), memory.end(), [&](const SophFact& f) {
                      return f.kind != "open" && same(f, fact) && startsWithHe(f.text);
                  });
            memory.erase(std::remove_if(memory.begin(), memory.end(), [&](const SophFact& f) { return same(f, fact); }),
                         memory.end());
        }
        return his;
    }
    if (fact.text.empty() || !known(fact.kind))
        return false;
    for (auto f = memory.begin(); f != memory.end();) {
        if (!same(*f, fact)) {
            ++f;
            continue;
        }
        fact.told = std::max(fact.told, f->told); // she has asked, however he put her off
        if (fact.kind == "promise" && f->at >= 0.f)
            fact.at = f->at; // (said once more, it is not a day younger)
        if (fact.feel.empty())
            fact.feel = f->feel;
        f = memory.erase(f);
    }
    memory.push_back(std::move(fact));
    while (memory.size() > cap)
        for (const Kind& k : kKinds) {
            const auto oldest = std::find_if(memory.begin(), memory.end(), [&](const SophFact& f) { return f.kind == k.id; });
            if (oldest == memory.end())
                continue;
            memory.erase(oldest);
            break;
        }
    return false;
}

std::vector<SophFact> parseFacts(const std::string& modelText)
{
    std::vector<SophFact> facts;
    std::istringstream in(modelText);
    for (std::string line; std::getline(in, line);) {
        const size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        SophFact f;
        f.kind = stripped(line.substr(0, colon), " \t-*#0123456789.)\"'");
        for (char& c : f.kind)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        f.text = stripped(line.substr(colon + 1), " \t\r\"*");
        if (f.text.size() > kLongest) {
            size_t end = kLongest;
            while (end > 0 && (static_cast<unsigned char>(f.text[end]) & 0xC0) == 0x80) // not inside a letter
                --end;
            f.text.resize(end);
        }
        // (what he has let go is for the rules to say, not for the model)
        if ((known(f.kind) || f.kind == kSettled) && f.kind != "broken" && !f.text.empty())
            facts.push_back(std::move(f));
    }
    return facts;
}

std::string factsInWords(const std::vector<SophFact>& memory, float now, bool lasting)
{
    std::string s;
    for (auto k = kKinds.rbegin(); k != kKinds.rend(); ++k) {
        std::string of;
        const std::string kind = k->id;
        if (lasting && (kind == "together" || kind == "quarrel"))
            continue;
        for (const SophFact& f : memory)
            if (f.kind == kind && !f.text.empty())
                of += " " + sentence(f, now);
        if (!of.empty())
            s += (s.empty() ? "" : "\n") + std::string(k->id) + ":" + of;
    }
    return s;
}

std::string fittingMoments(const std::vector<SophFact>& memory, const std::string& said, float now, size_t most)
{
    const std::set<std::string> talk = wordsOf(said);
    std::vector<std::pair<float, size_t>> order;
    for (size_t i = 0; i < memory.size(); ++i) {
        const SophFact& f = memory[i];
        if ((f.kind != "together" && f.kind != "quarrel") || f.text.empty())
            continue;
        size_t both = 0;
        for (const std::string& w : wordsOf(f.text)) // (words of four letters up: "the" says nothing)
            both += w.size() >= 4 && talk.count(w) != 0;
        // what is spoken of first, then what has touched her, then the latest
        order.push_back({ float(std::min(both, kMomentWords)) * 2.f + (f.feel.empty() ? 0.f : 1.f) +
                              float(i) / float(memory.size()), i });
    }
    std::sort(order.rbegin(), order.rend());
    order.resize(std::min(order.size(), most));
    std::string s;
    for (const auto& [score, i] : order)
        s += (s.empty() ? "" : " ") + sentence(memory[i], now) +
             (memory[i].feel.empty() ? "" : " (felt: " + memory[i].feel + ")");
    return s;
}

float cosineSimilarity(const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.empty() || a.size() != b.size())
        return 0.f;
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += double(a[i]) * b[i];
        na += double(a[i]) * a[i];
        nb += double(b[i]) * b[i];
    }
    return (na <= 0.0 || nb <= 0.0) ? 0.f : float(dot / std::sqrt(na * nb));
}

std::vector<SophFact> relevantFacts(const std::vector<SophFact>& memory,
                                    const std::vector<float>& query,
                                    const std::vector<std::vector<float>>& factVecs,
                                    size_t most, float minScore)
{
    std::vector<char> take(memory.size(), 0);
    std::vector<std::pair<float, size_t>> scored;
    for (size_t i = 0; i < memory.size(); ++i) {
        const SophFact& f = memory[i];
        if (f.kind == "open" || f.kind == "promise" || f.kind == "broken") {
            take[i] = 1; // still owed: never left out for a low score
            continue;
        }
        if (query.empty() || i >= factVecs.size() || factVecs[i].empty())
            continue;
        const float score = cosineSimilarity(query, factVecs[i]);
        if (score >= minScore)
            scored.push_back({ score, i });
    }
    std::sort(scored.begin(), scored.end(), [](const std::pair<float, size_t>& a,
                                                const std::pair<float, size_t>& b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    for (size_t n = 0; n < most && n < scored.size(); ++n)
        take[scored[n].second] = 1;
    std::vector<SophFact> out;
    for (size_t i = 0; i < memory.size(); ++i)
        if (take[i])
            out.push_back(memory[i]);
    return out;
}

bool hisPromise(const SophFact& fact) { return fact.kind == "promise" && startsWithHe(fact.text); }

int factToBringUp(const std::vector<SophFact>& memory, uint32_t roll, float now)
{
    std::vector<int> left, overdue;
    for (size_t i = 0; i < memory.size(); ++i) {
        const SophFact& f = memory[i];
        const float age = now >= 0.f && f.at >= 0.f ? now - f.at : 1e9f;
        if ((f.kind == "open" || f.kind == "promise") && f.told < 2 && age >= (f.told == 0 ? kSoonest : kOverdue)) {
            left.push_back(int(i));
            if (hisPromise(f) && f.at >= 0.f && age >= kOverdue)
                overdue.push_back(int(i));
        } else if (f.kind == "broken" && f.told < 1)
            overdue.push_back(int(i));
        else if (f.kind == "together" && !f.feel.empty() && f.at >= 0.f && f.told < 1 && age >= kOverdue && age < 1e8f)
            left.push_back(int(i));
    }
    const std::vector<int>& from = overdue.empty() ? left : overdue;
    return from.empty() ? -1 : from[roll % from.size()];
}

int promiseOfPlace(const std::vector<SophFact>& memory, const std::vector<std::string>& placeWords)
{
    for (size_t i = 0; i < memory.size(); ++i) {
        if (!startsWithHe(memory[i].text) || (memory[i].kind != "promise" && memory[i].kind != "broken"))
            continue;
        std::string low = " ";
        for (const char c : memory[i].text)
            low += letter(c) ? char(std::tolower(static_cast<unsigned char>(c))) : ' ';
        low += ' ';
        const auto says = [&](const std::string& w) { return !w.empty() && low.find(w) != std::string::npos; };
        // to be there with her keeps it only when that was the promise, not to mend something there
        const bool goes = says(" show ") || says(" take her ") || says(" bring her ") || says(" go ") ||
                          says(" walk ") || says(" visit ") || says(" come ") || says(" meet ");
        // (whole words: the lighthouse is no house)
        if (goes && std::any_of(placeWords.begin(), placeWords.end(), [&](const std::string& w) { return !w.empty() && says(" " + w); }))
            return int(i);
    }
    return -1;
}

void keepPromise(std::vector<SophFact>& memory, int index, float now)
{
    if (index < 0 || size_t(index) >= memory.size())
        return;
    SophFact kept { "together", "He kept his word. " + memory[size_t(index)].text, 0, "glad", now };
    memory.erase(memory.begin() + index);
    rememberFact(memory, std::move(kept));
}

int breakPromise(std::vector<SophFact>& memory, float now)
{
    for (size_t i = 0; i < memory.size(); ++i) {
        SophFact& f = memory[i];
        if (!hisPromise(f) || f.told < 2 || f.at < 0.f || now - f.at < kGivenUp)
            continue;
        f.kind = "broken";
        f.told = 0;
        f.feel = "sad";
        return int(i);
    }
    return -1;
}

} // namespace vf::game
