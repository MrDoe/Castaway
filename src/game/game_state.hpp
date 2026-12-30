#pragma once
// The player's progress: flags, inventory, abilities, where they stand. The
// verbs (collect, interact) change it and return the effects the app still has
// to show (paint a light, change the sun, play a sound, print a message).
//
// A save is <dir>/save.json, written temp+rename. A save that cannot be read
// is never overwritten in place: retireSave() moves it aside first.
#include "game/felling.hpp"
#include "game/game_data.hpp"
#include "game/memory.hpp"
#include "game/settings.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace vf::game {

enum class BarrelUse { Nothing, Stored, Taken };
enum class FireResult { Missing, NoWood, Laid };
enum class InteractResult { Unknown, Missing, AlreadyDone, Done, TooEarly };
// Outdated: a readable save from an earlier version of the game.
enum class LoadResult { None, Loaded, Corrupt, Outdated };

inline constexpr const char* kSaveFile = "save.json";
inline constexpr const char* kEditsFile = "edits.vxw";

// Her body: the same needs as his, 1 = fine (tired: 0 = rested). They end
// nothing; she says so, and looks after them (sophia_intent.hpp).
struct SophiaBody {
    float warmth = 0.8f, tired = 0.f, fed = 0.8f, water = 0.8f;
    float spirit = 0.05f; // 0 = despair, as after the wreck
};

// What she has come to think of him from their talks (sophia_regard.hpp).
struct SophiaRegard {
    struct Note {
        std::string kind, words; // how it came across, and what he said
        float points = 0.f, clock = 0.f; // what it did to her affection, in percent
    };
    // In percent, by the measure's name: affection (the hearts are read off it),
    // trust, interest, humour, annoyance ... (game.json sophia.chat.measures).
    std::map<std::string, float> levels;
    std::set<std::string> counted;     // the deeds of sophia.affinity already in it
    std::map<std::string, int> counts; // kind -> how often, ever
    std::vector<Note> notes;           // the last ones, oldest first
};

// How long he has been at the step that is shown first (seconds of play).
struct GoalWatch {
    int step = -1;
    float seconds = 0.f;
    void tick(int now, float dt)
    {
        seconds = now == step ? seconds + dt : 0.f;
        step = now;
    }
};
// What the compass and the things nearby give away, at the level he chose.
struct GoalHelp {
    bool mark = false;   // the way to the step on the compass
    bool metres = false; // ... and how far it is
    float glint = 0.f;   // m: things he can take show a gold mark this close
};
GoalHelp goalHelp(Guidance level, const GuideDef& guide, float searched);

// A name as he typed it, fit to stand in a sentence and in a prompt: letters of
// any alphabet, digits, spaces, - and ', at most 24 of them.
std::string cleanName(const std::string& typed);

// What she means to do on one day (day_plan.hpp).
struct SophPlan {
    int day = -1;                        // GameState::nights when she made it
    bool told = false;                   // he knows of it
    std::vector<std::string> todo, done; // actions
};

// A quarrel between them (own_will.hpp): it is over when they have talked it out.
struct SophQuarrel {
    enum Stage { None, Open, Sorry }; // Open: he has not made up for it; Sorry: he has, but it lingers
    int stage = None;
    int day = 0;                      // GameState::nights when it began, or he said he was sorry
    bool raised = false;              // she has told him what hurt her
    std::string words;                // his
};

// What he asked her for and she put off (own_will.hpp).
struct SophLater {
    std::string action;
    float at = -1.f; // GameState::hoursLived
};

// The diving course: how often she has asked for it, and when; when the last lesson was
// (GameState::nights, -1 = never).
struct DiveCourse {
    int asked = 0, askedNight = -1, lessonNight = -1;
};

struct GameState {
    std::set<std::string> flags;
    std::string playerName; // "" = he has not said it
    SophiaBody her;
    SophiaRegard regard;
    std::vector<std::string> inventory;
    SophPlan sophiaPlan;                // hers for today (day_plan.hpp)
    SophQuarrel quarrel;
    SophLater sophiaLater;
    DiveCourse dive;
    std::vector<SophFact> sophiaMemory; // what she remembers across sessions
    // Who said what since she last made facts of it: kept until that is done.
    std::vector<std::pair<std::string, std::string>> sophiaUnread;
    // Initiative stats: topic id -> (times offered, times he answered warmly).
    // A topic offered often and never taken is dropped from her choices.
    std::map<std::string, std::pair<int, int>> sophiaTopics;
    std::set<std::string> abilities;
    std::map<std::string, int> resources; // surface name -> voxels dug
    std::set<std::string> litRegions;
    bool torchOn = false;
    bool night = false; // something has called the night, or it has fallen (see advanceClock)
    float clock = 0.f;  // time of day in hours
    int nights = 0;     // slept through until the morning
    float thirst = 1.f, hunger = 1.f;   // 1 = full, 0 = the end
    float tired = 0.f;                  // 0 = rested, 1 = worn out
    bool watered = false, fed = false;  // had a drink / a meal
    int stones = 0;                     // carried, for the well
    int strikes = 0;                    // on the stone being worked loose
    int wood = 0;                       // logs carried, for the fire
    int chops = 0;                      // blows on the log being chopped
    int rounds = 0;                     // logs carried to split (chop.logs)
    int trunks = 0;                     // so many of them out of trees he felled (wholeLogs)
    int blockLog = -1;                  // the chopping block a log stands on; -1: none does
    float fireLeft = 0.f;               // seconds the fire still burns; 0 = out
    float stoveLeft = 0.f;              // seconds the kitchen stove still burns; 0 = out
    // the outhouse: its pit (game/outhouse.hpp) and how many logs are built into it
    bool hasPit = false;
    PitSite pit;
    int houseLogs = 0;
    std::map<std::string, AnimalBond> animals; // by layer: what each thinks of him
    int hay = 0;                               // handfuls, for them
    // Logs long enough to build with: what comes from the woodpile he burns first.
    int wholeLogs() const { return std::min(trunks, rounds); }
    void takeWholeLog() { trunks = wholeLogs() + 1, ++rounds; }
    bool canBuild(const OuthouseDef& def) const; // a whole log, and what ties it
    std::string missingFor(const OuthouseDef& def) const; // the first of what it takes that he has not; "": nothing
    bool layWholeLog();
    // the well: where it is (game/well.hpp WellSite) and how far it is built
    bool hasWell = false;
    glm::ivec3 wellCentre { 0 };
    int wellBottom = 0, wellTop = 0;
    int wellRings = 0;
    bool bottleFull = false;
    bool barrelFull = false; // a bottleful kept in the kitchen
    std::vector<FelledTree> felled; // the trees he has laid the axe to
    int herTree = -1, herLog = -1;  // the log of one of them on Sophia's arm: in a saved game it lies there again
    int rainDrawn = 0;       // bottles taken from the rain barrel
    std::map<std::string, float> regrow; // eaten meals: seconds until back
    std::string equipped;               // the tool in the hand (an item id), or none
    bool equippedSaved = false;         // the save said what is in the hand (empty is an answer)
    std::string tracked;                // the mission whose step is shown first
    // Her standing order (follow/stay/an errand/a place), resumed on load.
    // Empty or "none" when she has no order; transient orders (come, kiss)
    // are never written here.
    std::string sophiaOrder;
    glm::vec3 pos { 0.f }; // feet
    float yaw = 0.f, pitch = 0.f;

    static GameState newGame(const GameData& d);
    // To save in the middle of a dive: he stands on the beach, and she is dressed and without an order.
    GameState ashore(glm::vec3 hisFeet) const;

    bool has(const std::string& flag) const { return flags.count(flag) != 0; }
    bool can(const std::string& ability) const { return abilities.count(ability) != 0; }
    bool won() const { return has("won"); }
    // Hours since midnight of the first day: when something happened to them.
    float hoursLived() const { return 24.f * float(nights) + clock; }
    bool stepDone(const ObjectiveDef& o) const { return has(o.until) || (!o.orElse.empty() && has(o.orElse)); }

    // Pick an item up. False when unknown or already carried.
    bool collect(const GameData& d, const std::string& itemId, std::vector<Effect>& out);
    InteractResult interact(const GameData& d, const std::string& id,
                            std::vector<Effect>& out);
    // Let `seconds` of real time pass on the day clock. Once the night has
    // been called it arrives within a few seconds; the time holds at the stop
    // until he has won: from then on every evening turns into night by itself.
    void advanceClock(const ClockDef& day, float seconds);
    // How much of the storm's cloud still hangs over them: 1 = the sky is full, 0 = fair.
    float stormLeft(const StormDef& storm) const;
    // The day has all but reached its stop. Without a clock it is always dusk.
    bool isDusk(const ClockDef& day) const
    {
        return !day.enabled || clock >= day.stop - 0.25f;
    }
    // Would sleeping now last until morning? By day it lasts until dusk.
    bool sleepsTillMorning(const ClockDef& day) const
    {
        return day.enabled && day.morning >= 0.f && (night || isDusk(day));
    }
    // Sleep. Thirst and hunger do not move; he wakes rested. Returns the hours slept.
    float rest(const ClockDef& day)
    {
        const float from = clock;
        tired = 0.f;
        if (sleepsTillMorning(day)) {
            night = false;
            clock = day.morning;
            ++nights;
            return std::max(0.f, 24.f - from + clock);
        }
        if (day.enabled && clock < day.stop)
            clock = day.stop;
        return clock - from;
    }
    // Let `seconds` of play pass on the meters. Warnings go to `out`.
    void advanceNeeds(const NeedsDef& needs, float seconds, std::vector<Effect>& out);
    // The same for tiredness. `effort`: how hard he goes at it, 1 = standing or
    // walking, more = running, swimming, climbing; 0 = sitting, which rests him.
    void advanceTired(const NeedsDef& needs, float seconds, float effort, std::vector<Effect>& out);
    // One stroke with a tool.
    void tireStroke(const NeedsDef& needs, std::vector<Effect>& out);
    // One course of stones laid in the well.
    void tireWell(const NeedsDef& needs, std::vector<Effect>& out);
    // One blow of the pickaxe on ground of material `mat`. True when it brings
    // a stone loose.
    bool strikeRock(const QuarryDef& quarry, int mat);
    // The tools carried (items with a `tool`), in the order they were found.
    std::vector<std::string> tools(const GameData& d) const;
    // Take a carried tool in the hand; false when it is not carried or no tool.
    bool equip(const GameData& d, const std::string& itemId);
    // The next (+1) or previous (-1) carried tool.
    void cycleTool(const GameData& d, int step);
    // The tool kind in the hand ("dig", "pick", "chop"), empty with nothing.
    std::string heldTool(const GameData& d) const;
    // Put the tool in the hand away.
    void unequip() { equipped.clear(); }
    // After a load: a stale hand takes the first tool carried, and so does an
    // empty one in a save that never said (an older save); a hand the save
    // left empty on purpose stays empty.
    void normaliseEquipped(const GameData& d);
    // Put a log out of the bag on a chopping block; false with none, or when one stands there.
    bool putLog(const ChopDef& chop, int block);
    // One blow of the axe at a chopping block. True when a log falls.
    bool chopLog(const ChopDef& chop, int block = 0);
    // The one thing of its name goes back out of his bag, with all it lets him
    // do: to its place, or into her hands. False when he does not carry it.
    bool putBack(const GameData& d, const std::string& id);
    // Lay logs on the fire (lighting it, if it is out). Missing = a needed flag
    // is not set (the torch); NoWood = too few logs.
    FireResult layFire(const FireDef& fire) { return layLogs(fire, fireLeft); }
    bool fireBurns() const { return fireLeft > 0.f; }
    // Let `seconds` of play pass at the fire. True when it has just gone out.
    bool advanceFire(float seconds) { return burnDown("fire", fireLeft, seconds); }
    // The same for the kitchen stove (GameData::stove).
    FireResult layStove(const FireDef& stove) { return layLogs(stove, stoveLeft); }
    bool stoveBurns() const { return stoveLeft > 0.f; }
    bool advanceStove(float seconds) { return burnDown("stove", stoveLeft, seconds); }
    // Of an interactable's needs, those not held now.
    std::vector<std::string> missingNeeds(const InteractDef& it) const;
    // The moments whose box he stands in and whose flags hold: each once.
    bool reachMoments(const GameData& d, const glm::vec3& feet, std::vector<Effect>& out);
    // Is the item gone from its place: carried, used, or eaten and not back yet?
    bool taken(const ItemDef& item) const;
    // Give a carried thing to Sophia: food is gone and grows again, the bottle, full or
    // empty, is with her from then on. False when it is not carried.
    bool giveAway(const GameData& d, const std::string& id);
    // Eat the first meal carried that can be eaten now: a coconut is broken
    // open with the pickaxe (ability "pick"), a "cook" meal is grilled when the
    // player stands at a burning fire. `eaten` receives its id.
    // `cooked`: only one that came off the fire.
    bool openMeal(const GameData& d, bool atFire = false, std::string* eaten = nullptr,
                  bool cooked = false);
    // Is a meal carried that can be held into the burning fire, and all that takes?
    bool canRoast(const GameData& d) const;
    // What the finished well still lacks to give water (empty when nothing).
    bool wellReady(const GameData& d) const;
    // Fill the bottle at the finished well; false without bottle or well, when
    // something the well asks for is missing, or when it is full already.
    bool fillBottle(const GameData& d);
    // Bottles of rain water left (0 without a rain barrel).
    int rainLeft(const GameData& d) const;
    // Is there fresh water to be had, in the rain barrel or in the well? (Without a
    // rain barrel in the data there always is: she knows a place.)
    bool waterThere(const GameData& d) const;
    // Someone takes a bottleful: from the rain barrel first, then from the well. Sets
    // "rain:empty" with the last one, "rain:last" while one is left and there is no
    // well, and "water:none" while there is no water at all.
    bool drawWater(const GameData& d);
    // He fills his bottle at the rain barrel.
    bool fillAtRain(const GameData& d);
    void waterFlags(const GameData& d); // "water:none", as things stand
    void addStones(const GameData& d, int n); // brought to him, up to what the well needs
    // At the barrel: pour a full bottle in, or fill an empty one from it.
    BarrelUse useBarrel();
    // Drink the bottle empty; false when there is nothing in it, or she has it.
    bool drinkBottle();
    // There is one bottle for the two of them, and one of them has it: he, once it is
    // found, or she while the flag "bottle:hers" holds.
    bool bottleHers() const { return has("bottle:hers"); }
    bool hasBottle() const { return has("item:bottle") && !bottleHers(); }
    bool lendBottle();  // out of his bag into her hands; false when he has none
    bool returnBottle(); // and back to him, as it is; false when she has none
    // She drinks from the bottle in her hands. False when it is his, or empty.
    bool sheDrinks();
    // What an empty bottle calls for just now, said to him.
    const char* emptyBottle(const GameData& d) const;
    void drink() { thirst = 1.f; watered = true; }
    void eat() { hunger = 1.f; fed = true; }
    void drinkMilk(const AnimalsDef& a); // he and Sophia, a share each
    bool dead() const { return thirst <= 0.f || hunger <= 0.f; }
    bool weak() const { return thirst < 0.1f || hunger < 0.1f; }
    bool wornOut() const { return tired >= 0.9f; } // no more running until he rests
    // The step to show first: the tracked mission's first open objective (with
    // no missions defined: the first open one of all); objectives.size() when
    // there is none.
    int objectiveIndex(const GameData& d) const;
    // A step of another open mission, to show beside it; -1 when there is none.
    int otherObjectiveIndex(const GameData& d) const;

    // Is this told for the first time in this game? (Remembered in the save: he does not
    // say a thing over and over.)
    bool tellOnce(const std::string& what) { return flags.insert("told:" + what).second; }

    // ---- the mission book
    bool missionOpen(const GameData& d, const MissionDef& m) const; // in the book
    bool missionDone(const GameData& d, const MissionDef& m) const;
    // The tracked mission if it is open and not done, else the first one that is.
    std::string trackedMission(const GameData& d) const;
    // First open objective of a mission; objectives.size() when all are done.
    int missionStep(const GameData& d, const std::string& mission) const;

    // ---- cooking
    // How many ingredients of a kind are carried.
    int carried(const GameData& d, const std::string& kind) const;
    int bites(const GameData& d) const; // things in his pack that can be eaten raw
    // One of them eaten (`id`: this one). Its id; "" when there is none.
    std::string bite(const GameData& d, const std::string& id = {});
    // Is the camp fire more than a place to cook: in the evening and at night?
    bool fireMatters(const GameData& d) const;
    // The first recipe that all is there for: its ingredients, what it is cooked in
    // (and a full bottle if it asks), over a fire or stove that is `burning`.
    // `lacking`: one that only wants for what it is cooked in.
    const RecipeDef* canCook(const GameData& d, bool burning, const RecipeDef** lacking = nullptr) const;
    // Cook and eat it: the ingredients and the water are used up, the plants
    // grow again, hunger is stilled. Null: nothing to cook.
    const RecipeDef* cook(const GameData& d, bool burning);
    // The two halves of it, for a pot that simmers in between: what it takes goes in; it is eaten.
    const RecipeDef* putIn(const GameData& d, bool burning);
    void serve(const RecipeDef& recipe);

    std::string toJson() const;
    bool fromJson(const std::string& text);

private:
    void apply(const std::vector<Effect>& fx);
    // Lay logs on a fire or stove whose burn time is `left`; let it burn down.
    FireResult layLogs(const FireDef& fire, float& left);
    bool burnDown(const std::string& flag, float& left, float seconds);
};

// The texture a mesh model shows (GameData::variants): the last entry for that
// layer whose flag holds, or nullptr for the model's standard one.
const std::string* pickVariant(const GameData& d, const GameState& s, std::string_view layer);

bool saveGame(const std::string& dir, const GameState& s);
LoadResult loadGame(const std::string& dir, GameState& s);
// Move the slot's files aside as <name>.<tag>-<unix seconds>. True when every
// existing file was moved (also when there was nothing to move).
bool retireSave(const std::string& dir, const char* tag);

} // namespace vf::game
