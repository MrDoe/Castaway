#pragma once
// A kiss or a hug: what her own words say counts. Asked by him, her yes stands in
// for the hearts ("yes:<action>", held by the app for a while); of her own accord
// she still waits until she loves him.
#include "game/game_state.hpp"

#include <cctype>
#include <initializer_list>
#include <string>

namespace vf::game {

inline constexpr float kConsentSeconds = 90.f; // long enough to walk over to him

inline bool needMet(const GameState& state, const std::string& action, const std::string& need)
{
    return state.has(need) || (need.rfind("love:", 0) == 0 && state.has("yes:" + action));
}

namespace consent_detail {

// lower case, words apart by one space, a space at both ends
inline std::string words(const std::string& text)
{
    std::string out = " ";
    for (const char c : text) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '\'' || u >= 0x80)
            out += static_cast<char>(std::tolower(u));
        else if (out.back() != ' ')
            out += ' ';
    }
    if (out.back() != ' ')
        out += ' ';
    return out;
}

inline bool any(const std::string& w, std::initializer_list<const char*> of)
{
    for (const char* o : of)
        if (w.find(std::string(" ") + o + " ") != std::string::npos)
            return true;
    return false;
}

inline bool declines(const std::string& w)
{
    return w.find("n't ") != std::string::npos ||
           any(w, { "no", "not", "never", "later", "cannot", "rather", "wait", "nein", "nicht", "noch nicht" });
}

} // namespace consent_detail

inline bool sophiaAgreed(const std::string& said)
{
    const std::string w = consent_detail::words(said);
    return !consent_detail::declines(w) &&
           consent_detail::any(w, { "yes", "yeah", "okay", "all right", "alright", "of course", "come here",
                                    "come closer", "i want that", "i'd like that", "ja", "gern", "komm her" });
}

// "kiss", "hug" or "": what she asks him for in these words
inline std::string sophiaInvites(const std::string& said)
{
    const std::string w = consent_detail::words(said);
    if (consent_detail::declines(w))
        return {};
    if (consent_detail::any(w, { "kiss me", "let me kiss you", "küss mich" }))
        return "kiss";
    if (consent_detail::any(w, { "hold me", "hug me", "let me hold you", "let me hug you", "halt mich", "umarm mich" }))
        return "hug";
    return {};
}

} // namespace vf::game
