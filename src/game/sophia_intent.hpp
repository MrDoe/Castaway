#pragma once
// What Sophia says and what she then does: the pure half of her mind (no
// device, no network), so it is tested on strings.
#include "game/game_data.hpp"
#include "game/game_state.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace vf::game {

struct SophReply {
    std::string say;            // the spoken sentence ("" = stays quiet)
    std::string action = "none"; // one of the known ids, else "none"
    std::string feel = "calm";   // how she feels as she says it, one of the known ones
    std::string he;              // how his words came across (sophia.chat.regard), "" = not said
};

// The string value of "key" in an object of which perhaps only the beginning is
// there: Open = its end is still missing, `out` holds what has come so far.
enum class FieldRead { None, Open, Closed };
FieldRead readField(std::string_view obj, const char* key, std::string& out);

// action, feel and he of such an object (`say` stays empty); what is missing,
// unfinished or unknown keeps its default.
SophReply readSophiaFields(std::string_view obj, const std::vector<std::string>& known,
                           const std::vector<std::string>& feelings);

// Read a model's answer: the first {...} object holding "say"/"action" (code
// fences and chatter around it are ignored). Text without such an object is
// all speech. An action outside `known` counts as "none", a feeling outside
// `feelings` as "calm".
SophReply parseSophiaReply(const std::string& text, const std::vector<std::string>& known,
                           const std::vector<std::string>& feelings = {});

// The plain reading of a request, for when the model is away or names no
// action: the first of `words` (action id, phrases) with a phrase in `text`.
struct SophPhrase {
    std::string action;
    std::vector<std::string> phrases; // lower case, matched as substrings
};
std::string sophiaActionFromRequest(const std::string& text,
                                    const std::vector<SophPhrase>& words);

// What he types in the live chat: words, and between asterisks what he does
// instead of saying it ("Come here. *Kiss her*").
struct ChatWords {
    std::string said, done;
};
ChatWords splitChatWords(const std::string& text);

// Live-state gates for errands (`condition` in game.json): what she should
// offer right now. Unknown names fail game data load; here they are false.
bool sophiaConditionKnown(const std::string& condition);
bool sophiaActionAvailable(const SophActionDef& action, const GameData& data,
                           const GameState& state);

// A moment she witnessed, for her episodic memory (recent, ring-buffered).
struct SophEpisode {
    std::string text;
    float age = 0.f; // seconds since it happened
};

// The recent moments, newest first, as one bounded note for a prompt.
std::string episodeDigest(const std::vector<SophEpisode>& episodes,
                          size_t charCap = 260);

// True when `hour` (0..24) lies in one of the action's clock windows; a
// window with hi < lo wraps past midnight, and lo == hi is rejected as empty
// at game data load. An empty list is "anytime".
bool inHoursWindow(const std::vector<std::pair<float, float>>& hours, float hour);

// What she could take up of her own accord, best first: only actions with a
// spot that pass `sophiaActionAvailable` are scored. Urgency comes from the
// live need the action answers (scaled by `drive`), plus a schedule bonus
// inside `hours`, an idle pull for `idleOk` places, minus the walk.
struct SophNeedInput {
    float warmth = 1.f, tired = 0.f, fed = 1.f, water = 1.f; // her own needs
    float thirst = 1.f, hunger = 1.f;           // his, banded 0..1 (1 = fine)
    float spirit = 1.f;                         // hers: 0 = despair
    float fireLeftFrac = -1.f; // remaining/burnMinutes; < 0 = the fire is out
    float woodFrac = 1.f;      // wood / chop.need, clamped to 0..1
    bool night = false;
    float clockHour = 12.f;    // hours 0..24
    glm::vec2 her { 0.f };     // where she stands now
    float idleSeconds = 0.f;   // how long she has had nothing to do
    bool cool = false;         // he hurt her and has not made up for it
    bool willing = false;      // he asks her and she is in love with him: only a hurt holds her back
    std::vector<std::string> notYet; // done lately: she leaves these for now
};

// What is round her, for her body (advanceSophiaBody).
struct SophAround {
    bool fire = false;   // warm by a burning fire
    bool night = false;
    bool wet = false;    // her hair is
    bool seated = false; // sitting: she rests
    bool alone = false;  // he is nowhere near
    float effort = 1.f;  // 1 walking, less standing about (work: SophActionDef::tires)
};
// Her needs move on by dt seconds: warmth settles where the day, the night, the
// fire and wet hair put it; the others run down, and tiredness goes in a seat.
void advanceSophiaBody(SophiaBody& her, const SophBodyDef& def, const SophAround& at, float dt);
// How tired she feels at this hour: what she has done, and the time of day on top.
float sophiaTired(const SophBodyDef& def, const SophiaBody& her, float hour);
// Hours of sleep; true when she is still tired after them and would lie in.
bool sophiaSleeps(SophiaBody& her, const SophBodyDef& def, float hours);
// How far she is into one of her states (cold, tired, hungry, thirsty, desperate): 0 = not
// in it, 1 = as bad as it gets. States the game data leaves out never hold.
float sophiaState(const SophBodyDef& def, const SophNeedInput& in, const std::string& state);
// The state she most wants to do something about; "" when she is well.
std::string sophiaWorst(const SophBodyDef& def, const SophNeedInput& in);
// Of the actions that still this state now, the one nearest to her; nullptr: none.
const SophActionDef* sophiaEase(const GameData& data, const GameState& state,
                                const SophNeedInput& in, const std::string& need);

// Thirsty, with one bottle for the two of them: she drinks what is in the bottle she has
// (Bottle), goes to the water and fills it there, or has it out of her hands (Barrel), asks
// him for the bottle he has (Asks), waits for his answer (Waits), or cannot help it (Nothing).
enum class Thirst { Nothing, Bottle, Barrel, Asks, Waits };
constexpr float kAskPatience = 40.f; // s she waits for his answer,
constexpr float kAskAgain = 180.f;   // and until she asks him once more
Thirst sophiaThirst(const GameData& data, const GameState& state, float askedAgo);
// She has the bottle and it is empty: she goes and fills it (the barrel's last she leaves to him).
bool sophiaFillsBottle(const GameData& data, const GameState& state);
// She has laid one load of stones (`action.trips`): marks it. True while more are to be fetched.
bool sophiaLaidStones(const SophActionDef& action, GameState& state);
// The action draws water and wants the bottle for it: the well is too deep for a hand.
bool sophiaNeedsBottle(const SophActionDef& action, const GameData& data, const GameState& state);

// Why she would rather not do this now, as a key of the action's `refuse`; ""
// when she is willing (an action without `refuse` she always does).
std::string sophiaUnwilling(const SophActionDef& action, const SophNeedInput& in);

// What she says when one of its needs is missing and she takes nothing up
// `instead`; "" when none is, or she has no word for it.
// (with the `data`, also for want of its condition: no milk, food enough)
std::string sophiaNotYet(const SophActionDef& action, const GameState& state, const GameData* data = nullptr);
bool aboutFire(const GameData& data, const std::string& words); // (FireDef::about)
// Can he talk her out of this reason to refuse, as things stand? `good`: with a good
// reason he can, however well she likes him (givesReason).
bool sophiaPersuadable(const SophActionDef& action, const GameState& state, const std::string& reason, bool good = false);

std::vector<std::pair<std::string, float>>
scoreSophiaActions(const GameData& data, const GameState& state, const SophNeedInput& in);

// Compass word for the direction from `from` to `to` (+x east, +z south),
// eight 45-degree sectors; "right beside" under half a metre.
std::string sophiaCompass(const glm::vec2& from, const glm::vec2& to);

// Her location sense: the nearest labelled place order to `her` (goto actions
// with a `label` in game.json). Returns the label and sets `dist` in metres;
// "" when no labelled place exists.
std::string sophiaNearestPlace(const GameData& data, const glm::vec2& her, float& dist);

} // namespace vf::game
