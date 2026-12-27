#pragma once
// What Sophia keeps of her talks with the player: short facts, each of a kind,
// made by the language model when a talk has come to rest and kept in the save.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vf::game {

struct SophFact {
    std::string kind = "together"; // person promise open quarrel together
    std::string text;
    int told = 0; // times she has come back to it by herself
};

bool factKindKnown(const std::string& kind);

// Keep it. One that says nearly the same as an older one of its kind takes that
// one's place; over `cap` the least important kind loses its oldest.
void rememberFact(std::vector<SophFact>& memory, SophFact fact, size_t cap = 40);

// The model's answer, "kind: sentence" on each line; anything else is dropped.
std::vector<SophFact> parseFacts(const std::string& modelText);

// All of it for a prompt, by kind ("" when she knows nothing).
std::string factsInWords(const std::vector<SophFact>& memory);

// Something he meant to tell or that was promised, for her to come back to, at
// most twice each. The index, or -1.
int factToBringUp(const std::vector<SophFact>& memory, uint32_t roll);

} // namespace vf::game
