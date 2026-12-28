// What goes on in Sophia (game.json sophia.heart) and her round from door to door
// (SophActionDef::visit): which of it holds now. No engine in here.
#pragma once

#include "game/game_data.hpp"
#include "game/game_state.hpp"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace vf {
namespace game {

// `cool`: he has hurt her and not made up for it (regardCool).
bool sophiaWhen(const SophWhen& when, const GameState& state, float hour, bool cool);

// How it is with her now, for the model ("" = nothing said about it).
std::string heartWords(const GameData& data, const GameState& state, float hour, bool cool);

// The moment that is due, or null: he is `dist` m away, she has had nothing to do for `idle` s.
const SophHeartDef::Moment* heartMoment(const GameData& data, const GameState& state, float hour, bool cool,
                                        float dist, float idle);

// What she holds against him begins (true: just now), and what he has done since for
// them both counts once (the flags; empty: nothing new).
bool grudgeBegins(const GameData& data, GameState& state);
std::vector<std::string> grudgeAmends(const GameData& data, GameState& state);
// She has not forgiven him yet.
bool holdsGrudge(const GameData& data, const GameState& state);

// The stop to go to: the first that holds, at a door she has not `been` at. `doorOpen`
// tells how a door stands. visit.size() = none is left.
size_t visitNext(const std::vector<SophStopDef>& visit, const std::set<std::string>& been,
                 const std::function<bool(const std::string&)>& doorOpen, const GameState& state, float hour, bool cool);

} // namespace game
} // namespace vf
