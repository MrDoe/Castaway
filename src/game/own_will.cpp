#include "game/own_will.hpp"

#include "game/sophia_regard.hpp"

#include <algorithm>
#include <cctype>

namespace vf::game {
namespace {

constexpr int kReasonWords = 3;     // fewer after "because" say nothing
constexpr float kPutOffHours = 1.f; // of the game, before she comes back to it by herself
constexpr float kForgets = 60.f;    // hours: he has long forgotten it, too

std::string lower(std::string s)
{
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool letter(char c) { return std::isalnum(static_cast<unsigned char>(c)) || static_cast<unsigned char>(c) >= 0x80; }

// `word` in `s` from `from` on, not as a part of another word.
size_t findWord(const std::string& s, const std::string& word, size_t from = 0)
{
    for (size_t at = s.find(word, from); !word.empty() && at != std::string::npos; at = s.find(word, at + 1))
        if ((at == 0 || !letter(s[at - 1])) && (at + word.size() == s.size() || !letter(s[at + word.size()])))
            return at;
    return std::string::npos;
}

int countWords(const std::string& s)
{
    int n = 0;
    bool in = false;
    for (const char c : s) {
        const bool now = letter(c) || (in && c == '\'');
        n += now && !in;
        in = now;
    }
    return n;
}

const SophActionDef* action(const GameData& data, const std::string& id)
{
    for (const SophActionDef& a : data.sophiaActions)
        if (a.id == id)
            return &a;
    return nullptr;
}

void put(std::string& text, const std::string& what)
{
    if (const size_t at = text.find("{what}"); at != std::string::npos)
        text.replace(at, 6, what);
}

} // namespace

bool givesReason(const SophWillDef& will, const std::string& his)
{
    const std::string t = lower(his);
    for (const std::string& u : will.urgent)
        if (findWord(t, u) != std::string::npos)
            return true;
    for (const std::string& r : will.reasons)
        for (size_t at = findWord(t, r); at != std::string::npos; at = findWord(t, r, at + 1)) {
            const size_t from = at + r.size();
            const std::string why = t.substr(from, t.find_first_of(".!?", from) - from);
            if (countWords(why) >= kReasonWords &&
                std::none_of(will.noReasons.begin(), will.noReasons.end(),
                             [&](const std::string& no) { return findWord(why, no) != std::string::npos; }))
                return true;
        }
    return false;
}

std::string tasteWords(const SophWillDef& will, const GameState& state, const std::string& talk, size_t most)
{
    const std::string t = lower(talk);
    std::string s;
    for (const SophTasteDef& d : will.tastes) {
        if (most == 0)
            break;
        if (std::none_of(d.about.begin(), d.about.end(),
                         [&](const std::string& w) { return findWord(t, w) != std::string::npos; }))
            continue;
        s += " " + (!d.until.empty() && state.has(d.until) ? d.then : d.text);
        --most;
    }
    return s.empty() ? s : " Your own opinion, and you stay with it:" + s;
}

const SophTasteDef* tasteToTell(const SophWillDef& will, const GameState& state, uint32_t roll)
{
    std::vector<const SophTasteDef*> open;
    for (const SophTasteDef& d : will.tastes)
        if (!state.has("told:taste:" + d.id))
            open.push_back(&d);
    return open.empty() ? nullptr : open[roll % open.size()];
}

SophFirst sophiaFirst(const GameData& data, const GameState& state, const SophNeedInput& in,
                      const SophActionDef& asked)
{
    SophFirst none;
    const bool goes = asked.hasSpot || asked.id == "follow";
    if (!data.sophiaWill.enabled || !goes || asked.here || asked.quiet || !asked.stage.empty())
        return none;
    // (what he asks for stills a want of hers: nothing to put before it)
    for (const auto& [need, flag] : asked.eases)
        if (sophiaState(data.sophiaBody, in, need) > 0.f)
            return none;
    float most = 0.f;
    SophFirst best;
    for (const SophFirstDef& f : data.sophiaWill.first) {
        const float bad = sophiaState(data.sophiaBody, in, f.state);
        if (bad < f.at || bad <= most)
            continue;
        if ((f.state == "thirsty" && asked.water) || (f.state == "hungry" && asked.condition == "food") ||
            (f.state == "cold" && asked.condition == "fire_low"))
            continue; // on the way to it already
        const SophActionDef* act = sophiaEase(data, state, in, f.state);
        if (!act || act->id == asked.id || (state.hasBottle() && sophiaNeedsBottle(*act, data, state)))
            continue;
        most = bad;
        best = { act, &f };
    }
    return best;
}

void putOff(const SophWillDef& will, GameState& state, const std::string& id, const std::string& reason)
{
    if (std::find(will.later.begin(), will.later.end(), reason) != will.later.end())
        state.sophiaLater = { id, state.hoursLived() };
}

bool takesUpAgain(const GameData& data, const GameState& state, const SophNeedInput& in)
{
    const SophActionDef* a = action(data, state.sophiaLater.action);
    const float ago = state.hoursLived() - state.sophiaLater.at;
    return a && ago >= kPutOffHours && ago < kForgets && !in.night && sophiaActionAvailable(*a, data, state) &&
           sophiaUnwilling(*a, in).empty();
}

QuarrelTurn quarrelHears(const GameData& data, GameState& state, const std::string& kind, const std::string& his)
{
    const SophRegardDef& regard = data.sophiaChat.regard;
    const SophQuarrelDef& def = data.sophiaWill.quarrel;
    const SophRegardKind* k = regard.kind(kind);
    SophQuarrel& q = state.quarrel;
    if (!data.sophiaWill.enabled || !k)
        return QuarrelTurn::None;
    const bool cool = regardCool(regard, state.regard);
    const auto hurts = k->moves.find(regard.coolMeasure);
    if (hurts != k->moves.end() && hurts->second > 0.f) {
        if (!cool)
            return QuarrelTurn::None;
        const bool fresh = q.stage != SophQuarrel::Open;
        q = { SophQuarrel::Open, state.nights, false, his.substr(0, his.find_first_of("\n")) };
        if (q.words.size() > 120)
            q.words = q.words.substr(0, q.words.find_last_of(' ', 120));
        return fresh ? QuarrelTurn::Begins : QuarrelTurn::None;
    }
    if (q.stage == SophQuarrel::Open && !cool) {
        q.stage = SophQuarrel::Sorry;
        q.day = state.nights;
        if (!q.raised)
            return QuarrelTurn::Sorry;
        q = {}; // she had told him what it was, and he is sorry: that is the talk
        return QuarrelTurn::Over;
    }
    if (q.stage == SophQuarrel::Sorry && q.raised &&
        std::find(def.settles.begin(), def.settles.end(), kind) != def.settles.end()) {
        q = {};
        return QuarrelTurn::Over;
    }
    return QuarrelTurn::None;
}

bool quarrelSlept(GameState& state)
{
    if (state.quarrel.stage != SophQuarrel::Sorry || state.nights <= state.quarrel.day)
        return false;
    state.quarrel = {};
    return true;
}

std::string quarrelWords(const SophWillDef& will, const SophQuarrel& quarrel, bool now)
{
    std::string s;
    if (!now && quarrel.stage == SophQuarrel::Sorry && !will.quarrel.sore.empty())
        s += " " + will.quarrel.sore;
    if (now && quarrel.stage != SophQuarrel::None && !will.quarrel.tell.empty())
        s += " " + will.quarrel.tell;
    put(s, quarrel.words);
    return s;
}

std::string momentWant(const GameState& state, const SophMoment& m)
{
    std::string want;
    if (state.quarrel.stage == SophQuarrel::Open)
        want = "an honest word from him about what he said; you do not act as if nothing had happened";
    else if (state.quarrel.stage == SophQuarrel::Sorry)
        want = "to clear up what still stands between you";
    else if (m.worst == "desperate")
        want = "not to be alone with your fear";
    else if (!m.first.empty())
        want = "first this: " + m.first + "; after that, as he asked: " + m.then;
    else if (!m.doing.empty())
        want = "to get on with this: " + m.doing;
    else if (m.worst == "cold" || m.worst == "tired" || m.worst == "hungry" || m.worst == "thirsty")
        want = m.worst == "cold"     ? "to get warm"
               : m.worst == "tired"  ? "to rest"
               : m.worst == "hungry" ? "something to eat"
                                     : "something to drink";
    else if (m.fire)
        want = "to sit here with him; not everything has to be said";
    else if (m.talks)
        want = m.hearts > 1   ? "to be close to him"
               : m.hearts > 0 ? "to know him better"
                              : "to find out what kind of man he is";
    return want.empty() ? want : " What you want at this moment: " + want + ".";
}

} // namespace vf::game
