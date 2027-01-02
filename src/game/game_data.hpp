#pragma once
// The authored definition of a game, read from <scenery>/game.json. Everything
// a scenery contributes (positions, materials, props, quest steps, texts) is
// data here; the code only knows the verbs. parseGameData() cross-checks every
// reference, so a typo fails at load with a message naming it instead of
// producing a quest that cannot be finished.
#include "game/felling.hpp"
#include "game/animals.hpp"
#include "game/outhouse.hpp"
#include "game/player.hpp"

#include <glm/glm.hpp>

#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace vf::game {

struct Effect {
    enum class Kind { Flag, Light, Dark, Sun, Sound, Message, Win, Voice, Drink, Eat, Stage, Order };
    Kind kind = Kind::Message;
    std::string arg;
    // Optional conditions (flags): the effect applies only while `when` holds
    // and only while `unless` does not. Empty = no condition.
    std::string when, unless;
};

struct SurfaceDef {
    int mat = -1;
    std::string name;
    std::string sound;     // footstep family: "sand", "grass", "wood", "stone"
    bool diggable = false; // the spade takes it
    bool hard = false;     // rock: only the pickaxe takes it
};

struct PropDef {
    std::string id;
    std::string file;      // micro .vxw, relative to the scenery folder
    glm::vec3 pos { 0.f }; // world position of the object's BASE CENTRE
    float yawDeg = 0.f;
    float tiltDeg = 0.f;   // rotation about X; 90 lays a flat object down
    float scale = 1.f;     // size multiplier about the base centre
    // a drawer, say: slid by `slide` (m, world) once the flag `slideWhen` holds;
    // a door: turned `swing` degrees about the upright through `hinge` (a lid: about `swingAxis`)
    glm::vec3 slide { 0.f };
    std::string slideWhen;
    float swing = 0.f;
    glm::vec3 swingAxis { 0.f, 1.f, 0.f }; // its length is of no matter
    glm::vec3 hinge { 0.f };
    std::string showWhen; // a flag: out of sight until it holds
    std::string hideWhen; // a flag: gone once it holds
    bool held = false;    // out of sight but while somebody holds it up (SophActionDef::dressShow)
    bool decor = false;   // seen but not felt: a towel on the sand stops nobody
};

// A micro layer of the scenery that is broken until the player repairs it:
// until the flag holds, another file stands in its place and nothing moves.
struct MachineDef {
    std::string layer;      // the manifest layer's name
    std::string runsWhen;   // the flag, e.g. "done:windmill"
    std::string brokenFile; // micro .vxw, relative to the scenery folder
};

// Which texture a mesh model shows while the flag holds: other clothes, another
// condition. `layer` is a manifest layer's name, or the id of a prop or of an
// item in the hand. The last entry of a layer whose flag holds wins.
struct VariantDef {
    std::string layer;
    std::string variant; // a texture's name in the model file
    std::string when;    // a flag; empty = always
};

// The day clock. Without one the sun stays where the scenery puts it.
struct ClockDef {
    bool enabled = false;
    float start = 17.f;            // hours
    float stop = 20.f;             // hours; the evening holds here
    float secondsPerMinute = 3.f;  // real seconds per game minute
    float nightAt = 20.f;          // where a called night ends up (>= stop)
    float morning = -1.f;          // when he wakes after sleeping at dusk (< 0: there is no next day)
    bool nightFalls = false;       // the evening does not hold at `stop`: it goes on to nightAt, by itself
};

// The storm they came through is still drawing off when the game begins: thick cloud
// passes over until `until` on the first day and is gone at `clear`.
struct StormDef {
    bool enabled = false;
    float until = 0.f, clear = 0.f; // hours
};

// The island's electricity: these micro objects (their files) are lamps on its
// wires, and stay dark until the flag says that it runs.
struct PowerDef {
    std::string when;
    std::vector<std::string> lamps;
};

// Diving: how long a breath lasts below the surface, and how fast it comes back above it.
struct DiveDef {
    bool enabled = false;
    float airSeconds = 45.f;
    float recoverSeconds = 3.f;
};

// Thirst and hunger. The meters run from 1 (full) to 0, which ends the game.
// Tiredness runs the other way, from 0 (rested) to 1 (worn out), and ends nothing.
struct NeedsDef {
    bool enabled = false;
    float thirstMinutes = 18.f; // real minutes from the start until empty
    float hungerMinutes = 25.f;
    float refillMinutes = 20.f; // how long a drink or a meal lasts after that
    // How often between morning and night he gets thirsty or hungry (0: the minutes above
    // count). With a day clock they set all of its minutes, so a longer day has no more meals.
    float drinksPerDay = 0.f, mealsPerDay = 0.f;
    float drinkLasts = 0.f, mealLasts = 0.f; // minutes, worked out from these (0: refillMinutes)
    float tireMinutes = 45.f;   // real minutes of standing and walking about until worn out
    float sitMinutes = 5.f;     // ... of sitting until rested again
    float tireStroke = 0.004f;  // what one stroke of a tool adds
    float tireWell = 0.f;       // ... and one course of stones laid in the well
    std::string thirstVoice, hungerVoice; // spoken with the warnings
};

// Rock the pickaxe breaks stones from.
struct QuarryDef {
    std::vector<int> mats; // terrain materials that yield
    int strikes = 3;       // per stone
    int need = 12;         // no more can be carried
};

// The well the player builds (game/well.hpp).
struct WellDef {
    bool enabled = false;
    std::vector<int> ground { 0, 1, 8, 2 }; // ground a well may be dug in
    std::vector<int> sand { 3, 22, 7 };     // where the water would be salty
    float radius = 0.35f;                   // inside the wall (m)
    int stone = 35;                         // the wall's material
    float waterLevel = -0.9f;
    int rings = 4;
    std::string voice; // spoken when the wall stands
    // What the finished well still asks for before it gives water (flags, e.g.
    // "item:rope"), and what the player is told while one is missing.
    std::vector<std::string> needs;
    std::string missing;
    std::string missingVoice;
};

// The fire the player lays from logs and keeps burning. Its flames are a region
// of the scenery (painted lit while it burns), so they give light like a lamp.
struct FireDef {
    bool enabled = false;
    glm::vec3 pos { 0.f };         // the pit
    float radius = 1.1f;           // how near to it counts as at the fire (m)
    int logs = 3;                  // laid at once
    float burnMinutes = 6.f;       // real minutes one laying burns
    std::vector<std::string> needs; // flags to light it, e.g. "item:torch"
    std::string missing;           // said when one is missing
    std::string notNow;            // told to her model while the fire is of no matter (GameState::fireMatters),
    std::vector<std::string> about; // and words by which a memory is about it
    std::string region;            // RegionDef of the flames: lit while it burns
    // The flames themselves, while it burns: a glTF micro file with a flame
    // hull (tools/player_hands/fire_flame.py), its base centre at flamePos.
    std::string flame;
    glm::vec3 flamePos { 0.f };
    // Smoke from its chimney while it burns (a stove): a glTF micro file with a
    // smoke hull (tools/player_hands/chimney_smoke.py), its base centre at smokePos.
    std::string smoke;
    glm::vec3 smokePos { 0.f };
    // The pit only: a pot hung over it from three poles (a recipe with "pot").
    struct Pot {
        std::string needs;       // the flag to hang it, e.g. "item:pot"; empty: none
        std::string model, full; // the poles with the empty pot, and with a dish in it
        std::string flame;       // the lower flames under it
        std::string steam;       // over it while it simmers
        glm::vec3 pos { 0.f }, steamPos { 0.f }; // the middle of the models' foot, and the steam's
        std::string prompt = "Hang the pot over the fire", message;
    } pot;
    // Meals held into the flames on a stick (items with "cook").
    struct Roast {
        std::vector<std::string> needs;   // flags, e.g. "item:stick"
        std::string missing, message;     // said without them, and as he begins
        std::string raw, done;            // the stick with the cob on it: models for the hand
        float seconds = 8.f;
        std::string offer;                // prompt: to hold it out to Sophia while he eats it
        std::vector<std::string> thanks;  // what she says after her bite, in turn
        // given to her: she takes the cob off the stick and eats it out of her hands
        std::string cob, bitten;          // the cob alone, and what she leaves of it
        std::string stick;                // the stick without it, in his hand
        float length = 0.f;               // m of kernels, from the tip down
        std::string fist;                 // the clip her fingers close by
    } roast;
    // A log bench on one side of the pit: the direction to it (x, z) and the
    // height of its top. Without one (zero) people sit on the ground.
    glm::vec2 seatDir { 0.f };
    float seatY = 0.f;
    float seatTop = 0.f; // world height of the bench top: the seated are placed from it
    // Flags it sets: "done:<flag>" once laid, "<flag>:lit" while it burns
    // ("fire" for the pit, "stove" for the kitchen stove).
    std::string flag = "fire";
    // A stove only: the hinge group (world.json "hinge <group> ...") of the
    // door that keeps its warmth in; "<flag>:shut" holds while that door is
    // shut. And where its glow lights the room from while it burns.
    std::string door;
    glm::vec3 glow { 0.f };
    float glowRadius = 0.f; // 0: no light
    // The companion's wet hair dries once she has sat this long at the fire
    // (the first time she sits there; 0 = never); she then wears the second
    // look of her model.
    float drySeconds = 0.f;
    std::string dryMessage; // said once, when it has
};

// A place that can be used again and again (the kitchen's table and barrel).
struct SpotDef {
    bool enabled = false;
    glm::vec3 pos { 0.f };
    float radius = 0.4f;
};

// Wood the axe chops loose at a chopping block (hold the left mouse button).
struct ChopDef {
    bool enabled = false;
    std::string ability = "chop"; // granted by an item
    int strikes = 3;              // blows per log
    int need = 9;                 // no more can be carried
    std::vector<SpotDef> blocks;
    // Logs to split, carried from a pile (game.json chop.logs; absent: the
    // block always has one) and put on the block one by one. Each splits into
    // `perRound` pieces of firewood.
    bool rounds = false;
    int perRound = 3, carry = 3;
    std::vector<SpotDef> piles;
    std::vector<std::string> pileNeeds;
    std::string pilePrompt = "Take logs", pileMissing, pileFull, noRound;
    std::string putPrompt = "Put a log on the block"; // ... and what is said to one who strikes before
    std::string bare = "Put a log on the block first.";
    std::string leavePrompt = "Leave the axe in the block";
    // The block this place (x, z) is on; -1: none.
    int blockAt(glm::vec2 p) const
    {
        for (size_t i = 0; i < blocks.size(); ++i)
            if (glm::distance(p, glm::vec2(blocks[i].pos.x, blocks[i].pos.z)) <= blocks[i].radius)
                return int(i);
        return -1;
    }
};

struct ItemDef {
    std::string id, name, prop, prompt, message;
    std::vector<std::string> grants; // abilities: "dig", "compass", "torch"
    std::vector<Effect> effects;
    bool buried = false; // may only be taken once it is dug out
    std::string until;   // a flag: hidden and not to be had before it holds (a shut drawer)
    // what it takes to light it (the torch: a lighter), and what is said without
    std::vector<std::string> lightNeeds;
    std::string lightMissing;
    std::string note;    // text to read in a panel once taken
    bool meal = false;   // opened with the pickaxe and eaten; hangs again later
    bool cook = false;   // a meal that is grilled at a burning fire instead
    std::string eatMessage; // shown when it is eaten
    float bite = 0.f;       // eaten raw, out of the pack, it stills so much of the hunger (0..1)
    // A tool: it can be equipped (the bag, the number keys, the mouse wheel) and
    // works when used with the left mouse button. `tool` is the ability it
    // grants that the use needs ("dig", "pick", "chop"); `toolName` what the bag
    // calls it when that differs from the item (the spade on the backpack); `held`
    // is a micro file of the model in the player's hand (empty: not shown).
    std::string tool, toolName, held;
    // An ingredient (of a recipe): taken, carried until it is cooked; the plant
    // bears again after `growMinutes` real minutes (0: the needs' refillMinutes).
    std::string ingredient;
    float growMinutes = 0.f;
    // The picture in the bag and on the tool bar (spade, pickaxe, axe, torch, bottle, rope,
    // coconut, corn, carrot, cabbage, herb, book, key, compass, bag, note, cassette, can, cog);
    // empty: a tool takes the picture of its kind, anything else a gem.
    std::string icon;
};

// A sound with a place in the world: either a micro layer that carries it (an
// animal calls from where it stands) or a fixed point.
struct EmitterDef {
    std::string sound;
    std::string layer;        // micro layer of world.json, or
    glm::vec3 pos { 0.f };    // a point
    bool loop = false;        // a continuous sound; otherwise now and then:
    float everyMin = 0.f, everyMax = 0.f; // seconds between calls
    float nearDist = 2.f, farDist = 30.f; // full volume .. silent (m)
    float gain = 1.f;
    std::string when;         // flag it waits for; empty = always
};

// The sea: a loop heard from the nearest shore, softer the further off it is,
// and not at all in a house whose doors are shut.
struct ShoreDef {
    std::string sound;                    // empty = none
    float nearDist = 3.f, farDist = 45.f; // full volume .. silent (m)
    float gain = 0.4f;
};

// The wind outside: a loop all round him, stronger the higher he stands. It
// comes and goes, and like the sea it stays outside when the doors are shut.
struct WindDef {
    std::string sound;                 // empty = none
    float gain = 0.12f, highGain = 0.3f; // at the water; `high` metres above it
    float high = 20.f;
};

// The scenery's audio. Files are paths inside the scenery folder. A sound name
// without files keeps the synthesised sound of that name.
struct AudioDef {
    std::map<std::string, std::vector<std::string>> sounds; // name -> variants
    std::map<std::string, std::string> music;  // "title", "explore", "win"
    std::map<std::string, std::string> voices; // line id -> file
    std::map<std::string, std::string> spoken; // exact text of a message -> voice id; a message can
                                               // also name its line itself: "@<voice id>"
    std::map<std::string, std::string> hints;  // voice id -> what is written beside it (keys to press)
    struct Line {
        std::string speaker, words;
    };
    std::map<std::string, Line> lines;         // voice id -> its words (audio/lines.json), for subtitles
    std::string intro;                         // line read with the intro text
    // What he says at a moment of play: event name -> voice line ids, taken in turn
    // ("fire_lit", "dive_first", ...; the names the game code calls, see gameSay)
    std::map<std::string, std::vector<std::string>> say;
    std::vector<EmitterDef> emitters;
    ShoreDef shore;
    WindDef wind;
    // How much of a sound a surface swallows (0..1), by its family (SurfaceDef::sound).
    // Only what is listed makes a room or stops a sound: leaves are not.
    std::map<std::string, float> absorb;
};

// What she has to tell him in a scene. The model puts `facts` into her own
// words; without one the recordings `voice` play and `message` is shown.
struct SophTellDef {
    std::string he;                 // what he says to begin with (in his recording)
    std::string facts;              // "" = the scene has nothing to tell
    std::vector<std::string> voice;
    std::string message;
};

struct InteractDef {
    std::string id, prompt, missing;
    std::string missingVoice; // spoken with `missing`
    // Words for one need that is the only one missing (flag -> text); with
    // more missing, or none listed, `missing` is said.
    std::map<std::string, std::string> missingEach;
    glm::vec3 pos { 0.f };    // aim point (or the home, when `layer` is set)
    glm::vec3 to { 0.f };     // a long thing (a log): its other end (default: pos)
    float radius = 1.2f;
    std::vector<std::string> needs; // flags, e.g. "item:gascan"
    std::vector<std::string> unless; // flags that end it: it is offered no more
    bool dusk = false;              // only once the day has reached its stop
    std::string restText;           // the rest offer's words here (empty: the lamp's "too early")
    std::string restNight;          // the same from dusk on, when he sleeps until morning (empty: he cannot)
    bool enabled = true;            // false: never offered (entry kept in data)
    // A micro layer of world.json (by NAME) whose object this follows - a
    // person who walks about, say. The aim point is the object's centre,
    // wherever it currently stands; `pos` is then only its home.
    std::string layer;
    bool repeat = false; // stays usable: done:<id> is not latched
    // Wins over the close-range typed-chat fallback ("Talk freely"): a
    // one-shot authored beat (the fire-side courtship, the kiss, the evening
    // talk) is offered even while she is within chat distance.
    bool overChat = false;
    // For Sophia: offered in her choices while the AI chat is there; all else
    // is then said and done by talking to her.
    bool withChat = false;
    // For a person: offered in her choices once these flags hold, even before
    // `needs` do (choosing it early answers with `missing`).
    std::vector<std::string> offer;
    std::vector<Effect> effects;
    SophTellDef tells; // after the effects
};

// A hinged door that starts locked. Keyed by the `group` in a micro layer's
// "hinge <group> ..." behaviour, so a lock lives in game.json and the code
// knows no door by name. `needs` are ordinary flags (e.g. "item:barnkey");
// until all hold the leaves refuse to open and `missing` is shown.
struct DoorLockDef {
    std::string group;
    std::vector<std::string> needs;
    std::string missing;
    std::string missingVoice;
    std::string unlock; // shown on the first successful opening
    std::string flag;   // latches that first opening (optional)
};

// A box of voxels that glows or not: cells of material `lit` inside it are
// painted `unlit` when a new game starts, and back when the effect fires.
// One job Sophia does on her own while the player is away (see the work
// cycle in game_mode): chop wood, fetch water, gather food, tend the fire.
// Outcomes land through the same state the player's own work uses; the line
// and message play when she hands the result over on the player's return.
struct SophWorkDef {
    std::string id;
    float everyLo = 0.1f, everyHi = 0.2f; // game-hours between jobs (random)
    std::vector<std::string> needs;       // flags, like an interactable's
    std::string uses;                     // a tool there is only one of: not while he has it
    int wood = 0;                         // logs stacked for the player
    std::string item;                     // item granted on delivery
    bool water = false;                   // fills the bottle (or slakes thirst)
    float fuel = 0.f;                     // layFire worths added at once
    std::string line;                     // voice id spoken on delivery
    std::string message;                  // text shown on delivery
};

// When something of hers holds: flags, the nights spent on the island ([from, to]),
// hours of the day, and whether she is cool towards him (SophRegardDef::coolAt).
struct SophWhen {
    std::vector<std::string> needs, unless;
    int nightFrom = 0, nightTo = std::numeric_limits<int>::max();
    std::vector<std::pair<float, float>> hours;
    int cool = -1; // 1: only while she is, 0: only while she is not, -1: either way
};

// A stop on her round from door to door (SophActionDef::visit). She stands there
// for `seconds`; what she does, says and what is heard comes by the clock (`beats`).
struct SophStopDef {
    glm::vec3 spot { 0.f };
    glm::vec2 face { 0.f };
    std::string door;  // the group of a hinge: the stop is for while that
    bool open = false; // stands open or shut, and one stop per door is enough
    SophWhen when;
    float seconds = 3.f;
    struct Beat {
        float at = 0.f;
        std::string clip;         // her motion from here on,
        std::string hand, left;   // with the clips that close her right and left hand
        std::string line;         // a line of audio/lines.json, hers or his: it waits until nobody speaks
        float near = 0.f;         // his only while he is so near (m; 0 = always)
        std::string sound;
        float shake = 0.f;        // s the door shakes in its frame
        SophWhen when;
    };
    std::vector<Beat> beats; // in the order of their time
};

// One lesson of her diving course (game.json sophia.dive.lessons; game/dive_course.hpp).
struct DiveLessonDef {
    std::string id;
    glm::vec2 stand { 0.f }, duck { 0.f }; // x, z: where both can stand; where it is deep enough to go under
    std::vector<glm::vec2> round;          // the way she swims under water, once she can
    float holds = 15.f;                    // s under water together that end it
    std::string flag;                      // set when it is done
    std::map<std::string, std::vector<std::string>> says; // beat -> lines, hers and his
    std::map<std::string, std::string> hints;             // beat -> what his keys do now
    std::vector<std::string> signs;                       // what `E` says for each of the three signs he shows her
};

// She dives with him on one breath (game.json sophia.dive; game/dive_along.hpp).
struct SophDiveDef {
    bool enabled = false;
    float side = 1.5f, behind = 0.5f; // m from him
    float room = 0.5f;                // m to rock and sand; `trailRoom` on his line, where it is narrow
    float trailRoom = 0.25f;
    float pace = 1.8f, rise = 2.0f; // m/s along, up and down
    std::vector<float> air { 25.f, 35.f, 45.f }; // s, by lessons done; the last one stays
    float upAt = 0.3f;                           // so little air left: up
    float breathes = 6.f;                        // s at the surface
    float losesAt = 15.f, waits = 20.f;          // m off he is lost to her; s she waits
    float beyond = 40.f;                         // m past the edge of the voxel square, no farther
    std::string answer;                          // what `E` says when her sign asks him whether all is well
    std::vector<std::string> gone;               // what she says when he left her waiting out there
    SophWhen wish;                               // when she asks for her course,
    float trust = 0.f;                           // trusting him so far (percent),
    int again = 2;                               // and nights until she asks once more
    std::vector<std::string> asks, asksAgain;    // the lines of it, hers and his,
    std::vector<std::string> onYes, onLater;     // and hers to his answer
    std::vector<DiveLessonDef> lessons;          // one a day, in this order
};

// Something Sophia can be asked (or decide) to do. A job has a spot: she walks
// there, works `seconds`, comes back and hands the outcome over. With `goto`
// (game.json "goto": true) the place is the whole order: she walks there and
// waits, facing `face`, until another order calls her away.
struct SophActionDef {
    std::string id;
    std::string hint;                 // told to the model: when to pick it
    std::vector<std::string> phrases; // plain requests, without a model
    std::vector<std::string> saidAs;  // ... and whole sentences that ask for it, for the embedding model (sense.hpp)
    bool hasSpot = false;
    bool gotoSpot = false;            // walk there and wait (no work, no return)
    glm::vec2 spot { 0.f };           // x, z: where she stands to work
    glm::vec2 face { 0.f };           // x, z: what she turns to
    float seconds = 6.f;              // time at work
    float holdSeconds = 0.f;          // goto: wait this long, then return (0 = until another order)
    std::string clip;                 // her animation while working / waiting there
    std::string tool;                 // prop model held in her hand on the way and at work
    std::string carry;                // prop model in her hand on the way back
    std::string offers;               // prop model she holds out to the animal she wins over
    std::vector<std::string> stands;  // prop models that stand beside her at work instead of `tool`, one after the other
    bool toolThere = false;           // `tool` is there: not in her hand on the way
    // The one thing of this name on the island that the work takes (an item id):
    // out of his bag or from its place, and back there when she is done.
    std::string uses;
    std::string asks;                 // what she says when she takes it from him,
    std::string without;              // and when he has it after all once she is there
    // Logs she fetches first ("fetch": the pile) and then splits at the chopping
    // block at `face`, one after the other (sophia_chop.cpp).
    int logs = 0;
    bool builds = false;              // the logs are whole ones out of the wood, and go into the outhouse (sophia_build.cpp)
    bool chops() const { return logs > 0 && !builds; }
    glm::vec2 fetchSpot { 0.f }, fetchFace { 0.f };
    float fetchSeconds = 3.f;
    std::string fetchClip, load;      // her motion at the pile; what she carries from it
    // Loads of stones she fetches from a heap ("fetch": "trips") and lays at `spot`, one after the other;
    // each leaves the flag `sets`.1, .2 ..., and the last of them `sets` itself.
    int trips = 0;
    // He comes closer than this (m) while the axe flies: she stops and says so.
    float warnNear = 0.f;
    std::vector<std::string> warns;
    // How a held prop lies in her hand, both ways ("grip"): the place of its
    // base centre from the wrist (m) and its turn (degrees), in the hand as it
    // hangs at rest. Without it the prop hangs from the forearm like a tool.
    bool hasGrip = false;
    glm::vec3 gripAt { 0.f }, gripTurn { 0.f };
    std::string gripHand;             // clip whose tracks close her hand round it ("hand")
    std::string gripLeft;             // and her left one, where both are on it ("left")
    bool dive = false;                // from `spot` into the sea and under water beside him (SophDiveDef)
    bool here = false;                // done where she stands: no spot, no way there
    std::string sets;                 // flag that holds once the work is done
    std::string plan;                 // the work as she names it when she tells of her day
    bool withHim = false;             // work he can help her with by being there (sophia_plan.cpp)
    std::string then;                 // the action she takes up when she is back with him
    std::string instead;              // taken up in its place while its needs are missing
    float againMinutes = 0.f;         // real minutes before she takes it up herself again
    float tires = 0.f;                // what doing it once adds to her tiredness, 0..1
    std::vector<std::string> needs;   // flags, like an interactable's
    std::vector<std::string> unless;  // flags that must be absent for her to offer it
    std::string condition;            // live-state gate: water / food / fire_low / wood_low / stones / milk / build
    int wood = 0;
    int stones = 0;                   // for the well
    std::string item;
    bool water = false;
    float fuel = 0.f;
    std::string line;                 // voice id at delivery
    std::string message;              // text at delivery
    std::string label;                // place orders: her name for this spot, so
                                      // her location sense can say "near the barn"
    // Self-agency (sophia-agency-roadmap): when she chooses work herself.
    std::vector<std::pair<float, float>> hours; // clock windows [lo,hi) in hours she
                                                // tends to do this (hi<lo wraps;
                                                // lo==hi is rejected as empty)
    std::vector<std::string> why;     // lines she says when she takes it up herself
    std::string arrived;              // line she says once, when she has reached
                                      // him (the come order: "I'm here — what is it?")
    bool idleOk = false;              // may be taken up for want of something to do
    float drive = 1.f;                // base urgency of the need it answers
    // Her own will: asked for it when she would rather not, she says so and does
    // not. Reason ("night", "cold", "tired", "again", "mood", "hurt") -> what she says. "needs":
    // said when its needs are missing and she takes up `instead` first; or one of
    // its needs by name: said when that one is missing; or one of `unless`: while it holds.
    std::map<std::string, std::string> refuse;
    std::string accept;               // what she says to a request for it, without a model
    // A swim: from the spot along these points (x, z) into the sea and back to
    // the last of them, on the beach. It wets her hair, which is dry again
    // after `dryMinutes` (real ones; 0 = only by the fire).
    std::vector<glm::vec2> swim;
    bool intoWater() const { return dive || !swim.empty(); }
    float dryMinutes = 0.f;
    // Changing for the swim: `dressItem` (an item id) she takes from his
    // backpack first; he holds it up (the towel) while she changes into her
    // bikini at the spot (the app's "sophia:bikini" flag, game.json
    // "variants"), and the like again coming ashore. `dressAsk` she says
    // taking it, `dressMissing` when his pack holds none (no swim then).
    // `dressFinds`: said at the spot, her bag set down there, her bikini out of it.
    std::string dressItem, dressAsk, dressMissing, dressFinds;
    std::string dressShow; // the prop (`held`) he holds up; "" = the item's own
    // Without `swim` she only changes and lies down there, for `minutes`, when he asks.
    // Drying in the sun after the swim (needs dressItem): her clothes lie on the
    // sand while she is in her bikini, she spreads her towel there and, ashore
    // again by day, lies on it on her back until her hair is dry. These name
    // props (shown by the flags beach:clothes, beach:towel, beach:his_towel);
    // where a towel lies, and which way, is where one lies on it.
    struct Sun {
        std::string towel, hisTowel, clothes;
        float minutes = 3.f;    // real ones, until her hair is dry there
        std::string lies, dry;  // what she says lying down, and getting up again
        std::string away;       // shown when he would spread the towels too far from there
        // These flags, and she moves over to him as they both lie there, saying `beside`.
        std::vector<std::string> besideNeeds;
        std::string beside;
    } sun;
    std::string asked;                // said when she takes it up because he wanted it earlier (sophia.will.later)
    std::vector<std::string> mishaps; // now and then, done with it: what went wrong, and she laughs at herself
    // The reasons of `refuse` he can talk her out of, once these flags hold or he has
    // a good reason of his own (sophia.will), and what she says giving in.
    std::vector<std::string> persuade, persuadeNeeds, persuadeWords;
    std::string persuaded;
    std::string stage;                // a moment close with him: kiss, hug, arm (StageKind)
    bool quiet = false;               // never offered to the model: the game asks for it
    // A round from door to door instead of work at a spot (sophia_visit.cpp). `message`
    // and `line` are for him only where he was not with her.
    std::vector<SophStopDef> visit;
    // Which of her own needs it stills (SophBodyDef::states) -> the flag that
    // must hold for that ("" = always): the camp fire warms while it burns.
    std::map<std::string, std::string> eases;
};

// Her body, like the player's (game.json sophia.body): warmth, tiredness, food
// and water run while she lives beside him, and she looks after them herself.
struct SophStateDef {
    float below = 0.35f; // the state holds under this level (tired: over 1 - below)
    std::string say;     // when she goes to do something about it
    std::string without; // when nothing here helps (no fire burns)
    std::string his;     // as she takes something out of his pack for it
    std::string clip;    // how it shows on her while she stands about
    float eyes = 0.f;    // where her eyes go meanwhile, in radians up (below 0: down, to her hands); 0 = as always
    std::string she, you; // told to the model, about her and to her
    std::string inBed;    // tired: to her, while she lies in in the morning
    std::string woken;    // tired: to her, when he has just woken her
    std::string wokenSay; // what she says then without a model
};
struct SophBodyDef {
    bool enabled = false;
    float waterMinutes = 24.f;  // real minutes from full to empty
    float foodMinutes = 30.f;
    float tireMinutes = 40.f;   // ... of walking until worn out
    float sitMinutes = 6.f;     // ... of sitting until rested
    float dayWarmth = 0.95f, nightWarmth = 0.1f; // where her warmth settles, dry
    float wetChill = 0.45f;     // and how much lower with wet hair
    float coolMinutes = 5.f;    // how slowly it gets there; by the fire far quicker
    float cheerMinutes = 20.f;  // real minutes from the bottom of despair to good spirits
    float gloomMinutes = 6.f;   // ... and down again, in the dark alone or in real want
    std::vector<std::pair<float, float>> sleepy; // hour -> what it adds to her tiredness
    float sleepHours = 10.f;    // hours of sleep from worn out to rested
    float lieIn = 0.1f;         // over this she stays in bed in the morning
    std::map<std::string, SophStateDef> states; // cold, tired, hungry, thirsty, desperate
};

// How she stands about (game.json sophia.stands): loops of her whole body, each
// from these spirits on, one of them for when he keeps her waiting.
struct SophStandDef {
    std::string clip;
    float spirit = 0.f;
};
struct SophStandsDef {
    std::vector<SophStandDef> ways;
    glm::vec2 every { 9.f, 20.f }; // s she stands in one way: least, most
    SophStandDef waiting;
    float waitSeconds = 25.f;      // so long without a word or a step of his, and she shows it
    std::vector<std::string> hands; // clips that close her hands: with nothing in them, standing or
    float loose = 0.f;              // walking, her fingers are bent by this share of them
};

// Her shoulder bag: lost on the beach, looked for, found, looked through, and
// from then on worn (game.json sophia.bag; src/app/game/sophia_bag.cpp).
struct SophBagDef {
    bool enabled = false;
    std::string model, track;    // the bag, and how it moves in her hands (prop_track.hpp)
    std::string flag;            // holds once she has it back
    std::string action;          // the sophia.actions entry that looks for it
    std::string clip;            // her motion with it, on the track's clock
    glm::vec2 pos { 0.f };       // x, z: where it lies until then
    float yawDeg = 0.f;          // which way she faces before it (0 = +z, 90 = +x)
    std::vector<glm::vec2> search; // where she looks on the way there
    std::string seen;            // flag: he has shown it to her, so she goes straight to it
    std::string missed, missedFlag; // said once, near him, that it is gone
    std::string none, found;     // said on the way: nothing here; there it is
    std::vector<std::pair<float, std::string>> say; // s into the clip -> line
    float grab = 0.f, wear = 0.f;  // s into the clip: her hand closes on the strap; it is on her
    std::string brushOf;         // the action whose tool she takes out of it,
    float brushFrom = 0.f, brushTo = 0.f; // between these seconds
    std::vector<std::pair<float, float>> fists; // when her right hand is closed
    bool hasBed = false;
    glm::vec3 bedAt { 0.f };     // where it stands while she sleeps in the bed
    float bedYawDeg = 0.f;
    std::string without, with;   // told to the model: before and after
};

// What shows while something is chopped open: models parked until needed.
struct ChoppingDef {
    std::string round, roundHalf;
    std::string coconut, coconutHalf;
    float blockTop = 0.f; // world height of the chopping block's top
};

// One way his words can come across to her (sophia_regard.hpp).
struct SophRegardKind {
    std::string id;
    std::string means;              // told to the model: when to choose it
    std::string noticed;            // told to the model: what she makes of it
    std::string tired;              // ... and once it wears on her
    // What it does to her affection, in percent: the 1st, 2nd, ... of late (the
    // last one repeats), and to the other measures, each time.
    std::vector<float> points;
    std::map<std::string, float> moves;
    std::vector<std::string> words; // read without a model: lower case, as substrings
    std::vector<std::string> ofHer; // the same, one word each, but only said of her: "you look stunning"
    bool asks = false;              // ... and only in a question
    bool sure = false;              // the words settle it, whatever the model says
    bool toHer = false;             // the model's word for it counts only where he speaks to her, or of her
    bool once = false;              // it makes up for things only once, until he hurts her again
    // From this flag on it is nothing to her any more, and `then` is told to the model.
    std::string until, then;
};
// What she measures him by, in percent (affection is always there).
struct SophMeasureDef {
    std::string id;
    float start = 0.f;
    float fadeMinutes = 0.f; // real minutes from 100 to 0 by itself (0 = it stays)
};
struct SophRegardDef {
    std::vector<SophRegardKind> kinds;
    std::vector<std::string> her; // what he calls her: "you", "your" (SophRegardKind::ofHer)
    std::vector<SophMeasureDef> measures;
    // From `coolAt` percent of this measure up she is cool towards him: short,
    // at a distance. Time alone does not take it below that. "" = never.
    std::string coolMeasure;
    float coolAt = 100.f;
    std::string coolYou;          // told to the model meanwhile
    const SophRegardKind* kind(const std::string& id) const
    {
        for (const SophRegardKind& k : kinds)
            if (!id.empty() && k.id == id)
                return &k;
        return nullptr;
    }
};

// What goes on in her (game.json sophia.heart, sophia_heart.hpp): how it is with her
// now, told to the model, and moments in which she says so by herself, each once.
struct SophHeartDef {
    struct Stage {
        SophWhen when;
        std::string you;
    };
    struct Moment {
        std::string id;           // "said:heart_<id>" holds once it was
        SophWhen when;
        std::vector<std::string> says; // lines of audio/lines.json, hers and his, one after the other
        float near = 5.f;         // m: he is with her
        float alone = 0.f;        // or she has had nothing to do for so many s (0 = only with him)
        std::string does;         // the action she takes up with it
        std::string clip;         // her motion meanwhile, standing,
        float seconds = 0.f;      // for so long,
        bool hasFace = false;     // turned to this place
        glm::vec2 face { 0.f };
    };
    std::vector<Stage> stages;    // the first that holds
    std::vector<Moment> moments;  // the first that holds and has not been
    float first = 20.f, pause = 90.f; // s before the first, and from one to the next
    // What she holds against him from the start: with this flag her cool measure
    // stands at `level`, and only what he does brings it down again. His excuse is
    // in the first talk: another one alone does not count. `amends`: flags of what
    // he does for them both that count as `amendKind` of sophia.chat.regard.
    std::string grudge;
    float grudgeLevel = 0.f;
    std::string excuseKind, amendKind;
    std::vector<std::string> amends;
    std::string refuse;           // what she says instead of "hurt" until she has forgiven him
    std::string forgiven;         // the moment (its id) in which she does
};

struct SophChatDef {
    std::string system; // persona prompt for the LIVE conversation (Gemma)
    SophRegardDef regard;
    std::vector<std::string> onlyTalk; // sentences that ask for nothing (sense.hpp)
};

// What becomes of a thing he gives her (game.json sophia.give): the first entry
// that fits the item counts; one without item, ingredient and meal fits all.
struct SophGiveDef {
    std::string item, ingredient;
    bool meal = false;
    std::string eases;              // the state of hers it stills: hungry, thirsty, cold
    bool keep = false;              // he has it still (she only borrows it)
    bool takes = false;             // a present: hers from then on, though it stills nothing
    std::string flag;               // holds from then on
    std::string action;             // the sophia.actions entry she does with it, on her feet
    std::vector<std::string> lines; // what she says, in turn
    std::string full;               // ... when she does not need it now
    std::string unready;            // ... when it cannot be had like this (raw, shut, empty)
};

// What she says about the one bottle the two of them share (game.json sophia.bottle).
struct SophBottleDef {
    std::vector<std::string> asks; // thirsty, while he has it, in turn
    std::string gives;             // when he asks her for it
    std::string filled;            // the message as she brings it to him full
};

// How she keeps up a talk (game.json sophia.talk).
struct SophTalkDef {
    float followLo = 8.f, followHi = 14.f;             // s of silence until she may add something
    float chanceAsked = 0.6f, chanceElse = 0.35f;      // that she does: after a question of hers, else
    float textWait = 4.f;                              // s a sentence waits for its voice
    float hears = 12.f;                                // m within which a talk goes on
    float restSeconds = 25.f;                          // s of silence that end it
    float feelSeconds = 40.f;                          // s over which a feeling fades from her face
    std::string chatty, quiet;                         // told to the model, in a good mood and in a low one
    std::vector<std::string> himWords;                 // one of them: the sentence is about him
};

// What she thinks about something (game.json sophia.will.tastes): told to the model
// when the talk turns to it (`about`, lower case), so that she says the same today
// and tomorrow. Only what happens changes her mind: once `until` holds, she thinks `then`.
struct SophTasteDef {
    std::string id, text;
    std::vector<std::string> about;
    std::string until, then;
};

// Asked for something while she is in want herself (`state` of sophia.body, at
// least `at` far in it), she sees to that first and then does what he asked.
struct SophFirstDef {
    std::string state;
    float at = 0.15f;
    std::vector<std::string> go, work; // what she says: he wants to go somewhere; he wants something done
};

// A quarrel lasts until they have talked it out (game.json sophia.will.quarrel).
struct SophQuarrelDef {
    std::vector<std::string> settles; // what his words must be for that (sophia.chat.regard)
    std::string made;                 // the regard kind that counts once it is over
    std::string tell;                 // told to the model when she has to say what hurt her ({what}: his words)
    std::string sore;                 // ... and until it is over
    std::vector<std::string> raises;  // what she says when she brings it up: he has not said he is sorry,
    std::vector<std::string> after;   // or he has, but it still stands between them
    float raiseMinutes = 4.f;         // of being with him before she does
};

// Her own will (game.json sophia.will; src/game/own_will.hpp).
struct SophWillDef {
    bool enabled = false;
    std::string you;                    // told to the model, always
    std::vector<SophTasteDef> tastes;
    std::vector<SophFirstDef> first;
    std::vector<std::string> stands;    // he asks again and gives no reason: she stays with it
    std::vector<std::string> yields;    // he gives her a good one
    std::vector<std::string> now;       // she has seen to herself: now for what he asked
    std::vector<std::string> reasons;   // words a reason begins with ("because"), lower case,
    std::vector<std::string> noReasons; // what follows them and is none ("i say so"),
    std::vector<std::string> urgent;    // and what is reason enough by itself ("a ship")
    std::vector<std::string> later;     // reasons of `refuse` that pass: what she said no to then
                                        // she takes up by herself another time (SophActionDef::asked)
    SophQuarrelDef quarrel;
};

// A little slip she makes now and then (game.json sophia.timing.slips.kinds).
struct SophSlipDef {
    std::string id, from, you; // `from`: the flag it begins with; `you`: told to the model
};

// The time she takes (game.json sophia.timing; src/game/timing.hpp). Spans in seconds.
struct SophTimingDef {
    bool enabled = false;
    glm::vec2 brief { 0.3f, 0.7f }, plain { 0.6f, 1.4f }, deep { 1.6f, 3.f }; // before she answers
    std::vector<std::string> deepWords;    // in what he says: she has to think about it
    glm::vec2 between { 0.15f, 0.45f };    // from one sentence to the next
    glm::vec2 hesitate { 0.9f, 1.8f };     // before something personal: a sentence about herself
    std::vector<std::string> personal;     // with one of these words, or
    std::vector<std::string> personalFeels; // said with one of these feelings
    // Side by side at the fire she sometimes says nothing for a while, and likes it so.
    float silenceChance = 0.f;
    glm::vec2 silence { 35.f, 80.f };
    std::vector<std::string> silenceNeeds;
    std::string silenceYou;                // told to the model after it
    // She breaks off in the middle of a sentence (SophReactionDef::breaks), and
    // when he walks away from her while she speaks, further than `leaves` (m).
    float leaves = 0.f;
    std::vector<std::string> left;
    float slipChance = 0.f, slipMinutes = 6.f;
    std::vector<SophSlipDef> slips;
    // How much she says without being spoken to: at most `ownMost` things in a row,
    // then one every `ownSeconds` (`ownSeated`: at the fire beside him).
    int ownMost = 3;
    float ownSeconds = 70.f, ownSeated = 35.f;
    std::string ignored;                   // told to the model when he has not taken up the last ones
};

// How a feeling sounds and shows (game.json sophia.feelings, by id). Every answer
// of hers carries one.
struct SophFeelDef {
    std::string hint;                // told to the model: when she feels so
    std::string sound;               // put before the text, for a voice that knows such sounds
    float voice = 0.55f, pace = 0.5f; // Chatterbox: exaggeration, cfg_weight
    float smile = 0.f, lids = 1.f;   // 0..1; lids 1 = open
    float sorrow = 0.f;              // 0..1: how unhappy her face is
    float headDown = 0.f;            // degrees
    float tilt = 0.f;                // degrees her head leans aside as she listens
    std::string eyes = "him";        // where she looks: him, hold (they do not leave him), down, away
    bool flirts = false;             // she may flirt while she feels so
};

// Where she looks in a talk once `flag` holds (game.json sophia.gaze, in rising
// order), and how she flirts.
struct SophGazeDef {
    std::string flag;                     // "" = from the start
    float listen = 0.85f, speak = 0.65f;  // share of the time her eyes are on him; 1 = always
    float aside = 1.f;                    // the look aside while she thinks; 0 = none
    glm::vec2 flirtEvery { 0.f };         // s from one to the next, at random between the two; 0 = never
    float smile = 0.f, lids = 1.f, tilt = 0.f, dip = 0.f; // of a flirt; tilt in degrees, dip of her eyes in rad
    float soft = 1.f;                     // size and speed of her gestures
    bool flirtHand = false;               // every other flirt is a slow hand to her hair
    float nearTo = 1.6f;                  // m she comes to him as a talk begins ("near")
};

// What her hands do in a talk (game.json sophia.gestures).
struct SophGestureDef {
    std::string id;
    std::string clip;       // whose arm tracks are laid over her pose; "" = her arm reaches there itself
    std::string when;       // explains, you, seated, listens, asked, worried, back, laughs, tender, closed
    std::string from;       // the flag from which on she does it ("" = from the start)
    float seconds = 1.6f;   // it lasts ("closed": as long as the reason for it)
    float again = 0.f;      // s before she touches herself (`self`) or him (`within`) again
    float within = 0.f;     // she touches him: he is no further away than this (m)
    bool self = false;      // she touches herself
    bool quick = false;     // at double speed
    std::vector<std::string> notOver; // the clips whose arms are not to be moved by it (hands round her knees)
};
bool sophiaGestureKnown(const std::string& when);

// What has happened, told to the model once `flag` holds.
struct SophStoryDef {
    std::string flag, text;
    // What she makes of it when she was not there, until he speaks of it (words
    // of `about`). "" = she knows it anyway.
    std::string unseen;
    std::vector<std::string> about; // lower case
    std::vector<std::string> unless; // flags that end it: she knows better by then
};

// Something that happens between them and stays with her (game.json sophia.moments):
// when `flag` is set for the first time, or on a deed of this kind (sophia.chat.regard).
struct SophMomentDef {
    std::string flag, regard;
    std::string text; // of him as He, of her as She; {what}: the thing he gave her
    std::string feel; // an id of sophia.feelings
};

// Something of her own that goes on for days (game.json sophia.projects): one step
// a day, each an action that `sets` a flag of its own; the rules are in day_plan.hpp.
struct SophProjectDef {
    std::string id, what;           // told to the model: what it is and what it is for
    std::string parts;              // what the steps are: "letters"
    std::vector<std::string> steps; // actions, in order
};

struct SophTopicDef {
    std::string id;   // an interactable id
    std::string when; // decision-model criteria text for this topic
    std::string tell; // what there is to tell (empty: the interactable's messages)
    std::vector<std::string> about; // words that show it has been talked about in the live chat
    // Not hers to tell but his: only words of his settle it, and they hold one of these
    // besides one of `about`. Lower case.
    std::vector<std::string> his;
};

struct SophAffinityDef {
    std::string flag;
    int points = 0;
};

// A moment Sophia reacts to with her own words (game.json sophia.reactions):
// `hint` is what the moment is about; `fallback` is her line when no LLM is
// available. `lines` are voice ids recorded for that fallback text (audio/
// lines.json), taken in turn and then held on the last, so a repeat beat
// (the kiss) can have a first, second and settled line. `cooldown` is seconds
// between repeats of the same reaction.
struct SophReactionDef {
    std::string id;
    std::string hint;
    std::vector<std::string> needs; // flags
    std::string fallback;           // authored line (offline / deterministic)
    std::vector<std::string> lines; // voice ids spoken with the fallback
    float cooldown = 60.f;
    std::string gesture;            // optional: nod, look_sea, look_fire, smile, ...
    bool leans = false;             // she leans on him with it (sophia.leans)
    std::string feel;               // optional: how she feels about it (sophia.feelings)
    std::string he;                 // optional: what his words count as (sophia.chat.regard)
    std::string breaks;             // optional: said at once, in the middle of what she is saying
};

// A kiss she leans in for herself once: when the moments named by `needs` hold
// (and, with `dusk`, the day has reached its stop), while the player is within
// `near` metres of her, she takes the `action` and says `message`.
struct SophTourDef {
    struct Stop {
        glm::vec3 spot { 0.f };          // where she stands (feet)
        glm::vec2 face { 0.f };          // x, z: what she looks at
        std::string line;                // said once he is there too
        float near = 4.f;                // m: how close that is
        float hold = 5.f;                // s she stays after it
        std::vector<std::string> needs, unless;
    };
    std::string id, label;               // label: what the place is called
    glm::vec3 min { 0.f }, max { 0.f };  // both of them in this box: she begins
    std::vector<std::string> needs, unless;
    std::vector<Stop> stops;
};

// On the log beside him she leans on his shoulder of her own accord, when they
// have sat there quietly for `after` seconds and `needs` hold; not again for
// `againMinutes`. (game.json sophia.leans)
struct SophLeanDef {
    bool enabled = false;
    std::vector<std::string> needs;
    float after = 12.f;
    float againMinutes = 4.f;
    std::string noticed; // what she is told has just happened
    std::string measure; // she trusts him that far ("trust:high") from `at` percent
    float at = 0.f;      // of this measure up (chat.measures)
    std::vector<std::string> lapNeeds; // with these she lies down with her head on his lap,
    float lapAfter = 20.f;             // so long (s) after she leaned on him
};

struct SophKissDef {
    bool enabled = false;
    std::string action = "kiss";    // the sophia.actions entry she takes
    std::vector<std::string> needs; // flags, like an interactable's
    bool dusk = false;              // only once the day has reached its stop
    float near = 4.f;               // metres from him
    std::string message;            // shown as she leans in
    std::string voice;              // voice id spoken as she leans in ("" = none)
};

struct RegionDef {
    std::string id;
    glm::vec3 min { 0.f }, max { 0.f };
    int lit = -1, unlit = -1;
};

// Something that happens by itself, once, when he comes into the box and the flags
// hold ("done:<id>" from then on): the lanterns on the lighthouse stair going out.
struct MomentDef {
    std::string id;
    glm::vec3 min { 0.f }, max { 0.f }; // where his feet are
    std::vector<std::string> needs, unless;
    std::vector<Effect> effects;
};

// A shape painted onto the ground at a new game (marks a buried item): an X
// with arms `half` metres long, or a disk of radius `half`.
struct MarkDef {
    enum class Shape { Cross, Disk };
    Shape shape = Shape::Cross;
    glm::vec3 center { 0.f };
    float half = 0.6f;
    float width = 0.2f; // arm width of a cross (m)
    int mat = -1;
};

// A mission in the mission book: its steps are the objectives that name it.
struct MissionDef {
    std::string id, title, text;
    std::string unlock; // flag that adds it to the book (empty: from the start)
    std::string done;   // flag that completes it (empty: when its last step is done)
};

// What can be cooked at the burning fire from the ingredients carried.
struct RecipeDef {
    std::string name;
    std::map<std::string, int> needs; // ingredient kind -> how many
    bool water = false;               // also a full bottle, emptied by the cooking
    std::vector<std::string> with;    // flags of what it is cooked in, e.g. "item:pan"; kept
    std::string missing;              // the hint at the fire when only that is not there
    bool pot = false;                 // at the pit it simmers in the pot over the flames ...
    float simmer = 20.f;              // ... for so many seconds
    std::string start, ready;         // said as it goes on, and when it is done
    std::string flag = "cooked";      // cooking it sets "done:<flag>"
    std::string leaves;               // holds while her share of it is still there
    std::string message;              // shown when it is cooked and eaten
    std::string shared;               // ... and she eats with him
    std::string voice;
};

// How the game helps him find the next step (game.json guidance), by the level
// he chose in the options (settings.hpp Guidance).
struct GuideDef {
    float stuckSeconds = 240.f; // so long at one step and the compass points the way
    float glint = 7.f;          // m: the gold mark over a thing in reach of the eye
    float glintLess = 3.f;      // ... when he wants to look for himself
};

// Rain water in an open barrel: some bottles full, then it is empty for good,
// and the well has to be dug.
struct RainDef {
    bool enabled = false;
    glm::vec3 pos { 0.f };
    float radius = 0.5f;
    int bottles = 6;                 // drawn by him or by her
    std::string mission;             // the one he follows once it is empty ("" = he keeps his)
    std::string last;                // told with the last bottle
    std::string low;                 // told while no more than two are left
    std::string empty;               // told at the empty barrel
    std::string holds, dry, well;    // told to the model: how it stands with the water
};

struct ObjectiveDef {
    std::string text;
    std::string until;          // flag that completes it
    std::string orElse;         // or this one ("or"): another way made it needless
    std::string mission = "main"; // the mission it is a step of
    bool hasMarker = false;
    glm::vec3 marker { 0.f };   // compass target
};

// The film before a new game: paths inside the scenery folder. Without the
// files the page with the player's name tells the story instead.
struct FilmDef {
    std::string pictures; // raw H.264, baseline profile ("" = no film)
    std::string sound;
    float rate = 24.f;    // pictures a second
};

struct GameData {
    std::string title = "Game";
    std::string intro;
    FilmDef film;
    glm::vec3 spawn { 0.f };
    float spawnYawDeg = 0.f;
    PlayerParams player;
    float reach = 2.8f;
    // Nothing is carried without this flag (the backpack): its item excepted.
    std::string carryNeeds, carryMissing;
    float digDiameter = 0.7f;
    float pickDiameter = 0.45f; // one blow of the pickaxe (m)
    float digRough = 0.f;       // how uneven a stroke is (planDig)
    AnimalsDef animals;
    std::string animalRefusal = "I don't do things like that.";
    std::vector<SurfaceDef> surfaces;
    std::vector<PropDef> props;
    std::vector<MachineDef> machines;
    std::vector<VariantDef> variants;
    ClockDef clock;
    StormDef storm;
    PowerDef power;
    NeedsDef needs;
    DiveDef dive;
    QuarryDef quarry;
    WellDef well;
    ChopDef chop;
    FellingDef felling;
    OuthouseDef outhouse;
    FireDef fire;
    FireDef stove; // the kitchen stove: same rules, its own logs and burn time
    std::vector<Climbable> climbables;
    SpotDef table, barrel;
    RainDef rain;
    std::vector<ItemDef> items;
    std::vector<InteractDef> interactables;
    std::vector<MomentDef> moments;
    std::vector<DoorLockDef> doorLocks; // hinged door groups that start locked
    std::vector<SophWorkDef> sophiaWork;
    std::vector<SophAffinityDef> sophiaAffinity;
    std::vector<SophReactionDef> sophiaReactions; // game.json sophia.reactions
    std::vector<SophTopicDef> sophiaTopics;
    std::vector<SophProjectDef> sophiaProjects; // game.json sophia.projects
    std::vector<SophMomentDef> sophiaMoments; // game.json sophia.moments
    std::vector<SophStoryDef> sophiaStory; // game.json sophia.story, in the order it happens
    std::vector<SophGiveDef> sophiaGive;     // game.json sophia.give
    SophBottleDef sophiaBottle;              // game.json sophia.bottle
    std::string sophiaCoolMessage;           // affinity.coolMessage: a tier is lost again
    SophTalkDef sophiaTalk;
    SophWillDef sophiaWill;                  // game.json sophia.will
    SophTimingDef sophiaTiming;              // game.json sophia.timing
    std::vector<SophGestureDef> sophiaGestures;
    std::vector<SophGazeDef> sophiaGaze; // "" first; empty = her eyes wander as they always did
    std::map<std::string, SophFeelDef> sophiaFeelings; // game.json sophia.feelings
    SophChatDef sophiaChat; // live-conversation persona (game.json sophia.chat)
    std::vector<SophActionDef> sophiaActions; // game.json sophia.actions
    std::vector<SophTourDef> sophiaTours;     // game.json sophia.tours
    SophBagDef sophiaBag;                     // game.json sophia.bag
    SophDiveDef sophiaDive;                   // game.json sophia.dive
    SophHeartDef sophiaHeart;                 // game.json sophia.heart
    SophBodyDef sophiaBody;
    SophStandsDef sophiaStands;
    SophKissDef sophiaKiss;                   // game.json sophia.kissInitiation
    SophLeanDef sophiaLeans;
    std::string sophiaBedTaken;               // game.json sophia.bedTaken: she has the bed to herself
    // A note she leaves him when a tier of the affinity is first reached
    // (game.json sophia.affinity warmMessage / closeMessage / inloveMessage).
    std::string sophiaWarmMessage, sophiaCloseMessage, sophiaLoveMessage;
    // She speaks up of her own accord every [min, max] seconds while the
    // player is within `near` metres (game.json sophia.initiative).
    float sophiaTalkMin = 60.f, sophiaTalkMax = 150.f, sophiaTalkNear = 30.f;
    // Farther off than that she calls him, by his name (game.json sophia.call).
    struct Call {
        float near = 0.f, far = 0.f;           // m between which she calls; far 0 = never
        float min = 45.f, max = 100.f;         // s between two calls
        float voiceNear = 7.f, voiceFar = 60.f; // a call carries farther than talk
        std::vector<std::string> lines;        // "{name}" stands for his name
        std::vector<std::string> unnamed;      // when he has not told it
        std::vector<std::string> needs, needsUnnamed; // ... and when she needs him
        std::vector<std::string> his;          // his recorded calls for her (V)
    } sophiaCall;
    std::string callWords(const std::string& name, unsigned pick, bool need = false) const;
    std::vector<std::string> sophiaMoods; // what may be on her mind, one per remark
    // What may be on her mind once she is warm / close / in love with him
    // (game.json sophia.initiative.tiers.<tier>.moods and its `.seated.moods`);
    // replaces the plain list while the tier holds.
    std::map<std::string, std::vector<std::string>> sophiaTierMoods;
    std::map<std::string, std::vector<std::string>> sophiaSeatedTierMoods;
    // Sitting together (at the start, at the fire) she talks more often and of
    // other things (game.json sophia.initiative.seated).
    float sophiaSeatedMin = 14.f, sophiaSeatedMax = 32.f;
    std::vector<std::string> sophiaSeatedMoods;
    ChoppingDef chopping; // game.json chopping
    // A new game begins with the player sitting beside her (game.json opening).
    bool openingSits = false;
    glm::vec2 openingSeat { 0.f }; // x, z
    float openingYawDeg = 0.f;
    float openingTalkAfter = 4.f; // seconds until the first talk begins by itself
    int sophiaWarmAt = 2, sophiaCloseAt = 5, sophiaLoveAt = 8;
    std::vector<RegionDef> regions;
    std::vector<MarkDef> marks;
    GuideDef guide;
    std::vector<ObjectiveDef> objectives;
    std::vector<MissionDef> missions;
    std::vector<RecipeDef> recipes;
    // The fewest of an ingredient that a recipe asks for (1: none does).
    int ingredientNeed(const std::string& kind) const;
    AudioDef audio;

    const ItemDef* item(const std::string& id) const;
    const ItemDef* itemForProp(const std::string& propId) const;
    const PropDef* prop(const std::string& id) const;
    const InteractDef* interactable(const std::string& id) const;
    const DoorLockDef* doorLock(const std::string& group) const;
    const RegionDef* region(const std::string& id) const;
    const SurfaceDef* surface(int mat) const;
    const MissionDef* mission(const std::string& id) const;
    // Is this voice line Sophia's? Hers are named sophia..., or are the lines
    // of her reactions.
    bool sophiaSpeaks(const std::string& voiceId) const;
    // The voice line a message stands for ("@id", or by its exact text), "" = it is only written.
    std::string lineOf(const std::string& message) const;
    // A message in words: those of its line for "@id".
    std::string words(const std::string& message) const;
};

bool parseGameData(const std::string& text, GameData& out, std::string& err);
bool loadGameData(const std::string& path, GameData& out, std::string& err);

} // namespace vf::game
