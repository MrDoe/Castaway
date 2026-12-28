// The one bottle, which the two of them share: whoever has it can drink from it
// and fill it. Thirsty, she drinks what is in it, or fills it at the water; does
// he have it, she asks him for it of her own accord, and before a bottle is
// found, or when he gives no answer, she drinks from the barrel out of her hands.
// Data: game.json sophia.bottle, the "bottle" of sophia.give; rules: GameState.
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"
#include "game/sophia_intent.hpp"

#include <algorithm>
#include <spdlog/spdlog.h>

namespace vf {
namespace app {
namespace {

constexpr float kAsksWithin = 4.f;  // m: she asks him from where she stands,
constexpr float kWalksUp = 25.f;    // and from so far she comes to him for it
constexpr float kHadEnough = 0.85f; // of her water: she leaves it to him

const vf::game::SophActionDef* drinksThere(const vf::game::GameData& d)
{
    for (const vf::game::SophActionDef& a : d.sophiaActions)
        if (a.eases.count("thirsty") && !a.here)
            return &a;
    return nullptr;
}

const vf::game::SophActionDef* fetches(const vf::game::GameData& d)
{
    for (const vf::game::SophActionDef& a : d.sophiaActions)
        if (a.water)
            return &a;
    return nullptr;
}

const vf::game::SophGiveDef* gift(const vf::game::GameData& d)
{
    for (const vf::game::SophGiveDef& v : d.sophiaGive)
        if (v.item == "bottle")
            return &v;
    return nullptr;
}

} // namespace

// On her feet and free she does it there and then, and then goes back to him or stays.
void App::sophiaDoesNow(const std::string& action)
{
    GameRuntime& g = m_game;
    const std::string before = g.mind.order;
    if (action.empty() || g.staging || g.sophiaFireSit || g.sitting || sheSitsOnLog() ||
        (before != "none" && before != "follow" && before != "stay"))
        return;
    sophiaOrder(action);
    if (g.mind.order == action && before != "none")
        g.mind.careThen = before;
}

// She is thirsty and nothing holds her. True when she sees to it now; else it has
// to `wait`, or is left to what eases it (the way to the water).
bool App::sophiaThirsty(float dist, bool tells, bool& wait)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    using vf::game::Thirst;
    Thirst what = vf::game::sophiaThirst(g.data, g.state, m.askedAgo);
    if (what == Thirst::Asks && (dist > kWalksUp || m.order == "stay")) // too far to ask
        what = vf::game::sophiaThirst(g.data, g.state, vf::game::kAskPatience + 1.f);
    wait = what == Thirst::Waits || what == Thirst::Nothing;
    if (what == Thirst::Bottle && g.state.sheDrinks()) {
        if (const vf::game::SophGiveDef* v = gift(g.data))
            sophiaDoesNow(v->action);
        spdlog::info("game: sophia drinks from the bottle she has");
        sophiaNoteEvent("you drank the bottle empty");
        gameSave();
        return true;
    }
    if (what != Thirst::Asks || g.data.sophiaBottle.asks.empty())
        return false;
    if (dist < kAsksWithin) {
        if (!tells)
            return false;
        sophiaAsksForBottle();
    } else {
        sophiaOrder("come");
        if (m.order != "come")
            return false;
        m.asksBottle = true; // once she is with him
        m.askedAgo = 0.f;
        spdlog::info("game: sophia comes to ask him for the bottle");
    }
    return true;
}

void App::sophiaAsksForBottle()
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    m.asksBottle = false;
    m.askedAgo = 0.f;
    if (!g.state.hasBottle())
        return;
    const std::vector<std::string>& asks = g.data.sophiaBottle.asks;
    sophiaMeans(asks[m.askedCount++ % asks.size()]);
    sophiaNoteEvent("you asked him for the bottle, you are thirsty");
    spdlog::info("game: sophia asks him for the bottle");
}

// He holds the bottle out to her.
void App::gameGiveBottle(const vf::game::SophGiveDef& v)
{
    GameRuntime& g = m_game;
    vf::game::SophiaBody& her = g.state.her;
    const bool full = g.state.bottleFull, thirsty = her.water <= kHadEnough;
    if (full && !thirsty) {
        sophiaUtter(v.full, "");
        return;
    }
    // an empty one she fills: for herself first, or only for him
    const vf::game::SophActionDef* fill = full ? nullptr : thirsty ? drinksThere(g.data) : fetches(g.data);
    if (!full && (!fill || !vf::game::sophiaActionAvailable(*fill, g.data, g.state))) {
        sophiaUtter(fill ? vf::game::sophiaNotYet(*fill, g.state) : v.unready, "");
        return;
    }
    if (!g.state.giveAway(g.data, "bottle"))
        return;
    g.mind.askedAgo = 1e9f;
    g.audio.play("pickup");
    sophiaUtter(full ? v.lines[size_t(g.gaveCount++) % v.lines.size()] : v.unready, "");
    sophiaNoteEvent(full ? "he gave you the bottle with water in it" : "he gave you the empty bottle to fill");
    spdlog::info("game: gave sophia the bottle, {}", full ? "full" : "empty");
    if (full) {
        g.state.sheDrinks();
        her.spirit = std::min(1.f, her.spirit + 0.1f);
        if (!v.flag.empty())
            g.state.flags.insert(v.flag);
        sophiaRegardNote("gift", "(his water)");
        sophiaDoesNow(v.action);
    } else {
        const std::string before = g.mind.order;
        sophiaOrder(fill->id);
        if (g.mind.order == fill->id && before == "follow")
            g.mind.careThen = before;
    }
    gameSyncProps();
    gameSave();
}

// He asks her for the bottle.
void App::gameAskBottle()
{
    GameRuntime& g = m_game;
    if (!g.state.returnBottle())
        return;
    if (g.sophiaPendingWater) { // (that is what she was bringing him)
        g.sophiaPendingWater = false;
        g.sophiaPendingLine.clear();
        g.sophiaPendingMsg.clear();
    }
    g.audio.play("pickup");
    if (!g.data.sophiaBottle.gives.empty())
        sophiaUtter(g.data.sophiaBottle.gives, "");
    gameMessage(g.state.bottleFull ? "Sophia gives you the bottle. It is full."
                                   : std::string("Sophia gives you the bottle. ") + g.state.emptyBottle(g.data));
    spdlog::info("game: sophia gives him the bottle, {}", g.state.bottleFull ? "full" : "empty");
    gameSyncProps();
    gameSave();
}

// At the water: she drinks, out of the bottle or her hands. Has she the bottle she
// fills it once more and brings it to him, unless that would be the barrel's last.
void App::sophiaDrinksThere()
{
    GameRuntime& g = m_game;
    if (!g.state.drawWater(g.data))
        return;
    g.state.her.water = 1.f;
    if (!g.state.bottleHers() || g.state.bottleFull || g.state.has("rain:last") || !g.state.drawWater(g.data))
        return;
    g.state.bottleFull = true;
    g.sophiaPendingWater = true;
    g.sophiaPendingMsg = g.data.sophiaBottle.filled;
    spdlog::info("game: sophia has filled the bottle");
}

} // namespace app
} // namespace vf
