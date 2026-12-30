#pragma once
// The diving course: when she asks for it (game.json sophia.dive.wish), and how a
// lesson goes (sophia.dive.lessons). Plain rules, without the game.
#include "game/dive_signs.hpp"
#include "game/game_data.hpp"
#include "game/game_state.hpp"

namespace vf::game {

enum class DiveWish { None, Asks, AsksAgain };
struct WishScene {
    float hour = 0.f, trust = 0.f; // of the day; how far she trusts him (0..100)
    bool cool = false;             // she is angry with him
    bool onBeach = false, heIsNear = false;
};
DiveWish diveWish(const GameData& data, const GameState& state, const WishScene& s);
void diveAsked(GameState& state);         // she has: it counts, and the night is noted
bool lessonToday(const GameState& state); // one has been today

// The lesson that is next, if he has agreed to teach her and none has been today.
const DiveLessonDef* lessonNext(const GameData& data, const GameState& state);
int lessonsDone(const GameData& data, const GameState& state);
void lessonFinished(GameState& state, const DiveLessonDef& def);

enum class LessonBeat {
    Way,      // to where both can stand
    Fear,     // she tells him what she is afraid of
    Breathe,  // with the swell
    HeFirst,  // he goes under, she after him
    Splutter, // and is up again at once
    OnceMore, // longer
    Signs,    // the three of them, above water
    Round,    // under water together
    Proud,
    Done,
};
struct Lesson {
    LessonBeat beat = LessonBeat::Way;
    float t = 0.f;                     // s in this beat
    float inTime = 0.f;                // s he has breathed with the swell
    float together = 0.f, alone = 0.f; // s under water side by side; s he has been away
    int copied = 0;                    // signs she has shown after him
    int said = 0;                      // how much of this beat has been spoken
    float quiet = 0.f;                 // s since the last word
    float under = 0.f;                 // s she has been under in this beat
    float since = 0.f;                 // s since the last sign
    bool brokenOff = false;            // he did not come back
};
struct LessonScene {
    bool bothThere = false;   // within 1.5 m of the beat's place
    bool talking = false;     // someone still speaks
    bool heBreathesIn = false; // his key
    float swell = 0.f;         // -1..1: above 0 it lifts them, below it sets them down
    bool heIsUnder = false, sheIsUnder = false, heShowsSign = false;
    bool heIsAshore = false;
    float apart = 0.f; // m
};
struct LessonTurn {
    std::vector<std::string> says; // lines to speak now
    bool sheDucks = false;         // she is to be under
    bool sheComesUp = false;       // she is to be up, at once
    DiveSign sign = DiveSign::None; // she shows this one now
    std::string flag;              // the lesson is done
};
inline constexpr float kSwellPeriod = 8.f; // s

LessonTurn lessonStep(const DiveLessonDef& def, Lesson& lesson, const LessonScene& s, float dt);
const char* lessonName(LessonBeat beat);                              // as in `says` and `hints`
bool lessonTakesSign(const DiveLessonDef& def, const Lesson& lesson); // is `E` his next sign?

} // namespace vf::game
