#pragma once
// How Sophia comes to think of the player from what he says to her: each of his
// sentences is one kind of thing (game.json sophia.chat.regard.kinds), each kind
// moves her a little, and the same kind over and over moves her less, or the
// other way. The notes are kept in the save and told to the model.
#include "game/game_data.hpp"
#include "game/game_state.hpp"

#include <string>

namespace vf::game {

// The plain reading of a sentence, when no model judges it: a kind, "" for none.
std::string regardFromWords(const SophRegardDef& def, const std::string& text);

// The model's verdict and the plain reading together: unkind words and
// compliments are what they are, whatever the model makes of them.
// With `flags` (GameState::flags), a kind that no longer counts for her is plain talk
// (SophRegardKind::until).
std::string regardKind(const SophRegardDef& def, const std::string& verdict,
                       const std::string& text, const std::set<std::string>* flags = nullptr);

// May she do this now? What answers unkindness (a reaction with a `he`: she walks
// off) only when his words were that, or while she is cool towards him.
bool regardLetsHerGo(const GameData& d, const SophiaRegard& regard, const std::string& deed,
                     const std::string& verdict, const std::string& his);

// Is this an apology (a kind that counts `once`), and nothing worse besides?
bool regardMakesUp(const SophRegardDef& def, const std::string& text);

// Where a measure stands, in percent.
float regardLevel(const SophRegardDef& def, const SophiaRegard& regard, const std::string& measure);

// Is she cool towards him: hurt, and he has not made up for it?
bool regardCool(const SophRegardDef& def, const SophiaRegard& regard);

// How talkative she is, 0 (hardly a word) .. 1 (in the best of moods): her spirits,
// less what he has annoyed her; hurt, she says no more than she must.
float regardChatty(const SophRegardDef& def, const SophiaRegard& regard, float spirit);

// How far she smiles, 0..1, when `want` is what the moment is worth: not at all while she despairs
// (`spirit`), and a broad smile settles to a lighter one after a moment (`since`, seconds it has lasted).
// Up to 0.42 her lips stay together, beyond that they part (glb_mesh.vert).
float sophiaSmiles(float want, float spirit, float since);

// How unhappy she looks, 0..1: by her spirits (all of it after the wreck, gone once she is
// halfway up again), by what she feels as she speaks, and a little as long as a quarrel stands.
float sophiaSorrow(float spirit, float feels, bool sore);
// The seconds she keeps quiet of her own accord, for that mood.
inline float chattyPause(float seconds, float chatty) { return seconds * (2.4f - 1.8f * chatty); }

// Time passes: annoyance and the like wear off, and each deed of the affinity
// table whose flag holds counts once. True when a deed was counted.
bool regardAdvance(const GameData& d, GameState& state, float dt);

// How many hearts her affection comes to, 0..3. A heart once won is only lost a
// good way under the line it was won at (`now` = the hearts he has).
int regardHearts(const GameData& d, float affection, int now);

// What one more of this kind does to her affection now, in percent. The more he
// annoys her, the less any good word is worth.
float regardWorth(const SophRegardDef& def, const SophiaRegard& regard, const std::string& kind);

// Note it down and move her; returns what it was worth.
float regardNote(const SophRegardDef& def, SophiaRegard& regard, const std::string& kind,
                 const std::string& words, float clock);

// What she has noticed about him, for the model ("" before the first note).
std::string regardWords(const SophRegardDef& def, const SophiaRegard& regard,
                        const std::set<std::string>* flags = nullptr);

} // namespace vf::game
