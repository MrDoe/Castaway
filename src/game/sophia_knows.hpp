// What Sophia is told of the story: what she has seen, what he has told her, and
// nothing she cannot know (game.json sophia.story and sophia.topics).
#pragma once

#include "game/game_state.hpp"

#include <string>

namespace vf::game {

// The flag that says: `flag` happened without her, and he has not spoken of it yet.
std::string unseenFlag(const std::string& flag);

// What has happened so far, as far as she knows it.
std::string storyWords(const GameData& data, const GameState& state);

// Can this be talked about now, and has it not been yet?
bool topicOpen(const GameData& data, const GameState& state, const SophTopicDef& topic);

// The first open topic, as what she could bring up herself. "" = there is none.
std::string topicNotes(const GameData& data, const GameState& state);

// Do these words settle the topic? `his`: he said them, not she.
bool topicTold(const SophTopicDef& topic, const std::string& said, bool his);

} // namespace vf::game
