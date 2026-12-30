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
#include "game/well.hpp"
#include "voxel/micro_field.hpp"
#include "voxel/picking.hpp"
#include "voxel/worldfile.hpp"

#include <imgui.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "app/game/game_helpers.hpp"

namespace vf {
namespace app {


using namespace game_detail;

void App::gameFindTargets()
{
    sophiaSteerKick(); // refresh the cached topic choice (no-op when fresh/off)
    GameRuntime& g = m_game;
    g.targetItem.clear();
    g.targetInteract.clear();
    g.targetWell = false;
    g.targetSpot = 0;
    g.prompt.clear();
    g.hint.clear();
    g.targetDoor = -1;
    if (g.chatting || g.talkLine) {
        g.targetPerson.clear();
        return; // live chat owns interaction; no world prompt behind it
    }
    if (g.roastT >= 0.f) { // his hands are full of the cob; but she may have a bite of it
        g.targetPerson.clear();
        if (g.offerT < 0.f && gameCanOffer()) {
            g.prompt = g.data.fire.roast.offer;
            g.targetSpot = 13;
        }
        return;
    }
    const glm::vec3 ro = m_camera.pos;
    const glm::vec3 rd = m_camera.forward();
    if (milkLessonHis(g.milking.animal)) { // she sits behind it, and it is his turn
        gameFindAnimal(ro, rd);
        if (g.targetSpot == 17 && g.careWants.animal == g.milking.animal)
            return;
        g.targetSpot = 0;
        g.prompt.clear();
    }
    float reach = g.data.reach;
    const vf::voxel::PickHit world =
        vf::voxel::rayPickStore(m_layers.store(), ro, rd, reach + 2.0f);
    // Someone under the crosshair hides what is behind them, and only then is
    // there anything to do with them: standing near is not enough.
    float personT = 1e9f;
    std::string personFile;
    for (const std::string& file : g.interactLayerFile)
        if (!file.empty() && file != personFile)
            if (const float t = figureOnRay(file, ro, rd); t >= 0.f && t < personT) {
                personT = t;
                personFile = file;
            }
    const float worldT = std::min(world.hit ? world.dist : 1e9f, personT);
    if (personT < reach)
        reach = personT; // for all but the person

    float best = 1e9f;
    for (const vf::game::ItemDef& item : g.data.items) {
        if (gameItemGone(item) || (!item.until.empty() && !g.state.has(item.until)))
            continue;
        const vf::game::PropDef* prop = g.data.prop(item.prop);
        for (const vf::voxel::MicroOccluder& o : m_microOccluders) {
            if (!prop || o.layerFile != prop->file)
                continue;
            const glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                                 0.5f * (o.aabbMin.z + o.aabbMax.z));
            if (glm::distance(base, prop->pos) > 0.5f)
                continue; // another instance of the same file
            const float t = rayBox(ro, rd, o.aabbMin - kPickPad, o.aabbMax + kPickPad);
            // (what the crosshair is on comes before what it only passes close by)
            const float rank = rayBox(ro, rd, o.aabbMin, o.aabbMax) >= 0.f ? t : t + 100.f;
            if (t >= 0.0f && t <= reach && t <= worldT + 0.05f && rank < best) {
                const glm::vec3 rim(kMicroMargin, 0.0f, kMicroMargin);
                if (item.buried &&
                    vf::game::coveredShare(gameCellQuery(), o.aabbMin + rim,
                                           o.aabbMax - rim) > kDugOutShare) {
                    g.hint = "Still buried. Dig it free.";
                    continue;
                }
                best = rank;
                g.targetItem = item.id;
                g.prompt = item.prompt;
            }
        }
    }
    if (!g.targetItem.empty())
        return;
    g.targetDoor = aimedDoor(ro, rd, reach);
    if (g.targetDoor >= 0) {
        const bool open = m_microBehaviours[size_t(g.targetDoor)].open;
        const bool locked = !open && doorLocked(g.targetDoor);
        g.prompt = open ? "Close the door" : locked ? "Unlock the door" : "Open the door";
        if (locked)
            if (const vf::game::DoorLockDef* lock = doorLock(g.targetDoor))
                g.hint = g.data.lineOf(lock->missing).empty() ? lock->missing : ""; // (he says it when he tries)
        if (!open && outhouseStands() && outhouseDoorAimed(g.targetDoor))
            g.hint = "Left mouse button: knock.";
        return;
    }
    // The cottage stove's mouth wins over the sleeping place before it while
    // there is something to do at it: logs to lay, or a cold stove to explain.
    const vf::game::RecipeDef *dish = nullptr, *lacking = nullptr;
    if (const vf::game::FireDef& stove = g.data.stove;
        stove.enabled && spotInView(stove.pos, stove.radius, ro, rd, reach) &&
        ((dish = g.state.canCook(g.data, g.state.stoveBurns(), &lacking)) || lacking ||
         g.state.wood >= stove.logs || !g.state.stoveBurns())) {
        if (dish) {
            g.prompt = "Cook " + dish->name;
            g.targetSpot = 7;
        } else if (g.state.wood >= stove.logs) {
            g.prompt = g.state.stoveBurns() ? "Put logs in the stove" : "Light the stove";
            g.targetSpot = 6;
        } else if (lacking) {
            g.hint = g.data.words(lacking->missing);
        } else {
            g.hint = "A cold stove. It takes " + std::to_string(stove.logs) +
                     " logs of firewood (you carry " + std::to_string(g.state.wood) + ").";
        }
        return;
    }
    const std::string steerId = sophiaSteerChoice();
    std::string steeredHit;
    int liveIdx = -1; // sophia_livechat index when it is in view-range data
    float bestMiss = 1e9f; // m the crosshair is off the middle of the best so far
    for (size_t ii = 0; ii < g.data.interactables.size(); ++ii) {
        const vf::game::InteractDef& it = g.data.interactables[ii];
        if (!it.enabled)
            continue; // disabled in data (kept for later): never offered
        if (it.id == "beach_lie" && (g.sitting || !(g.state.has("beach:towel") || g.towelsSpread)))
            continue; // his towel beside hers: once hers lies there, or he has spread them
        if (it.id == "sophia_livechat")
            liveIdx = int(ii);
        if (g.scripted && it.id == "sophia_livechat" &&
            !std::getenv("VF_TEST_CHAT"))
            continue; // live chat is interactive-only (deterministic gates)
        // A person's prompt only shows once its moment has come: a layer-bound
        // interactable with unmet needs is not offered (the prompt would be a
        // "not yet" on the wrong moment); other interactables still show so
        // their missing text can explain a locked thing.
        if (!it.layer.empty()) {
            bool met = true, offered = !it.offer.empty();
            for (const std::string& need : it.needs)
                met = met && g.state.has(need);
            for (const std::string& f : it.offer)
                offered = offered && g.state.has(f);
            if (!met && !offered)
                continue;
        }
        if ((!it.repeat && g.state.has("done:" + it.id)) ||
            std::any_of(it.unless.begin(), it.unless.end(),
                        [&](const std::string& f) { return g.state.has(f); }))
            continue;
        // A layer-bound interactable (a person) is aimed at by the body, where
        // and how it is now; the others are a place and a radius.
        const bool person = ii < g.interactLayerFile.size() && !g.interactLayerFile[ii].empty();
        float t = personT, miss = 0.f, before = 0.15f;
        if (person) {
            if (g.interactLayerFile[ii] != personFile || personT > g.data.reach || worldT < personT || gameHeadUnder())
                continue;
        } else {
            miss = rayToSegment(ro, rd, it.pos, it.to, t);
            before += it.radius;
            if (t <= 0.0f || t > std::max(g.data.reach, it.radius + 1.0f) ||
                miss > it.radius || worldT < t - it.radius - 0.1f || personT < t)
                continue;
        }
        // of several about one line, what the crosshair is nearest the middle of
        if (miss >= bestMiss)
            continue;
        // the ray above may slip through a one-cell shell: walls hide things
        if (!vf::game::clearView(gameCellQuery(), ro, ro + rd * std::max(0.f, t - before)))
            continue;
        bestMiss = miss;
        g.targetInteract = it.id;
        g.prompt = it.prompt;
        if (it.id == steerId)
            steeredHit = it.id;
    }
    if (!steeredHit.empty()) {
        g.targetInteract = steeredHit;
        g.prompt = g.data.interactable(steeredHit)->prompt;
    }
    static const bool testChatHook = std::getenv("VF_TEST_CHAT") != nullptr;
    if ((!g.scripted || testChatHook) && !g.chatting && liveIdx >= 0 && !gameHeadUnder() &&
        g.state.has("done:sophia_talk")) {
        // Free conversation is the fallback up close: with her under the
        // crosshair, the idly repeated ambient prompt steps aside for typed talk, but a
        // specific authored beat marked `overChat` (the fire-side courtship,
        // the kiss, the evening talk) wins over the open chat box.
        const vf::game::InteractDef* sel =
            g.targetInteract.empty() ? nullptr : g.data.interactable(g.targetInteract);
        const bool beat = sel && sel->overChat;
        if (!beat && g.interactLayerFile[size_t(liveIdx)] == personFile &&
            personT <= g.data.reach && worldT >= personT) {
            g.targetInteract = "sophia_livechat";
            g.prompt = "Talk freely";
        }
    }
    // a person: E brings up all that can be said or done with her
    g.targetPerson.clear();
    if (const vf::game::InteractDef* sel =
            g.targetInteract.empty() ? nullptr : g.data.interactable(g.targetInteract);
        sel && !sel->layer.empty()) {
        const std::vector<std::string> c = gamePersonChoices(sel->layer);
        if (c.size() == 1 && sel->layer == "sophia" && sophiaChatOnline()) {
            g.targetInteract = c.front();
            g.prompt = g.data.interactable(c.front())->prompt;
        }
        if (c.size() > 1) {
            g.targetPerson = sel->layer;
            std::string name = sel->layer;
            name[0] = char(std::toupper(static_cast<unsigned char>(name[0])));
            g.prompt = name + " ...";
        }
    }
    if (personT <= g.data.reach)
        return; // she is what he looks at, whether or not there is anything to say
    if (g.targetInteract.empty())
        gameFindWell(ro, rd);
    if (g.prompt.empty() && g.hint.empty() && g.targetInteract.empty())
        gameFindPit(ro, rd);
    if (g.prompt.empty() && g.targetInteract.empty())
        gameFindSpot(ro, rd);
    if (g.prompt.empty() && g.hint.empty() && g.targetInteract.empty())
        gameFindAnimal(ro, rd);
    if (g.prompt.empty() && g.hint.empty() && !g.player.onTrunk && !g.state.weak())
        for (const vf::game::Climbable& c : g.data.climbables) {
            const glm::vec2 to(c.base.x - g.player.pos.x, c.base.z - g.player.pos.z);
            if (glm::length(to) < c.radius + g.data.player.radius + 0.35f &&
                std::abs(g.player.pos.y - c.base.y) < 0.8f)
                g.hint = "Hold forward at the trunk to climb.";
        }
}

// The kitchen's table and barrel, when there is something to do at them.

void App::gameFindSpot(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const auto inView = [&](const vf::game::SpotDef& s) {
        const glm::vec3 to = s.pos - ro;
        const float t = glm::dot(to, rd);
        return s.enabled && t > 0.f && glm::length(to) <= g.data.reach &&
               glm::length(to - rd * t) <= s.radius;
    };
    const vf::game::RainDef& rain = g.data.rain;
    if (rain.enabled && spotInView(rain.pos, rain.radius, ro, rd, g.data.reach)) {
        if (g.state.rainLeft(g.data) < 1)
            g.hint = rain.empty;
        else if (!g.state.hasBottle())
            g.hint = g.state.bottleHers() ? "Sophia has the bottle." : "You need a bottle to take the water with you.";
        else if (g.state.bottleFull)
            g.hint = "Rain water. Your bottle is full.";
        else {
            g.prompt = "Fill the bottle at the rain barrel";
            g.targetSpot = 10;
        }
    } else if (inView(g.data.barrel)) {
        if (g.state.bottleFull && g.state.hasBottle() && !g.state.barrelFull)
            g.prompt = "Pour your bottle into the barrel";
        else if (!g.state.bottleFull && g.state.barrelFull && g.state.hasBottle())
            g.prompt = "Fill your bottle from the barrel";
        else
            g.hint = g.state.barrelFull ? "The barrel holds a bottleful."
                                        : "An empty water barrel.";
        g.targetSpot = g.prompt.empty() ? 0 : 2;
    } else if (inView(g.data.table)) {
        bool meal = false;
        for (const std::string& id : g.state.inventory)
            if (const vf::game::ItemDef* item = g.data.item(id))
                meal |= item->meal && !item->cook;
        if (meal && g.state.can("pick"))
            g.prompt = "Break open the coconut and eat";
        else if (g.state.bottleFull && g.state.hasBottle())
            g.prompt = "Sit and drink";
        g.targetSpot = g.prompt.empty() ? 0 : 1;
    } else if (const vf::game::FireDef& fire = g.data.fire;
               fire.enabled && spotInView(fire.pos, fire.radius, ro, rd, g.data.reach + 0.8f)) {
        const std::string logs = std::to_string(fire.logs);
        const vf::game::RecipeDef* lacking = nullptr;
        if (gamePotSpot()) {
        } else if (const vf::game::RecipeDef* dish = g.state.canCook(g.data, g.state.fireBurns(), &lacking)) {
            g.prompt = "Cook " + dish->name;
            g.targetSpot = 4;
        } else if (g.state.wood >= fire.logs) {
            g.prompt = g.state.fireBurns() ? "Put logs on the fire" : "Light the fire";
            g.targetSpot = 3;
        } else if (lacking && !lacking->missing.empty()) {
            g.hint = g.data.words(lacking->missing);
        } else if (g.state.fireBurns()) {
            g.hint = "The fire burns. Corn can be grilled over it on a stick (F).";
        } else {
            g.hint = "A fire pit. It takes " + logs + " logs (you carry " +
                     std::to_string(g.state.wood) + ").";
        }
    } else if (g.data.chop.enabled && g.data.chop.rounds &&
               std::any_of(g.data.chop.piles.begin(), g.data.chop.piles.end(),
                           [&](const vf::game::SpotDef& p) { return spotInView(p.pos, p.radius, ro, rd, g.data.reach); })) {
        g.prompt = g.data.chop.pilePrompt + " (" + std::to_string(g.state.rounds) + " / " +
                   std::to_string(g.data.chop.carry) + ")";
        g.targetSpot = 5;
    } else if (const vf::game::ChopDef& chop = g.data.chop; chop.enabled) {
        for (size_t i = 0; i < chop.blocks.size(); ++i) {
            if (!spotInView(chop.blocks[i].pos, chop.blocks[i].radius, ro, rd, g.data.reach))
                continue;
            const bool axe = g.state.can(chop.ability);
            const bool ready = !chop.rounds || g.state.blockLog == int(i);
            if (sophiaAtBlock(int(i)))
                g.hint = "Sophia is splitting logs here.";
            else if (ready && !axe)
                g.hint = g.mind.holds.empty() ? "A log on the chopping block. You would need an axe."
                                              : "Sophia has the axe.";
            else if (ready)
                g.hint = "Hold the left mouse button to chop wood (" + std::to_string(g.state.wood) + " / " +
                         std::to_string(chop.need) + ").";
            else if (g.state.rounds > 0 && g.state.blockLog < 0) {
                g.prompt = chop.putPrompt + " (" + std::to_string(g.state.rounds) + ")";
                g.targetSpot = 8;
                g.targetBlock = int(i);
            } else if (axe && !gameChopItem().empty()) {
                g.prompt = chop.leavePrompt;
                g.targetSpot = 9;
            } else
                g.hint = "A chopping block. You would need an axe.";
            break;
        }
    }
    if (g.prompt.empty() && g.hint.empty())
        gameFindTree(ro, rd);
}

// The fire's flames follow its state: lit voxels while it burns, charcoal after.

void App::gameSetFire(bool lit)
{
    GameRuntime& g = m_game;
    const std::string& region = g.data.fire.region;
    if (region.empty())
        return;
    if (lit)
        g.state.litRegions.insert(region);
    else
        g.state.litRegions.erase(region);
    gamePaintRegion(region, lit);
    gameSay(lit ? "fire_lit" : "fire_out", 60.f);
    vkDeviceWaitIdle(m_ctx.device());
    uploadLightSources(); // the flames are a light now (or no longer)
}

// A blow at the chopping block under the crosshair. False when none is there.

bool App::gameChop(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const vf::game::ChopDef& chop = g.data.chop;
    if (!chop.enabled || !g.state.can(chop.ability))
        return false;
    int block = -1;
    for (size_t i = 0; i < chop.blocks.size() && block < 0; ++i)
        if (spotInView(chop.blocks[i].pos, chop.blocks[i].radius, ro, rd, g.data.reach))
            block = int(i);
    if (block < 0)
        return false;
    if (g.state.wood >= chop.need) {
        gameMessage("You carry all the wood you can.");
        return true;
    }
    if (chop.rounds && g.state.blockLog != block) { // nothing on the block to split
        if (!g.splitHinted)
            gameMessage(g.state.rounds > 0 ? chop.bare : chop.noRound);
        g.splitHinted = true;
        return true;
    }
    g.splitHinted = false;
    g.audio.play("chop");
    if (g.state.chopLog(chop, block)) {
        g.splitT = 0.f; // the round on the block falls apart
        g.splitBlock = block;
        g.audio.play("pickup");
        gameMessage(chop.rounds ? "The log splits into firewood (" + std::to_string(g.state.wood) +
                                      " of " + std::to_string(chop.need) + ", " +
                                      std::to_string(g.state.rounds) + (g.state.rounds == 1 ? " log left)." : " logs left).")
                                : "A log falls apart (" + std::to_string(g.state.wood) + " of " +
                                      std::to_string(chop.need) + ")."); 
        gameSay(g.state.wood >= chop.need ? "wood_enough" : "chop", 120.f);
        gameSave();
    }
    return true;
}


void App::gameUseSpot()
{
    GameRuntime& g = m_game;
    if (g.targetSpot == 11) { // the pot on its poles over the pit
        g.state.flags.insert("pot:hung");
        g.audio.playOr("pot", "pickup");
        gameMessage(g.data.fire.pot.message.empty() ? "The pot hangs over the fire." : g.data.fire.pot.message);
        spdlog::info("game: the pot hangs over the fire");
    } else if (const vf::game::RecipeDef* next =
                   g.targetSpot == 4 ? g.state.canCook(g.data, g.state.fireBurns()) : nullptr;
               next && next->pot && g.state.has("pot:hung")) {
        g.state.putIn(g.data, true);
        g.state.flags.insert("pot:boils");
        g.simmerT = 0.f;
        g.audio.playOr("pour", "pickup");
        gameMessage(next->start.empty() ? "It simmers over the fire." : next->start);
        spdlog::info("game: {} simmers", next->name);
    } else if (g.targetSpot == 4 || g.targetSpot == 7 || g.targetSpot == 12) { // over the fire, on the stove, from the pot
        const vf::game::RecipeDef* dish =
            g.targetSpot == 12 ? gamePotDish()
                               : g.state.cook(g.data, g.targetSpot == 4 ? g.state.fireBurns() : g.state.stoveBurns());
        if (!dish)
            return;
        if (g.targetSpot == 12) {
            g.state.flags.erase("pot:ready");
            g.state.flags.erase("pot:boils");
            g.state.serve(*dish);
        } else if (dish->pot && !g.state.has("pot:boils") && !g.state.has("pot:ready")) {
            g.state.flags.erase("pot:hung"); // he has carried it indoors
        }
        g.audio.playOr(dish->pot ? "eat" : "frying", "pickup");
        const std::string alone = dish->message.empty() ? "You cook " + dish->name + " and eat it." : dish->message;
        gameMessage(sophiaSharedMeal() && !dish->shared.empty() ? dish->shared : alone);
        if (!dish->voice.empty())
            gameSpeak(dish->voice);
    } else if (g.targetSpot == 8) { // a log out of the bag on the block
        if (!g.state.putLog(g.data.chop, g.targetBlock))
            return;
        g.splitT = -1.f; // (the last one's halves are cleared away)
        g.audio.playOr("log", "step_wood");
        gameSave();
    } else if (g.targetSpot == 9) { // the axe back into the block, for whoever needs it next
        const std::string id = gameChopItem();
        if (!g.state.putBack(g.data, id))
            return;
        g.audio.play("chop");
        gameMessage("The axe stands in the block.");
        gameSyncProps();
        gameSave();
    } else if (g.targetSpot == 16) {
        gameTakeHay();
        return;
    } else if (g.targetSpot == 17) {
        gameCareFor();
        return;
    } else if (g.targetSpot == 15) {
        gameLayLog();
        return;
    } else if (g.targetSpot == 14) {
        gameTakeLog();
        return;
    } else if (g.targetSpot == 5) { // logs from the pile into the bag
        const vf::game::ChopDef& chop = g.data.chop;
        for (const std::string& n : chop.pileNeeds)
            if (!g.state.has(n)) {
                g.audio.play("click");
                gameMessage(chop.pileMissing);
                return;
            }
        if (g.state.rounds >= chop.carry) {
            gameMessage(chop.pileFull);
            return;
        }
        const int took = chop.carry - g.state.rounds;
        g.state.rounds = chop.carry;
        g.audio.playOr("log", "pickup");
        gameMessage("You load " + std::to_string(took) + (took == 1 ? " log" : " logs") +
                    " into your backpack. Split them at the chopping block.");
    } else if (g.targetSpot == 3) {
        const vf::game::FireDef& fire = g.data.fire;
        const bool burning = g.state.fireBurns();
        switch (g.state.layFire(fire)) {
        case vf::game::FireResult::Missing:
            g.audio.play("click");
            gameMessage(fire.missing);
            return;
        case vf::game::FireResult::NoWood: return;
        case vf::game::FireResult::Laid: break;
        }
        if (!burning)
            gameSetFire(true);
        g.audio.playOr(burning ? "log" : "light_fire", "pickup");
        gameMessage(burning ? "You put more logs on the fire."
                            : "The logs catch. A fire crackles in the pit.");
    } else if (g.targetSpot == 6) {
        const vf::game::FireDef& stove = g.data.stove;
        const bool burning = g.state.stoveBurns();
        switch (g.state.layStove(stove)) {
        case vf::game::FireResult::Missing:
            g.audio.play("click");
            gameMessage(stove.missing);
            return;
        case vf::game::FireResult::NoWood: return;
        case vf::game::FireResult::Laid: break;
        }
        if (!burning && !stove.region.empty()) {
            g.state.litRegions.insert(stove.region);
            gamePaintRegion(stove.region, true);
        }
        g.audio.playOr(burning ? "log" : "light_fire", "pickup");
        spdlog::info("game: stove {} ({:.0f} s)", burning ? "fed" : "lit", g.state.stoveLeft);
        gameMessage(burning ? "You push more logs into the stove."
                            : "The kindling catches. The stove starts to crackle, and warmth "
                              "spreads through the cottage.");
    } else if (g.targetSpot == 10) {
        if (!g.state.fillAtRain(g.data))
            return;
        g.audio.playOr("fill", "pickup");
        const bool last = g.state.rainLeft(g.data) < 1;
        gameMessage(last && !g.data.rain.last.empty() ? g.data.rain.last
                                                      : "The bottle fills with rain water. Press Q to drink.");
        gameRainLow();
        if (last)
            sophiaNoteEvent("the rain barrel is empty now");
        spdlog::info("game: {} bottles left in the rain barrel", g.state.rainLeft(g.data));
    } else if (g.targetSpot == 2) {
        const vf::game::BarrelUse used = g.state.useBarrel();
        if (used == vf::game::BarrelUse::Nothing)
            return;
        gameMessage(used == vf::game::BarrelUse::Stored
                        ? "You pour the water into the barrel for later."
                        : "You fill the bottle from the barrel.");
        g.audio.playOr(used == vf::game::BarrelUse::Stored ? "pour" : "fill", "pickup");
    } else if (g.state.openMeal(g.data)) {
        g.audio.playOr("stone", "step_stone");
        g.audio.playOr("eat", "pickup");
        gameMessage("You split the coconut at the table and eat it.");
        sophiaSharedMeal();
    } else if (g.state.drinkBottle()) {
        g.audio.playOr("drink", "click");
        gameMessage(sophiaSharedDrink() ? "Cool, fresh water. You hand Sophia the bottle, and she drinks too."
                                        : "Cool, fresh water.");
    } else {
        return;
    }
    gameSave();
}

// The pot over the pit: hung there, it takes what the soup needs, simmers and is eaten from.
// True when there is something to say or do about it.

bool App::gamePotSpot()
{
    GameRuntime& g = m_game;
    const vf::game::FireDef::Pot& pot = g.data.fire.pot;
    if (pot.needs.empty() || !g.state.has(pot.needs))
        return false;
    if (g.state.has("pot:ready")) {
        g.prompt = "Eat from the pot";
        g.targetSpot = 12;
        return true;
    }
    const bool burning = g.state.fireBurns();
    if (g.state.has("pot:boils") && burning) {
        g.hint = "The pot simmers over the fire.";
        return true;
    }
    if (g.state.has("pot:hung") || !burning)
        return false;
    if (const vf::game::RecipeDef* dish = g.state.canCook(g.data, burning); dish && !dish->pot)
        return false; // the mussels he has the pan for come first
    g.prompt = pot.prompt;
    g.targetSpot = 11;
    return true;
}

const vf::game::RecipeDef* App::gamePotDish() const
{
    for (const vf::game::RecipeDef& r : m_game.data.recipes)
        if (r.pot)
            return &r;
    return nullptr;
}

void App::gamePotTick(float dt)
{
    GameRuntime& g = m_game;
    if (!g.state.has("pot:boils")) {
        g.simmerT = 0.f;
        return;
    }
    const vf::game::RecipeDef* dish = gamePotDish();
    if (!dish || !g.state.fireBurns())
        return;
    g.simmerT += dt;
    if (g.simmerT < dish->simmer)
        return;
    g.state.flags.erase("pot:boils");
    g.state.flags.insert("pot:ready");
    gameMessage(dish->ready.empty() ? "It is ready." : dish->ready);
    spdlog::info("game: {} is ready", dish->name);
    gameSave();
}

// The unfinished well in view: offer to lay its next ring of stones.

void App::gameFindWell(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const vf::game::WellDef& def = g.data.well;
    if (!def.enabled || !g.state.hasWell)
        return;
    const glm::vec3 mouth =
        vf::game::cellCentre({ g.state.wellCentre.x, g.state.wellTop, g.state.wellCentre.z });
    const glm::vec3 to = mouth - ro;
    const float t = glm::dot(to, rd);
    if (t <= 0.f || glm::length(to) > g.data.reach + 0.8f || glm::length(to - rd * t) > 0.8f)
        return;
    if (g.state.wellRings >= def.rings) { // finished: water to take
        if (!g.state.hasBottle()) {
            g.hint = g.state.bottleHers() ? "Sophia has the bottle." : "You need a bottle to take the water with you.";
            return;
        }
        if (g.state.bottleFull)
            return;
        g.targetWell = true;
        g.prompt = "Fill the bottle";
        return;
    }
    const int cost = (g.data.quarry.need + def.rings - 1) / def.rings;
    if (g.state.stones < cost) {
        g.hint = "Your well needs " + std::to_string(cost - g.state.stones) +
                 " more stones from the volcano.";
        return;
    }
    g.targetWell = true;
    g.prompt = "Lay stones (ring " + std::to_string(g.state.wellRings + 1) + " of " +
               std::to_string(def.rings) + ")";
}


void App::gameBuildWell()
{
    GameRuntime& g = m_game;
    const vf::game::WellDef& def = g.data.well;
    if (g.state.wellRings >= def.rings) {
        if (!g.state.wellReady(g.data)) { // the well asks for more (a rope)
            g.audio.play("click");
            gameMessage(def.missing);
            sophiaSawHimFail(def.missing);
            if (!def.missingVoice.empty() && !g.audio.mixer()->queued("voice:" + def.missingVoice)) {
                g.audio.mixer()->hush();
                gameSpeak(def.missingVoice);
            }
            return;
        }
        if (g.state.fillBottle(g.data)) {
            g.audio.playOr("well_fill", "pickup");
            gameMessage("You lower the bottle on the rope. It comes up full. Press Q to drink.");
            gameSave();
        }
        return;
    }
    vf::game::WellSite site;
    site.centre = g.state.wellCentre;
    site.bottom = g.state.wellBottom;
    site.top = g.state.wellTop;
    const std::vector<glm::ivec3> ring = vf::game::planRing(site, g.state.wellRings, def);
    if (vf::game::ringBlocks(ring, g.player.pos, g.data.player.radius, g.data.player.height)) {
        gameMessage("Climb out of the way first.");
        return;
    }
    std::vector<vf::voxel::StoreEdit> edits;
    if (g.state.wellRings == 0) { // the shaft, cleared down to the water
        const vf::game::CellQuery query = gameCellQuery();
        for (const glm::ivec3& c : vf::game::planShaft(site, def)) {
            if (!query(c.x, c.y, c.z).solid)
                continue;
            vf::voxel::StoreEdit e;
            e.x = c.x;
            e.y = c.y;
            e.z = c.z;
            e.mode = vf::voxel::StoreEdit::Mode::Clear;
            edits.push_back(e);
        }
    }
    for (const glm::ivec3& c : ring) {
        vf::voxel::StoreEdit e;
        e.x = c.x;
        e.y = c.y;
        e.z = c.z;
        e.mode = vf::voxel::StoreEdit::Mode::Set; // object cells: no spade takes them
        e.mat = uint8_t(def.stone);
        edits.push_back(e);
    }
    gameCommit(edits);
    g.state.stones -= (g.data.quarry.need + def.rings - 1) / def.rings;
    ++g.state.wellRings;
    std::vector<vf::game::Effect> warnings;
    g.state.tireWell(g.data.needs, warnings);
    for (const vf::game::Effect& e : warnings)
        gameMessage(e.arg);
    g.audio.playOr("stone", "step_stone");
    g.audio.play("pickup");
    spdlog::info("game: well ring {} of {}", g.state.wellRings, def.rings);
    if (g.state.wellRings >= def.rings) {
        g.state.flags.insert({ "done:well", "done:stones" });
        gameMessage("The wall is built. Fresh water stands in your well.");
        if (!g.data.well.voice.empty())
            gameSpeak(g.data.well.voice);
    }
    gameSave();
}

void App::gameRainLow()
{
    GameRuntime& g = m_game;
    const int left = g.state.rainLeft(g.data);
    if (left > 0 && left <= 2 && !g.state.wellReady(g.data) && !g.data.rain.low.empty())
        gameMessage(g.data.rain.low);
}

// After a spade stroke: has the hole become a place for the well?

void App::gameCheckWell(glm::ivec3 dug, const std::map<int, int>& removed)
{
    GameRuntime& g = m_game;
    const vf::game::WellDef& def = g.data.well;
    if (!def.enabled || (g.state.hasWell && g.state.wellRings > 0))
        return; // one well; once begun it stays where it is
    const auto site = vf::game::findWellSite(gameCellQuery(), dug, def);
    if (site && site->spot == vf::game::WellSpot::Ready) {
        const bool first = !g.state.hasWell;
        g.state.hasWell = true;
        g.state.wellCentre = site->centre;
        g.state.wellBottom = site->bottom;
        g.state.wellTop = site->top;
        if (first) {
            g.state.flags.insert("done:wellsite");
            g.audio.play("pickup");
            gameMessage("Water! This can be your well. Line it with stones from the volcano.");
            spdlog::info("game: well site found");
        }
        return;
    }
    const auto any = [&](const std::vector<int>& mats) {
        for (const int m : mats)
            if (removed.count(m))
                return true;
        return false;
    };
    // What he says about it, he says once, and only while they need a well: every other hole
    // is dug for something else.
    const vf::game::MissionDef* need = g.data.mission(g.data.rain.mission);
    if (g.state.hasWell || (need && !g.state.missionOpen(g.data, *need)))
        return;
    if (site || any(def.sand)) {
        if (g.state.tellOnce("well_sand"))
            gameMessage("Water from sand would be salty. Dig your well on the grass.");
    } else if (any(def.ground) && ++g.grassStrokes >= 6 && g.state.tellOnce("well_deeper")) {
        gameMessage("Keep digging until water shows. Lower ground is nearer the water.");
    }
}


std::vector<glm::vec3> App::gameVisibleItems()
{
    std::vector<glm::vec3> out;
    GameRuntime& g = m_game;
    const float range =
        vf::game::goalHelp(g.settings.guidance, g.data.guide, g.goalWatch.seconds).glint;
    if (range <= 0.f)
        return out;
    for (const vf::game::ItemDef& item : g.data.items) {
        const vf::game::PropDef* prop = g.data.prop(item.prop);
        if (!prop || gameItemGone(item))
            continue;
        for (const vf::voxel::MicroOccluder& o : m_microOccluders) {
            if (o.layerFile != prop->file)
                continue;
            const glm::vec3 at = 0.5f * (o.aabbMin + o.aabbMax);
            const glm::vec3 to = at - m_camera.pos;
            const float dist = glm::length(to);
            if (dist > range || dist < 0.1f ||
                glm::distance(glm::vec2(at.x, at.z),
                              glm::vec2(prop->pos.x, prop->pos.z)) > 0.5f)
                continue;
            // buried or behind a wall: no glint
            const vf::voxel::PickHit hit =
                vf::voxel::rayPickStore(m_layers.store(), m_camera.pos, to / dist, dist);
            if (!hit.hit || hit.dist > dist - 0.25f)
                out.push_back(glm::vec3(at.x, o.aabbMax.y, at.z));
        }
    }
    return out;
}


std::vector<std::string> App::gamePersonChoices(const std::string& layer) const
{
    const GameRuntime& g = m_game;
    std::vector<std::string> out;
    static const bool testChat = std::getenv("VF_TEST_CHAT") != nullptr;
    const bool online = sophiaChatOnline();
    for (const vf::game::InteractDef& it : g.data.interactables) {
        if (!it.enabled || it.layer != layer)
            continue;
        if (it.id == "sophia_give") { // out of the bag, whatever there is in it
            if (g.state.has("done:sophia_talk") && !g.data.sophiaGive.empty() && !g.state.inventory.empty())
                out.push_back(it.id);
            continue;
        }
        if (online && !(it.withChat && !it.needs.empty())) { // all else goes by talking to her
            if (it.withChat || std::none_of(g.data.interactables.begin(), g.data.interactables.end(),
                                            [&](const vf::game::InteractDef& o) {
                                                return o.layer == layer && o.withChat;
                                            }))
                out.push_back(it.id);
            continue;
        }
        if (it.id == "sophia_livechat") { // free talk, once they have met
            if ((!g.scripted || testChat || online) && g.state.has("done:sophia_talk"))
                out.push_back(it.id);
            continue;
        }
        if ((!it.repeat && g.state.has("done:" + it.id)) ||
            std::any_of(it.unless.begin(), it.unless.end(),
                        [&](const std::string& f) { return g.state.has(f); }))
            continue;
        bool met = true, offered = !it.offer.empty();
        for (const std::string& need : it.needs)
            met = met && g.state.has(need);
        for (const std::string& f : it.offer)
            offered = offered && g.state.has(f);
        if (met || offered)
            out.push_back(it.id);
    }
    return out;
}

void App::gameUse()
{
    GameRuntime& g = m_game;
    std::vector<vf::game::Effect> effects;
    if (g.targetItem.empty() && g.targetDoor >= 0) {
        const vf::game::DoorLockDef* lock = doorLock(g.targetDoor);
        if (lock && doorLocked(g.targetDoor)) {
            g.audio.play("click");
            gameMessage(lock->missing);
            sophiaSawHimFail(lock->missing);
            if (!lock->missingVoice.empty() &&
                !g.audio.mixer()->queued("voice:" + lock->missingVoice)) {
                g.audio.mixer()->hush();
                gameSpeak(lock->missingVoice);
            }
            return;
        }
        if (gameOuthouseTaken())
            return;
        toggleDoor(g.targetDoor);
        g.audio.play("barn_open");
        if (lock && !lock->unlock.empty() && (lock->flag.empty() || !g.state.has(lock->flag)) &&
            m_microBehaviours[size_t(g.targetDoor)].open) {
            gameMessage(lock->unlock);
            if (!lock->flag.empty()) {
                g.state.flags.insert(lock->flag);
                gameSave();
            }
        }
    } else if (!g.targetItem.empty()) {
        const std::string id = g.targetItem;
        if (!g.data.carryNeeds.empty() && "item:" + id != g.data.carryNeeds &&
            !g.state.has(g.data.carryNeeds)) {
            g.audio.play("click");
            gameMessage(g.data.carryMissing);
            return;
        }
        if (!g.state.collect(g.data, id, effects))
            return;
        spdlog::info("game: picked up '{}'", id);
        sophiaWitness("he picked up '" + id + "'", g.player.pos);
        g.targetItem.clear();
        g.prompt.clear();
        g.hint.clear();
        gameSyncProps(); // without the prop
        g.audio.mixer()->hush(); // a new remark replaces the old
        if (const vf::game::ItemDef* item = g.data.item(id); item && !item->note.empty()) {
            g.noteTitle = item->name;
            g.noteText = item->note;
            g.screen = GameScreen::Note;
        }
        gameApply(effects);
    } else if (g.targetSpot == 13) { // he holds the grilled cob out to her
        g.offerT = g.offerStep = 0.f;
        g.offered = true;
    } else if (g.targetSpot != 0 && g.targetInteract.empty()) {
        gameUseSpot();
    } else if (g.targetWell && g.targetInteract.empty()) {
        gameBuildWell();
    } else if (!g.targetPerson.empty() && g.screen == GameScreen::Playing) {
        g.choices = gamePersonChoices(g.targetPerson);
        g.choiceHover = -1;
        g.screen = GameScreen::Choice;
        g.audio.play("click");
    } else if (!g.targetInteract.empty()) {
        const std::string id = g.targetInteract;
        if (id == "firesit") { // engine-handled: sit by the fire (toggle)
            if (g.sitting) {
                g.sitting = false;
                gameMessage("You stand up by the fire.");
            } else {
                const vf::game::FireDef& fire = g.data.fire;
                const bool lit = g.state.fireBurns();
                glm::vec2 dir(g.player.pos.x - fire.pos.x,
                              g.player.pos.z - fire.pos.z);
                if (glm::length(dir) < 1e-4f)
                    dir = glm::vec2(1.f, 0.f);
                dir = glm::normalize(dir);
                const bool bench = glm::length(fire.seatDir) > 0.f;
                if (bench) // onto the log, whichever side he came from
                    dir = fire.seatDir;
                const float out = fire.radius + (bench ? 0.45f : 0.30f);
                g.sitPos = glm::vec3(fire.pos.x + dir.x * out, g.player.pos.y,
                                     fire.pos.z + dir.y * out);
                if (fire.seatY > 0.f) {
                    // the place she leaves him, else the one he stands nearer to
                    const glm::vec2 at(g.player.pos.x, g.player.pos.z);
                    const auto nearer = [&](glm::vec2 p) {
                        return glm::distance(p, fireSeat(1.f)) < glm::distance(p, fireSeat(-1.f)) ? 1.f : -1.f;
                    };
                    g.sitSide = nearer(at);
                    if (sheSitsOnLog()) {
                        const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
                        const glm::vec3 her = b.toWorld(b.rig.center);
                        g.sitSide = -nearer({ her.x, her.z });
                    }
                    const glm::vec2 seat = fireSeat(g.sitSide);
                    g.sitPos = glm::vec3(seat.x, fire.seatTop, seat.y);
                } else if (bench) { // its top, found from above
                    const vf::voxel::SolidTest solid = gameSolid(g.sitPos);
                    float y = g.player.pos.y + 1.2f;
                    while (y > g.player.pos.y - 1.5f &&
                           !solid({ g.sitPos.x, y - 0.05f, g.sitPos.z }))
                        y -= 0.05f;
                    g.sitPos.y = y;
                }
                // (square to the log: turned to the flames his legs went into the wood)
                g.sitYaw = bench ? std::atan2(-dir.y, -dir.x)
                                 : std::atan2(fire.pos.z - g.sitPos.z, fire.pos.x - g.sitPos.x);
                g.sitting = true;
                if (lit)
                    g.state.flags.insert("care:firesit"); // sitting with her: earns love
                g.player.settleView();
                gameMessage(lit ? "You settle down on the log by the fire." : "You sit down on the log.");
                spdlog::info("game: player sits by the fire");
            }
            gameSave();
            return;
        }
        if (id == "beach_lie") { // engine-handled: on his towel beside her
            gameLieDown();
            return;
        }
        if (id == "sophia_give") { // engine-handled: the bag, open for her
            g.giving = true;
            g.screen = GameScreen::Inventory;
            return;
        }
        if (id == "sophia_bottle_give" || id == "sophia_bottle_ask") { // engine-handled: the one bottle
            if (id == "sophia_bottle_ask")
                gameAskBottle();
            else
                gameGive("bottle");
            return;
        }
        if (id == "dive_yes" || id == "dive_later") { // engine-handled: her diving course
            gameDiveAnswer(id == "dive_yes");
            return;
        }
        if (id == "sophia_livechat") { // engine-handled: live conversation
            if (!g.state.has("done:sophia_talk") && sophiaChatOnline()) {
                g.targetInteract = "sophia_talk"; // it begins with their first words
                gameUse();
            } else if (!g.state.has("done:sophia_talk")) {
                gameMessage("She is still watching the sea flatten out. Talk to her first.");
                return;
            }
            gameChatOpen();
            return;
        }
        if (id == "bed") { // engine-handled: rest alone or beside her
            gameUseBed();
            return;
        }
        switch (g.state.interact(g.data, id, effects)) {
        case vf::game::InteractResult::Missing: {
            g.audio.play("click");
            // one need alone missing may have its own words (missingEach)
            const vf::game::InteractDef& def = *g.data.interactable(id);
            const std::vector<std::string> lacking = g.state.missingNeeds(def);
            const auto each = lacking.size() == 1 ? def.missingEach.find(lacking.front())
                                                  : def.missingEach.end();
            const bool own = each != def.missingEach.end(); // (the recording is of the common words)
            const std::string& text = own ? each->second : def.missing;
            const std::string line = own ? std::string() : def.missingVoice;
            if (!line.empty() && g.audio.mixer()->queued("voice:" + line))
                break; // she is saying it already
            if (!line.empty())
                g.audio.mixer()->hush();
            if (text.starts_with("@")) {
                gameMessage(text); // his own words
            } else if (def.layer == "sophia" || g.data.sophiaSpeaks(line)) {
                sophiaSays(text, line.empty() ? std::vector<std::string>() : std::vector<std::string> { line });
            } else {
                gameMessage(text);
                if (!line.empty())
                    gameSpeak(line);
                sophiaSawHimFail(text);
            }
            break;
        }
        case vf::game::InteractResult::TooEarly:
            g.audio.play("click");
            gameOfferRest(*g.data.interactable(id)); // until dusk
            break;
        case vf::game::InteractResult::Done: {
            spdlog::info("game: used '{}'", id);
            g.targetInteract.clear();
            g.prompt.clear();
            if (const vf::game::InteractDef* place = g.data.interactable(id);
                !place->restNight.empty() && g.state.sleepsTillMorning(g.data.clock))
                gameOfferRest(*place); // a place to sleep, from dusk on: the night through
            // a repair swaps a broken machine for the running one
            if (std::any_of(g.data.machines.begin(), g.data.machines.end(),
                            [&](const vf::game::MachineDef& m) {
                                return m.runsWhen == "done:" + id;
                            }))
                gameReloadMicro();
            // What is told now is heard at once: with her, it ends the talk they
            // were having; elsewhere she may finish what she is saying.
            bool hers = false;
            for (size_t k = 0; k < g.data.interactables.size() && k < g.interactLayerFile.size(); ++k)
                hers = hers || (g.data.interactables[k].id == id && m_sophiaMicro >= 0 &&
                                g.interactLayerFile[k] == m_sophiaFile);
            if (hers) {
                sophiaBreakOff();
                sophiaTellWritten();
                g.talk.open = g.talk.hisWords = false;
            }
            if (hers || g.talk.sounding.empty())
                g.audio.mixer()->hush();
            gameApply(effects);
            if (const vf::game::InteractDef* scene = g.data.interactable(id); !scene->tells.facts.empty())
                sophiaTells(scene->tells);
            if (id == "sophia_share_meal")
                sophiaSharedMeal(); // (out of the second bowl)
            // an authored beat may also speak in her own words (offline:
            // its `fallback` line; see game.json sophia.reactions)
            if (std::any_of(g.data.sophiaReactions.begin(), g.data.sophiaReactions.end(),
                             [&](const vf::game::SophReactionDef& r) { return r.id == id; }))
                sophiaReact(id);
            // A staged effect: ...
            // stand gets her up once the talking is over. Only an
            // interactable knows whose layer it is, so both are bound here.
            for (const vf::game::Effect& e : effects) {
                if (e.kind != vf::game::Effect::Kind::Stage)
                    continue;
                if ((!e.when.empty() && !g.state.has(e.when)) ||
                    (!e.unless.empty() && g.state.has(e.unless)))
                    continue;
                const vf::game::InteractDef* it = g.data.interactable(id);
                size_t ii = 0;
                while (ii < g.data.interactables.size() && g.data.interactables[ii].id != id)
                    ++ii;
                if (!it || it->layer.empty() || ii >= g.interactLayerFile.size() ||
                    g.interactLayerFile[ii].empty())
                    continue;
                if (e.arg == "stand") {
                    // Persistent intent, not a transient request: a micro
                    // reload or a saved game must keep her on her feet. The
                    // per-frame binding gets her up once the dialogue is
                    // quiet (micro_objects.cpp).
                    g.state.flags.insert("stood:" + g.interactLayerFile[ii]);
                    gameSave();
                    spdlog::info("game: '{}' will stand up after the talk",
                                 it->layer);
                    continue;
                }
                if (e.arg != "kiss" && e.arg != "hug" && e.arg != "arm")
                    continue;
                int behaviour = -1;
                for (size_t k = 0; k < m_microOccluders.size(); ++k)
                    if (m_microOccluders[k].layerFile == g.interactLayerFile[ii]) {
                        behaviour = int(k);
                        break;
                    }
                gameStageStart(vf::game::stageKindOf(e.arg), g.interactLayerFile[ii], behaviour);
                spdlog::info("game: {} staging {} s to layer '{}'", e.arg, g.stagingLen, it->layer);
            }
            break;
        }
        default: break;
        }
    }
}


} // namespace app
} // namespace vf
