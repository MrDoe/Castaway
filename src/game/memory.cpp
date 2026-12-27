#include "game/memory.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <set>
#include <sstream>

namespace vf::game {
namespace {

struct Kind {
    const char* id;
    const char* words; // before the facts of this kind in a prompt
};
// What matters least comes first: it is the first to be forgotten.
constexpr std::array<Kind, 5> kKinds { { { "together", "What you have been through together" },
                                         { "quarrel", "What stood between you" },
                                         { "open", "What he meant to tell you or to do" },
                                         { "promise", "What was promised" },
                                         { "person", "What you know about him" } } };
constexpr size_t kLongest = 200;
const char* const kSettled = "settled"; // no fact: what was open or promised is over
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

std::string stripped(const std::string& s, const char* what)
{
    const size_t a = s.find_first_not_of(what), b = s.find_last_not_of(what);
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

} // namespace

bool factKindKnown(const std::string& kind) { return known(kind); }

void rememberFact(std::vector<SophFact>& memory, SophFact fact, size_t cap)
{
    if (fact.kind == kSettled) {
        for (const char* kind : { "open", "promise" }) {
            fact.kind = kind;
            memory.erase(std::remove_if(memory.begin(), memory.end(), [&](const SophFact& f) { return same(f, fact); }),
                         memory.end());
        }
        return;
    }
    if (fact.text.empty() || !known(fact.kind))
        return;
    for (auto f = memory.begin(); f != memory.end();) {
        if (!same(*f, fact)) {
            ++f;
            continue;
        }
        fact.told = std::max(fact.told, f->told); // she has asked, however he put her off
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
        if ((known(f.kind) || f.kind == kSettled) && !f.text.empty())
            facts.push_back(std::move(f));
    }
    return facts;
}

std::string factsInWords(const std::vector<SophFact>& memory)
{
    std::string s;
    for (auto k = kKinds.rbegin(); k != kKinds.rend(); ++k) {
        std::string of;
        for (const SophFact& f : memory)
            if (f.kind == k->id)
                of += " " + f.text + (letter(f.text.back()) ? "." : "");
        if (!of.empty())
            s += (s.empty() ? "" : " ") + std::string(k->words) + ":" + of;
    }
    return s;
}

int factToBringUp(const std::vector<SophFact>& memory, uint32_t roll)
{
    std::vector<int> left;
    for (size_t i = 0; i < memory.size(); ++i)
        if ((memory[i].kind == "open" || memory[i].kind == "promise") && memory[i].told < 2)
            left.push_back(int(i));
    return left.empty() ? -1 : left[roll % left.size()];
}

} // namespace vf::game
