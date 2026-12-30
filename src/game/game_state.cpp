#include "game/game_state.hpp"

#include "game/json.hpp"
#include "voxel/worldfile.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace vf::game {

namespace {

constexpr int kSaveVersion = 3; // 3: the day of thirst, hunger and the well
constexpr float kRushHoursPerSecond = 1.0f;

template <class C>
Json stringList(const C& c)
{
    Json a = Json::makeArray();
    for (const std::string& s : c)
        a.push(Json::makeString(s));
    return a;
}

std::vector<std::string> readList(const Json& root, const char* key)
{
    std::vector<std::string> out;
    if (const Json* v = root.find(key); v && v->type == Json::Type::Array)
        for (const Json& e : v->arr)
            if (e.type == Json::Type::String)
                out.push_back(e.s);
    return out;
}

} // namespace

std::string cleanName(const std::string& typed)
{
    constexpr size_t kLongest = 24;
    std::string out;
    size_t letters = 0;
    for (const char c : typed) {
        const unsigned char u = static_cast<unsigned char>(c);
        const bool inside = (u & 0xC0) == 0x80; // the rest of a letter of several bytes
        const bool space = c == ' ' || c == '\t';
        if (u < 0x80 && !std::isalnum(u) && !space && c != '-' && c != '\'')
            continue;
        if (space && (out.empty() || out.back() == ' '))
            continue;
        if (!inside && letters++ == kLongest)
            break;
        out += space ? ' ' : c;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

GameState GameState::ashore(glm::vec3 hisFeet) const
{
    GameState s = *this;
    s.pos = hisFeet;
    s.sophiaOrder.clear();
    s.flags.erase("sophia:bikini");
    return s;
}

GameState GameState::newGame(const GameData& d)
{
    GameState s;
    s.pos = d.spawn;
    s.yaw = glm::radians(d.spawnYawDeg);
    s.clock = d.clock.start;
    return s;
}

void GameState::advanceClock(const ClockDef& day, float seconds)
{
    if (!day.enabled)
        return;
    const float rate = night ? kRushHoursPerSecond
                             : 1.f / (60.f * day.secondsPerMinute);
    // the day holds at its stop, unless night falls by itself (as every evening once
    // the great lamp burns); a called one hurries
    const float late = std::max(day.nightAt, day.stop);
    const bool falls = day.nightFalls || won();
    const float last = night || falls ? late : day.stop;
    // (the first day begins late, the ones after it in the morning)
    const float first = nights > 0 && day.morning >= 0.f ? day.morning : day.start;
    clock = std::clamp(clock + std::max(seconds, 0.f) * rate, first, last);
    night = night || (falls && clock >= late);
}

float GameState::stormLeft(const StormDef& storm) const
{
    if (!storm.enabled || nights > 0)
        return 0.f;
    const float u = std::clamp((clock - storm.until) / (storm.clear - storm.until), 0.f, 1.f);
    return 1.f - u * u * (3.f - 2.f * u);
}

bool GameState::strikeRock(const QuarryDef& quarry, int mat)
{
    if (stones >= quarry.need ||
        std::find(quarry.mats.begin(), quarry.mats.end(), mat) == quarry.mats.end())
        return false;
    if (++strikes < quarry.strikes)
        return false;
    strikes = 0;
    if (++stones >= quarry.need)
        flags.insert("done:stones"); // an objective, kept when they are used up
    return true;
}

std::vector<std::string> GameState::tools(const GameData& d) const
{
    std::vector<std::string> out;
    for (const std::string& id : inventory)
        if (const ItemDef* item = d.item(id); item && !item->tool.empty())
            out.push_back(id);
    return out;
}

bool GameState::equip(const GameData& d, const std::string& itemId)
{
    const std::vector<std::string> carried = tools(d);
    if (std::find(carried.begin(), carried.end(), itemId) == carried.end())
        return false;
    equipped = itemId;
    return true;
}

void GameState::cycleTool(const GameData& d, int step)
{
    const std::vector<std::string> carried = tools(d);
    if (carried.empty())
        return;
    const auto at = std::find(carried.begin(), carried.end(), equipped);
    const int n = int(carried.size());
    const int from = at == carried.end() ? (step > 0 ? -1 : 0) : int(at - carried.begin());
    equipped = carried[size_t(((from + step) % n + n) % n)];
}

std::string GameState::heldTool(const GameData& d) const
{
    const ItemDef* item = equipped.empty() ? nullptr : d.item(equipped);
    return item && std::find(inventory.begin(), inventory.end(), equipped) != inventory.end()
               ? item->tool
               : std::string();
}

void GameState::normaliseEquipped(const GameData& d)
{
    const std::vector<std::string> carried = tools(d);
    if (carried.empty())
        equipped.clear();
    else if (equipped.empty() ? !equippedSaved
                              : std::find(carried.begin(), carried.end(), equipped) ==
                                    carried.end())
        equipped = carried.front();
}

bool GameState::putLog(const ChopDef& chop, int block)
{
    if (!chop.rounds || block < 0 || rounds <= 0 || blockLog >= 0)
        return false;
    --rounds;
    blockLog = block;
    chops = 0;
    return true;
}

bool GameState::canBuild(const OuthouseDef& def) const
{
    return wholeLogs() > 0 && std::all_of(def.needs.begin(), def.needs.end(), [this](const std::string& f) { return has(f); });
}

std::string GameState::missingFor(const OuthouseDef& def) const
{
    for (const std::string& f : def.needs)
        if (!has(f)) {
            const auto own = def.missingEach.find(f);
            return own == def.missingEach.end() ? def.missing : own->second;
        }
    return {};
}

bool GameState::layWholeLog()
{
    if (wholeLogs() < 1)
        return false;
    trunks = wholeLogs() - 1;
    --rounds;
    return true;
}

bool GameState::putBack(const GameData& d, const std::string& id)
{
    const auto it = std::find(inventory.begin(), inventory.end(), id);
    const ItemDef* item = d.item(id);
    if (!item || (it == inventory.end() && !has("item:" + id)))
        return false;
    if (it != inventory.end())
        inventory.erase(it);
    flags.erase("item:" + id);
    for (const std::string& a : item->grants) // (unless something else he carries does it too)
        if (std::none_of(inventory.begin(), inventory.end(), [&](const std::string& other) {
                const ItemDef* o = d.item(other);
                return o && std::find(o->grants.begin(), o->grants.end(), a) != o->grants.end();
            }))
            abilities.erase(a);
    if (equipped == id)
        equipped.clear();
    return true;
}

bool GameState::chopLog(const ChopDef& chop, int block)
{
    if (!chop.enabled || !can(chop.ability) || wood >= chop.need ||
        (chop.rounds && (blockLog < 0 || blockLog != block)))
        return false;
    if (++chops < chop.strikes)
        return false;
    chops = 0;
    if (chop.rounds) {
        blockLog = -1;
        wood = std::min(chop.need, wood + chop.perRound);
    } else {
        ++wood;
    }
    flags.insert("done:wood");
    return true;
}

FireResult GameState::layLogs(const FireDef& fire, float& left)
{
    for (const std::string& need : fire.needs)
        if (!has(need))
            return FireResult::Missing;
    if (wood < fire.logs)
        return FireResult::NoWood;
    wood -= fire.logs;
    left += 60.f * fire.burnMinutes;
    flags.insert("done:" + fire.flag);
    flags.insert(fire.flag + ":lit");
    return FireResult::Laid;
}

bool GameState::burnDown(const std::string& flag, float& left, float seconds)
{
    if (!(left > 0.f))
        return false;
    left = std::max(0.f, left - seconds);
    if (left > 0.f)
        return false;
    flags.erase(flag + ":lit");
    return true;
}

std::vector<std::string> GameState::missingNeeds(const InteractDef& it) const
{
    std::vector<std::string> out;
    for (const std::string& need : it.needs)
        if (!has(need))
            out.push_back(need);
    return out;
}

bool GameState::taken(const ItemDef& item) const
{
    if (!item.meal && item.ingredient.empty())
        return has("item:" + item.id);
    return regrow.count(item.id) != 0 ||
           std::find(inventory.begin(), inventory.end(), item.id) != inventory.end();
}

bool GameState::giveAway(const GameData& d, const std::string& id)
{
    const auto it = std::find(inventory.begin(), inventory.end(), id);
    const ItemDef* item = d.item(id);
    if (it == inventory.end() || !item)
        return false;
    if (id == "bottle")
        return lendBottle();
    if (!item->meal && item->ingredient.empty()) {
        const bool present = std::any_of(d.sophiaGive.begin(), d.sophiaGive.end(),
                                         [&](const SophGiveDef& v) { return v.takes && v.item == id; });
        if (present)
            inventory.erase(it); // (found once: "item:<id>" stays)
        return present;
    }
    regrow[id] = 60.f * (item->growMinutes > 0.f ? item->growMinutes : d.needs.refillMinutes);
    inventory.erase(it);
    if (const std::string& kind = item->ingredient; !kind.empty() && carried(d, kind) < d.ingredientNeed(kind))
        flags.erase("have:" + kind);
    return true;
}

int GameState::bites(const GameData& d) const
{
    return int(std::count_if(inventory.begin(), inventory.end(), [&](const std::string& id) {
        const ItemDef* item = d.item(id);
        return item && item->bite > 0.f;
    }));
}

std::string GameState::bite(const GameData& d, const std::string& id)
{
    for (const std::string& has : inventory)
        if (const ItemDef* item = d.item(has); item && item->bite > 0.f && (id.empty() || id == has)) {
            const std::string eaten = has;
            if (!giveAway(d, eaten))
                return {};
            hunger = std::min(1.f, hunger + item->bite);
            flags.insert("done:eat");
            return eaten;
        }
    return {};
}

bool GameState::fireMatters(const GameData& d) const { return night || isDusk(d.clock); }

bool GameState::canRoast(const GameData& d) const
{
    return fireBurns() &&
           std::all_of(d.fire.roast.needs.begin(), d.fire.roast.needs.end(),
                       [&](const std::string& f) { return has(f); }) &&
           std::any_of(inventory.begin(), inventory.end(), [&](const std::string& id) {
               const ItemDef* item = d.item(id);
               return item && item->meal && item->cook;
           });
}

bool GameState::openMeal(const GameData& d, bool atFire, std::string* eaten, bool cooked)
{
    for (auto it = inventory.begin(); it != inventory.end(); ++it) {
        const ItemDef* item = d.item(*it);
        if (!item || !item->meal ||
            !(item->cook ? atFire && canRoast(d) : !cooked && can("pick")))
            continue;
        if (eaten)
            *eaten = item->id;
        regrow[item->id] = 60.f * d.needs.refillMinutes;
        inventory.erase(it);
        eat();
        flags.insert("done:eat");
        return true;
    }
    return false;
}

bool GameState::wellReady(const GameData& d) const
{
    if (!has("done:well"))
        return false;
    return std::all_of(d.well.needs.begin(), d.well.needs.end(),
                       [&](const std::string& f) { return has(f); });
}

bool GameState::fillBottle(const GameData& d)
{
    if (bottleFull || !hasBottle() || !wellReady(d))
        return false;
    bottleFull = true;
    return true;
}

int GameState::rainLeft(const GameData& d) const
{
    return d.rain.enabled ? std::max(0, d.rain.bottles - rainDrawn) : 0;
}

bool GameState::waterThere(const GameData& d) const
{
    return !d.rain.enabled || rainLeft(d) > 0 || wellReady(d);
}

bool GameState::drawWater(const GameData& d)
{
    if (!waterThere(d))
        return false;
    if (rainLeft(d) > 0 && ++rainDrawn >= d.rain.bottles) {
        flags.insert("rain:empty");
        if (!d.rain.mission.empty())
            tracked = d.rain.mission;
    }
    waterFlags(d);
    return true;
}

bool GameState::fillAtRain(const GameData& d)
{
    if (bottleFull || !hasBottle() || rainLeft(d) < 1)
        return false;
    return bottleFull = drawWater(d);
}

void GameState::waterFlags(const GameData& d)
{
    if (waterThere(d))
        flags.erase("water:none");
    else
        flags.insert("water:none");
    // the last of the rain is his: she leaves it alone while there is no other water
    if (rainLeft(d) == 1 && !wellReady(d))
        flags.insert("rain:last");
    else
        flags.erase("rain:last");
    // a wall laid ring by ring, never with all its stones in his bag at once
    if (has("done:well"))
        flags.insert("done:stones");
}

void GameState::addStones(const GameData& d, int n)
{
    stones = std::max(stones, std::min(d.quarry.need, stones + n));
    if (stones >= d.quarry.need)
        flags.insert("done:stones");
}

BarrelUse GameState::useBarrel()
{
    if (!hasBottle())
        return BarrelUse::Nothing;
    if (bottleFull && !barrelFull) {
        bottleFull = false;
        barrelFull = true;
        return BarrelUse::Stored;
    }
    if (!bottleFull && barrelFull) {
        barrelFull = false;
        bottleFull = true;
        return BarrelUse::Taken;
    }
    return BarrelUse::Nothing;
}

bool GameState::drinkBottle()
{
    if (!bottleFull || !hasBottle())
        return false;
    bottleFull = false;
    drink();
    flags.insert("done:drink");
    return true;
}

bool GameState::lendBottle()
{
    const auto it = std::find(inventory.begin(), inventory.end(), "bottle");
    if (it == inventory.end() || !hasBottle())
        return false;
    inventory.erase(it);
    flags.insert("bottle:hers");
    return true;
}

bool GameState::returnBottle()
{
    if (flags.erase("bottle:hers") == 0)
        return false;
    inventory.push_back("bottle");
    return true;
}

bool GameState::sheDrinks()
{
    if (!bottleHers() || !bottleFull)
        return false;
    bottleFull = false;
    her.water = 1.f;
    return true;
}

const char* GameState::emptyBottle(const GameData& d) const
{
    if (rainLeft(d) > 0)
        return "The bottle is empty. Fill it at the rain barrel beside the cottage.";
    if (wellReady(d))
        return "The bottle is empty. Fill it at the well.";
    return d.rain.enabled ? "The bottle is empty, and so is the rain barrel. It takes a well now."
                          : "The bottle is empty. It takes a well to fill it.";
}

void GameState::advanceNeeds(const NeedsDef& needs, float seconds, std::vector<Effect>& out)
{
    if (!needs.enabled || !(seconds > 0.f))
        return;
    for (auto it = regrow.begin(); it != regrow.end();) {
        it->second -= seconds;
        it = it->second <= 0.f ? regrow.erase(it) : std::next(it);
    }
    const auto drain = [&](float& meter, bool had, float first, float lasts, const char* low,
                           const char* critical, const std::string& voice) {
        const float before = meter;
        meter = std::max(0.f, meter - seconds / (60.f * (!had ? first : lasts > 0.f ? lasts : needs.refillMinutes)));
        const bool bad = before >= 0.1f && meter < 0.1f;
        if (!bad && !(before > 1.f / 3.f && meter <= 1.f / 3.f))
            return;
        out.push_back({ Effect::Kind::Message, bad ? critical : low });
        if (!voice.empty())
            out.push_back({ Effect::Kind::Voice, voice });
    };
    drain(thirst, watered, needs.thirstMinutes, needs.drinkLasts, "You are getting thirsty.",
          "You badly need water. You can barely walk.", needs.thirstVoice);
    drain(hunger, fed, needs.hungerMinutes, needs.mealLasts, "You are getting hungry.",
          "You badly need food. You can barely walk.", needs.hungerVoice);
}

namespace {
void addTired(GameState& s, float amount, std::vector<Effect>& out)
{
    const float before = s.tired;
    s.tired = std::clamp(s.tired + amount, 0.f, 1.f);
    if (before < 0.9f && s.tired >= 0.9f)
        out.push_back({ Effect::Kind::Message, "You are worn out and can't run any more. Sit down by a fire, or sleep." });
    else if (before < 0.65f && s.tired >= 0.65f)
        out.push_back({ Effect::Kind::Message, "You are getting tired." });
}
} // namespace

void GameState::advanceTired(const NeedsDef& needs, float seconds, float effort, std::vector<Effect>& out)
{
    if (!needs.enabled || !(seconds > 0.f))
        return;
    addTired(*this, effort > 0.f ? effort * seconds / (60.f * needs.tireMinutes) : -seconds / (60.f * needs.sitMinutes), out);
}

void GameState::tireStroke(const NeedsDef& needs, std::vector<Effect>& out)
{
    if (needs.enabled)
        addTired(*this, needs.tireStroke, out);
}

void GameState::tireWell(const NeedsDef& needs, std::vector<Effect>& out)
{
    if (needs.enabled)
        addTired(*this, needs.tireWell, out);
}

void GameState::apply(const std::vector<Effect>& fx)
{
    for (const Effect& e : fx) {
        if ((!e.when.empty() && !has(e.when)) ||
            (!e.unless.empty() && has(e.unless)))
            continue;
        switch (e.kind) {
        case Effect::Kind::Flag: flags.insert(e.arg); break;
        case Effect::Kind::Light: litRegions.insert(e.arg); break;
        case Effect::Kind::Dark: litRegions.erase(e.arg); break;
        case Effect::Kind::Sun: night = e.arg == "night"; break;
        case Effect::Kind::Win: flags.insert("won"); break;
        case Effect::Kind::Drink: drink(); break;
        case Effect::Kind::Eat: eat(); break;
        case Effect::Kind::Voice:
        case Effect::Kind::Sound:
        case Effect::Kind::Message: break;
        }
    }
}

bool GameState::collect(const GameData& d, const std::string& itemId,
                        std::vector<Effect>& out)
{
    const ItemDef* item = d.item(itemId);
    if (!item || taken(*item))
        return false;
    flags.insert("item:" + itemId);
    inventory.push_back(itemId);
    for (const std::string& a : item->grants)
        abilities.insert(a);
    if (!item->tool.empty())
        equipped = itemId; // a tool just found is taken in hand
    if (item->meal)
        flags.insert("done:picked"); // whichever palm it came from
    if (!item->ingredient.empty() && carried(d, item->ingredient) >= d.ingredientNeed(item->ingredient))
        flags.insert("have:" + item->ingredient);
    std::vector<Effect> fx { { Effect::Kind::Sound, "pickup" } };
    if (!item->message.empty())
        fx.push_back({ Effect::Kind::Message, item->message });
    fx.insert(fx.end(), item->effects.begin(), item->effects.end());
    apply(fx);
    out.insert(out.end(), fx.begin(), fx.end());
    return true;
}

InteractResult GameState::interact(const GameData& d, const std::string& id,
                                   std::vector<Effect>& out)
{
    const InteractDef* it = d.interactable(id);
    if (!it)
        return InteractResult::Unknown;
    if (!it->repeat && has("done:" + id))
        return InteractResult::AlreadyDone;
    for (const std::string& f : it->unless)
        if (has(f))
            return InteractResult::AlreadyDone;
    for (const std::string& need : it->needs)
        if (!has(need))
            return InteractResult::Missing;
    if (it->dusk && !isDusk(d.clock))
        return InteractResult::TooEarly;
    if (!it->repeat)
        flags.insert("done:" + id);
    apply(it->effects);
    out.insert(out.end(), it->effects.begin(), it->effects.end());
    return InteractResult::Done;
}

bool GameState::reachMoments(const GameData& d, const glm::vec3& feet, std::vector<Effect>& out)
{
    bool any = false;
    for (const MomentDef& m : d.moments) {
        const auto holds = [&](const std::string& f) { return has(f); };
        if (has("done:" + m.id) || !glm::all(glm::greaterThanEqual(feet, m.min)) ||
            !glm::all(glm::lessThanEqual(feet, m.max)) ||
            !std::all_of(m.needs.begin(), m.needs.end(), holds) ||
            std::any_of(m.unless.begin(), m.unless.end(), holds))
            continue;
        flags.insert("done:" + m.id);
        apply(m.effects);
        out.insert(out.end(), m.effects.begin(), m.effects.end());
        any = true;
    }
    return any;
}

int GameState::missionStep(const GameData& d, const std::string& mission) const
{
    for (size_t i = 0; i < d.objectives.size(); ++i)
        if (d.objectives[i].mission == mission && !stepDone(d.objectives[i]))
            return int(i);
    return int(d.objectives.size());
}

bool GameState::missionOpen(const GameData& d, const MissionDef& m) const
{
    (void)d;
    return m.unlock.empty() || has(m.unlock);
}

bool GameState::missionDone(const GameData& d, const MissionDef& m) const
{
    if (!m.done.empty())
        return has(m.done);
    return missionStep(d, m.id) == int(d.objectives.size());
}

std::string GameState::trackedMission(const GameData& d) const
{
    const auto live = [&](const MissionDef& m) { return missionOpen(d, m) && !missionDone(d, m); };
    if (const MissionDef* m = d.mission(tracked); m && live(*m))
        return m->id;
    for (const MissionDef& m : d.missions)
        if (live(m))
            return m.id;
    return {};
}

GoalHelp goalHelp(Guidance level, const GuideDef& guide, float searched)
{
    switch (level) {
    case Guidance::Always: return { true, true, guide.glint };
    case Guidance::Stuck: return { searched >= guide.stuckSeconds, false, guide.glintLess };
    case Guidance::Never: break;
    }
    return {};
}

int GameState::objectiveIndex(const GameData& d) const
{
    if (d.missions.empty()) {
        for (size_t i = 0; i < d.objectives.size(); ++i)
            if (!stepDone(d.objectives[i]))
                return int(i);
        return int(d.objectives.size());
    }
    return missionStep(d, trackedMission(d));
}

int GameState::otherObjectiveIndex(const GameData& d) const
{
    const std::string now = trackedMission(d);
    for (const MissionDef& m : d.missions) {
        if (m.id == now || !missionOpen(d, m) || missionDone(d, m))
            continue;
        const int step = missionStep(d, m.id);
        if (step < int(d.objectives.size()))
            return step;
    }
    return -1;
}

int GameState::carried(const GameData& d, const std::string& kind) const
{
    int n = 0;
    for (const std::string& id : inventory)
        if (const ItemDef* item = d.item(id); item && item->ingredient == kind)
            ++n;
    return n;
}

const RecipeDef* GameState::canCook(const GameData& d, bool burning, const RecipeDef** lacking) const
{
    if (!burning)
        return nullptr;
    for (const RecipeDef& r : d.recipes) {
        if ((r.water && !(bottleFull && hasBottle())) || std::any_of(r.needs.begin(), r.needs.end(), [&](const auto& need) {
                return carried(d, need.first) < need.second;
            }))
            continue;
        if (std::all_of(r.with.begin(), r.with.end(), [&](const std::string& f) { return has(f); }))
            return &r;
        if (lacking && !*lacking)
            *lacking = &r;
    }
    return nullptr;
}

const RecipeDef* GameState::putIn(const GameData& d, bool burning)
{
    const RecipeDef* recipe = canCook(d, burning);
    if (!recipe)
        return nullptr;
    for (const auto& [kind, n] : recipe->needs) {
        for (int taken = 0; taken < n; ++taken) {
            for (auto it = inventory.begin(); it != inventory.end(); ++it) {
                const ItemDef* item = d.item(*it);
                if (!item || item->ingredient != kind)
                    continue;
                regrow[item->id] =
                    60.f * (item->growMinutes > 0.f ? item->growMinutes : d.needs.refillMinutes);
                inventory.erase(it);
                break;
            }
        }
        if (carried(d, kind) < d.ingredientNeed(kind))
            flags.erase("have:" + kind);
    }
    if (recipe->water)
        bottleFull = false;
    return recipe;
}

void GameState::serve(const RecipeDef& recipe)
{
    eat();
    flags.insert("done:" + recipe.flag);
    flags.insert("done:eat");
    if (!recipe.leaves.empty())
        flags.insert(recipe.leaves);
}

const RecipeDef* GameState::cook(const GameData& d, bool burning)
{
    const RecipeDef* recipe = putIn(d, burning);
    if (recipe)
        serve(*recipe);
    return recipe;
}

void GameState::drinkMilk(const AnimalsDef& a)
{
    for (float* water : { &thirst, &her.water })
        *water = std::min(1.f, *water + a.milkWater);
    for (float* food : { &hunger, &her.fed })
        *food = std::min(1.f, *food + a.milkFood);
    watered = true;
}

std::string GameState::toJson() const
{
    Json root = Json::makeObject();
    root.set("version", Json::makeNumber(kSaveVersion));
    root.set("flags", stringList(flags));
    root.set("inventory", stringList(inventory));
    {
        Json facts = Json::makeArray(), lines = Json::makeArray();
        for (const SophFact& f : sophiaMemory) {
            Json o = Json::makeObject();
            o.set("kind", Json::makeString(f.kind));
            o.set("text", Json::makeString(f.text));
            o.set("told", Json::makeNumber(f.told));
            if (!f.feel.empty())
                o.set("feel", Json::makeString(f.feel));
            if (f.at >= 0.f)
                o.set("at", Json::makeNumber(f.at));
            facts.push(std::move(o));
        }
        for (const auto& [who, said] : sophiaUnread)
            lines.push(stringList(std::vector<std::string> { who, said }));
        root.set("sophiaMemory", std::move(facts));
        root.set("sophiaUnread", std::move(lines));
    }
    if (sophiaPlan.day >= 0) {
        Json o = Json::makeObject();
        o.set("day", Json::makeNumber(sophiaPlan.day));
        o.set("told", Json::makeNumber(sophiaPlan.told));
        o.set("todo", stringList(sophiaPlan.todo));
        o.set("done", stringList(sophiaPlan.done));
        root.set("sophiaPlan", std::move(o));
    }
    if (quarrel.stage != SophQuarrel::None) {
        Json o = Json::makeObject();
        o.set("stage", Json::makeNumber(quarrel.stage));
        o.set("day", Json::makeNumber(quarrel.day));
        o.set("raised", Json::makeNumber(quarrel.raised));
        o.set("words", Json::makeString(quarrel.words));
        root.set("quarrel", std::move(o));
    }
    if (dive.asked || dive.askedNight >= 0 || dive.lessonNight >= 0) {
        Json o = Json::makeObject();
        o.set("asked", Json::makeNumber(dive.asked));
        o.set("askedNight", Json::makeNumber(dive.askedNight));
        o.set("lessonNight", Json::makeNumber(dive.lessonNight));
        root.set("dive", std::move(o));
    }
    if (!sophiaLater.action.empty()) {
        Json o = Json::makeObject();
        o.set("action", Json::makeString(sophiaLater.action));
        o.set("at", Json::makeNumber(double(sophiaLater.at)));
        root.set("sophiaLater", std::move(o));
    }
    root.set("playerName", Json::makeString(playerName));
    {
        Json tp = Json::makeObject();
        for (const auto& [id, st] : sophiaTopics) {
            Json v = Json::makeArray();
            v.push(Json::makeNumber(st.first));
            v.push(Json::makeNumber(st.second));
            tp.set(id, std::move(v));
        }
        root.set("sophiaTopics", std::move(tp));
    }
    root.set("abilities", stringList(abilities));
    root.set("lit", stringList(litRegions));
    Json res = Json::makeObject();
    for (const auto& [name, n] : resources)
        res.set(name, Json::makeNumber(n));
    root.set("resources", std::move(res));
    root.set("torch", Json::makeBool(torchOn));
    root.set("night", Json::makeBool(night));
    root.set("clock", Json::makeNumber(clock));
    if (nights > 0)
        root.set("nights", Json::makeNumber(nights));
    root.set("thirst", Json::makeNumber(thirst));
    root.set("hunger", Json::makeNumber(hunger));
    root.set("tired", Json::makeNumber(tired));
    root.set("watered", Json::makeBool(watered));
    root.set("stones", Json::makeNumber(stones));
    root.set("wood", Json::makeNumber(wood));
    root.set("rounds", Json::makeNumber(rounds));
    if (wholeLogs() > 0)
        root.set("trunks", Json::makeNumber(wholeLogs()));
    if (hasPit) {
        Json p = Json::makeArray();
        for (const float v : { float(pit.centre.x), float(pit.centre.y), float(pit.centre.z), pit.yaw, float(houseLogs) })
            p.push(Json::makeNumber(v));
        root.set("outhouse", std::move(p));
    }
    if (hay > 0)
        root.set("hay", Json::makeNumber(hay));
    if (!animals.empty()) {
        Json all = Json::makeObject();
        for (const auto& [layer, b] : animals) {
            Json one = Json::makeArray();
            for (const float v : { b.trust, b.strokedAt, b.fedAt, b.milkedAt, b.hers })
                one.push(Json::makeNumber(v));
            all.set(layer, std::move(one));
        }
        root.set("animals", std::move(all));
    }
    root.set("blockLog", Json::makeNumber(blockLog));
    root.set("fire", Json::makeNumber(fireLeft));
    root.set("stove", Json::makeNumber(stoveLeft));
    root.set("bottleFull", Json::makeBool(bottleFull));
    root.set("barrelFull", Json::makeBool(barrelFull));
    if (rainDrawn > 0)
        root.set("rainDrawn", Json::makeNumber(rainDrawn));
    Json growing = Json::makeObject();
    for (const auto& [id, left] : regrow)
        growing.set(id, Json::makeNumber(left));
    root.set("regrow", std::move(growing));
    if (!felled.empty()) {
        Json all = Json::makeArray();
        for (const FelledTree& f : felled) {
            const int taken = f.tree == herTree && herLog >= 0 ? f.taken & ~(1 << herLog) : f.taken;
            Json one = Json::makeArray();
            for (const float v : { float(f.tree), float(f.blows), f.away, f.down ? 1.f : 0.f, f.butt.x, f.butt.y, f.butt.z,
                                   f.pitch, float(f.cuts), float(taken), f.at })
                one.push(Json::makeNumber(v));
            all.push(std::move(one));
        }
        root.set("felled", std::move(all));
    }
    if (hasWell) {
        Json w = Json::makeArray();
        for (const int v : { wellCentre.x, wellCentre.y, wellCentre.z, wellBottom, wellTop,
                             wellRings })
            w.push(Json::makeNumber(v));
        root.set("well", std::move(w));
    }
    root.set("fed", Json::makeBool(fed));
    root.set("tracked", Json::makeString(tracked));
    root.set("equipped", Json::makeString(equipped));
    root.set("sophiaOrder", Json::makeString(sophiaOrder));
    Json body = Json::makeObject();
    body.set("warmth", Json::makeNumber(her.warmth));
    body.set("tired", Json::makeNumber(her.tired));
    body.set("fed", Json::makeNumber(her.fed));
    body.set("water", Json::makeNumber(her.water));
    body.set("spirit", Json::makeNumber(her.spirit));
    root.set("sophiaBody", std::move(body));
    Json view = Json::makeObject(), counts = Json::makeObject(), notes = Json::makeArray();
    Json levels = Json::makeObject(), counted = Json::makeArray();
    for (const auto& [id, percent] : regard.levels)
        levels.set(id, Json::makeNumber(percent));
    for (const std::string& f : regard.counted)
        counted.push(Json::makeString(f));
    view.set("percent", std::move(levels));
    view.set("counted", std::move(counted));
    for (const auto& [kind, n] : regard.counts)
        counts.set(kind, Json::makeNumber(n));
    for (const SophiaRegard::Note& n : regard.notes) {
        Json o = Json::makeObject();
        o.set("kind", Json::makeString(n.kind));
        o.set("points", Json::makeNumber(n.points));
        o.set("clock", Json::makeNumber(n.clock));
        o.set("words", Json::makeString(n.words));
        notes.push(std::move(o));
    }
    view.set("counts", std::move(counts));
    view.set("notes", std::move(notes));
    root.set("sophiaRegard", std::move(view));
    Json p = Json::makeArray();
    for (int c = 0; c < 3; ++c)
        p.push(Json::makeNumber(pos[c]));
    root.set("pos", std::move(p));
    root.set("yaw", Json::makeNumber(yaw));
    root.set("pitch", Json::makeNumber(pitch));
    return root.dump();
}

bool GameState::fromJson(const std::string& text)
{
    Json root;
    std::string err;
    if (!Json::parse(text, root, err) || root.type != Json::Type::Object)
        return false;
    const Json* version = root.find("version");
    const Json* p = root.find("pos");
    if (!version || int(version->num(0)) != kSaveVersion || !p ||
        p->type != Json::Type::Array || p->arr.size() != 3)
        return false;
    GameState s;
    for (int c = 0; c < 3; ++c) {
        if (p->arr[size_t(c)].type != Json::Type::Number)
            return false;
        s.pos[c] = float(p->arr[size_t(c)].n);
    }
    for (const std::string& f : readList(root, "flags"))
        s.flags.insert(f);
    s.inventory = readList(root, "inventory");
    for (const std::string& m : readList(root, "sophiaMemory")) // (saves before facts had a kind)
        s.sophiaMemory.push_back({ "together", m });
    if (const Json* m = root.find("sophiaMemory"); m && m->type == Json::Type::Array)
        for (const Json& e : m->arr) {
            const Json* kind = e.find("kind");
            const Json* said = e.find("text");
            const Json* told = e.find("told");
            const Json* feel = e.find("feel");
            const Json* at = e.find("at");
            if (kind && said && factKindKnown(kind->s) && !said->s.empty())
                s.sophiaMemory.push_back({ kind->s, said->s, told ? int(told->num(0)) : 0,
                                           feel ? feel->s : std::string(), at ? float(at->num(-1)) : -1.f });
        }
    if (const Json* p = root.find("sophiaPlan"); p && p->type == Json::Type::Object) {
        const Json* day = p->find("day");
        const Json* told = p->find("told");
        s.sophiaPlan = { day ? int(day->num(-1)) : -1, told && told->num(0) > 0, readList(*p, "todo"), readList(*p, "done") };
    }
    if (const Json* q = root.find("quarrel"); q && q->type == Json::Type::Object) {
        const Json* stage = q->find("stage");
        const Json* day = q->find("day");
        const Json* raised = q->find("raised");
        const Json* words = q->find("words");
        s.quarrel = { stage ? std::clamp(int(stage->num(0)), 0, 2) : 0, day ? int(day->num(0)) : 0,
                      raised && raised->num(0) > 0, words ? words->s : std::string() };
    }
    if (const Json* o = root.find("dive"); o && o->type == Json::Type::Object) {
        const auto whole = [&](const char* key, int otherwise) {
            const Json* v = o->find(key);
            return v ? int(v->num(otherwise)) : otherwise;
        };
        s.dive = { whole("asked", 0), whole("askedNight", -1), whole("lessonNight", -1) };
    }
    if (const Json* l = root.find("sophiaLater"); l && l->type == Json::Type::Object) {
        const Json* action = l->find("action");
        const Json* at = l->find("at");
        s.sophiaLater = { action ? action->s : std::string(), at ? float(at->num(-1)) : -1.f };
    }
    if (const Json* m = root.find("sophiaUnread"); m && m->type == Json::Type::Array)
        for (const Json& e : m->arr)
            if (e.type == Json::Type::Array && e.arr.size() == 2 && !e.arr[1].s.empty())
                s.sophiaUnread.push_back({ e.arr[0].s, e.arr[1].s });
    if (const Json* tp = root.find("sophiaTopics"); tp && tp->type == Json::Type::Object)
        for (size_t i = 0; i < tp->keys.size(); ++i)
            if (tp->arr[i].type == Json::Type::Array && tp->arr[i].arr.size() == 2)
                s.sophiaTopics[tp->keys[i]] = {int(tp->arr[i].arr[0].num(0)),
                                               int(tp->arr[i].arr[1].num(0))};
    for (const std::string& a : readList(root, "abilities"))
        s.abilities.insert(a);
    for (const std::string& a : readList(root, "lit"))
        s.litRegions.insert(a);
    if (const Json* res = root.find("resources"); res && res->type == Json::Type::Object)
        for (size_t i = 0; i < res->keys.size(); ++i)
            s.resources[res->keys[i]] = int(res->arr[i].num(0));
    if (const Json* v = root.find("torch"))
        s.torchOn = v->boolean(false);
    if (const Json* v = root.find("night"))
        s.night = v->boolean(false);
    if (const Json* v = root.find("clock"))
        s.clock = float(v->num(0));
    if (const Json* v = root.find("nights"))
        s.nights = std::max(0, int(v->num(0)));
    if (const Json* v = root.find("thirst"))
        s.thirst = std::clamp(float(v->num(1)), 0.f, 1.f);
    if (const Json* v = root.find("hunger"))
        s.hunger = std::clamp(float(v->num(1)), 0.f, 1.f);
    if (const Json* v = root.find("tired"))
        s.tired = std::clamp(float(v->num(0)), 0.f, 1.f);
    if (const Json* v = root.find("watered"))
        s.watered = v->boolean(false);
    if (const Json* v = root.find("stones"))
        s.stones = std::max(0, int(v->num(0)));
    if (const Json* v = root.find("wood"))
        s.wood = std::max(0, int(v->num(0)));
    if (const Json* v = root.find("rounds"))
        s.rounds = std::max(0, int(v->num(0)));
    if (const Json* v = root.find("trunks"))
        s.trunks = std::max(0, int(v->num(0)));
    if (const Json* p = root.find("outhouse"); p && p->type == Json::Type::Array && p->arr.size() == 5) {
        s.hasPit = true;
        s.pit.centre = { int(p->arr[0].num(0)), int(p->arr[1].num(0)), int(p->arr[2].num(0)) };
        s.pit.yaw = float(p->arr[3].num(0));
        s.houseLogs = std::max(0, int(p->arr[4].num(0)));
    }
    if (const Json* v = root.find("blockLog"))
        s.blockLog = std::max(-1, int(v->num(-1)));
    if (const Json* v = root.find("fire"))
        s.fireLeft = std::max(0.f, float(v->num(0)));
    if (s.fireLeft > 0.f)
        s.flags.insert("fire:lit");
    if (const Json* v = root.find("stove"))
        s.stoveLeft = std::max(0.f, float(v->num(0)));
    if (s.stoveLeft > 0.f)
        s.flags.insert("stove:lit");
    if (const Json* w = root.find("well");
        w && w->type == Json::Type::Array && w->arr.size() == 6) {
        const auto at = [&](size_t i) { return int(w->arr[i].num(0)); };
        s.hasWell = true;
        s.wellCentre = { at(0), at(1), at(2) };
        s.wellBottom = at(3);
        s.wellTop = at(4);
        s.wellRings = at(5);
    }
    if (const Json* g = root.find("regrow"); g && g->type == Json::Type::Object)
        for (size_t i = 0; i < g->keys.size(); ++i)
            s.regrow[g->keys[i]] = float(g->arr[i].num(0));
    if (const Json* v = root.find("hay"))
        s.hay = std::max(0, int(v->num(0)));
    if (const Json* v = root.find("animals"); v && v->type == Json::Type::Object)
        for (size_t i = 0; i < v->keys.size(); ++i)
            if (const Json& one = v->arr[i]; one.type == Json::Type::Array && one.arr.size() >= 4)
                s.animals[v->keys[i]] = { std::clamp(float(one.arr[0].num(0)), 0.f, 1.f), float(one.arr[1].num(0)),
                                          float(one.arr[2].num(0)), float(one.arr[3].num(0)),
                                          one.arr.size() > 4 ? std::clamp(float(one.arr[4].num(0)), 0.f, 1.f) : 0.f };
    s.felled.clear();
    s.herTree = s.herLog = -1;
    if (const Json* v = root.find("felled"); v && v->type == Json::Type::Array)
        for (const Json& one : v->arr) {
            if (one.type != Json::Type::Array || one.arr.size() < 11)
                continue;
            const auto at = [&](size_t i) { return float(one.arr[i].num(0)); };
            s.felled.push_back({ .tree = int(at(0)), .blows = int(at(1)), .away = at(2), .down = at(3) > 0.5f,
                                 .butt = { at(4), at(5), at(6) }, .pitch = at(7), .cuts = int(at(8)),
                                 .taken = int(at(9)), .at = at(10) });
        }
    if (const Json* v = root.find("rainDrawn"))
        s.rainDrawn = std::max(0, int(v->num(0)));
    if (const Json* v = root.find("barrelFull"))
        s.barrelFull = v->boolean(false);
    if (const Json* v = root.find("bottleFull"))
        s.bottleFull = v->boolean(false);
    if (const Json* v = root.find("equipped"); v && v->type == Json::Type::String) {
        s.equipped = v->s;
        s.equippedSaved = true;
    }
    if (const Json* v = root.find("tracked"); v && v->type == Json::Type::String)
        s.tracked = v->s;
    if (const Json* v = root.find("playerName"); v && v->type == Json::Type::String)
        s.playerName = cleanName(v->s);
    if (const Json* v = root.find("sophiaOrder"); v && v->type == Json::Type::String)
        s.sophiaOrder = v->s;
    if (const Json* v = root.find("fed"))
        s.fed = v->boolean(false);
    if (const Json* v = root.find("sophiaBody"); v && v->type == Json::Type::Object) {
        const auto level = [&](const char* key, float& to) {
            if (const Json* n = v->find(key))
                to = std::clamp(float(n->num(to)), 0.f, 1.f);
        };
        level("warmth", s.her.warmth);
        level("tired", s.her.tired);
        level("fed", s.her.fed);
        level("water", s.her.water);
        s.her.spirit = 0.7f; // (a save from before she could despair)
        level("spirit", s.her.spirit);
    }
    if (const Json* v = root.find("sophiaRegard"); v && v->type == Json::Type::Object) {
        if (const Json* l = v->find("percent"); l && l->type == Json::Type::Object)
            for (size_t i = 0; i < l->keys.size(); ++i)
                s.regard.levels[l->keys[i]] = std::clamp(float(l->arr[i].num(0)), 0.f, 100.f);
        if (const Json* l = v->find("counted"); l && l->type == Json::Type::Array)
            for (const Json& f : l->arr)
                s.regard.counted.insert(f.str());
        if (const Json* c = v->find("counts"); c && c->type == Json::Type::Object)
            for (size_t i = 0; i < c->keys.size(); ++i)
                s.regard.counts[c->keys[i]] = int(c->arr[i].num(0));
        if (const Json* l = v->find("notes"); l && l->type == Json::Type::Array)
            for (const Json& o : l->arr) {
                SophiaRegard::Note note;
                if (const Json* x = o.find("kind"))
                    note.kind = x->str();
                if (const Json* x = o.find("words"))
                    note.words = x->str();
                if (const Json* x = o.find("points"))
                    note.points = float(x->num(0));
                if (const Json* x = o.find("clock"))
                    note.clock = float(x->num(0));
                s.regard.notes.push_back(std::move(note));
            }
    }
    if (const Json* v = root.find("yaw"))
        s.yaw = float(v->num(0));
    if (const Json* v = root.find("pitch"))
        s.pitch = float(v->num(0));
    *this = std::move(s);
    return true;
}

const std::string* pickVariant(const GameData& d, const GameState& s, std::string_view layer)
{
    const std::string* found = nullptr;
    for (const VariantDef& v : d.variants)
        if (v.layer == layer && (v.when.empty() || s.has(v.when)))
            found = &v.variant;
    return found;
}

bool saveGame(const std::string& dir, const GameState& s)
{
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string path = (fs::path(dir) / kSaveFile).string();
    const std::string tmp = vf::voxel::worldfile::tempPathFor(path);
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        spdlog::error("game: cannot write '{}'", tmp);
        return false;
    }
    const std::string text = s.toJson();
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = (std::fclose(f) == 0) && ok;
    if (ok)
        fs::rename(tmp, path, ec);
    if (!ok || ec) {
        spdlog::error("game: saving '{}' failed", path);
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

LoadResult loadGame(const std::string& dir, GameState& s)
{
    const fs::path path = fs::path(dir) / kSaveFile;
    std::error_code ec;
    if (!fs::exists(path, ec))
        return LoadResult::None;
    std::FILE* f = std::fopen(path.string().c_str(), "rb");
    if (!f)
        return LoadResult::Corrupt;
    std::string text;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        text.append(buf, n);
    std::fclose(f);
    if (s.fromJson(text))
        return LoadResult::Loaded;
    Json root;
    std::string err;
    if (Json::parse(text, root, err) && root.type == Json::Type::Object) {
        const Json* v = root.find("version");
        if (v && int(v->num(0)) > 0 && int(v->num(0)) < kSaveVersion)
            return LoadResult::Outdated;
    }
    return LoadResult::Corrupt;
}

bool retireSave(const std::string& dir, const char* tag)
{
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
    bool ok = true;
    for (const char* name : { kSaveFile, kEditsFile }) {
        const fs::path src = fs::path(dir) / name;
        std::error_code ec;
        if (!fs::exists(src, ec))
            continue;
        const std::string base =
            src.string() + "." + tag + "-" + std::to_string(secs);
        std::string dst = base;
        for (int i = 1; fs::exists(dst, ec); ++i)
            dst = base + "-" + std::to_string(i);
        fs::rename(src, dst, ec);
        if (ec) {
            spdlog::error("game: cannot move '{}' aside: {}", src.string(), ec.message());
            ok = false;
        }
    }
    return ok;
}

} // namespace vf::game
