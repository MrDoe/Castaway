#include "game/sophia_regard.hpp"

#include <algorithm>
#include <cctype>

namespace vf::game {
namespace {

constexpr size_t kLately = 8;   // sentences back that still wear on her
constexpr size_t kNotes = 60;   // kept in the save
constexpr float kLost = 8.f;    // percent under its line before a heart is lost

std::string lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// One of `words` a few words behind something he calls her, in the same clause:
// "you look so beautiful" is about her, "what a beautiful evening" is not.
bool saidOfHer(const std::string& t, const std::vector<std::string>& her, const std::vector<std::string>& words)
{
    int since = 99; // words since he named her
    std::string word;
    for (size_t i = 0; i <= t.size(); ++i) {
        const unsigned char c = i < t.size() ? static_cast<unsigned char>(t[i]) : ' ';
        if (std::isalnum(c) || c == '\'' || c >= 0x80) {
            word += char(c);
            continue;
        }
        if (!word.empty()) {
            ++since;
            if (std::find(her.begin(), her.end(), word) != her.end())
                since = 0;
            for (const std::string& w : words)
                if (since > 0 && since <= 5 && word.rfind(w, 0) == 0)
                    return true;
            word.clear();
        }
        if (c == '.' || c == ',' || c == ';' || c == '!' || c == '?')
            since = 99;
    }
    return false;
}

bool speaksOfHer(const std::string& t, const std::vector<std::string>& her)
{
    std::string word;
    for (size_t i = 0; i <= t.size(); ++i) {
        const unsigned char c = i < t.size() ? static_cast<unsigned char>(t[i]) : ' ';
        if (std::isalnum(c) || c == '\'' || c >= 0x80) {
            word += char(c);
            continue;
        }
        if (std::find(her.begin(), her.end(), word) != her.end())
            return true;
        word.clear();
    }
    return false;
}

int lately(const SophiaRegard& regard, const std::string& kind)
{
    int n = 0;
    const size_t from = regard.notes.size() > kLately ? regard.notes.size() - kLately : 0;
    for (size_t i = from; i < regard.notes.size(); ++i)
        n += regard.notes[i].kind == kind;
    return n;
}

// Has he said this since he last hurt her?
bool madeUp(const SophRegardDef& def, const SophiaRegard& regard, const std::string& kind)
{
    for (size_t i = regard.notes.size(); i-- > 0;) {
        const SophRegardKind* k = def.kind(regard.notes[i].kind);
        if (regard.notes[i].kind == kind)
            return true;
        if (const auto hurts = k ? k->moves.find(def.coolMeasure) : std::map<std::string, float>::const_iterator();
            k && hurts != k->moves.end() && hurts->second > 0.f)
            return false;
    }
    return false;
}

// A kind that is nothing to her any more (SophRegardKind::until).
bool past(const SophRegardKind& k, const std::set<std::string>* flags)
{
    return flags && !k.until.empty() && flags->count(k.until) != 0;
}

} // namespace

std::string regardFromWords(const SophRegardDef& def, const std::string& text)
{
    const std::string t = lower(text);
    for (const SophRegardKind& k : def.kinds) { // (the first that fits: order in game.json)
        if (k.asks && t.find('?') == std::string::npos)
            continue;
        for (const std::string& w : k.words)
            if (t.find(w) != std::string::npos)
                return k.id;
        if (saidOfHer(t, def.her, k.ofHer))
            return k.id;
    }
    return {};
}

std::string regardKind(const SophRegardDef& def, const std::string& verdict, const std::string& text,
                       const std::set<std::string>* flags)
{
    const std::string plain = regardFromWords(def, text), said = lower(verdict);
    const auto counts = [&](const std::string& id) {
        const SophRegardKind* k = def.kind(id);
        return k && past(*k, flags) ? std::string("neutral") : id;
    };
    if (const SophRegardKind* k = def.kind(plain); k && k->sure)
        return counts(plain);
    const SophRegardKind* k = def.kind(said);
    // ("I smoked today": a small model takes a confession for an offence)
    return counts(k && !(k->toHer && !speaksOfHer(lower(text), def.her)) ? said : plain);
}

bool regardLetsHerGo(const GameData& d, const SophiaRegard& regard, const std::string& deed,
                     const std::string& verdict, const std::string& his)
{
    const SophRegardDef& def = d.sophiaChat.regard;
    return regardCool(def, regard) ||
           std::none_of(d.sophiaReactions.begin(), d.sophiaReactions.end(), [&](const SophReactionDef& r) {
               return r.id == deed && !r.he.empty() && regardKind(def, verdict, his) != r.he;
           });
}

bool regardMakesUp(const SophRegardDef& def, const std::string& text)
{
    const std::string t = lower(text);
    if (const SophRegardKind* k = def.kind(regardFromWords(def, text)); k && k->sure)
        return false;
    return std::any_of(def.kinds.begin(), def.kinds.end(), [&](const SophRegardKind& k) {
        return k.once && std::any_of(k.words.begin(), k.words.end(),
                                     [&](const std::string& w) { return t.find(w) != std::string::npos; });
    });
}

float regardLevel(const SophRegardDef& def, const SophiaRegard& regard, const std::string& measure)
{
    if (const auto at = regard.levels.find(measure); at != regard.levels.end())
        return at->second;
    for (const SophMeasureDef& m : def.measures)
        if (m.id == measure)
            return m.start;
    return 0.f;
}

bool regardCool(const SophRegardDef& def, const SophiaRegard& regard)
{
    return !def.coolMeasure.empty() && regardLevel(def, regard, def.coolMeasure) >= def.coolAt;
}

float regardChatty(const SophRegardDef& def, const SophiaRegard& regard, float spirit)
{
    if (regardCool(def, regard))
        return 0.f;
    return std::clamp(spirit, 0.f, 1.f) * (1.f - regardLevel(def, regard, "annoyance") / 100.f);
}

namespace {
float ease(float a, float b, float x)
{
    const float u = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return u * u * (3.f - 2.f * u);
}
} // namespace

float sophiaSmiles(float want, float spirit, float since)
{
    const float broad = std::max(want - 0.42f, 0.f);
    return ease(0.25f, 0.60f, spirit) * (want - 0.6f * broad * ease(1.2f, 3.5f, since));
}

float sophiaSorrow(float spirit, float feels, bool sore)
{
    return std::clamp(std::max({ 1.f - ease(0.15f, 0.55f, spirit), feels, sore ? 0.45f : 0.f }), 0.f, 1.f);
}

bool regardAdvance(const GameData& d, GameState& state, float dt)
{
    const SophRegardDef& def = d.sophiaChat.regard;
    SophiaRegard& regard = state.regard;
    for (const SophMeasureDef& m : def.measures)
        if (const auto at = regard.levels.find(m.id); m.fadeMinutes > 0.f && at != regard.levels.end()) {
            const float least = m.id == def.coolMeasure && regardCool(def, regard) ? def.coolAt : 0.f;
            at->second = std::max(least, at->second - 100.f * dt / (60.f * m.fadeMinutes));
        }
    bool more = false;
    for (const SophAffinityDef& a : d.sophiaAffinity)
        if (state.has(a.flag) && regard.counted.insert(a.flag).second) {
            regard.levels["affection"] =
                std::clamp(regardLevel(def, regard, "affection") + float(a.points), 0.f, 100.f);
            more = true;
        }
    return more;
}

int regardHearts(const GameData& d, float affection, int now)
{
    const int at[3] = { d.sophiaWarmAt, d.sophiaCloseAt, d.sophiaLoveAt };
    int hearts = 0;
    for (int i = 0; i < 3; ++i)
        if (affection >= float(at[i]) - (now > i ? kLost : 0.f))
            hearts = i + 1;
    return hearts;
}

float regardWorth(const SophRegardDef& def, const SophiaRegard& regard, const std::string& kind)
{
    const SophRegardKind* k = def.kind(kind);
    if (!k || k->points.empty())
        return 0.f;
    const float worth = k->points[std::min(size_t(lately(regard, kind)), k->points.size() - 1)];
    return worth > 0.f ? worth * (1.f - regardLevel(def, regard, "annoyance") / 100.f) : worth;
}

float regardNote(const SophRegardDef& def, SophiaRegard& regard, const std::string& kind,
                 const std::string& words, float clock)
{
    const SophRegardKind* k = def.kind(kind);
    if (!k)
        return 0.f;
    const float worth = regardWorth(def, regard, kind);
    const auto move = [&](const std::string& id, float by) {
        regard.levels[id] = std::clamp(regardLevel(def, regard, id) + by, 0.f, 100.f);
    };
    // (what annoys her does so only once it is too much of it)
    const bool again = k->once && madeUp(def, regard, kind);
    for (const auto& [id, by] : k->moves)
        if (by < 0.f ? !again : id != "annoyance" || worth <= 0.f)
            move(id, by);
    move("affection", worth);
    ++regard.counts[kind];
    std::string kept = words.substr(0, 100);
    while (!kept.empty() && kept.size() < words.size() && (static_cast<unsigned char>(kept.back()) & 0x80))
        kept.pop_back(); // no half letter at the cut
    regard.notes.push_back({ kind, kept, worth, clock });
    if (regard.notes.size() > kNotes)
        regard.notes.erase(regard.notes.begin());
    return worth;
}

std::string regardWords(const SophRegardDef& def, const SophiaRegard& regard, const std::set<std::string>* flags)
{
    std::string s, percent;
    for (const SophMeasureDef& m : def.measures)
        percent += (percent.empty() ? "" : ", ") + m.id + " " +
                   std::to_string(int(regardLevel(def, regard, m.id) + 0.5f));
    for (const SophRegardKind& k : def.kinds) {
        const auto n = regard.counts.find(k.id);
        if (n == regard.counts.end() || n->second < 1 || k.noticed.empty() || past(k, flags))
            continue;
        s += (s.empty() ? "" : "; ") + k.noticed + (n->second > 2 ? " (often)" : "");
    }
    if (!s.empty())
        s = " What you have noticed about him so far: " + s + ".";
    if (!percent.empty())
        s = " How you feel about him now, out of 100 (never say the numbers): " + percent + "." + s;
    if (regardCool(def, regard))
        s += " " + def.coolYou;
    // the last time a kind that wears on her did so
    for (const SophRegardKind& k : def.kinds)
        if (past(k, flags))
            s += k.then.empty() || regardCool(def, regard) ? "" : " " + k.then;
        else if (!k.tired.empty() && regardWorth(def, regard, k.id) < 0.f && lately(regard, k.id) > 0)
            s += " " + k.tired;
    return s;
}

} // namespace vf::game
