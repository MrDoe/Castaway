#pragma once
// The talk with Sophia, the pure half (no device, no network): her answer cut
// into sentences while it is still coming, and a sentence cut short.
#include "game/game_data.hpp"
#include "game/sophia_intent.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vf::game {

// One past the end of the first finished sentence in `s`; npos while none is
// finished. What follows the mark must be known, so the last sentence of a
// text is never "finished" here. Very short ones are joined to the next.
size_t sentenceEnd(std::string_view s);

// A model's answer, read piece by piece as it comes: every sentence of "say" is
// given out as soon as it is finished. An answer that does not begin with an
// object is held until the end and read by parseSophiaReply.
class ReplyStream {
public:
    // Past `longest` letters she ends with the sentence she is in.
    ReplyStream(std::vector<std::string> known, std::vector<std::string> feelings, size_t longest = 320);
    std::vector<std::string> add(std::string_view piece); // the sentences this piece finished
    std::vector<std::string> finish();                    // what is left at the end
    // `say` is what was given out; feel and he are there as soon as they are read.
    const SophReply& reply() const { return m_reply; }
    bool torn() const { return m_open && !m_over; } // it broke off before "say" was at its end

private:
    bool give(std::string sentence, std::vector<std::string>& out);
    void split(const std::string& say, bool closed, std::vector<std::string>& out);

    std::vector<std::string> m_known, m_feelings;
    size_t m_longest;
    std::string m_raw;
    size_t m_given = 0; // how far "say" has been given out
    bool m_open = false; // "say" has begun and not ended
    bool m_over = false; // long enough: the rest is left unsaid
    SophReply m_reply;
};

// A sentence of which only `share` (0..1) was heard: up to the last whole word,
// with a dash. "" when hardly anything was heard, the whole one near the end.
std::string cutShort(const std::string& sentence, float share);

// What of an authored line is speech: the parts in single quotes, without what is
// told between them; a line without quotes is speech as a whole.
std::string quotedWords(const std::string& line);

// How strongly she still feels what she felt with her last words, `since`
// seconds after them: 1 while she speaks, 0 after `lasts`.
float feelStrength(float since, float lasts);

// Is a recorded line of hers a cheerful one? (Those carry no feeling.)
bool cheerful(const std::string& line);

// He has said nothing since her last word: after how many seconds does she think
// of adding something, and does she? `asked`: her last sentence was a question.
struct TalkPause {
    float wait = 0.f;
    bool speaks = false;
};
// `chatty`: her mood, 0..1 (regardChatty); at 0.5 the data's own numbers hold.
TalkPause talkPause(const SophTalkDef& def, bool asked, uint32_t roll, float chatty = 0.5f);

// The last `most` turns of a talk (speaker, text): what one of them said in
// several pieces is one turn. Of a long turn of hers only the newest pieces are
// kept (she remarks this and that for hours); his words are kept, they want an
// answer.
std::vector<std::pair<std::string, std::string>>
chatTail(const std::vector<std::pair<std::string, std::string>>& log, size_t most);

// Which file holds the recording of which words. When it is full the oldest one
// goes; the files nobody needs any more are handed back to be deleted.
class VoiceStore {
public:
    explicit VoiceStore(size_t most) : m_most(most) {}
    std::string find(const std::string& key) const; // "" = not made yet
    std::vector<std::string> add(const std::string& key, const std::string& file);
    std::vector<std::string> clear();

private:
    size_t m_most;
    std::vector<std::pair<std::string, std::string>> m_all; // key, file; oldest first
};

} // namespace vf::game
