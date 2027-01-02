// Game mode: start-up, the per-frame update that replaces the editor's camera
// and input slices, interaction and the effects on the world. Every rule comes
// from src/game/; every scenery fact comes from <scenery>/game.json.
#include "app/app.hpp"
#include "app/game/player_work.hpp"

#include "app/sun_angles.hpp"
#include "app/ui/sun_time.hpp"
#include "app/world/store_overlay.hpp"
#include "game/gamepad.hpp"
#include "game/dig.hpp"
#include "game/sophia_regard.hpp"
#include "game/well.hpp"
#include "voxel/micro_field.hpp"
#include "voxel/picking.hpp"
#include "voxel/worldfile.hpp"

#include <imgui.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include <glm/gtc/quaternion.hpp>

#include "app/game/game_helpers.hpp"

namespace vf {
namespace app {


using namespace game_detail;

// Her fingers round what she holds, on top of whatever pose she has: the tracks
// of the clip its grip names ("hand"), eased in and out. Empty hands are never
// stretched flat: standing and walking her fingers are a little bent. The bones hang
// from the hand, so nothing else moves.
void App::sophiaCloseHand(vf::voxel::MicroBehaviour& b, float dt)
{
    SophiaMind& m = m_game.mind;
    m.fist = std::clamp(m.fist + (m.fistWant.empty() ? -4.f : 5.f) * dt, 0.f, 1.f);
    m.leftHand = std::clamp(m.leftHand + (m.leftWant > 0.f ? 5.f : -4.f) * dt, 0.f, 1.f);
    if (!m.fistWant.empty())
        m.fistClip = m.fistWant;
    const vf::game::SophStandsDef& stands = m_game.data.sophiaStands;
    const bool free = !(b.clip && b.clipActive) && !m_game.staging && !sophiaLying();
    m.loose = std::clamp(m.loose + (free ? 2.5f : -4.f) * dt, 0.f, 1.f);
    if (b.boneRot.size() != b.rig.bones.size() || b.boneXform.size() != b.boneRot.size() ||
        size_t(m_sophiaMicro) >= m_microClips.size())
        return;
    for (const auto& clip : m_microClips[size_t(m_sophiaMicro)]) {
        const vf::voxel::MicroClip& c = *clip;
        const auto eased = [](float x) { return x * x * (3.f - 2.f * x); };
        const float held = eased(c.name == m.fistClip ? m.fist
                                 : c.name == m.fistLeft ? std::max(m.axeBoth, m.leftHand) : 0.f);
        const bool hand = std::find(stands.hands.begin(), stands.hands.end(), c.name) != stands.hands.end();
        const float w = std::max(held, hand ? stands.loose * eased(m.loose) : 0.f);
        if (w <= 0.f)
            continue;
        for (size_t k = 0; k < b.rig.bones.size(); ++k) {
            const vf::voxel::MicroBone& bone = b.rig.bones[k];
            if (bone.role != vf::voxel::BoneRole::Finger || bone.parent < 0)
                continue;
            const auto track = std::find_if(c.tracks.begin(), c.tracks.end(),
                                            [&](const vf::voxel::BoneTrack& t) { return t.boneId == bone.id; });
            if (track == c.tracks.end()) // (the other hand's)
                continue;
            const glm::mat3 local = glm::mat3_cast(
                glm::slerp(glm::quat(1.f, 0.f, 0.f, 0.f),
                           glm::quat_cast(vf::voxel::boneEulerMatrix(vf::voxel::sampleTrackEuler(track->keys, 0.f))), w));
            const glm::mat3& hand = b.boneRot[size_t(bone.parent)];
            b.boneXform[k] = hand * (bone.a - local * bone.a) + b.boneXform[size_t(bone.parent)];
            b.boneRot[k] = hand * local;
        }
    }
}

void App::sophiaHoldTool()
{
    SophiaMind& m = m_game.mind;
    m.fistWant.clear();
    if (m_sophiaMicro < 0 || m_sophiaMicro >= int(m_microBehaviours.size()))
        return;
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    // her right forearm: the one on the -x side of a body facing +z
    int arm = -1;
    for (size_t k = 0; k < b.rig.bones.size(); ++k)
        if (b.rig.bones[k].name.rfind("forearm", 0) == 0 && b.rig.bones[k].a.x < b.rig.center.x)
            arm = int(k);
    int wrist = -1; // her right hand
    for (size_t k = 0; k < b.rig.bones.size(); ++k)
        if (b.rig.bones[k].name.rfind("hand", 0) == 0 && b.rig.bones[k].a.x < b.rig.center.x)
            wrist = int(k);
    m.leftWant = 0.f;
    if (m.phase == SophiaMind::Phase::Working && m.order == m.visit.order) { // at a door
        m.fistWant = m.visit.hand;
        m.leftWant = m.visit.clipLeft > 0.f && !m.fistLeft.empty() ? 1.f : 0.f;
    }
    if (m.cob > 0.55f) // the cob he gives her
        m.fistWant = m_game.data.fire.roast.fist;
    // the strap of her bag, or what she looks for in it
    if (m.bag.clip >= 0.f)
        for (const auto& [from, to] : m_game.data.sophiaBag.fists)
            if (m.bag.clip >= from && m.bag.clip < to)
                for (const vf::game::SophActionDef& a : m_game.data.sophiaActions)
                    if (a.id == m_game.data.sophiaBag.brushOf)
                        m.fistWant = a.gripHand;
    int slot = 0;
    for (const vf::game::SophActionDef& a : m_game.data.sophiaActions)
        for (const std::string* what : sophiaThings(a)) {
            const std::string& file = *what;
            const bool back = what == &a.carry, load = what == &a.load;
            if (file.empty())
                continue;
            const float z = kHeldParking.z + sophiaSlotZ(slot++);
            for (size_t i = 0; i < m_microOccluders.size(); ++i) {
                const vf::voxel::MicroOccluder& o = m_microOccluders[i];
                glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                               0.5f * (o.aabbMin.z + o.aabbMax.z));
                if (const auto box = m_glbBoxes.find(int(i)); box != m_glbBoxes.end())
                    base = box->second.first + box->second.second * glm::vec3(0.5f, 0.f, 0.5f);
                if (o.layerFile != file || base.x > -40.f ||
                    std::abs(base.z - z) > 0.5f * kSophiaSlot)
                    continue;
                if (what == &a.offers) { // held out to an animal (milking.cpp)
                    glm::vec3 at;
                    glm::mat3 turn(1.f);
                    const bool now = m.order == a.id && milkCarrotAt(a, at, turn);
                    m_microSvoPass.setWorldAnimation(i, now ? at - base : glm::vec3(0.f), turn, base, now);
                    if (now && m_game.milking.offersLeft) {
                        m.fistLeft = a.gripLeft;
                        m.leftWant = 1.f;
                    } else if (now) {
                        m.fistWant = a.gripHand;
                    }
                    continue;
                }
                if (what != &a.tool && !back && !load) { // stands beside her while she works
                    const size_t k = size_t(what - a.stands.data());
                    glm::vec3 foot;
                    glm::mat3 turn;
                    constexpr float kFull = 18.f; // turns of her hands (milking.cpp)
                    const bool now = m.order == a.id && milkBucketAt(foot, turn) &&
                                     std::min(size_t(float(a.stands.size()) * m_game.milking.turn / kFull), a.stands.size() - 1) == k;
                    m_microSvoPass.setWorldAnimation(i, now ? foot - base : glm::vec3(0.f), now ? turn : glm::mat3(1.f), base, now);
                    if (now) {
                        m.fistWant = a.gripHand; // round what she works at
                        m.fistLeft = a.gripLeft;
                        m.leftWant = 1.f;
                    }
                    continue;
                }
                // what she takes out of her bag, while she holds it up
                const vf::game::SophBagDef& pouch = m_game.data.sophiaBag;
                const bool outOfBag = !back && m.bag.found && m.bag.clip >= pouch.brushFrom &&
                                      m.bag.clip < pouch.brushTo && a.id == pouch.brushOf;
                // what she brings is gone from her hand once it is handed over
                // (a tool there is one of: while she has it; logs from the pile: on the way)
                // (stones she has in her hand from the first she picks up until the last lies)
                const bool show = (load ? m.order == a.id && ((m.phase == SophiaMind::Phase::Going && m.logsLeft > 0) ||
                                          (a.trips > 0 && (m.phase == SophiaMind::Phase::Working ||
                                                           (m.phase == SophiaMind::Phase::Fetching && m.t > 2.f))))
                                   : !back && !a.uses.empty() ? m.holds == a.uses && (m.order == a.id || m.holdsHis)
                                   : outOfBag || (m.order == a.id && m.bag.clip < 0.f &&
                                  (m.phase == SophiaMind::Phase::Returning) == back &&
                                  (back || (a.stands.empty() ? !a.toolThere || m.phase == SophiaMind::Phase::Working
                                                             : m.phase == SophiaMind::Phase::Going)) &&
                                  // (no bottle found yet: she drinks out of her hands)
                                  (!a.eases.count("thirsty") || m_game.state.bottleHers()) &&
                                  // (what is hers she keeps in her hand until she is with him)
                                  (!back || m_game.sophiaBrings()))) &&
                                  arm >= 0 && b.boneRot.size() == b.rig.bones.size();
                if (!show) {
                    m_microSvoPass.setWorldAnimation(i, glm::vec3(0.f), glm::mat3(1.f), base,
                                                     false);
                    continue;
                }
                if (load) { // under her left arm
                    glm::mat4 M = sophiaLoadAt(b);
                    if (const auto box = m_glbBoxes.find(int(i)); box != m_glbBoxes.end()) // (a long one by its middle)
                        M[3] -= M[1] * std::max(0.f, 0.45f * (box->second.second.y - 0.32f));
                    m_microSvoPass.setWorldAnimation(i, glm::vec3(M[3]) - base, glm::mat3(M), base, true);
                    continue;
                }
                m.fistWant = a.gripHand;
                const glm::mat3 swing = b.renderRot() * b.boneRot[size_t(arm)];
                const glm::vec3 hand =
                    b.toWorld(b.boneRot[size_t(arm)] * b.rig.bones[size_t(arm)].b +
                              b.boneXform[size_t(arm)]);
                glm::mat3 R = b.renderRot(); // carried: upright, turned with her
                glm::vec3 grip(0.f, 0.06f, 0.f);
                if (const auto box = m_glbBoxes.find(int(i)); !a.stands.empty() && box != m_glbBoxes.end())
                    grip.y = box->second.second.y - 0.012f; // by its handle
                if (!back && a.clip == "chop") {
                    glm::vec3 haft = swing * glm::normalize(glm::vec3(0.f, 0.25f, 1.f));
                    glm::vec3 side = swing * glm::vec3(1.f, 0.f, 0.f);
                    grip = glm::vec3(0.f, 0.12f, 0.f);
                    R = glm::mat3(side, haft, glm::normalize(glm::cross(side, haft)));
                }
                glm::vec3 at = hand;
                if (!back && a.clip == "chop" && m.axeBoth > 0.f) { // from one hand into both, and back
                    const float w = m.axeBoth * m.axeBoth * (3.f - 2.f * m.axeBoth);
                    R = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(R)),
                                                  glm::normalize(glm::quat_cast(b.renderRot() * m.axeTurn)), w));
                    at = glm::mix(at - R * grip, b.toWorld(m.axeEnd), w);
                    grip = glm::vec3(0.f);
                }
                // what has a grip of its own lies in the hand and turns with the wrist
                if (a.hasGrip && wrist >= 0) {
                    const glm::mat3& held = b.boneRot[size_t(wrist)];
                    at = b.toWorld(held * (b.rig.bones[size_t(wrist)].a + sophiaSize(b.scale) * a.gripAt) + b.boneXform[size_t(wrist)]);
                    R = b.renderRot() * held * vf::voxel::boneEulerMatrix(a.gripTurn);
                    grip = glm::vec3(0.f);
                }
                m_microSvoPass.setWorldAnimation(i, at - base - R * grip, R, base, true);
            }
        }
}


void App::gameUpdateHeld(float dt)
{
    GameRuntime& g = m_game;
    g.swing += dt;
    if (g.heldWorld.empty()) {
        for (const vf::game::ItemDef& item : g.data.items) {
            if (item.held.empty())
                continue;
            for (size_t i = 0; i < m_microOccluders.size(); ++i)
                if (m_microOccluders[i].layerFile == item.held &&
                    m_microOccluders[i].aabbMin.x < -40.f &&
                    m_microOccluders[i].aabbMin.z < kHeldParking.z + 0.5f * kSophiaToolRow)
                    g.heldWorld[item.id] = i;
        }
        if (g.heldWorld.empty())
            return;
    }
    const bool visible = g.worldReady && !g.reloadPending &&
                         (g.screen == GameScreen::Playing || g.screen == GameScreen::Inventory);
    // what is not in a hand waits out of sight; what is, the body's own hands
    // hold (player_work.cpp)
    for (const auto& [id, index] : g.heldWorld) {
        const vf::game::ItemDef* item = g.data.item(id);
        const vf::voxel::MicroOccluder& o = m_microOccluders[index];
        const glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                             0.5f * (o.aabbMin.z + o.aabbMax.z));
        const bool inHand = item && !item->tool.empty() && id == g.state.equipped &&
                            g.state.heldTool(g.data) == item->tool;
        const bool torch = item && item->tool.empty() && g.state.torchOn &&
                           std::find(item->grants.begin(), item->grants.end(), "torch") !=
                               item->grants.end();
        if (!visible || (!inHand && !torch))
            m_microSvoPass.setWorldAnimation(index, glm::vec3(0.f), glm::mat3(1.f), base, false);
    }
}


void App::gameToggleTorch()
{
    GameRuntime& g = m_game;
    if (!g.state.can("torch"))
        return;
    if (!g.state.torchOn) // lit with what the torch's item names (a lighter)
        for (const vf::game::ItemDef& item : g.data.items)
            if (std::find(item.grants.begin(), item.grants.end(), "torch") != item.grants.end())
                for (const std::string& n : item.lightNeeds)
                    if (!g.state.has(n)) {
                        g.audio.play("click");
                        gameMessage(item.lightMissing);
                        return;
                    }
    g.state.torchOn = !g.state.torchOn;
    g.audio.playOr(g.state.torchOn ? "lighter" : "click", "click");
    if (g.state.torchOn)
        gameSay("torch_on", 120.f);
    spdlog::info("game: torch {}", g.state.torchOn ? "on" : "off");
}

// The breath: it drains with the head below the surface and comes back above it. Out of air
// he strikes for the surface (a panic stroke, see Player::step), gasps, and is fine; there is
// no drowning, only the scare. What he says about the water is a few firsts, said once.

void App::gameAdvanceBreath(float dt)
{
    GameRuntime& g = m_game;
    const vf::game::DiveDef& d = g.data.dive;
    if (!d.enabled)
        return;
    const auto first = [&](const char* event) {
        const std::string flag = std::string("said:") + event;
        if (g.state.has(flag))
            return;
        g.state.flags.insert(flag);
        gameSay(event, 0.f);
    };
    const float eye = g.player.pos.y + g.data.player.eye - g.player.stoop;
    const bool under = g.player.inWater && eye < g.data.player.waterLevel - 0.08f;
    if (g.player.inWater && g.player.pos.y < g.data.player.waterLevel - 1.0f)
        first("swim_first");
    if (under) {
        sophiaLesson() ? void() : first("dive_first"); // (in a lesson the lesson speaks)
        g.underTime += dt;
        g.air = std::max(0.f, g.air - dt / d.airSeconds);
        if (g.air < 0.3f)
            gameSay("breath_low", 14.f);
        if (g.air <= 0.f)
            g.panic = true;
    } else {
        if (g.underTime > 5.f)
            gameSay(g.panic ? "gasp" : "surface", 20.f);
        g.underTime = 0.f;
        g.panic = false;
        g.air = std::min(1.f, g.air + dt / d.recoverSeconds);
    }
}

// A mission that has just opened or been finished says so, once (the flags
// keep it in the save).

void App::gameCheckMissions()
{
    GameRuntime& g = m_game;
    for (const vf::game::MissionDef& m : g.data.missions) {
        const std::string seen = "mission:" + m.id + ":open", done = "mission:" + m.id + ":done";
        if (g.state.missionOpen(g.data, m) && !g.state.has(seen)) {
            g.state.flags.insert(seen);
            gameSay("mission_open_" + m.id, 30.f);
            if (m.id != "main") {
                gameMessage("New mission: " + m.title + "  (J)");
                g.audio.play("pickup");
            }
        }
        if (g.state.has(seen) && g.state.missionDone(g.data, m) && !g.state.has(done)) {
            g.state.flags.insert(done);
            gameSay("mission_done_" + m.id, 30.f);
            gameMessage("Mission complete: " + m.title);
        }
    }
}


bool App::gameEquip(const std::string& itemId, bool toggle)
{
    GameRuntime& g = m_game;
    if (toggle && g.state.equipped == itemId && g.state.heldTool(g.data) != "") {
        g.state.unequip();
        g.audio.play("click");
        gameMessage("Your hands are free.");
        gameSave();
        return true;
    }
    if (!g.state.equip(g.data, itemId))
        return false;
    g.audio.play("click");
    if (const vf::game::ItemDef* item = g.data.item(itemId))
        gameMessage(item->toolName + " in your hand.");
    gameSave();
    return true;
}


GameKeys App::gamePollKeys()
{
    GameKeys k;
    if (m_game.headless)
        return k;
    const auto down = [&](int key) { return m_window.keyPressed(key); };
    k.move.y = float(down(GLFW_KEY_W) || down(GLFW_KEY_UP)) -
               float(down(GLFW_KEY_S) || down(GLFW_KEY_DOWN));
    k.move.x = float(down(GLFW_KEY_D) || down(GLFW_KEY_RIGHT)) -
               float(down(GLFW_KEY_A) || down(GLFW_KEY_LEFT));
    k.run = down(GLFW_KEY_LEFT_SHIFT) || down(GLFW_KEY_RIGHT_SHIFT);
    k.jump = down(GLFW_KEY_SPACE);
    k.dive = down(GLFW_KEY_C) || down(GLFW_KEY_LEFT_CONTROL);
    k.use = down(GLFW_KEY_E) || down(GLFW_KEY_ENTER);
    k.torch = down(GLFW_KEY_L);
    k.drink = down(GLFW_KEY_Q);
    k.meal = down(GLFW_KEY_F);
    k.call = down(GLFW_KEY_V); // call Sophia over
    k.sex = (down(GLFW_KEY_LEFT_CONTROL) || down(GLFW_KEY_RIGHT_CONTROL)) && down(GLFW_KEY_X);
    k.talk = down(GLFW_KEY_T);
    k.kiss = down(GLFW_KEY_K);
    k.arrowUp = down(GLFW_KEY_UP);
    k.arrowDown = down(GLFW_KEY_DOWN);
    k.pause = down(GLFW_KEY_ESCAPE);
    k.fullscreen = down(GLFW_KEY_F11);
    k.bag = down(GLFW_KEY_I) || down(GLFW_KEY_TAB);
    k.book = down(GLFW_KEY_J);
    k.console = down(GLFW_KEY_F1) || down(GLFW_KEY_GRAVE_ACCENT);
    for (int n = 0; n < 9; ++n)
        if (down(GLFW_KEY_1 + n))
            k.slot = n + 1;
    // the wheel changes the tool in the hand, like the number keys
    if (m_window.mouseCaptured()) {
        const float wheel = ImGui::GetIO().MouseWheel;
        k.wheel = wheel > 0.f ? 1 : wheel < 0.f ? -1 : 0;
    }
    // the button only digs while it belongs to the game, not to a menu
    k.dig = m_game.toolButton.works(m_window.mouseDown(GLFW_MOUSE_BUTTON_LEFT), m_window.mouseCaptured());
    gameAddPad(k);
    return k;
}

// The first gamepad plugged in adds to what the keys ask for (game/gamepad.hpp).

bool App::gameAddPad(GameKeys& k)
{
#ifdef VF_MOBILE
    (void)k; // the phone has no GLFW, and its own touch controls
    return false;
#else
    for (int jid = GLFW_JOYSTICK_1; jid <= GLFW_JOYSTICK_LAST; ++jid) {
        GLFWgamepadstate s;
        if (!glfwJoystickIsGamepad(jid) || !glfwGetGamepadState(jid, &s))
            continue;
        vf::game::PadState p;
        p.leftX = s.axes[GLFW_GAMEPAD_AXIS_LEFT_X];
        p.leftY = s.axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
        p.rightX = s.axes[GLFW_GAMEPAD_AXIS_RIGHT_X];
        p.rightY = s.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y];
        p.leftTrigger = s.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER];
        p.rightTrigger = s.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER];
        const auto held = [&s](int button) { return s.buttons[button] == GLFW_PRESS; };
        p.a = held(GLFW_GAMEPAD_BUTTON_A);
        p.b = held(GLFW_GAMEPAD_BUTTON_B);
        p.x = held(GLFW_GAMEPAD_BUTTON_X);
        p.y = held(GLFW_GAMEPAD_BUTTON_Y);
        p.leftBumper = held(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER);
        p.rightBumper = held(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER);
        p.back = held(GLFW_GAMEPAD_BUTTON_BACK);
        p.start = held(GLFW_GAMEPAD_BUTTON_START);
        p.leftThumb = held(GLFW_GAMEPAD_BUTTON_LEFT_THUMB);
        p.up = held(GLFW_GAMEPAD_BUTTON_DPAD_UP);
        p.down = held(GLFW_GAMEPAD_BUTTON_DPAD_DOWN);
        p.left = held(GLFW_GAMEPAD_BUTTON_DPAD_LEFT);
        const vf::game::PadInput in = vf::game::readPad(p, m_game.screen != GameScreen::Playing);
        k.move = glm::clamp(k.move + in.move, glm::vec2(-1.f), glm::vec2(1.f));
        k.look = in.look;
        k.run = k.run || in.run;
        k.jump = k.jump || in.jump;
        k.dive = k.dive || in.dive;
        k.use = k.use || in.use;
        k.dig = k.dig || (in.dig && m_game.screen == GameScreen::Playing);
        k.torch = k.torch || in.torch;
        k.drink = k.drink || in.drink;
        k.meal = k.meal || in.meal;
        k.pause = k.pause || in.pause;
        k.bag = k.bag || in.bag;
        k.book = k.book || in.book;
        if (in.wheel != m_game.prevPadWheel)
            k.wheel = in.wheel != 0 ? in.wheel : k.wheel;
        m_game.prevPadWheel = in.wheel;
        return true;
    }
    m_game.prevPadWheel = 0;
    return false;
#endif
}


void App::gameFootsteps(bool moving, bool run, float walkedBefore, float dt)
{
    GameRuntime& g = m_game;
    const vf::game::Player& pl = g.player;
    if (pl.jumped)
        g.audio.play("jump");
    if (pl.landed)
        g.audio.play("land");
    const float level = g.data.player.waterLevel;
    const bool under = pl.inWater && pl.pos.y + g.data.player.eye - pl.stoop < level - 0.08f;
    const bool swims = pl.inWater && pl.pos.y < level - 1.0f; // out of his depth
    if (pl.inWater != g.wasInWater) {
        g.audio.play(swims ? "dive" : "step_water"); // (in at a jump, or on foot)
        g.wasInWater = pl.inWater;
        g.wasUnder = under;
    } else if (under != g.wasUnder) {
        g.audio.play(under ? "dive" : "surface");
        g.wasUnder = under;
    }
    if (pl.inWater) {
        g.stepAccum += moving ? dt * (swims ? 0.85f : 1.7f) * (run ? 1.3f : 1.f) : 0.0f; // strokes by time
    } else {
        g.stepAccum += pl.walked - walkedBefore;
    }
    if (g.stepAccum < (run ? 1.9f : 1.45f) || (!pl.onGround && !pl.inWater))
        return;
    g.stepAccum = 0.0f;
    if (pl.inWater) {
        g.audio.play(under ? "swim_under" : swims ? "swim" : "step_water");
        return;
    }
    std::string family = "wood"; // standing on a small object
    const vf::game::CellQuery query = gameCellQuery();
    for (float depth = 0.05f; depth <= 0.25f; depth += 0.1f) {
        const glm::ivec3 c = vf::game::cellOf(pl.pos - glm::vec3(0.f, depth, 0.f));
        const vf::game::DigCell cell = query(c.x, c.y, c.z);
        if (!cell.solid)
            continue;
        const vf::game::SurfaceDef* s = g.data.surface(cell.mat);
        family = s ? s->sound : "stone";
        break;
    }
    g.audio.play("step_" + family);
}

// The carried torch is one more light at the head of the base set.

void App::gameUpdateTorch()
{
    GameRuntime& g = m_game;
    const bool want = g.state.torchOn && g.state.can("torch") && g.worldReady;
    // the glow of the fires while they burn: a light before the cottage stove's
    // mouth and one in the pit's flames, in the list only when one is near
    // (every light costs each pixel a little). Bit 0 the stove, bit 1 the pit
    int glow = 0;
    const auto glows = [&](const vf::game::FireDef& f, bool burns, float seen) {
        return burns && f.enabled && f.glowRadius > 0.f && g.worldReady &&
               glm::distance(m_camera.pos, f.glow) < f.glowRadius + seen;
    };
    glow |= glows(g.data.stove, g.state.stoveBurns(), 10.f) ? 1 : 0;
    glow |= glows(g.data.fire, g.state.fireBurns(), 60.f) ? 2 : 0;
    // (setLights drains the GPU queue: the glow is set when it comes or goes,
    // never per frame; only a carried torch flickers)
    if (!want && !g.torchApplied && glow == g.glowApplied && g.lightSerial == m_baseLightsSerial)
        return;
    vf::voxel::LightUBO ubo = m_baseLights;
    for (const int bit : { 1, 2 }) {
        if (!(glow & bit) || ubo.count >= int(vf::voxel::kMaxLights))
            continue;
        const vf::game::FireDef& f = bit == 1 ? g.data.stove : g.data.fire;
        ubo.posRadius[ubo.count] = glm::vec4(f.glow, f.glowRadius);
        ubo.colorIntensity[ubo.count] = glm::vec4(1.0f, 0.55f, 0.25f, bit == 1 ? 1.2f : 1.7f);
        ++ubo.count;
    }
    // the kitchen's walls keep the stove's light in; a map no longer needed is given back
    if (glow != g.glowApplied || (glow && g.lightSerial != m_baseLightsSerial))
        bakeLampShadows(ubo);
    if (want) {
        const int count = std::min(ubo.count + 1, int(vf::voxel::kMaxLights));
        for (int i = count - 1; i > 0; --i) {
            ubo.posRadius[i] = ubo.posRadius[i - 1];
            ubo.colorIntensity[i] = ubo.colorIntensity[i - 1];
        }
        // from the flame in the left hand (player_work.cpp, kTorch)
        const glm::vec3 p = m_camera.pos + m_camera.forward() * 0.46f -
                            m_camera.right() * 0.20f + glm::vec3(0.f, 0.16f, 0.f);
        const float flicker =
            1.0f + 0.05f * std::sin(g.time * 11.0f) + 0.03f * std::sin(g.time * 27.0f);
        ubo.posRadius[0] = glm::vec4(p, 8.0f);
        ubo.colorIntensity[0] = glm::vec4(1.0f, 0.72f, 0.45f, 1.4f * flicker);
        ubo.count = count;
        vf::voxel::lampShadows().bakeCarried(lampBlocker(), ubo.posRadius[0]);
    }
    m_svoPass.setLights(ubo);
    m_splatPass.setLights(ubo);
    m_microSvoPass.setLights(ubo);
    m_furPass.setLights(ubo);
    g.torchApplied = want;
    g.glowApplied = glow;
    g.lightSerial = m_baseLightsSerial;
}


void App::gameInitSettings()
{
    GameRuntime& g = m_game;
    // start from what the engine does now (scenery "ui" block, env overrides)
    vf::game::Settings& s = g.settings;
    for (const char* name : { "shadows", "ao", "ssao", "reflections", "detail", "grass",
                              "grassShadows" }) {
        vf::game::Settings only;
        bool* flag = only.option(name);
        *flag = true;
        const int withIt = only.renderFlags(0);
        *flag = false;
        const int bit = withIt & ~only.renderFlags(0);
        *s.option(name) = (m_renderFlags & bit) != 0;
    }
    s.motionBlur = m_motionBlurEnabled;
    s.depthOfField = m_dofEnabled;
    s.temporalAA = m_taaEnabled;
    s.animalFur = m_furEnabled;
    s.exposure = m_exposure;
    s.renderer = m_renderMode == RenderMode::Svo   ? vf::game::Renderer::Voxels
                 : m_renderMode == RenderMode::Dgs ? vf::game::Renderer::Gaussians
                 : m_renderMode == RenderMode::Hybrid
                     ? vf::game::Renderer::Hybrid
                     : vf::game::Renderer::Surfels;
    s.splatSize = m_splatPass.radiusScale();
    s.furDensity = m_furPerCell;
    s.furLength = m_furLength;
    s.furOpacity = m_furOpacity;
    vf::game::loadSettings(g.settingsFile, s);
    gameApplySettings();
    // run.cpp applies saved player settings after the first coat was grown,
    // so re-grow once here with the persisted density/length/alpha.
    rebuildFurCards();
}


void App::gameApplySettings()
{
    GameRuntime& g = m_game;
    const vf::game::Settings& s = g.settings;
    m_renderFlags = s.renderFlags(m_renderFlags);
    m_motionBlurEnabled = s.motionBlur;
    m_dofEnabled = s.depthOfField;
    // Deferred: this runs from the game's ImGui step, and the toggle drains
    // the queue to create/destroy the history images. Applied between frames
    // by App::applyTaaPending in the frame loop.
    requestTaaEnabled(s.temporalAA);
    m_exposure = s.exposure;
    m_resolutionScale = s.resolutionScale; // applied between frames
    gameApplyClock(); // the sun shows a picked time at once, also in the menu
    m_splatPass.setRadiusScale(s.splatSize);
    m_splatPass.setOpacity(1.0f);
    m_furPass.setCoats(s.animalFur);
    m_furEnabled = s.animalFur;
    m_furPerCell = s.furDensity;
    m_furLength = s.furLength;
    m_furOpacity = s.furOpacity;
    RenderMode mode = s.renderer == vf::game::Renderer::Voxels      ? RenderMode::Svo
                      : s.renderer == vf::game::Renderer::Gaussians ? RenderMode::Dgs
                      : s.renderer == vf::game::Renderer::Hybrid    ? RenderMode::Hybrid
                                                                    : RenderMode::Splats;
    // 3DGS creates its render targets on first use (as the editor's F key does)
    if (softRimMode(mode) && !ensureOitTargets()) {
        spdlog::error("game: 3DGS is not available - using surfels");
        mode = RenderMode::Splats;
        g.settings.renderer = vf::game::Renderer::Surfels;
    }
    if (mode != m_renderMode) {
        setRenderMode(mode);
        // the re-bake reloads the world: keep the progress, then wait for it
        if (m_pendingWorldReload && g.worldReady) {
            gameSave();
            g.reloadPending = true;
        }
    }
    // never for a run that nobody is looking at, or one with its own size
    if (!g.headless && !g.scripted && !m_args.windowed)
        m_window.setFullscreen(s.fullscreen && !g.fullscreenRefused);
}

// Called every turn of the frame loop: a fullscreen that is drawn to but shows
// nothing (see game/present_watch.hpp) is given up for a window, so the player
// always sees the game.

void App::gameWatchPicture(double now)
{
    GameRuntime& g = m_game;
    const bool watching = !g.headless && !g.scripted && m_window.fullscreen() &&
                          !glfwGetWindowAttrib(m_window.handle(), GLFW_ICONIFIED);
    if (!g.presentWatch.stuck(m_frameIdx, now, watching))
        return;
    spdlog::warn("game: fullscreen shows no picture - switching to a window");
    g.fullscreenRefused = true;
    m_window.setFullscreen(false);
    gameMessage("Fullscreen showed no picture, so the game is in a window. "
                "F11 tries again.");
}

// Thirst and hunger run only while the player is playing: not in menus, notes
// or panels. When a meter is empty the game ends and its save is set aside, so
// that "Continue" cannot bring back a starving player.

void App::gameAdvanceNeeds(float dt)
{
    GameRuntime& g = m_game;
    std::vector<vf::game::Effect> warnings;
    const size_t growing = g.state.regrow.size();
    if (g.data.rain.enabled)
        g.state.waterFlags(g.data);
    g.state.advanceNeeds(g.data.needs, dt, warnings);
    // running, swimming and climbing tire him faster; seated he recovers
    const float speed = glm::length(glm::vec2(g.player.vel.x, g.player.vel.z));
    const bool up = g.player.climbing || g.player.onTrunk;
    const float effort = g.sitting                                ? 0.f
                       : up                                       ? 4.f
                       : g.player.inWater && speed > 0.2f         ? 3.f
                       : speed > 1.15f * g.data.player.walkSpeed ? 3.f
                                                                  : 1.f;
    g.state.advanceTired(g.data.needs, dt, effort, warnings);
    if (g.state.regrow.size() < growing) // something hangs in its place again
        gameSyncProps();
    for (const vf::game::Effect& e : warnings)
        if (e.kind == vf::game::Effect::Kind::Voice)
            gameSpeak(e.arg);
        else
            gameMessage(e.arg);
    if (g.state.advanceFire(dt)) {
        gameSetFire(false);
        gameMessage("The fire has burnt down to embers.");
    }
    gamePotTick(dt);
    if (g.state.advanceStove(dt)) {
        if (const std::string& region = g.data.stove.region; !region.empty()) {
            g.state.litRegions.erase(region);
            gamePaintRegion(region, false);
        }
        gameMessage("The stove has burnt down. The cottage slowly cools.");
    }
    // "<stove>:shut" while the door that keeps the stove's warmth in is shut
    if (const vf::game::FireDef& stove = g.data.stove; stove.enabled && !stove.door.empty()) {
        bool shut = false;
        for (const vf::voxel::MicroBehaviour& b : m_microBehaviours)
            if (b.kind == vf::voxel::MicroBehaviour::Kind::Hinge && b.group == stove.door)
                shut = !b.open && b.swing <= 0.f;
        if (shut)
            g.state.flags.insert(stove.flag + ":shut");
        else
            g.state.flags.erase(stove.flag + ":shut");
    }
    if (!g.state.dead())
        return;
    g.screen = GameScreen::GameOver;
    m_overlayWriter.flush(); // nothing of this game may land after the move
    if (!vf::game::retireSave(g.saveDir, "died"))
        spdlog::warn("game: the save of the ended game could not be set aside");
    g.started = false;
    spdlog::info("game: over ({})", g.state.thirst <= 0.f ? "thirst" : "hunger");
}


bool App::gameMenu(const std::string& action)
{
    GameRuntime& g = m_game;
    const GameScreen at = g.screen;
    const auto changed = [&]() {
        gameApplySettings();
        vf::game::saveSettings(g.settingsFile, g.settings);
    };
    if (action == "quit") {
        g.quit = true;
    } else if (action == "rest" && at == GameScreen::Rest) {
        const bool night = g.state.sleepsTillMorning(g.data.clock);
        const bool tired = vf::game::sophiaSleeps(g.state.her, g.data.sophiaBody, g.state.rest(g.data.clock)); // she slept too
        if (g.settings.timeOfDay >= 0.f) // (the hour he picked for the island wakes with him)
            g.settings.timeOfDay = g.state.clock;
        g.state.her.warmth = std::max(g.state.her.warmth, 0.8f);
        gameApplyClock();
        g.screen = GameScreen::Playing;
        gameMessage(night ? "You sleep through the night, and wake to the morning sun over the sea."
                          : "You rest until the sun is low.");
        if (night && tired && g.herBed >= 0.f)
            sophiaLiesIn();
        else
            sophiaOutOfBed(); // she slept in the loft bed: now she gets up
        gameSave();
    } else if (action.rfind("choose ", 0) == 0 && at == GameScreen::Choice) {
        g.screen = GameScreen::Playing;
        g.targetItem.clear();
        g.targetDoor = -1;
        g.targetSpot = 0;
        g.targetWell = false;
        g.targetPerson.clear();
        g.targetInteract = action.substr(7);
        gameUse();
    } else if (action == "close" && at == GameScreen::Choice) {
        g.screen = GameScreen::Playing;
    } else if (action == "close" && (at == GameScreen::Rest || at == GameScreen::Inventory ||
                                     at == GameScreen::Missions)) {
        g.screen = GameScreen::Playing;
    } else if (action == "missions" &&
               (at == GameScreen::Playing || at == GameScreen::Inventory)) {
        g.screen = GameScreen::Missions;
    } else if (action.rfind("track ", 0) == 0 && at == GameScreen::Missions) {
        const vf::game::MissionDef* m = g.data.mission(action.substr(6));
        if (!m || !g.state.missionOpen(g.data, *m))
            return false;
        g.state.tracked = m->id;
        gameSave();
    } else if (action == "inventory" && at == GameScreen::Playing) {
        g.giving = false;
        g.screen = GameScreen::Inventory;
    } else if (action.rfind("give ", 0) == 0 && at == GameScreen::Inventory && g.giving) {
        g.screen = GameScreen::Playing;
        g.giving = false;
        gameGive(action.substr(5));
    } else if (action.rfind("equip ", 0) == 0 &&
               (at == GameScreen::Inventory || at == GameScreen::Playing)) {
        if (!gameEquip(action.substr(6), true))
            return false;
    } else if (action == "drink" && at == GameScreen::Inventory) {
        gameDrink();
    } else if (action == "eat" && at == GameScreen::Inventory) {
        gameEat();
    } else if (action.rfind("bite ", 0) == 0 && at == GameScreen::Inventory) {
        gameBite(action.substr(5));
    } else if (action == "torch" && at == GameScreen::Inventory) {
        gameToggleTorch();
    } else if (action == "towels" && at == GameScreen::Inventory) {
        if (!gameTowels())
            return false;
        g.screen = GameScreen::Playing; // (to see them lie there)
    } else if (action == "retry" && at == GameScreen::GameOver) {
        gameNewGame(); // day one, on the beach
    } else if (action == "continue" && at == GameScreen::Title) {
        g.screen = g.started ? GameScreen::Playing : GameScreen::Intro;
    } else if (action.rfind("read ", 0) == 0 && at == GameScreen::Inventory) {
        const vf::game::ItemDef* item = g.data.item(action.substr(5)); // a page in the bag, once more
        if (!item || item->note.empty() ||
            std::find(g.state.inventory.begin(), g.state.inventory.end(), item->id) == g.state.inventory.end())
            return false;
        g.noteTitle = item->name;
        g.noteText = item->note;
        g.noteFromBag = true;
        g.audio.playOr("page", "click");
        g.screen = GameScreen::Note;
    } else if (action == "close" && at == GameScreen::Note) {
        g.screen = g.noteFromBag ? GameScreen::Inventory : GameScreen::Playing;
        g.noteFromBag = false;
    } else if (action.rfind("name ", 0) == 0 &&
               (at == GameScreen::Intro || at == GameScreen::Options)) {
        g.state.playerName = vf::game::cleanName(action.substr(5));
    } else if (action == "film" && (at == GameScreen::Intro || at == GameScreen::Title)) {
        if (!gameFilmStart())
            return false;
    } else if (action == "begin" && (at == GameScreen::Intro || at == GameScreen::Film)) {
        g.naming = false;
        g.prevUse = true; // the Enter that took his name does nothing else
        // (a script goes straight into the game; "menu film" shows it there too)
        if (at == GameScreen::Intro && !g.scripted && gameFilmStart())
            return true;
        gameFilmOver();
        g.screen = GameScreen::Playing;
        g.started = true;
    } else if (action == "resume" &&
               (at == GameScreen::Paused || at == GameScreen::Win)) {
        g.screen = GameScreen::Playing;
    } else if (action == "title" &&
               (at == GameScreen::Paused || at == GameScreen::Win)) {
        gameSave();
        g.started = true;
        g.screen = GameScreen::Title;
    } else if (action == "slots" && at == GameScreen::Title) {
        gameListSlots();
        g.screen = GameScreen::Slots;
    } else if (action == "back" && at == GameScreen::Slots) {
        g.screen = GameScreen::Title;
    } else if (action.rfind("slot ", 0) == 0 && at == GameScreen::Slots) {
        const int n = std::atoi(action.c_str() + 5);
        if (n < 1 || n > vf::game::kSaveSlots)
            return false;
        gameSwitchSlot(n);
    } else if (action == "options" &&
               (at == GameScreen::Title || at == GameScreen::Paused)) {
        g.optionsBack = at;
        g.screen = GameScreen::Options;
    } else if (action == "newgame" && (at == GameScreen::Title || at == GameScreen::Paused ||
                                       at == GameScreen::Win)) {
        if (at == GameScreen::Title && !g.started) {
            g.screen = GameScreen::Intro; // nothing to lose
        } else {
            g.confirmBack = at == GameScreen::Title ? GameScreen::Title : GameScreen::Paused;
            g.screen = GameScreen::ConfirmNew;
        }
    } else if (action == "yes" && at == GameScreen::ConfirmNew) {
        gameNewGame();
    } else if (action == "no" && at == GameScreen::ConfirmNew) {
        g.screen = g.confirmBack;
    } else if (action == "back" && at == GameScreen::Options) {
        g.screen = g.optionsBack;
    } else if (action.rfind("preset ", 0) == 0 && at == GameScreen::Options) {
        const std::string which = action.substr(7);
        if (which != "low" && which != "medium" && which != "high")
            return false;
        g.settings.apply(which == "low"      ? vf::game::Preset::Low
                         : which == "medium" ? vf::game::Preset::Medium
                                             : vf::game::Preset::High);
        changed();
    } else if (action.rfind("renderer ", 0) == 0 && at == GameScreen::Options) {
        if (!g.settings.setRenderer(action.substr(9)))
            return false;
        changed();
    } else if (action.rfind("resolution ", 0) == 0 && at == GameScreen::Options) {
        char* end = nullptr;
        const float v = std::strtof(action.c_str() + 11, &end);
        if (end == action.c_str() + 11 || !std::isfinite(v))
            return false;
        g.settings.resolutionScale = std::clamp(v, vf::game::kMinResolutionScale,
                                                vf::game::kMaxResolutionScale);
        changed();
    } else if (action.rfind("timeofday ", 0) == 0 && at == GameScreen::Options) {
        const std::string value = action.substr(10);
        float hours = -1.0f; // "story"
        if (value != "story" && !parseSunTime(value.c_str(), hours))
            return false;
        g.settings.timeOfDay = hours;
        changed();
    } else if (action.rfind("splatsize ", 0) == 0 && at == GameScreen::Options) {
        char* end = nullptr;
        const float v = std::strtof(action.c_str() + 10, &end);
        if (end == action.c_str() + 10 || !std::isfinite(v))
            return false;
        g.settings.splatSize = std::clamp(v, vf::game::Settings::kMinSplatSize,
                                          vf::game::Settings::kMaxSplatSize);
        changed();
    } else if (action.rfind("track ", 0) == 0 && at == GameScreen::Options) {
        if (!g.settings.setMusicTrack(action.substr(6)))
            return false;
        changed();
    } else if (action.rfind("guidance ", 0) == 0 && at == GameScreen::Options) {
        if (!g.settings.setGuidance(action.substr(9)))
            return false;
        changed();
    } else if (action.rfind("page ", 0) == 0 && at == GameScreen::Options) {
        g.showPage = action.substr(5);
    } else if (action.rfind("volume ", 0) == 0 && at == GameScreen::Options) {
        const size_t space = action.find(' ', 7);
        float* volume = space == std::string::npos
                            ? nullptr
                            : g.settings.volume(action.substr(7, space - 7));
        char* end = nullptr;
        const char* text = volume ? action.c_str() + space + 1 : nullptr;
        const float v = text ? std::strtof(text, &end) : 0.f;
        if (!volume || end == text || !std::isfinite(v))
            return false;
        *volume = std::clamp(v, 0.f, 1.f);
        changed();
    } else if (action.rfind("toggle ", 0) == 0) {
        bool* flag = g.settings.option(action.substr(7));
        if (!flag)
            return false;
        if (flag == &g.settings.fullscreen && g.fullscreenRefused) {
            // the box shows what the window does: switching it on tries again
            g.fullscreenRefused = false;
            *flag = true;
        } else {
            *flag = !*flag;
        }
        changed();
    } else {
        return false;
    }
    return true;
}

// A tool or meal Sophia found for the player, granted with collect()'s
// bookkeeping minus the taken check and the prop sync: a gift is a second
// instance in the pack, not the world's own prop. (She has her own kit -
// the fiction collect() cannot see - so the world copy stays put.)

void App::gameGiftItem(const std::string& itemId)
{
    GameRuntime& g = m_game;
    const vf::game::ItemDef* item = g.data.item(itemId);
    if (!item)
        return;
    g.state.flags.insert("item:" + itemId);
    g.state.inventory.push_back(itemId);
    for (const std::string& a : item->grants)
        g.state.abilities.insert(a);
    if (!item->tool.empty() && g.state.equipped.empty())
        g.state.equipped = itemId;
    if (item->meal)
        g.state.flags.insert("done:picked");
    if (!item->ingredient.empty() &&
        g.state.carried(g.data, item->ingredient) >= g.data.ingredientNeed(item->ingredient))
        g.state.flags.insert("have:" + item->ingredient);
}

// Sophia works for the survival of both while the player is away: one job
// at a time from the game.json `sophia.work` table, its result handed over
// (with her line) when the player comes back to her. Fire fuel lands at
// once (it is world state, not carried); everything else is a pending gift.
// Disabled in scripted runs so the playthrough gate stays deterministic.

void App::sophiaWorkTick(float dt)
{
    GameRuntime& g = m_game;
    g.sophiaSteerAge += dt;
    if ((g.data.sophiaWork.empty() && g.data.sophiaActions.empty()) || m_sophiaMicro < 0 ||
        m_sophiaMicro >= int(m_microBehaviours.size()) ||
        m_sophiaMicro >= int(m_microOccluders.size()))
        return;
    const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
    const glm::vec3 herPos = 0.5f * (oc.aabbMin + oc.aabbMax) + b.renderOffset();
    const float dist = glm::length(g.state.pos - herPos);
    if (g.sophiaBrings() && dist < 3.5f) {
        if (g.sophiaPendingWood > 0)
            g.state.wood = std::max(g.state.wood, std::min(g.data.chop.need, g.state.wood + g.sophiaPendingWood));
        if (g.sophiaPendingStones > 0)
            g.state.addStones(g.data, g.sophiaPendingStones);
        if (!g.sophiaPendingItem.empty())
            gameGiftItem(g.sophiaPendingItem);
        if (g.sophiaPendingWater) {
            // (without a bottle in the game's data: out of her hands)
            if (!g.state.returnBottle() && !g.state.has("item:bottle"))
                g.state.drink();
            gameSyncProps();
        }
        if (!g.sophiaPendingLine.empty()) {
            g.audio.mixer()->hush();
            if (g.sophiaPendingLine.front() == '\'') // (words of hers, not the name of a recording)
                sophiaUtter(g.sophiaPendingLine, "glad");
            else
                gameSpeak(g.sophiaPendingLine);
        }
        if (!g.sophiaPendingMsg.empty())
            gameMessage(g.sophiaPendingMsg);
        if (g.sophiaPendingWater)
            gameRainLow();
        if (g.sophiaPendingMilk) {
            g.state.drinkMilk(g.data.animals);
            g.audio.play("drink");
            gameMessage(g.data.animals.milked);
        }
        sophiaNoteEvent("you handed her work over");
        g.sophiaPendingLine.clear();
        g.sophiaPendingMsg.clear();
        g.sophiaPendingItem.clear();
        g.sophiaPendingWood = 0;
        g.sophiaPendingWater = false;
        g.sophiaPendingStones = 0;
        g.sophiaPendingMilk = false;
        gameSave();
        spdlog::info("game: sophia delivered her work");
        return;
    }
    // jobs done unseen, while he is away (never in a scripted run)
    if (g.scripted || dist < 20.f || g.sophiaBrings() || g.mind.order != "none")
        return; // she works while you're away; one gift at a time
    g.sophiaWorkT += dt / 3600.f;
    if (g.sophiaWorkT < g.sophiaNextWork)
        return;
    g.sophiaWorkT = 0.f;
    auto rnd = [&]() {
        g.sophiaWorkSeed = g.sophiaWorkSeed * 1664525u + 1013904223u;
        return float(g.sophiaWorkSeed >> 8) / 16777216.f;
    };
    for (const vf::game::SophWorkDef& job : g.data.sophiaWork) {
        bool ok = true;
        for (const std::string& n : job.needs)
            if (!g.state.has(n))
                ok = false;
        if (ok && job.water)
            ok = g.state.bottleHers() && !g.state.bottleFull && g.state.waterThere(g.data);
        if (ok && job.fuel > 0.f)
            ok = g.state.fireBurns();
        if (ok && !job.uses.empty()) // he has the one there is
            ok = !g.state.has("item:" + job.uses);
        if (!ok)
            continue;
        g.sophiaNextWork = job.everyLo + rnd() * (job.everyHi - job.everyLo);
        if (job.water)
            g.state.bottleFull = g.state.drawWater(g.data);
        if (job.fuel > 0.f) {
            g.state.fireLeft += job.fuel * 60.f * g.data.fire.burnMinutes;
            g.state.flags.insert("fire:lit");
        }
        g.sophiaPendingLine = job.line;
        g.sophiaPendingMsg = job.message;
        g.sophiaPendingItem = job.item;
        g.sophiaPendingWood = job.wood;
        g.sophiaPendingWater = job.water;
        spdlog::info("game: sophia went to work ({})", job.id);
        return;
    }
    g.sophiaNextWork = 0.05f; // nothing eligible: re-check soon
}

// Affinity from milestones (data table): latch love:warm/close/inlove as
// the score crosses the thresholds. Deterministic on purpose - quest logic
// stays gate-testable; the decision model may flavor behaviour around the
// thresholds but never gates them (see [[concepts/sophia-arc-plan]]).

void App::sophiaLoveTick(float dt)
{
    GameRuntime& g = m_game;
    if (g.scripted || g.data.sophiaAffinity.empty())
        return;
    vf::game::regardAdvance(g.data, g.state, dt);
    const float percent = vf::game::regardLevel(g.data.sophiaChat.regard, g.state.regard, "affection");
    const struct { const char* flag; const std::string& note; } tiers[] = {
        { "love:warm", g.data.sophiaWarmMessage },
        { "love:close", g.data.sophiaCloseMessage },
        { "love:inlove", g.data.sophiaLoveMessage },
    };
    int had = 0;
    for (int i = 0; i < 3; ++i)
        if (g.state.has(tiers[i].flag))
            had = i + 1;
    const int hearts = vf::game::regardHearts(g.data, percent, had);
    if (hearts == had)
        return;
    spdlog::info("game: sophia's affection {:.0f} %: {} hearts (were {})", percent, hearts, had);
    for (int i = 0; i < 3; ++i) {
        if (i >= hearts) {
            g.state.flags.erase(tiers[i].flag);
            continue;
        }
        // a note she left him: the tier's own small scene, once
        if (g.state.flags.insert(tiers[i].flag).second &&
            g.state.flags.insert(std::string("told:") + tiers[i].flag).second && !tiers[i].note.empty())
            gameMessage(tiers[i].note);
    }
    if (hearts < had && !g.data.sophiaCoolMessage.empty())
        gameMessage(g.data.sophiaCoolMessage);
    gameSave();
}

// The barn loft bed. In love: the bed scene, the two of them under the
// blanket. Not in love, with her up here: the bed is hers, and he is sent to
// sleep by the cottage stove; his rest gets her up again. Alone: the ordinary
// Rest offer. followGround off while she lies: the heightfield under the barn
// would sink her through the loft floor.

// After lying together: she sleeps on beside him until the sun is low, or the night through.
void App::gameBedAfter()
{
    GameRuntime& g = m_game;
    // (the cover over the two goes when she pushes it aside, sophiaBedRisePose)
    g.state.her.warmth = std::max(g.state.her.warmth, 0.9f);
    g.state.her.fed = std::max(g.state.her.fed, 0.7f);
    const bool night = g.state.sleepsTillMorning(g.data.clock);
    const bool tired = vf::game::sophiaSleeps(g.state.her, g.data.sophiaBody, g.state.rest(g.data.clock));
    if (g.settings.timeOfDay >= 0.f)
        g.settings.timeOfDay = g.state.clock;
    gameApplyClock();
    gameMessage(night ? "You fall asleep with her in your arms, and wake to a new morning."
                      : "You fall asleep with her in your arms, and wake when the sun is low.");
    // she gets out of bed (sophiaBedRisePose/Place) and only then walks on the
    // ground again: standing up where she lay put her a metre up in the roof
    if (m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size())) {
        if (night && tired) { // he is up, she is not yet
            g.state.flags.insert("bed:together"); // (the cover: hers alone now)
            sophiaLiesIn();
            g.herNightWithHim = true;
        } else {
            g.bedRise = 0.f;
            g.bedRiseHips = m_game.kissEyes; // her eyes on the pillow, where the scene left them
        }
    }
    gameSave();
}

namespace {
constexpr float kHerBedNight = 240.f; // s she stays in the bed alone if he never sleeps
constexpr float kTalkPace = 0.6f;     // of his walk, while he types a line to her
constexpr float kLiesIn = 5.f;        // s in bed from which on her eyes are shut
constexpr float kWakeAgain = 60.f;    // s after he woke her in which she is not cross again
} // namespace

void App::gameUseBed()
{
    GameRuntime& g = m_game;
    const vf::game::InteractDef* bedDef = g.data.interactable("bed");
    if (bedDef) // a bed with nothing on it is no bed yet
        for (const std::string& n : bedDef->needs)
            if (!g.state.has(n)) {
                g.audio.play("click");
                gameMessage(bedDef->missing);
                return;
            }
    if (!g.state.has("done:bed_made")) {
        g.state.flags.insert("done:bed_made");
        gameMessage("You spread the blanket over the bed.");
    }
    // in love, she comes to bed with him, under the blanket, close
    if (g.state.has("love:inlove") && m_sophiaMicro >= 0 &&
        m_sophiaMicro < int(m_microBehaviours.size()) && m_sophiaMicro < int(m_microOccluders.size()) &&
        !g.staging) {
        g.staging = true;
        g.stagingKind = vf::game::StageKind::Bed;
        g.stagingLen = vf::game::stageSeconds(g.stagingKind);
        g.stagingT = g.stagingLen;
        g.bedKiss = {};
        g.stagingFromPos = m_camera.pos;
        g.stagingFromYaw = m_camera.yaw;
        g.stagingFromPitch = m_camera.pitch;
        g.stagingLayerFile = m_microOccluders[size_t(m_sophiaMicro)].layerFile;
        g.stagingBehaviour = m_sophiaMicro;
        g.state.flags.insert("bed:together");
        m_microBehaviours[size_t(m_sophiaMicro)].followGround = false;
        spdlog::info("game: bed staging {} s", g.stagingLen);
        return;
    }
    // Not in love, the bed is hers: if she is with him in the barn, she gets
    // into it herself and sends him down to the cottage stove. (A floor below
    // counts: the stairs are slow for her. She far off, he just sleeps in it,
    // as anywhere.)
    const bool sophiaHere = m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size());
    glm::vec3 lo(0.f), hi(0.f);
    const bool near = sophiaHere && microWorldBounds(size_t(m_sophiaMicro), lo, hi) &&
                      glm::distance(glm::vec2(0.5f * (lo.x + hi.x), 0.5f * (lo.z + hi.z)),
                                    glm::vec2(g.player.pos.x, g.player.pos.z)) < 8.f &&
                      std::abs(lo.y - g.player.pos.y) < 7.f;
    if (near && g.herLieIn) {
        gameMessage("Sophia is still asleep.");
        return;
    }
    if (near && g.state.has("done:sophia_talk") && !g.staging) {
        if (g.herBed < 0.f && g.bedRise < 0.f) {
            g.herBed = 0.f;
            g.state.flags.insert("bed:together"); // (the cover over the bed: hers alone now)
            m_microBehaviours[size_t(m_sophiaMicro)].followGround = false;
            spdlog::info("game: sophia takes the loft bed");
        }
        if (!g.herTurn() && !g.data.sophiaBedTaken.empty())
            sophiaMeans(g.data.sophiaBedTaken);
        return;
    }
    if (bedDef)
        gameOfferRest(*bedDef);
}

// To sleep here: until dusk by day, from dusk on until the next morning.
void App::gameOfferRest(const vf::game::InteractDef& place)
{
    GameRuntime& g = m_game;
    g.restNight = g.state.sleepsTillMorning(g.data.clock) && !place.restNight.empty();
    g.restText = g.restNight ? place.restNight : place.restText;
    g.screen = GameScreen::Rest;
}

// Morning, and she is still tired: she sleeps on until she is rested, or he asks something of her.
void App::sophiaLiesIn()
{
    m_game.herBed = kLiesIn;
    m_game.herLieIn = true;
    gameMessage("Sophia is still tired. She stays in bed a while longer.");
    spdlog::info("game: sophia lies in, tiredness {:.2f}", m_game.state.her.tired);
}

// He speaks to her. Asleep in the bed on her own, she is a bit cross at it; after
// a night at his side she is not.
void App::sophiaWoken()
{
    GameRuntime& g = m_game;
    if (g.herBed < kLiesIn || g.inTalk())
        return;
    const bool cross = !g.herNightWithHim && g.time - g.herWokenAt > kWakeAgain;
    g.herWokenAt = g.time;
    if (!cross)
        return;
    g.herWoken = true;
    spdlog::info("game: he wakes sophia");
}

// She gets out of the bed she slept in alone (after his rest, or a long night).
void App::sophiaOutOfBed()
{
    GameRuntime& g = m_game;
    if (g.herBed < 0.f)
        return;
    g.herBed = -1.f;
    g.herLieIn = g.herNightWithHim = false;
    // the evening talk follows a night under one roof, as it did when they
    // slept side by side
    if (g.state.has("love:close") && !g.state.has("done:sophia_evening"))
        g.state.flags.insert("sophia_evening_ready");
    if (m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size())) {
        g.bedRise = 0.f;
        g.bedRiseHips = g.kissEyes; // her eyes on the pillow (sophiaLieInBed)
    }
}


void App::updateGame(float dt)
{
    GameRuntime& g = m_game;
    if (g.scripted)
        dt = 1.0f / 60.0f; // a script replays identically at any frame rate
    if (!m_layers.loaded() || g.reloadPending) {
        double dx = 0, dy = 0;
        m_window.getMouseDelta(dx, dy);
        return;
    }
    if (!g.worldReady) {
        gamePlacePlayer();
        // A save without its terrain file (deleted, or moved aside as
        // unreadable by the overlay loader) must get the game's own world
        // changes back: the marks and the lamps' state.
        std::error_code ec;
        if (!std::filesystem::exists(g.saveDir + "/" + vf::game::kEditsFile, ec))
            g.prepareWorld = true;
        if (g.prepareWorld)
            gamePrepareWorld();
        // The start-up lights may predate the save's lamps (or the ones just
        // painted dark): derive them, and the light that bounces from them, from
        // the world as it is now. A paint alone leaves the bounce behind.
        vkDeviceWaitIdle(m_ctx.device());
        uploadLightSources();
        gameUpdateTorch();
        return;
    }
    g.time += dt;
    // time stands still on the title, in the menus and during the intro
    if (g.screen == GameScreen::Playing || g.screen == GameScreen::Win) {
        g.state.advanceClock(g.data.clock, dt);
        if (g.data.clock.enabled)
            g.settings.runOn(dt, g.data.clock.secondsPerMinute);
        gameApplyClock();
    }
    GameKeys keys = g.scripted ? gameScriptKeys(dt) : gamePollKeys();
    if (!g.scripted) { // the test console: F1 or ^ opens and closes it
        if (keys.console && !g.prevConsole)
            g.console = !g.console;
        g.prevConsole = keys.console;
        if (g.script.console && !g.script.finished) // its commands drive the game meanwhile
            keys = gameScriptKeys(dt);
        else if (g.console) // the keys are for typing
            keys = GameKeys {};
    }
    if (g.quit)
        return;
    if (g.screen == GameScreen::Playing && gameFilmKeyHeld())
        keys = GameKeys {};
    // Typed letters are text, not commands: W, A, S and D had him get up from his seat.
    if (g.chatting || g.naming)
        keys = vf::game::whileTyping(keys);
    const bool talkEdge = keys.talk && !g.prevTalk;
    g.prevTalk = keys.talk;
    if (keys.kiss && !g.prevKiss && g.staging && g.stagingKind == vf::game::StageKind::Bed && !g.console)
        g.bedKiss.ask();
    g.prevKiss = keys.kiss;
    const bool sexEdge = keys.sex && !g.prevSex;
    g.prevSex = keys.sex;
    g.talkKeyHeld = g.talkKeyHeld && keys.talk;
    if (g.talkLine && (g.screen != GameScreen::Playing || g.console || (g.staging && !g.armHold)))
        gameTalkLineClose();
    if (g.talkLine) {
        // Every letter is text here, so his legs have the arrow keys: up sets him
        // off, down stops him. The view stays the mouse's.
        // (seated or held by her he stays: he gets up once the line is closed)
        if (keys.arrowUp)
            g.talkWalks = true;
        if (keys.arrowDown || g.player.inWater || g.player.onTrunk || g.sitting || g.staging)
            g.talkWalks = false;
        keys = vf::game::whileTyping(keys);
        keys.move.y = g.talkWalks ? kTalkPace : 0.f;
    }
    g.running = false; // set again below while he is playing and does run
    const bool useEdge = keys.use && !g.prevUse;
    const bool torchEdge = keys.torch && !g.prevTorch;
    const bool drinkEdge = keys.drink && !g.prevDrink;
    g.prevDrink = keys.drink;
    const bool mealEdge = keys.meal && !g.prevMeal;
    g.prevMeal = keys.meal;
    const bool callEdge = keys.call && !g.prevCall;
    g.prevCall = keys.call;
    const bool bagEdge = keys.bag && !g.prevBag;
    g.prevBag = keys.bag;
    const bool bookEdge = keys.book && !g.prevBook;
    g.prevBook = keys.book;
    const int slotEdge = keys.slot != g.prevSlot ? keys.slot : 0;
    g.prevSlot = keys.slot;
    const bool pauseEdge = keys.pause && !g.prevPause;
    const bool jumpEdge = keys.jump;
    const bool fullscreenEdge = keys.fullscreen && !g.prevFullscreen;
    g.prevUse = keys.use;
    g.prevTorch = keys.torch;
    g.prevPause = keys.pause;
    g.prevFullscreen = keys.fullscreen;
    // Ctrl+X, hidden: on the beach towels it starts the straddle with the
    // sex phase wanted; mounted, it toggles the phase. Nowhere else (and
    // never while typing: whileTyping dropped the chord) does anything.
    if (sexEdge && g.screen == GameScreen::Playing && !g.chatting && !g.talkLine && !g.console) {
        if (!g.staging && gameLies() && g.lieAt >= vf::game::LieAt::kBack - 0.01f &&
            sophiaSunning() && sophiaNear(3.f) && g.state.has("sophia:bikini") &&
            g.state.has("love:inlove")) {
            gameStageStart(vf::game::StageKind::Straddle, m_sophiaFile, m_sophiaMicro);
            if (g.staging)
                g.sexWanted = true;
        } else if (g.staging && g.stagingKind == vf::game::StageKind::Straddle &&
                   g.straddle > 0.99f) {
            g.sexWanted = !g.sexWanted;
            spdlog::info("game: sex phase {}", g.sexWanted ? "wanted" : "let go");
        }
    }
    // During the kiss staging the player stands still and the camera is
    // scripted: no walking, no stick look (the mouse look is gated below).
    // The beach straddle is released the same way: E, setting off, or jumping.
    if (g.staging && g.straddleHold && g.screen == GameScreen::Playing &&
        (useEdge || glm::length(keys.move) > 0.3f || jumpEdge)) {
        g.straddleHold = false;
        gameMessage("She climbs off you again.");
    }
    // His arm round her stays until he sets off. E is for talking with her
    // meanwhile (where nobody can talk, it lets go as well).
    if (g.staging && g.armHold && g.screen == GameScreen::Playing &&
        ((useEdge && !gameMayChat()) || glm::length(keys.move) > 0.3f || jumpEdge)) {
        g.armHold = false;
        gameMessage(g.lap > 0.5f ? "She sits up beside you again." : "You take your arm from her shoulders.");
    }
    if (g.staging) {
        keys.move = glm::vec2(0.f);
        keys.look = glm::vec2(0.f);
    }
    // She sleeps in the loft bed alone: a night that runs long without his
    // rest ends too. The cover over the bed is there only while someone lies
    // under it (a save made meanwhile keeps the flag, not her).
    if (g.herBed >= 0.f && g.screen == GameScreen::Playing) {
        g.herBed += dt;
        const bool rested = g.state.her.tired <= g.data.sophiaBody.lieIn;
        if (!g.inTalk() && (g.herLieIn ? rested : rested && g.herBed > kHerBedNight))
            sophiaOutOfBed();
    }
    if (g.state.has("bed:together") && !g.staging && g.herBed < 0.f && g.bedRise < 0.f) {
        g.state.flags.erase("bed:together");
        g.state.flags.erase("bed:naked");
    }
    if (fullscreenEdge)
        gameMenu("toggle fullscreen");

    if (g.screen == GameScreen::Film) {
        gameFilmUpdate(dt);
        double dx = 0, dy = 0;
        m_window.getMouseDelta(dx, dy); // (nor does the view jump when the game begins)
        gameUpdateAudio(dt);
        return;
    }
    if (g.screen == GameScreen::Playing)
        g.fadeIn = std::max(0.f, g.fadeIn - dt);
    if (pauseEdge) {
        if (g.chatting) {
            gameChatClose();
        } else if (g.talkLine) {
            gameTalkLineClose();
        } else if (g.screen == GameScreen::Playing) {
            g.screen = GameScreen::Paused;
            gameSave();
        } else if (g.screen == GameScreen::ConfirmNew) {
            gameMenu("no");
        } else if (g.screen == GameScreen::Intro) {
            gameMenu("begin");
        } else if (g.screen == GameScreen::Options || g.screen == GameScreen::Slots) {
            gameMenu("back");
        } else if (g.screen != GameScreen::Title && g.screen != GameScreen::GameOver) {
            g.screen = GameScreen::Playing;
        }
    } else if (g.screen == GameScreen::Choice && slotEdge > 0) {
        if (size_t(slotEdge) <= g.choices.size())
            gameMenu("choose " + g.choices[size_t(slotEdge) - 1]);
        return;
    } else if (g.screen == GameScreen::Choice && useEdge) {
        if (g.choiceHover >= 0 && size_t(g.choiceHover) < g.choices.size())
            gameMenu("choose " + g.choices[size_t(g.choiceHover)]);
        else
            gameMenu("close"); // E again without a choice: never mind
        return;
    } else if (g.screen == GameScreen::Inventory && bagEdge) {
        g.screen = GameScreen::Playing;
    } else if (g.screen == GameScreen::Missions && bookEdge) {
        g.screen = GameScreen::Playing;
    } else if (g.screen == GameScreen::Intro && (useEdge || jumpEdge)) {
        gameMenu("begin");
        return; // the key that closed the panel does nothing else
    } else if (g.screen == GameScreen::Title && useEdge) {
        gameMenu("continue");
        return;
    } else if (g.screen == GameScreen::Note && useEdge) {
        gameMenu("close");
        return;
    }
    // Losing the window pauses, so a captured pointer is never held hostage.
    // A script needs no pointer and must not take the user's.
    const bool interactive = !g.headless && !g.scripted;
    const bool focused = glfwGetWindowAttrib(m_window.handle(), GLFW_FOCUSED) != 0;
    if (interactive && g.screen == GameScreen::Playing && !focused)
        g.screen = GameScreen::Paused;

    const bool capture =
        interactive && focused && g.screen == GameScreen::Playing && !g.chatting && !g.console;
    if (m_window.mouseCaptured() != capture)
        m_window.setMouseCaptured(capture);
    ImGuiIO& io = ImGui::GetIO();
    if (capture)
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    else
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    double dx = 0, dy = 0;
    m_window.getMouseDelta(dx, dy);
    if (capture && !g.staging)
        vf::Camera::applyLook(m_camera.yaw, m_camera.pitch, float(dx), float(dy));
    if (capture && g.staging && g.armHold) { // a look about, her shoulder under his arm
        vf::Camera::applyLook(g.armLookYaw, g.armLookPitch, float(dx), float(dy));
        g.armLookYaw = std::clamp(g.armLookYaw, -0.9f, 0.9f);
        g.armLookPitch = std::clamp(g.armLookPitch, -0.5f, 0.45f);
    }
    if (g.screen == GameScreen::Playing) {
        // the right stick at full tilt: 160 degrees a second round, 115 up and down
        m_camera.yaw -= keys.look.x * 2.8f * dt;
        m_camera.pitch = std::clamp(m_camera.pitch - keys.look.y * 2.0f * dt, -1.5533f, 1.5533f);
    }

    if (g.screen == GameScreen::Playing) {
        vf::game::PlayerInput in;
        in.move = keys.move * (g.mind.hands.held() && !keys.run ? vf::game::kHandPace : 1.f);
        in.run = keys.run && !g.state.weak() && !g.state.wornOut();
        in.jump = keys.jump;
        in.dive = keys.dive && g.data.dive.enabled;
        in.pitch = m_camera.pitch;
        in.panic = g.panic;
        in.yaw = m_camera.yaw;
        in.mayClimb = !g.state.weak();
        if (g.nutT >= 0.f || g.roastT >= 0.f)
            in.move = glm::vec2(0.f, g.offerT >= 0.f && g.offerWalk ? 0.45f : 0.f); // (a step to her with the cob)
        if (g.care.t >= 0.f) // down to the animal and close up to it (animals_care.cpp)
            in.kneel = kKneel, in.move = glm::vec2(0.f, g.care.walk ? 0.4f : 0.f);
        const float walkedBefore = g.player.walked;
        gameLieTick(dt);
        if (g.sitting) {
            // Seated by the fire: any move key or jump stands back up;
            // otherwise the body stays planted (the camera block below
            // pins the eye to the seat).
            if (gameLies()) { // on his towel: he takes his time
                const bool straddling = g.staging && g.stagingKind == vf::game::StageKind::Straddle;
                if (!straddling && (glm::length(keys.move) > 0.1f || jumpEdge))
                    g.lieGoal = 0.f;
                g.player.pos = g.sitPos;
                g.player.vel = glm::vec3(0.f);
            } else if (glm::length(keys.move) > 0.1f || (jumpEdge && !g.staging)) { // (first she sits up)
                g.sitting = false;
                gameMessage("You stand up.");
            } else {
                g.player.pos = g.sitPos;
                g.player.vel = glm::vec3(0.f);
            }
        }
        followSea(g.player.pos);
        in.mayDuck = dugRound(g.player.pos);
        const vf::voxel::SolidTest solid = gameSolid(g.player.pos);
        // geometry can arrive around the body (a layer hot-reload): lift it out
        // (not off his seat: the dinghy's tubes stand round him there)
        if (!g.player.onTrunk && !g.sitting &&
            vf::game::boxBlocked(solid, g.player.pos, g.player.body(g.data.player).radius,
                                 g.player.body(g.data.player).height))
            g.player.unstick(solid, g.data.player, 12.f, in.mayDuck);
        if (g.pushT > 0.f) { // pushed away by her: a step or two back
            g.pushT = std::max(0.f, g.pushT - dt);
            if (!g.sitting && g.pushT > 0.5f * kPushSeconds) {
                in.move = { 0.f, -0.9f };
                g.player.step(solid, in, g.data.player, dt);
            }
        }
        if (!g.sitting && !g.chatting && g.pushT <= 0.f &&
            !g.player.stepClimb(solid, g.data.climbables, in, g.data.player, dt))
            g.player.step(solid, in, g.data.player, dt);
        const float edge = m_sea.loaded() ? m_sea.half() - 4.f : kEdgeOfWorld;
        g.player.pos.x = std::clamp(g.player.pos.x, -edge, edge);
        g.player.pos.z = std::clamp(g.player.pos.z, -edge, edge);
        if (g.player.pos.y < kFallenOut) {
            spdlog::warn("game: fell out of the world - back to the start");
            gameReturnToStart();
        }
        if (!m_args.camSet) {
            m_camera.pos = g.player.eyePos(g.data.player);
            m_camera.pos.y += gameSwellLift();
        }
        if (gameLies())
            gameLieView(dt);
        else if (g.sitting) {
            // Seated eye: lower than standing, look clamped around the fire
            // so she and the flames stay in frame while seated beside her.
            // (his eyes stand before his neck, but do not go nearer to her; the body stays)
            // Seated you can still turn to whoever sits beside you: she is
            // up to ~120 degrees to the side and low on the seat, so the
            // clamp is wide enough to look at her (the old 2.0 / -0.45 left
            // her outside the view and the fire-side prompts out of reach).
            const float rel = std::remainder(m_camera.yaw - g.sitYaw, 6.28318531f);
            m_camera.yaw = g.sitYaw + std::clamp(rel, -2.4f, 2.4f);
            m_camera.pitch = std::clamp(m_camera.pitch, -1.10f, 0.6f);
            const float lean = heSitsOnLog() ? 0.f
                                             : vf::game::leanOverShoulder(m_camera.yaw - g.sitYaw, m_camera.pitch);
            glm::vec3 toHer(0.f);
            if (heSitsOnLog()) { // her place is free or not: it is the same, or he would start as she sits down
                const glm::vec2 way = glm::normalize(fireSeat(-g.sitSide) - fireSeat(g.sitSide));
                toHer = glm::vec3(way.x, 0.f, way.y);
            }
            m_camera.pos = g.sitPos + glm::vec3(0.f, g.data.player.eye * seatedEye(heSitsOnLog()) + lean, 0.f) +
                           vf::game::seatedEyes(m_camera.yaw, toHer) +
                           lean * glm::vec3(std::cos(m_camera.yaw), 0.f, std::sin(m_camera.yaw));
        }
        if (g.staging) {
            // The kiss shot: her eyes measured every frame (she turns), the
            // camera eased to them and back by the pure pose helper. She is
            // spoken to each frame, so she turns this way and holds still.
            // (kissing in bed, the scene stands still)
            g.stagingT -= g.stagingKind == vf::game::StageKind::Bed
                              ? g.bedKiss.step(dt, 1.f - g.stagingT / g.stagingLen)
                              : dt;
            const bool straddling = g.stagingKind == vf::game::StageKind::Straddle;
            if (straddling) {
                g.straddleFor += dt;
                if (g.heldStraddle >= 0.f)
                    g.straddle = std::clamp(g.heldStraddle, 0.f, 1.f);
                else
                    g.straddle = std::clamp(g.straddle + (g.straddleHold ? dt / 2.2f : -dt / 2.0f), 0.f, 1.f);
                // The sex phase eases in once mounted and out with the mount;
                // a script pins it (heldSex). She keeps her bikini.
                if (g.heldSex >= 0.f)
                    g.sexPhase = std::clamp(g.heldSex, 0.f, 1.f);
                else
                    g.sexPhase = std::clamp(g.sexPhase + ((g.sexWanted && g.straddle > 0.99f) ? dt / 3.f : -dt / 2.f),
                                            0.f, 1.f);
                if (g.sexPhase > 0.01f)
                    g.sexTime += dt;
                if (g.straddleHold && g.heldStraddle < 0.f &&
                    g.straddleFor > (g.sexPhase > 0.5f ? 45.f : 14.f)) {
                    g.straddleHold = false;
                    gameMessage("She climbs off you again.");
                }
                if (!g.straddleHold && g.heldStraddle < 0.f && g.straddle <= 0.f)
                    g.stagingT = 0.f; // the blend is home: do not keep the staged camera/input lock
            }
            const size_t k = size_t(std::max(g.stagingBehaviour, 0));
            const bool found = g.stagingBehaviour >= 0 && k < m_microBehaviours.size() &&
                               k < m_microOccluders.size() && m_microBehaviours[k].active &&
                               m_microOccluders[k].layerFile == g.stagingLayerFile;
            if (found) {
                vf::voxel::MicroBehaviour& b = m_microBehaviours[k];
                const vf::voxel::MicroOccluder& o = m_microOccluders[k];
                size_t head = b.rig.bones.size();
                for (size_t q = 0; q < b.rig.bones.size(); ++q)
                    if (b.rig.bones[q].name == "head")
                        head = q;
                const bool posed = head < b.boneRot.size() && head < b.boneXform.size();
                const auto eyesAt = m_glbEyes.find(int(k));
                const glm::mat3 turned = b.renderRot() * (posed ? b.boneRot[head] : glm::mat3(1.f));
                // (a model without eyes: near the top of its box)
                glm::vec3 eyes(0.5f * (o.aabbMin.x + o.aabbMax.x),
                               glm::mix(o.aabbMin.y, o.aabbMax.y, 0.9f),
                               0.5f * (o.aabbMin.z + o.aabbMax.z));
                eyes += b.renderOffset();
                if (posed && eyesAt != m_glbEyes.end())
                    eyes = b.toWorld(b.boneRot[head] * eyesAt->second + b.boneXform[head]);
                const glm::vec3 facing = glm::normalize(turned * b.rig.forward);
                glm::vec3 up = turned * b.rig.up;
                up = glm::normalize(up - facing * glm::dot(up, facing));
                g.kissEyes = eyes;
                g.kissHead = glm::mat3(glm::cross(up, facing), up, facing);
                const glm::vec2 him(g.stagingFromPos.x - eyes.x, g.stagingFromPos.z - eyes.z);
                const bool seated = !straddling && sophiaSeated() && g.stagingBehaviour == m_sophiaMicro;
                if (g.stagingKind != vf::game::StageKind::Bed && !straddling && !seated)
                    b.converse(him);
                // level with her own head: from this near, his eyes would have
                // her bow or throw back her head for every centimetre
                // (beside him she looks where he looks)
                if (posed)
                    g.kissLook = b.toWorld(b.rig.bones[head].a) +
                                 glm::vec3(0.f, 0.14f, 0.f) +
                                 3.f * glm::normalize(glm::vec3(him.x, 0.05f, him.y));
                const glm::vec3 herWay = b.renderRot() * b.rig.forward;
                const bool sideBySide = seated && g.sitting && g.stagingKind == vf::game::StageKind::Arm;
                if (sideBySide) { // into the flames, and where his hand goes: her upper arm on the far side
                    if (posed)
                        g.kissLook = b.toWorld(b.rig.bones[head].a) + 3.f * herWay - glm::vec3(0.f, 0.9f, 0.f);
                    const glm::vec3 herLeft = glm::normalize(glm::cross(glm::vec3(0.f, 1.f, 0.f), herWay));
                    const float hisSide = glm::dot(herLeft, glm::vec3(him.x, 0.f, him.y)) > 0.f ? 1.f : -1.f;
                    g.armLeft = hisSide < 0.f;
                    for (size_t q = 0; q < b.rig.bones.size() && posed; ++q) {
                        const vf::voxel::MicroBone& bone = b.rig.bones[q];
                        if (bone.name.rfind("forearm", 0) != 0 || bone.parent < 0 ||
                            (bone.a.x - b.rig.center.x) * hisSide > 0.f)
                            continue;
                        const size_t up = size_t(bone.parent);
                        const glm::vec3 shoulder = b.toWorld(b.boneRot[up] * b.rig.bones[up].a + b.boneXform[up]);
                        const glm::vec3 elbow = b.toWorld(b.boneRot[q] * bone.a + b.boneXform[q]);
                        g.herTop = shoulder;
                        g.armDown = glm::normalize(elbow - shoulder);
                        const glm::vec3 out = -hisSide * herLeft;
                        g.armOut = glm::normalize(out - g.armDown * glm::dot(out, g.armDown));
                        g.armOn = glm::mix(shoulder, elbow, 0.20f) + 0.055f * sophiaSize(b.scale) * g.armOut;
                    }
                }
                // it begins once she has turned to him
                const float off = std::atan2(him.x * facing.z - him.y * facing.x,
                                             him.x * facing.x + him.y * facing.z);
                if (g.stagingKind != vf::game::StageKind::Bed && !straddling && !seated && std::abs(off) > 0.45f &&
                    g.stagingT + dt >= g.stagingLen &&
                    (g.stagingWait += dt) < 2.5f)
                    g.stagingT = g.stagingLen;
                // the arm round her: held at its middle until he lets go
                const float holdAt = 0.5f * g.stagingLen;
                if (sideBySide) {
                    const bool leaning = g.stagingT <= holdAt;
                    g.leansFor = leaning && g.armHold && !g.inTalk() ? g.leansFor + dt : g.leansFor;
                    const bool down = leaning && g.armHold && sophiaMayLie() &&
                                      (g.lapNext || (g.armHers && g.leansFor > g.data.sophiaLeans.lapAfter));
                    if (down && !g.lapNext)
                        spdlog::info("game: sophia lies down with her head on his lap");
                    g.lapNext = g.lapNext || down;
                    g.lap = std::clamp(g.lap + (down ? dt : -dt) / 3.2f, 0.f, 1.f);
                    if (g.heldLap >= 0.f)
                        g.lap = g.heldLap;
                }
                if ((g.armHold || g.lap > 0.f) && g.stagingKind == vf::game::StageKind::Arm && g.stagingT < holdAt)
                    g.stagingT = holdAt;
                if (straddling) {
                    const float straddleHoldAt = 0.25f * g.stagingLen;
                    if (g.straddleHold && g.straddle > 0.99f && g.stagingT < straddleHoldAt)
                        g.stagingT = straddleHoldAt; // hold the kiss until released or patience runs out
                }
                if (g.heldKiss >= 0.f) // a script holds it there, for captures
                    g.stagingT = std::max(0.01f, 1.f - g.heldKiss) * g.stagingLen;
                const float u = 1.f - std::clamp(g.stagingT / g.stagingLen, 0.f, 1.f);
                g.shot = vf::game::kissShotPose(u, g.stagingFromPos, g.stagingFromYaw, g.stagingFromPitch, eyes,
                                                sideBySide ? herWay : facing, g.stagingKind, up, sideBySide,
                                                g.armHers, g.lap);
                if (g.stagingKind == vf::game::StageKind::Bed && g.bedKiss.t >= 0.f)
                    vf::game::bedKissShot(g.shot, g.bedKiss.t, eyes, up);
                m_camera.pos = g.shot.pos;
                m_camera.yaw = g.shot.yaw;
                m_camera.pitch = g.shot.pitch;
                m_camera.roll = g.shot.roll;
                if (g.stagingKind == vf::game::StageKind::Arm) { // his own look, eased out with the arm
                    const float k = std::clamp(g.shot.hands * 1.4f, 0.f, 1.f);
                    m_camera.yaw += g.armLookYaw * k;
                    m_camera.pitch += g.armLookPitch * k;
                }
            }
            if (!found || g.stagingT <= 0.f) {
                if (g.stagingKind == vf::game::StageKind::Bed) {
                    // he got up and stands beside the bed (kissShotPose): he stays there
                    if (found)
                        g.player.pos = g.shot.standAt - glm::vec3(0.f, g.data.player.eye + g.player.lift - g.player.down(), 0.f);
                    gameBedAfter();
                }
                if (straddling) {
                    const bool hadSex = g.sexNaked || g.sexPhase > 0.5f;
                    g.mind.sunGoal = g.straddleSunGoal;
                    g.straddleHold = false;
                    g.straddle = 0.f;
                    g.straddleFor = 0.f;
                    g.heldStraddle = -1.f;
                    g.sexWanted = false;
                    g.sexPhase = 0.f;
                    g.sexTime = 0.f;
                    g.heldSex = -1.f;
                    if (g.sexNaked) { // the phase may have been pinned up at the end
                        g.sexNaked = false;
                        g.state.flags.erase("bed:naked");
                        g.state.flags.insert("sophia:bikini");
                    }
                    if (hadSex)
                        g.state.flags.insert("done:sophia_sex");
                    if (found)
                        m_microBehaviours[k].followGround = false; // still on her towel; stage 7 resumes walking
                }
                g.staging = false;
                g.stagingWait = 0.f;
                g.armHold = g.armHers = g.lapNext = false;
                g.lap = g.leansFor = 0.f;
                g.armLookYaw = g.armLookPitch = 0.f;
                if (found && g.mind.order == "none")
                    m_microBehaviours[k].command = vf::voxel::MicroBehaviour::Command::Auto;
                g.shot = {};
                m_camera.roll = 0.f;
            }
        }
        sophiaTalkView(dt);
        sophiaTalkTick(dt);
        g.running = in.run && g.player.walked - walkedBefore > 1.2f * g.data.player.walkSpeed * dt;
        gameFootsteps(glm::length(keys.move) > 0.1f, keys.run, walkedBefore, dt);
        if (!g.staging)
            gameFindTargets();
        else {
            g.targetInteract.clear();
            g.hint.clear();
            g.prompt = g.armHold && gameMayChat() ? "Talk to her" : "";
        }
        // under water: her sign asks him whether all is well
        const bool answers = !g.staging && gameHeadUnder() && vf::game::signTakesUse(g.mind.signs, !g.prompt.empty() || !g.hint.empty());
        if (answers)
            g.prompt = g.data.sophiaDive.answer;
        const bool lesson = gameLessonKeys(useEdge);
        if (useEdge && lesson)
            ;
        else if (useEdge && answers)
            g.mind.signAnswer = true;
        else if (useEdge && !g.staging)
            gameUse();
        else if (useEdge && g.armHold)
            gameChatOpen();
        if (drinkEdge)
            gameDrink();
        if (mealEdge)
            gameEat();
        if (callEdge)
            gameCallSophia();
        if (talkEdge)
            gameTalkLineOpen(keys.move.y > 0.1f && !g.sitting);
        if (torchEdge)
            gameToggleTorch();
        if (slotEdge > 0) {
            const std::vector<std::string> carried = g.state.tools(g.data);
            if (size_t(slotEdge) <= carried.size())
                gameEquip(carried[size_t(slotEdge) - 1], true);
        } else if (keys.wheel != 0 && g.state.tools(g.data).size() > 1) {
            g.state.cycleTool(g.data, keys.wheel);
            gameEquip(g.state.equipped);
        }
        if (bagEdge) {
            g.giving = false;
            g.audio.playOr("bag", "click", 0.7f);
            g.screen = GameScreen::Inventory;
        }
        else if (bookEdge) {
            g.screen = GameScreen::Missions;
            g.audio.playOr("page", "click", 0.7f);
        }
        gameCheckMissions();
        g.goalWatch.tick(g.state.objectiveIndex(g.data), dt);
        g.digCooldown -= dt;
        playerNutTick(dt, keys);
        gameWoodTick(dt);
        gameAnimalsTick(dt, glm::length(keys.move) > 0.1f);
        gameWaterRings(dt);
        playerRoastTick(dt, keys);
        if (keys.dig && g.digCooldown <= 0.0f && !g.reloadPending && !g.staging) {
            gameDig();
            g.digCooldown = kDigCooldown;
        }
        g.autosaveIn -= dt;
        if (g.autosaveIn <= 0.0f)
            gameSave();
        gameAdvanceBreath(dt);
        gameAdvanceNeeds(dt);
        if (std::vector<vf::game::Effect> moment;
            !g.reloadPending && g.state.reachMoments(g.data, g.player.pos, moment))
            gameApply(moment);
        sophiaWorkTick(dt);
        sophiaMindTick(dt);
        sophiaLoveTick(dt);
        sophiaCloseTick();
        sophiaOnlineTick(dt);
        for (GameMessage& m : g.messages)
            m.ttl -= dt;
        std::erase_if(g.messages, [](const GameMessage& m) { return m.ttl <= 0.0f; });
        for (GameMessage& m : g.said)
            m.ttl -= dt;
        std::erase_if(g.said, [](const GameMessage& m) { return m.ttl <= 0.0f; });
        if (g.winDelay >= 0.0f && !g.reloadPending) {
            g.winDelay -= dt;
            if (g.winDelay < 0.0f)
                g.screen = GameScreen::Win;
        }
    }
    g.prevDig = keys.dig;
    // the first talk comes of itself to two who sit side by side
    static const bool testOpening = std::getenv("VF_TEST_OPENING") != nullptr;
    if (g.openingTalkIn >= 0.f && g.screen == GameScreen::Playing && g.worldReady &&
        (!g.scripted || testOpening)) {
        g.openingTalkIn -= dt;
        if (g.openingTalkIn < 0.f && g.sitting && !g.state.has("done:sophia_talk")) {
            g.targetItem.clear();
            g.targetPerson.clear(); // he looks straight at her: the talk, not the ring of choices
            g.targetDoor = -1;
            g.targetSpot = 0;
            g.targetWell = false;
            g.targetInteract = "sophia_talk";
            gameUse();
        }
    }
    gameSyncProps();
    gameStandOuthouse();
    gameSyncPower();
    gameSyncVariants();
    gameUpdateHeld(dt);
    playerHands(dt);
    // drawers and the like: they slide or swing open once their flag holds
    for (size_t at = 0; at < g.data.props.size(); ++at) {
        const vf::game::PropDef& p = g.data.props[at];
        if (p.slideWhen.empty() && p.showWhen.empty() && p.hideWhen.empty())
            continue;
        for (size_t i = 0; i < m_microOccluders.size(); ++i) {
            const vf::voxel::MicroOccluder& o = m_microOccluders[i];
            const glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                                 0.5f * (o.aabbMin.z + o.aabbMax.z));
            if (o.layerFile != p.file || glm::distance(glm::vec2(base.x, base.z), glm::vec2(p.pos.x, p.pos.z)) > 0.5f)
                continue;
            const float goal = !p.slideWhen.empty() && g.state.has(p.slideWhen) ? 1.f : 0.f;
            float& way = g.propOpen.try_emplace(at, goal).first->second; // (a loaded game: as it was left)
            constexpr float kOpenSeconds = 0.8f;
            way = goal > way ? std::min(goal, way + dt / kOpenSeconds) : std::max(goal, way - dt / kOpenSeconds);
            const float open = glm::smoothstep(0.f, 1.f, way);
            const bool shown = (p.showWhen.empty() || g.state.has(p.showWhen)) &&
                               (p.hideWhen.empty() || !g.state.has(p.hideWhen));
            const glm::mat3 turn(glm::rotate(glm::mat4(1.f), glm::radians(p.swing) * open, glm::normalize(p.swingAxis)));
            const glm::vec3 pivot = p.swing != 0.f ? p.hinge : base;
            const glm::vec3 off = shown ? p.slide * open : glm::vec3(0.f, -400.f, 0.f);
            m_microSvoPass.setWorldAnimation(i, off, turn, pivot, !shown || open > 0.f);
        }
    }
    // lying in bed, the bedding takes the same soft light from above as her face
    // (glb_mesh.frag: a hemi strength over 1.5 lights the whole model so)
    if (const vf::game::InteractDef* bed = g.data.interactable("bed")) {
        const bool lying = sophiaLying();
        // (her head and her lower shoulder keep the light off what they lie on)
        glm::vec4 head(0.f), shoulder(0.f);
        if (lying && m_sophiaMicro >= 0 && m_sophiaMicro < int(m_microBehaviours.size())) {
            const vf::voxel::MicroBehaviour& her = m_microBehaviours[size_t(m_sophiaMicro)];
            for (size_t k = 0; k < her.rig.bones.size() && k < her.boneRot.size() && k < her.boneXform.size(); ++k) {
                const vf::voxel::MicroBone& q = her.rig.bones[k];
                if (q.name == "head")
                    head = glm::vec4(her.toWorld(her.boneRot[k] * glm::mix(q.a, q.b, 0.5f) + her.boneXform[k]), 0.115f);
            }
            const glm::vec3 l = sophiaBoneWorld(her, "upperarm_l"), r = sophiaBoneWorld(her, "upperarm_r");
            shoulder = glm::vec4(l.y < r.y ? l : r, 0.10f);
        }
        for (size_t i = 0; i < m_microOccluders.size(); ++i) {
            if (int(i) == m_sophiaMicro)
                continue;
            const vf::voxel::MicroOccluder& o = m_microOccluders[i];
            const glm::vec2 c(0.5f * (o.aabbMin.x + o.aabbMax.x), 0.5f * (o.aabbMin.z + o.aabbMax.z));
            if (glm::distance(c, glm::vec2(bed->pos.x, bed->pos.z)) < 1.5f && o.layerFile.size() > 4 &&
                o.layerFile.compare(o.layerFile.size() - 4, 4, ".glb") == 0)
            {
                m_microSvoPass.setFaceHemi(i, lying ? glm::vec3(0.f, 2.f, 0.f) : glm::vec3(0.f));
                m_microSvoPass.setFaceWind(i, head);
                m_microSvoPass.setHairSwing(i, shoulder);
            }
        }
    }
    // VF_STAGE_OBSERVE="RIGHT UP AHEAD" (m, in her head's frame): pictures of a
    // staged scene from outside, for checking it; the scene itself is unchanged
    static const char* const observe = std::getenv("VF_STAGE_OBSERVE");
    if (observe && g.staging) {
        glm::vec3 o(0.f);
        if (std::sscanf(observe, "%f %f %f", &o.x, &o.y, &o.z) == 3) {
            m_camera.pos = g.kissEyes + g.kissHead * o;
            const glm::vec3 d = g.kissEyes - glm::vec3(0.f, 0.35f, 0.f) - m_camera.pos;
            m_camera.yaw = std::atan2(d.z, d.x);
            m_camera.pitch = std::atan2(d.y, std::hypot(d.x, d.z));
            m_camera.roll = 0.f;
        }
    }
    if (g.shotCam.on) {
        const glm::vec3 d = g.shotCam.at - g.shotCam.pos;
        m_camera.pos = g.shotCam.pos;
        m_camera.yaw = std::atan2(d.z, d.x);
        m_camera.pitch = std::atan2(d.y, std::hypot(d.x, d.z));
        m_camera.roll = g.shotCam.roll;
    }
    // the fire's and the stove's flames, and the stove's smoke, stand while they burn
    struct Shown { const std::string* file; glm::vec3 pos; bool burns; };
    const vf::game::FireDef& pit = g.data.fire;
    const bool hung = g.state.has("pot:hung"), dish = g.state.has("pot:boils") || g.state.has("pot:ready");
    for (const Shown& sh : { Shown { &pit.flame, pit.flamePos, g.state.fireBurns() && (!hung || pit.pot.flame.empty()) },
                             Shown { &pit.smoke, pit.smokePos, g.state.fireBurns() },
                             Shown { &pit.pot.flame, pit.flamePos, g.state.fireBurns() && hung },
                             Shown { &pit.pot.model, pit.pot.pos, hung && !dish },
                             Shown { &pit.pot.full, pit.pot.pos, hung && dish },
                             Shown { &pit.pot.steam, pit.pot.steamPos, hung && dish && g.state.fireBurns() },
                             Shown { &g.data.stove.flame, g.data.stove.flamePos, g.state.stoveBurns() },
                             Shown { &g.data.stove.smoke, g.data.stove.smokePos, g.state.stoveBurns() } })
        if (!sh.file->empty())
            for (size_t i = 0; i < m_microOccluders.size(); ++i)
                if (m_microOccluders[i].layerFile == *sh.file) // (each its own file)
                    m_microSvoPass.setWorldAnimation(
                        i, sh.burns ? glm::vec3(0.f) : glm::vec3(0.f, -400.f, 0.f), glm::mat3(1.f),
                        sh.pos, !sh.burns);
    playerChopProps(dt);
    sophiaToolBack();
    sophiaHoldTool();
    sophiaBagShow(dt);
    gameUpdateAudio(dt);
    gameUpdateTorch();
}



void App::shutdownGame()
{
    stopGameWorkers();
    GameRuntime& g = m_game;
    if (!g.active)
        return;
    gameSave();
    m_overlayWriter.flush();
    gameFilmDrop();
    g.audio.shutdown();
    if (g.scripted && !g.script.passed) {
        if (!g.script.finished)
            spdlog::error("game script: FAIL - the run ended before the script did");
        g.exitStatus = 1;
    }
}

// The threads that think and talk for her, stopped (also where a --smoke run
// ends without the game's own epilogue: nothing is saved there).
void App::stopGameWorkers()
{
    // Stop the embedding guard and reload what was loaded at start
    // (game_chat.cpp; the App destructor repeats this as a safety net
    // for exits that skip this epilogue).
    gameRestoreEmbeddingModels();
    if (m_game.sophiaSteerThread.joinable())
        m_game.sophiaSteerThread.join();
    // Quitting must not wait out a reply in the making: tell the workers it
    // is over and take the voice server away from them first.
    m_game.mind.quit = true;
    m_game.ttsStop = true;
    m_game.embedServer.over = true;
    {
        std::lock_guard<std::mutex> lk(m_game.chatMtx);
        ++m_game.chatGen;
    }
    gameChatStopTtsServer();
    if (m_game.chatThread.joinable())
        m_game.chatThread.join();
    if (m_game.chatAskThread.joinable())
        m_game.chatAskThread.join();
    sophiaVoiceStop();
    sophiaMindStop();
    embedStop();
    gameChatStopTtsServer(); // one a worker started meanwhile
    sophiaForgetVoices();
}

} // namespace app
} // namespace vf

