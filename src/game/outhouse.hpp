#pragma once
// The outhouse the two of them build (game.json "outhouse"). Pure rules over a cell query:
// where it may stand, when the pit under it is deep enough, and how the ground round the
// pit is levelled before the first log lies.
#include "game/dig.hpp"

#include <glm/glm.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vf::game {

struct OuthouseDef {
    bool enabled = false;
    std::string mission;          // begins with the flag `wanted`: she has asked for one, once they
    std::string wanted;           // have slept a night here and `after` holds
    std::vector<std::string> after;
    std::string asks;
    std::vector<int> ground { 0, 1, 8, 2 }; // what the pit may be dug in
    float depth = 0.6f;           // m the pit goes down
    float half = 0.7f;            // m from the middle to the hut's walls
    float slope = 0.35f;          // m the ground may rise under it
    float back = 0.32f;           // m from the middle back to the pit, which lies under the seat
    // Where it must not stand: places (x, z, radius) and what she says to that.
    struct Off {
        glm::vec2 at { 0.f };
        float radius = 0.f;
        std::string says;
    };
    std::vector<Off> off;
    std::string sand, steep, cramped; // and to a beach, a slope, a tree in the way
    std::string well;                 // and beside their own well
    // What each log of a felled tree adds; `at`: the middle of the model's base, from the
    // middle of the hut's floor, the door toward -z (tools/player_hands/outhouse.py prints them).
    struct Part {
        std::string file;
        glm::vec3 at { 0.f };
        std::string says;             // what he sees when it stands
        std::string hers;             // and what she says when it was she who built it in
        bool tied = false;            // with rope, too
    };
    std::vector<Part> stages;
    Part door;                        // comes with the last of them
    glm::vec2 hinge { 0.f };          // its upright axis, from the middle of the floor
    float swing = 100.f;              // degrees it opens
    // What is said on the way: she about the place he has found, he about a pit not yet deep
    // enough and about logs from the woodpile, she when it stands.
    std::string good, deeper, shortLogs, thanks;
    std::vector<std::string> needs; // to nail and tie the logs with ("item:rope"),
    std::string missing;            // what he is told without it,
    std::map<std::string, std::string> missingEach; // and without which
    std::string hammer;             // the item in his hand meanwhile
    int blows = 5;                  // of it for each log
    std::string herWork;            // she has built one in: "{}" of "{}"
    // She uses it, too (an action of hers), so many seconds behind the shut door.
    std::string action;
    float stays = 40.f;
    std::string waits;                 // he is in it himself
    std::vector<std::string> occupied; // to a knock
    std::vector<std::string> barges;   // he pulls at the door without one,
    std::vector<std::string> again;    // and after one
};

enum class PitPlace { Good, Sand, Steep, Cramped, Off };
struct PitJudged {
    PitPlace place = PitPlace::Good;
    int off = -1;           // index into OuthouseDef::off
};
// May it stand over the cell `at`, by the ground round about?
PitJudged judgePlace(const CellQuery& query, glm::ivec3 at, const OuthouseDef& def);
const std::string& placeWords(const OuthouseDef& def, const PitJudged& judged); // "" for a good one

struct PitSite {
    glm::ivec3 centre { 0 }; // the pit's middle column; y = the ground's top cell round it
    float yaw = 0.f;         // rad the hut is turned
};
// The hole at `dug`, once it is deep and wide enough.
std::optional<PitSite> findPit(const CellQuery& query, glm::ivec3 dug, const OuthouseDef& def);

struct PitLevel {
    std::vector<glm::ivec3> fill, clear; // earth put back beside the pit, and taken off
};
PitLevel levelPit(const CellQuery& query, const PitSite& site, const OuthouseDef& def);

// The hut's own frame (the middle of its floor, the door toward -z) and the world.
glm::vec3 outhouseAt(const PitSite& site, const OuthouseDef& def);
glm::vec3 houseToWorld(const PitSite& site, const OuthouseDef& def, glm::vec3 local);
glm::vec3 worldToHouse(const PitSite& site, const OuthouseDef& def, glm::vec3 world);
float doorTowards(const PitSite& site, glm::vec2 him); // the yaw that turns its door to him

// He nails a log fast.
inline constexpr float kNailStroke = 0.62f, kNailHit = 0.55f; // s for one blow, and the part of it until it strikes
struct Nailing {
    float t = -1.f; // s since he began; -1: not now
    bool on() const { return t >= 0.f; }
};
enum class NailBlow { None, Swings, Hits };
// What happens in the next `dt`: his arm goes up, or the hammer strikes. `leaves`: he walks off.
NailBlow nailBlow(Nailing& n, int blows, float dt, bool leaves);

} // namespace vf::game
