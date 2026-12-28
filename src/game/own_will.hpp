#pragma once
// Sophia's own will: what she thinks of things and stays with, what she wants to do
// first when he asks her for something, what counts as a good reason to change her
// mind, and a quarrel that is not over before they have talked it out. The rules say
// what she wants; the language model only finds the words (game.json sophia.will).
#include "game/game_data.hpp"
#include "game/game_state.hpp"
#include "game/sophia_intent.hpp"

#include <string>

namespace vf::game {

// Does he give a reason (words after "because", "so that", "before" ..., or something
// that is reason enough)? "Because I say so" is none.
bool givesReason(const SophWillDef& will, const std::string& his);

// What she thinks about what the talk is of, for a prompt: at most `most`.
std::string tasteWords(const SophWillDef& will, const GameState& state, const std::string& talk, size_t most = 2);
// One she has not told him yet ("told:taste:<id>"), or nullptr.
const SophTasteDef* tasteToTell(const SophWillDef& will, const GameState& state, uint32_t roll);

// He asks her for `asked` and she is in want of something herself: what she does
// before it, and which want that is. Nothing when it helps her anyway, is no way
// and no work, or cannot be stilled now.
struct SophFirst {
    const SophActionDef* act = nullptr;
    const SophFirstDef* def = nullptr;
};
SophFirst sophiaFirst(const GameData& data, const GameState& state, const SophNeedInput& in,
                      const SophActionDef& asked);

// She has said no to this for a reason that passes (sophia.will.later): she keeps it
// in mind. And later, when nothing speaks against it any more, is it time for it?
void putOff(const SophWillDef& will, GameState& state, const std::string& action, const std::string& reason);
bool takesUpAgain(const GameData& data, const GameState& state, const SophNeedInput& in);

// What `kind` (sophia.chat.regard; already counted in `state.regard`) does to a quarrel.
enum class QuarrelTurn { None, Begins, Sorry, Over };
QuarrelTurn quarrelHears(const GameData& data, GameState& state, const std::string& kind, const std::string& his);
// He was sorry and a night has passed: it is over without a word.
bool quarrelSlept(GameState& state);
// Told to the model while it lasts; with `now` instead: she says in this answer what has hurt her.
std::string quarrelWords(const SophWillDef& will, const SophQuarrel& quarrel, bool now);

// One sentence on what she wants at this moment, for the end of a prompt.
struct SophMoment {
    std::string doing;           // her order's plan or hint, "" = nothing
    std::string first, then;     // she sees to this before she does that
    std::string worst;           // the want she feels most (SophBodyDef::states), "" = she is well
    bool fire = false;           // sitting with him at the fire
    bool talks = false;          // they are talking
    int hearts = 0;
};
std::string momentWant(const GameState& state, const SophMoment& m);

} // namespace vf::game
