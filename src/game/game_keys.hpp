#pragma once
#include <glm/glm.hpp>

namespace vf::game {

// What the player is asking for this frame. Movement is held state; the
// actions are edges the update consumes once.
struct GameKeys {
    glm::vec2 move { 0.f };
    bool run = false, jump = false, dive = false;
    bool use = false, dig = false, torch = false, pause = false, drink = false, meal = false;
    bool call = false; // call Sophia over (the data's come order)
    bool sex = false;  // Ctrl+X: the hidden beach scene (see game_update.cpp)
    bool talk = false; // a line to say to her on the way
    bool arrowUp = false, arrowDown = false; // his legs while he types it
    bool kiss = false; // K: kiss her, lying beside her in the loft bed
    bool fullscreen = false;
    bool book = false;  // the mission book opens or closes
    bool console = false; // the test console (F1, ^) opens or closes
    bool bag = false;   // the bag (inventory) opens or closes
    int slot = 0;       // a tool slot asked for, 1 = the first tool; 0 = none
    int wheel = 0;      // +1 / -1: the next or previous tool
    glm::vec2 look { 0.f }; // a gamepad's right stick, -1..1
};

// While he types to her every letter is text: of the keys only `pause` (Esc
// closes the field) and a gamepad's look go on to the game.
inline GameKeys whileTyping(const GameKeys& keys)
{
    GameKeys only;
    only.pause = keys.pause;
    only.look = keys.look;
    return only;
}

} // namespace vf::game
