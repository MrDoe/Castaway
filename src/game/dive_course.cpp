#include "game/dive_course.hpp"

#include "game/sophia_heart.hpp"

#include <algorithm>
#include <array>

namespace vf::game {

namespace {

constexpr float kPause = 0.6f;            // s of quiet after a word, before anything goes on
constexpr float kLeft = 8.f;              // m off: he has left her
constexpr float kComesBack = 60.f;        // s the lesson waits for him
constexpr float kBreathes = 16.f;         // s with the swell,
constexpr float kBreathesAnyway = 40.f;   // and s after which she has had enough of it
constexpr float kSplutters = 0.6f;        // s she stays under the first time,
constexpr float kRecovers = 5.f;          // s until she tries again,
constexpr float kStays = 5.f;             // and s under then
constexpr float kShowsHerself = 10.f;     // s without a sign of his
constexpr float kTogether = 2.5f;         // m

} // namespace

DiveWish diveWish(const GameData& data, const GameState& state, const WishScene& s)
{
    const SophDiveDef& def = data.sophiaDive;
    if (!def.enabled || state.has("dive:course") || s.cool || !s.onBeach || !s.heIsNear || s.trust < def.trust ||
        !sophiaWhen(def.wish, state, s.hour, s.cool))
        return DiveWish::None;
    if (state.dive.asked == 0)
        return DiveWish::Asks;
    return state.nights - state.dive.askedNight >= def.again ? DiveWish::AsksAgain : DiveWish::None;
}

void diveAsked(GameState& state)
{
    ++state.dive.asked;
    state.dive.askedNight = state.nights;
    state.flags.insert("dive:asked");
}

bool lessonToday(const GameState& state) { return state.dive.lessonNight == state.nights; }

const DiveLessonDef* lessonNext(const GameData& data, const GameState& state)
{
    if (!data.sophiaDive.enabled || !state.has("dive:course") || lessonToday(state))
        return nullptr;
    for (const DiveLessonDef& def : data.sophiaDive.lessons)
        if (!state.has(def.flag))
            return &def;
    return nullptr;
}

int lessonsDone(const GameData& data, const GameState& state)
{
    int n = 0;
    for (const DiveLessonDef& def : data.sophiaDive.lessons)
        n += state.has(def.flag);
    return n;
}

void lessonFinished(GameState& state, const DiveLessonDef& def)
{
    state.flags.insert(def.flag);
    state.dive.lessonNight = state.nights;
}

const char* lessonName(LessonBeat beat)
{
    switch (beat) {
    case LessonBeat::Way: return "way";
    case LessonBeat::Fear: return "fear";
    case LessonBeat::Breathe: return "breathe";
    case LessonBeat::HeFirst: return "first";
    case LessonBeat::Splutter: return "splutter";
    case LessonBeat::OnceMore: return "once_more";
    case LessonBeat::Signs: return "signs";
    case LessonBeat::Round: return "round";
    case LessonBeat::Proud: return "proud";
    case LessonBeat::Done: return "done";
    }
    return "";
}

bool lessonTakesSign(const DiveLessonDef& def, const Lesson& lesson)
{
    return lesson.beat == LessonBeat::Signs && lesson.said == 1 && lesson.quiet >= kPause &&
           lesson.copied < int(def.signs.size()) && (lesson.copied == 0 || lesson.since >= kSignShown);
}

LessonTurn lessonStep(const DiveLessonDef& def, Lesson& l, const LessonScene& s, float dt)
{
    LessonTurn turn;
    if (l.beat == LessonBeat::Done || l.brokenOff)
        return turn;
    if (s.heIsAshore || s.apart > kLeft) { // the lesson waits for him, and she not under water
        l.alone += dt;
        l.brokenOff = l.alone >= kComesBack;
        turn.sheComesUp = true;
        return turn;
    }
    l.alone = 0.f;
    l.t += dt;
    l.since += dt;
    l.quiet = s.talking ? 0.f : l.quiet + dt;
    l.under += s.sheIsUnder ? dt : 0.f;

    const auto next = [&](LessonBeat beat) {
        const float quiet = l.quiet, together = l.together;
        l = {};
        l.beat = beat;
        l.quiet = quiet;
        l.together = together;
    };
    // part `part` of the beat's words; true once they are spoken. Under water nobody speaks.
    const auto spoken = [&](int part, const char* key) {
        if (l.said > part)
            return l.said > part + 1 || l.quiet >= kPause;
        if (l.said < part || s.heIsUnder || s.sheIsUnder || s.talking)
            return false;
        if (const auto it = def.says.find(key); it != def.says.end())
            turn.says = it->second;
        ++l.said;
        l.quiet = 0.f;
        return false;
    };
    const char* const name = lessonName(l.beat);

    switch (l.beat) {
    case LessonBeat::Way:
        if (s.bothThere && !s.talking)
            next(LessonBeat::Fear);
        break;
    case LessonBeat::Fear:
        if (spoken(0, name))
            next(LessonBeat::Breathe);
        break;
    case LessonBeat::Breathe:
        if (!spoken(0, name)) {
            l.t = 0.f;
            break;
        }
        if (s.heBreathesIn) // (half of each swell is the breath out)
            l.inTime = std::max(0.f, l.inTime + (s.swell > 0.f ? 2.f : -2.f) * dt);
        if (l.inTime >= kBreathes || l.t >= kBreathesAnyway)
            next(LessonBeat::HeFirst);
        break;
    case LessonBeat::HeFirst:
        if (l.said == 0 && s.bothThere)
            spoken(0, name);
        else if (l.said > 0 && s.heIsUnder) // (whatever is still being said)
            next(LessonBeat::Splutter);
        break;
    case LessonBeat::Splutter:
        turn.sheDucks = l.under < kSplutters && l.said == 0 && l.t < 3.f;
        turn.sheComesUp = !turn.sheDucks;
        if (!turn.sheDucks && spoken(0, name) && l.t >= kRecovers)
            next(LessonBeat::OnceMore);
        break;
    case LessonBeat::OnceMore:
        if (!spoken(0, name))
            break;
        turn.sheDucks = l.under < kStays;
        turn.sheComesUp = !turn.sheDucks;
        if (!turn.sheDucks && !s.sheIsUnder)
            next(LessonBeat::Signs);
        break;
    case LessonBeat::Signs: {
        if (!spoken(0, name)) {
            l.since = 0.f;
            break;
        }
        const int all = std::min(int(def.signs.size()), 3);
        if (l.copied < all) {
            if ((s.heShowsSign && lessonTakesSign(def, l)) || l.since >= kShowsHerself) {
                turn.sign = std::array { DiveSign::Ok, DiveSign::Up, DiveSign::Look }[size_t(l.copied)];
                ++l.copied;
                l.since = 0.f;
            }
        } else if (l.since >= kSignShown && spoken(1, "signs_done"))
            next(LessonBeat::Round);
        break;
    }
    case LessonBeat::Round:
        turn.sheDucks = s.heIsUnder;
        if (s.heIsUnder && s.sheIsUnder && s.apart <= kTogether)
            l.together += dt;
        if (l.together >= def.holds)
            next(LessonBeat::Proud);
        break;
    case LessonBeat::Proud:
        turn.sheComesUp = true;
        if (spoken(0, name)) {
            next(LessonBeat::Done);
            turn.flag = def.flag;
        }
        break;
    case LessonBeat::Done:
        break;
    }
    return turn;
}

} // namespace vf::game
