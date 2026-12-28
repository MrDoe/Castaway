#pragma once
// What Sophia keeps of her talks with the player: short facts, each of a kind,
// made by the language model when a talk has come to rest and kept in the save.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vf::game {

struct SophFact {
    std::string kind = "together"; // person promise open broken quarrel together
    std::string text;
    int told = 0;     // times she has come back to it by herself
    std::string feel; // how she felt about it (an id of sophia.feelings), "" for a plain fact
    float at = -1.f;  // when, in hours since the first morning (GameState::hoursLived), -1 unknown
};

bool factKindKnown(const std::string& kind);

// Keep it. One that says nearly the same as an older one of its kind takes that
// one's place; over `cap` the least important kind loses its oldest. True when
// it says that something he had promised is done.
bool rememberFact(std::vector<SophFact>& memory, SophFact fact, size_t cap = 40);

// The model's answer, "kind: sentence" on each line; anything else is dropped.
std::vector<SophFact> parseFacts(const std::string& modelText);

// All of it for a prompt, by kind ("" when she knows nothing); with `now` (hours)
// it says how long ago. `lasting`: only what she always has in mind, not the moments.
std::string factsInWords(const std::vector<SophFact>& memory, float now = -1.f, bool lasting = false);

// The moments and quarrels that fit what is being said, at most `most`, for a prompt.
std::string fittingMoments(const std::vector<SophFact>& memory, const std::string& said, float now, size_t most = 3);

// What she comes back to by herself: what is open or was promised, twice at most and
// not at once; a day later a moment that has touched her, once. A promise of his that
// has waited since yesterday goes first. The index, or -1.
int factToBringUp(const std::vector<SophFact>& memory, uint32_t roll, float now = -1.f);

// Did he promise it (and not she)?
bool hisPromise(const SophFact& fact);
// The promise of his to go somewhere with her that being at this place keeps, or -1.
int promiseOfPlace(const std::vector<SophFact>& memory, const std::vector<std::string>& placeWords);
// It is done: gone from what is promised, and a good memory.
void keepPromise(std::vector<SophFact>& memory, int index, float now);
// The next promise he has let go: she has reminded him twice, and two days are over.
// It becomes a thing he did not do. The index, or -1.
int breakPromise(std::vector<SophFact>& memory, float now);

} // namespace vf::game
