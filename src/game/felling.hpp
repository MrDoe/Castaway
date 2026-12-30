#pragma once
// Felling the trees of the wood (game.json "felling"). Pure rules, tested without a world:
// what a blow of the axe does to a tree, which way it falls, how it lies, and what is left
// of its cards (the bark and leaves one sees) and cells (its wood in the world) meanwhile.
// A tree keeps its number of cards for good, so that its stretch of the card buffer can be
// written over in place.
#include "voxel/grass_cards.hpp"

#include <glm/glm.hpp>

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace vf::game {

struct FellingDef {
    bool enabled = false;
    std::string trees;     // the file tools/isle_trees.py lists them in
    std::string ability = "chop"; // the axe: fells and limbs it
    std::string saw;              // cuts the lying stem into logs ("": the axe does that, too)
    std::string sawMissing;       // what he sees with the axe at a stem that wants sawing
    int blows = 8;         // until it falls
    int limbing = 3;       // blows that clear the lying stem of its crown
    int logs = 3;          // it is cut into so many
    int cut = 3;           // blows for each cut between two of them
    float height = 0.5f;   // m above the ground: the notch
    float fallSeconds = 2.6f;
    float sproutHours = 96.f; // until the stump's shoots are grown
    std::string prompt = "Take the log", her, animal; // the last two: who stands in its way
};

struct WoodCell {
    glm::ivec3 at { 0 };
    int mat = 0;
};
struct WoodTree {
    int id = 0;
    glm::vec3 foot { 0.f };
    float height = 0.f, radius = 0.f; // m, of the stem
    glm::vec3 fork { 0.f };           // where the stem ends and the limbs begin
    int first = 0, cards = 0;         // its stretch of the scenery's cards:
    int trunk = 0, roots = 0;         // the stem's come first, then the roots'
    std::vector<WoodCell> cells;
};
bool loadWood(const std::string& path, std::vector<WoodTree>& out);

// What has become of a tree he has laid the axe to (saved).
struct FelledTree {
    int tree = 0;       // WoodTree::id
    int blows = 0;
    float away = 0.f;   // yaw (rad) of the way the notch looks away from him, then the way it fell
    bool down = false;
    glm::vec3 butt { 0.f }; // the lying stem's thick end
    float pitch = 0.f;      // rad below the level that it lies at
    int cuts = 0;           // blows at the lying stem
    int taken = 0;          // a bit for each log carried off
    float at = 0.f;         // hours lived when it fell
};

glm::vec3 awayOf(float yaw); // (sin, 0, cos)

enum class Blow { None, Notched, Falls, Limbed, Cut, Parted };
Blow strikeTree(const FellingDef& def, FelledTree& f);
bool limbed(const FellingDef& def, const FelledTree& f);
// The tool that goes on with it: the axe, the saw, or "" once it is all logs.
std::string toolFor(const FellingDef& def, const FelledTree& f);
int cutsMade(const FellingDef& def, const FelledTree& f); // through the lying stem
// Log `i` lies loose and has not been carried off.
bool logLoose(const FellingDef& def, const FelledTree& f, int i);
bool allTaken(const FellingDef& def, const FelledTree& f);
int looseLogs(const FellingDef& def, const std::vector<FelledTree>& felled); // in the whole wood

// The way it falls: as near to `away` as the stems round it, the slope and what must not be
// hit allow. `ground`: the ground's height; `blocked`: something at this place that it must
// not fall on.
float fallAway(const WoodTree& tree, float away, const std::vector<WoodTree>& standing,
               const std::function<float(float, float)>& ground,
               const std::function<bool(glm::vec3)>& blocked);
// Lay it down that way: sets butt, pitch, away and down.
void layDown(const FellingDef& def, const WoodTree& tree, float away,
             const std::function<float(float, float)>& ground, FelledTree& f);

// The stem as he sees it where it lies, from the thick end to the thin one.
struct Stem {
    glm::vec3 a { 0.f }, b { 0.f };
    float ra = 0.f, rb = 0.f;
};
Stem lyingStem(const FellingDef& def, const WoodTree& tree, const FelledTree& f);

// Its cards now. `base`: its own stretch, as the tool wrote it. `fall`: 0 upright .. 1 lying,
// for a tree that is `down`. `hours`: lived so far.
std::vector<voxel::GrassCard> dressTree(const FellingDef& def, const WoodTree& tree,
                                        std::span<const voxel::GrassCard> base,
                                        const FelledTree& f, float fall, float hours);
// How far it has fallen `t` s after the last blow, 0..1: slowly at first, then with a crash.
float fallen(const FellingDef& def, float t);

// The cells its wood fills now: nothing while it is in the air.
std::vector<WoodCell> cellsNow(const FellingDef& def, const WoodTree& tree, const FelledTree& f,
                               bool inTheAir);

// What the crosshair is on. `log`: the loose log looked at, or -1; `dist`: m from the eye.
struct TreeAim {
    int tree = -1; // index in the wood
    int log = -1;
    float dist = 0.f;
};
TreeAim aimAtTree(const FellingDef& def, const std::vector<WoodTree>& wood,
                  const std::vector<FelledTree>& felled, glm::vec3 eye, glm::vec3 look, float reach);

} // namespace vf::game
