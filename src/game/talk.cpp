#include "game/talk.hpp"

#include <algorithm>
#include <array>
#include <cctype>

namespace vf::game {
namespace {

constexpr size_t kShortSentence = 12; // under this it is joined to the next one
constexpr size_t kLongTurn = 480;     // of her remarks, in one turn of a talk

bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string trim(std::string_view s)
{
    while (!s.empty() && space(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && space(s.back()))
        s.remove_suffix(1);
    return std::string(s);
}

// Is the word before the full stop at `dot` one that is always written with it?
bool abbreviation(std::string_view s, size_t dot)
{
    size_t from = dot;
    while (from > 0 && std::isalpha(static_cast<unsigned char>(s[from - 1])))
        --from;
    static constexpr std::array<std::string_view, 5> words { "Mr", "Mrs", "Ms", "Dr", "St" };
    return std::find(words.begin(), words.end(), s.substr(from, dot - from)) != words.end();
}

} // namespace

size_t sentenceEnd(std::string_view s)
{
    static constexpr std::string_view kDots = "\u2026"; // one character: an ellipsis
    static constexpr std::array<std::string_view, 4> closing { "'", "\"", "\u2019", "\u201d" };
    for (size_t i = 0; i < s.size(); ++i) {
        const bool dots = s.substr(i, kDots.size()) == kDots;
        if (!dots && s[i] != '.' && s[i] != '!' && s[i] != '?')
            continue;
        if (s[i] == '.' && abbreviation(s, i))
            continue;
        size_t end = i + (dots ? kDots.size() : 1);
        while (end < s.size() && (s[end] == '.' || s[end] == '!' || s[end] == '?'))
            ++end;
        for (const std::string_view q : closing)
            if (s.substr(end, q.size()) == q) {
                end += q.size();
                break;
            }
        i = end - 1;
        size_t next = end;
        while (next < s.size() && space(s[next]))
            ++next;
        if (next == s.size())
            return std::string_view::npos; // more may follow
        // "3.5", "... maybe": it goes on
        if (next == end || std::islower(static_cast<unsigned char>(s[next])))
            continue;
        if (end >= kShortSentence)
            return end;
    }
    return std::string_view::npos;
}

ReplyStream::ReplyStream(std::vector<std::string> known, std::vector<std::string> feelings, size_t longest)
    : m_known(std::move(known)), m_feelings(std::move(feelings)), m_longest(longest)
{
}

bool ReplyStream::give(std::string sentence, std::vector<std::string>& out)
{
    if (m_reply.say.empty() && sentence.rfind("Sophia:", 0) == 0)
        sentence = trim(std::string_view(sentence).substr(7));
    if (sentence.empty() || m_over)
        return false;
    if (sentence.size() > m_longest)
        sentence.resize(sentence.find_last_of(".!? ", m_longest) + 1);
    m_reply.say += (m_reply.say.empty() ? "" : " ") + sentence;
    m_over = m_reply.say.size() >= m_longest;
    out.push_back(std::move(sentence));
    return true;
}

void ReplyStream::split(const std::string& say, bool closed, std::vector<std::string>& out)
{
    const std::string_view all(say);
    for (size_t end; (end = sentenceEnd(all.substr(m_given))) != std::string_view::npos; m_given += end)
        give(trim(all.substr(m_given, end)), out);
    if (closed) { // her words are over: the last sentence needs no wait
        give(trim(all.substr(m_given)), out);
        m_given = say.size();
    }
}

std::vector<std::string> ReplyStream::add(std::string_view piece)
{
    std::vector<std::string> out;
    m_raw += piece;
    const size_t start = m_raw.find_first_not_of(" \t\r\n");
    if (start == std::string::npos || (m_raw[start] != '{' && m_raw[start] != '`'))
        return out;
    const size_t open = m_raw.find('{', start);
    if (open == std::string::npos)
        return out;
    const std::string_view obj = std::string_view(m_raw).substr(open);
    const SophReply read = readSophiaFields(obj, m_known, m_feelings);
    m_reply.action = read.action;
    m_reply.feel = read.feel;
    m_reply.he = read.he;
    std::string say;
    const FieldRead got = readField(obj, "say", say);
    m_open = got == FieldRead::Open;
    if (got != FieldRead::None)
        split(say, !m_open, out);
    return out;
}

std::vector<std::string> ReplyStream::finish()
{
    std::vector<std::string> out;
    if (m_given > 0 || m_over)
        return out; // (a sentence torn off in the middle is not spoken)
    const SophReply whole = parseSophiaReply(m_raw, m_known, m_feelings);
    m_reply.action = whole.action;
    m_reply.feel = whole.feel;
    m_reply.he = whole.he;
    split(whole.say, true, out);
    return out;
}

std::string cutShort(const std::string& sentence, float share)
{
    if (share < 0.05f)
        return {};
    const size_t n = size_t(float(sentence.size()) * share);
    if (share >= 0.95f || n >= sentence.size()) // (a recording ends with a little silence)
        return sentence;
    size_t end = n;
    if (!space(sentence[n]))
        end = sentence.find_last_of(' ', n);
    if (end == std::string::npos)
        return {};
    while (end > 0 && (space(sentence[end - 1]) || std::string_view(",;:-").find(sentence[end - 1]) != std::string_view::npos))
        --end;
    return end == 0 ? std::string() : sentence.substr(0, end) + " \u2014";
}

std::string quotedWords(const std::string& line)
{
    // (an apostrophe stands between two letters, a quote at the edge of a word)
    const auto edge = [&](size_t i) { return i >= line.size() || line[i] == ' '; };
    std::string out;
    size_t from = std::string::npos;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] != '\'')
            continue;
        if (from == std::string::npos) {
            if (edge(i - 1))
                from = i + 1;
        } else if (edge(i + 1)) {
            out += (out.empty() ? "" : " ") + line.substr(from, i - from);
            from = std::string::npos;
        }
    }
    return out.empty() ? line : out;
}

float feelStrength(float since, float lasts)
{
    return lasts > 0.f ? std::clamp(1.f - since / lasts, 0.f, 1.f) : 0.f;
}

bool cheerful(const std::string& line)
{
    static const char* const cheer[] = {
        "haha", "glad", "happy", "love", "thank", "great", "wonderful", "nice", "fun", "laugh", "smile", "beautiful",
        "perfect", "sweet", "delight", "yay", ":)", "good to", "well done", "brilliant", "amazing", "hehe", "of course!" };
    static const char* const against[] = { "not ", "n't", "never", "hardly" };
    std::string low = line;
    for (char& c : low)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    const auto has = [&](const char* w) { return low.find(w) != std::string::npos; };
    return std::any_of(std::begin(cheer), std::end(cheer), has) && std::none_of(std::begin(against), std::end(against), has);
}

TalkPause talkPause(const SophTalkDef& def, bool asked, uint32_t roll, float chatty)
{
    const float a = float(roll >> 20) / 4096.f, b = float((roll >> 8) & 0xFFFu) / 4096.f;
    return { def.followLo + (def.followHi - def.followLo) * a,
             b < (asked ? def.chanceAsked : def.chanceElse) * (0.4f + 1.2f * chatty) };
}

std::vector<std::pair<std::string, std::string>>
chatTail(const std::vector<std::pair<std::string, std::string>>& log, size_t most)
{
    std::vector<std::pair<std::string, std::string>> out; // the newest first
    bool full = false;
    for (size_t i = log.size(); i-- > 0;) {
        const auto& [who, text] = log[i];
        if (out.empty() || out.back().first != who) {
            if (out.size() == most)
                break;
            out.push_back({ who, text });
            full = false;
            continue;
        }
        std::string& turn = out.back().second;
        full = full || (who != "You" && text.size() + 1 + turn.size() > kLongTurn);
        if (!full)
            turn = text + " " + turn;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::string VoiceStore::find(const std::string& key) const
{
    for (const auto& [k, file] : m_all)
        if (k == key)
            return file;
    return {};
}

std::vector<std::string> VoiceStore::add(const std::string& key, const std::string& file)
{
    std::vector<std::string> gone;
    const auto drop = [&](size_t i) {
        if (m_all[i].second != file)
            gone.push_back(m_all[i].second);
        m_all.erase(m_all.begin() + long(i));
    };
    for (size_t i = m_all.size(); i-- > 0;)
        if (m_all[i].first == key)
            drop(i);
    while (!m_all.empty() && m_all.size() >= m_most)
        drop(0);
    m_all.push_back({ key, file });
    return gone;
}

std::vector<std::string> VoiceStore::clear()
{
    std::vector<std::string> gone;
    for (const auto& [k, file] : m_all)
        gone.push_back(file);
    m_all.clear();
    return gone;
}

} // namespace vf::game
