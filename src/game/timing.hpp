#pragma once
// The time Sophia takes when she talks: she thinks before she answers, takes a breath
// between two sentences, hesitates before something personal, is silent for a while at
// the fire and likes it, now and then makes a little slip, and does not talk on and on
// by herself (game.json sophia.timing). Rolls are 0..1.
#include "game/game_data.hpp"
#include "game/game_state.hpp"

#include <string>

namespace vf::game {

// Seconds from his last word to her first.
float thinkPause(const SophTimingDef& t, const std::string& his, float roll);
// ... and before a sentence of hers that is personal, more than that; 0 for any other.
float hesitates(const SophTimingDef& t, const std::string& sentence, const std::string& feel, float roll);
// ... and from one sentence to the next.
float breath(const SophTimingDef& t, float roll);

// Is she silent for a while now, side by side with him at the fire? The seconds, 0 = no.
// `chatty`: her mood (regardChatty); silence out of a bad mood is something else.
float silence(const SophTimingDef& t, const GameState& state, float chatty, float roll, float length);

// The slip she makes in this answer, or nullptr. `since`: s since the last one.
const SophSlipDef* slipNow(const SophTimingDef& t, const GameState& state, float since, float roll, float which);

// What she says without being spoken to. Each thing costs one; they come back with
// time, slowly when he takes none of it up.
struct OwnVoice {
    float left = -1.f; // < 0: as many as she may have
    int ignored = 0;   // things she has said since he last took one up
};
void ownVoiceTick(const SophTimingDef& t, OwnVoice& v, bool seated, float dt);
bool ownVoiceMay(const SophTimingDef& t, const OwnVoice& v);
void ownVoiceSpoke(const SophTimingDef& t, OwnVoice& v);
void ownVoiceHeard(const SophTimingDef& t, OwnVoice& v); // he answers her, or speaks to her

} // namespace vf::game
