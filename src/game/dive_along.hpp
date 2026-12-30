#pragma once
// Sophia dives with him on one breath: where she swims beside him, the room she
// keeps from rock and sand, her air, waiting for him, and her way home. Plain
// rules on a solid test, without the game. Headings: yaw 0 looks along +z,
// pi/2 along +x; pitch > 0 is up.
#include "game/game_data.hpp"
#include "voxel/collision.hpp"

#include <glm/glm.hpp>

#include <optional>
#include <vector>

namespace vf::game {

enum class DivePhase {
    Along,    // beside him
    Up,       // to the surface
    Breathes, // there, for a few breaths
    Waits,    // there, he is too far off
    Home,     // back the way she came, at the surface
    Ashore,   // where she went in: the dive is over
};

struct DiveBuddy {
    glm::vec3 pos { 0.f }, vel { 0.f }; // the middle of her body
    float yaw = 0.f, pitch = 0.f;
    float side = 1.f; // of him: 1 his right, -1 his left
    float air = 1.f;  // 0..1
    float t = 0.f;    // s in this phase (Waits: at the surface)
    DivePhase phase = DivePhase::Along;
    bool onHisLine = false;         // no room at his side
    std::vector<glm::vec3> trail;   // where he has been, a point each 0.25 m, 30 m of it
    std::vector<glm::vec2> wayHome; // x, z where she has been, from where she went in
    float line = 0.f;               // the way he is going; a mere look round does not change it
    float noRoom = 0.f, free = 0.f; // s: her side has had none, a side has been free again
    float stuck = 0.f;              // s she has not got on, though she would
    float hisLand = 0.f;            // s he has been out of the water
    bool goesHome = false;          // once she is up
    bool leftAlone = false;         // she has waited for him in vain and not told him so yet
};

struct DiveScene {
    glm::vec3 him { 0.f }, himVel { 0.f }; // the middle of his body (feet + 0.9)
    float himYaw = 0.f;
    bool himInWater = true;
    bool mustGo = false; // night, cold, tired, hurt
    bool comesUp = false; // something is amiss: up now, with air enough or not
    std::optional<glm::vec3> place; // where a lesson wants her, instead of his side
    float water = -0.9f;
    float edge = 51.2f; // half the width of the voxel square (m)
    vf::voxel::SolidTest solid;
};

// The middle of her body while she is at the surface, this far under it (m).
constexpr float kDiveSurface = 0.5f;

// Nothing solid within `room` of her, at three places along her body.
bool diveRoom(const vf::voxel::SolidTest& solid, glm::vec3 middle, float yaw, float pitch, float room);

// He left her out there: whether she tells him now, `apart` m from him. Once.
bool diveGoneTells(DiveBuddy& her, float apart, bool heIsUnder);

float diveAirSeconds(const SophDiveDef& def, int lessonsDone);

void diveBegin(DiveBuddy& her, glm::vec3 at, float yaw);
void diveStep(const SophDiveDef& def, DiveBuddy& her, const DiveScene& s, float airSeconds, float dt);

} // namespace vf::game
