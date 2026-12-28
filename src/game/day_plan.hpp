#pragma once
// What Sophia means to do today. In the morning she makes a plan out of what the two
// of them need, how she feels, and a project of her own that goes on for days
// (game.json sophia.projects). The rules decide what; the language model only finds
// the words for it. She goes on without him, and is glad when he helps.
#include "game/game_data.hpp"
#include "game/game_state.hpp"
#include "game/sophia_intent.hpp"

#include <string>
#include <vector>

namespace vf::game {

// The step of a project that is next: its action, or nullptr when the project is
// done or does not go on yet.
const SophActionDef* projectStep(const GameData& data, const GameState& state, const SophProjectDef& project);
// Is this action a step of a project?
const SophProjectDef* projectOf(const GameData& data, const std::string& action);

// Is it time for a new plan: another day, she is over the first talk, and it is day?
bool planDue(const GameState& state, const SophNeedInput& in);
// Today's: at most one step of a project (not when she is worn out or in despair),
// then what is needed most, three things in all. Too low for any of it: no plan yet (day -1).
SophPlan makePlan(const GameData& data, const GameState& state, const SophNeedInput& in);
// She has done this. True when it stood in the plan.
bool planDone(SophPlan& plan, const std::string& action);
// The plan for a prompt ("" without one): what is left, what is done, how far the project is.
std::string planWords(const GameData& data, const GameState& state);

} // namespace vf::game
