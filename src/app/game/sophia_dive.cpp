// Sophia dives with him (game.json sophia.actions, an action with `dive`): from its
// spot she wades in beside him, swims where it is deep enough and goes under when he
// does. Where she swims is game/dive_along.hpp's; here are her body, her motions
// (tools/sophia_swim/dive.py) and the way back to her clothes, which is the swim's.
#include "app/app.hpp"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <istream>
#include <string>
#include <utility>

#include "game/dive_course.hpp"
#include "game/sophia_regard.hpp"
#include "voxel/micro_clip.hpp"

namespace vf {
namespace app {

namespace {

using Behaviour = vf::voxel::MicroBehaviour;
using Stage = SophiaMind::DiveStage;

constexpr float kFloats = 1.0f;   // m of water in which she lets go of the bottom
constexpr float kStands = 1.35f;  // and in which she still stands, when he does not swim on
constexpr float kWaitsIn = 0.35f; // m of water she waits for him in,
constexpr float kWaitsFor = 60.f; // so long (s)
constexpr float kBlend = 0.4f;    // s from one motion to the next
constexpr float kLean = 24.f;     // degrees her head end is raised, swimming (tools/sophia_swim LEAN)
constexpr float kEyesUp = 0.13f;  // m her eyes are above the water then
constexpr float kFirstSign = 4.f, kNextSign = 20.f; // s both are under until she asks; and until she asks again
constexpr float kAskAside = 1.0f, kAskAhead = 1.9f, kAskPace = 2.8f; // m from him, to ask; m/s there, past him as he swims
constexpr float kTellsUp = 0.12f;       // of her air left over what sends her up, when she shows it
constexpr float kNearer = 1.0f;         // m from him, when he has not answered
constexpr float kAsksNear = 6.f, kAsksOnBeach = 15.f, kAsksAfter = 3.f; // m to him, m to the spot, s of quiet: her course
constexpr float kThere = 1.5f, kOpposite = 1.3f; // m from the lesson's place, both; and from him, if he stands on it
constexpr float kLessonPace = 1.2f, kRoundPace = 0.9f, kKeepsNear = 2.2f; // m/s; m to him before she swims on
constexpr float kDucks = 0.5f;          // how far she bends over to go under on the spot
constexpr float kShaken = 4.f;          // s until she has the salt out of her eyes
constexpr float kReads = 5.f;           // s for a line without a voice
constexpr float kSwellLifts = 0.05f;    // m
constexpr float kChills = 0.3f / 180.f; // warmth she loses each second

float eased(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

void towards(float& v, float to, float step) { v += std::clamp(to - v, -step, step); }

} // namespace

bool App::sophiaDiving() const
{
    return m_game.active && (m_game.mind.diveStage != Stage::Off || !m_game.mind.heldDive.clip.empty());
}

bool App::sophiaInWater() const { return sophiaSwimming() || sophiaDiving(); }

bool App::gameHeadUnder() const
{
    const GameRuntime& g = m_game;
    const float water = g.data.player.waterLevel;
    return (g.player.inWater && g.player.eyePos(g.data.player).y < water - 0.08f) ||
           (g.mind.diveStage == Stage::Dives && g.mind.buddy.pos.y < water - vf::game::kDiveSurface - 0.12f);
}

// The middle of her body at `middle`. `lie`: 0 upright, 1 stretched out along her
// way, which goes up by `pitch`.
void App::sophiaDivePlace(Behaviour& b, glm::vec3 middle, float yaw, float pitch, float lie)
{
    const glm::vec3 side = glm::normalize(glm::cross(glm::normalize(b.rig.up), glm::normalize(b.rig.forward)));
    const glm::mat3 turn(glm::vec3(std::cos(yaw), 0.f, -std::sin(yaw)), glm::vec3(0.f, 1.f, 0.f),
                         glm::vec3(std::sin(yaw), 0.f, std::cos(yaw)));
    lie = std::clamp(lie, 0.f, 1.f);
    b.heading = yaw;
    b.bodyRot = glm::mat3(1.f);
    b.rot = turn * glm::mat3_cast(glm::angleAxis((glm::half_pi<float>() - pitch) * lie, side));
    b.offset += middle - b.toWorld(b.rig.center);
}

void App::sophiaDiveStart(const vf::game::SophActionDef& action, glm::vec2 here)
{
    SophiaMind& m = m_game.mind;
    m.swim = action.id;
    m.swimDipped = false;
    m.diveStage = Stage::Wades;
    m.buddy = {};
    m.buddy.pos = { here.x, 0.f, here.y };
    m.diveFrom = here;
    m.diveFloats = m.diveLie = m.diveUp = m.diveWaits = 0.f;
    m.diveMoves = m.diveUnder = m.divePull = false;
    m.signs = {};
    m.signShown = vf::game::DiveSign::None;
    m.signHand = m.signTurn = m.signBoth = 0.f;
    m.signSince = kNextSign;
    m.signAnswer = false;
    const vf::game::DiveLessonDef* lesson = vf::game::lessonNext(m_game.data, m_game.state);
    m.lessonId = lesson ? lesson->id : "";
    m.lesson = {};
    m.lessonTurn = {};
    m.lessonPoint = 0;
    m.lessonSign = m.lessonDown = false;
    m.lessonReads = 0.f;
    m.lessonClock = m.lessonShowsFor = m.lessonShaken = 0.f;
    if (lesson)
        spdlog::info("game: diving lesson '{}' begins", m.lessonId);
    spdlog::info("game: sophia goes diving with him");
}

// Before the behaviour's own step: where to, and which motion.
void App::sophiaDiveSteer(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    using Command = Behaviour::Command;
    const auto motion = [&](const char* name) {
        const vf::voxel::MicroClip* c = nullptr;
        if (i < m_microClips.size())
            for (const auto& k : m_microClips[i])
                if (k->name == name)
                    c = k.get();
        if ((b.clipActive ? b.clip : nullptr) != c)
            b.changeClip(c, kBlend);
        b.clipSpeed = 1.f;
    };
    m.navDriving = m.navWantWalk = m.navOnRoute = true; // (no second opinion on the way)
    b.escapeValid = false;
    if (!m.heldDive.clip.empty()) {
        g.state.flags.erase("sophia:dry"); // (her hair is wet under water)
        b.followGround = false;
        b.hasHeadingTarget = false;
        b.command = Command::Stop;
        motion(m.heldDive.clip.c_str());
        return;
    }

    vf::game::DiveBuddy& her = m.buddy;
    const float water = g.data.player.waterLevel;
    const auto depthAt = [&](glm::vec2 p) {
        const float ground = terrainTopAt(p.x, p.y);
        return ground > -1e8f ? water - ground : 0.f;
    };
    const glm::vec2 here(her.pos.x, her.pos.z), him(g.player.pos.x, g.player.pos.z);
    const bool himIn = g.player.inWater || depthAt(him) > 0.3f;
    const vf::game::SophNeedInput needs = sophiaNeeds();
    const bool mustGo = m.order != m.swim || needs.night || g.state.isDusk(g.data.clock) || needs.warmth < 0.15f ||
                        needs.tired > 0.9f || needs.cool;
    const vf::voxel::SolidTest solid = sophiaSolid(m_sophiaMicro, false, false);
    const vf::game::DiveLessonDef* lesson = sophiaLesson();

    if (m.diveStage == Stage::Dives) {
        vf::game::DiveScene s;
        s.him = g.player.pos + glm::vec3(0.f, 0.9f, 0.f);
        s.himVel = g.player.vel;
        s.himYaw = std::atan2(std::cos(m_camera.yaw), std::sin(m_camera.yaw));
        s.himInWater = himIn;
        s.mustGo = mustGo || m.lesson.brokenOff;
        s.water = water;
        s.solid = solid;
        sophiaSignTick(dt);
        s.comesUp = m.signs.goesUp;
        vf::game::SophDiveDef def = g.data.sophiaDive;
        if (m.signs.nearer)
            def.side = std::min(def.side, kNearer);
        if (m.signs.open() || m.signs.shows == vf::game::DiveSign::Up || sophiaWantsToAsk()) { // to where he sees her hand
            def.side = std::min(def.side, kAskAside);
            def.behind = -kAskAhead;
            def.pace = std::max(def.pace, kAskPace);
        }
        if (lesson && !s.mustGo) {
            sophiaLessonTick(*lesson, himIn, dt);
            s.mustGo = m.lesson.brokenOff;
            if (sophiaLesson()) {
                s.place = sophiaLessonPlace(*lesson);
                def.pace = m.lesson.beat == vf::game::LessonBeat::Round ? kRoundPace : kLessonPace;
            }
        }
        const vf::game::DivePhase was = her.phase;
        vf::game::diveStep(def, her, s, vf::game::diveAirSeconds(g.data.sophiaDive, vf::game::lessonsDone(g.data, g.state)), dt);
        if (her.phase != was)
            spdlog::info("game: sophia under water: phase {}, air {:.2f}", int(her.phase), her.air);
        g.state.her.warmth = std::max(0.f, g.state.her.warmth - kChills * dt);

        const float pace = glm::length(her.vel);
        m.diveMoves = pace > (m.diveMoves ? 0.2f : 0.35f);
        const bool up = her.pos.y > water - vf::game::kDiveSurface - 0.12f;
        const bool stands = up && !m.diveMoves && depthAt({ her.pos.x, her.pos.z }) < kStands;
        towards(m.diveFloats, stands ? 0.f : 1.f, dt / 1.2f);
        towards(m.diveUp, up ? 1.f : 0.f, dt / 0.7f);
        // (upright her head is hardly under where it is shallow: she bends forward into it)
        const bool ducks = m.lessonTurn.sheDucks && !m.lessonId.empty() && !m.diveMoves;
        towards(m.diveLie, m.diveMoves ? 1.f : ducks ? kDucks : 0.f, dt / (ducks ? 0.5f : 0.9f));
        motion(stands ? "" : !m.diveMoves ? "hover" : up ? "swim" : "dive");
        if (m.diveMoves && !up)
            b.clipSpeed = std::clamp(pace / 1.2f, 0.7f, 1.4f);
        if (m.diveMoves && up && b.clip) { // a stroke is heard
            const float phase = std::fmod(b.clipTime, b.clip->length) / b.clip->length;
            const bool pull = phase > 0.35f && phase < 0.8f;
            if (pull && !m.divePull)
                g.audio.mixer()->playAt("swim", { glm::vec3(her.pos.x, water, her.pos.z), 2.f, 24.f }, 0.6f);
            m.divePull = pull;
        }
        b.command = Command::Stop;
        b.followGround = m.diveFloats <= 0.f;
        b.hasHeadingTarget = false;
        b.heading = her.yaw;
        if (her.phase == vf::game::DivePhase::Ashore)
            m.diveStage = Stage::Back;
        return;
    }

    // On her feet, in and out.
    if (m.diveStage == Stage::Wades && (mustGo || m.diveWaits > kWaitsFor))
        m.diveStage = Stage::Back;
    glm::vec2 goal = here;
    if (m.diveStage == Stage::Back)
        goal = m.diveFrom;
    else if (himIn) { // at his side, the one she is on
        const glm::vec2 out = him - m.diveFrom;
        glm::vec2 side = glm::length(out) > 0.5f ? glm::normalize(glm::vec2(-out.y, out.x)) : glm::vec2(1.f, 0.f);
        if (glm::dot(here - him, side) < 0.f)
            side = -side;
        goal = lesson ? lesson->stand : him + side * g.data.sophiaDive.side;
    } else if (depthAt(here) < kWaitsIn)
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.id == m.swim)
                goal = here + glm::normalize(a.face - a.spot + glm::vec2(1e-4f)) * 1.f;
    const float depth = depthAt(here);
    const glm::vec2 to = goal - here;
    const float left = glm::length(to);
    m.diveWaits = m.diveStage == Stage::Wades && left < 0.3f ? m.diveWaits + dt : 0.f;
    // the deeper, the slower
    const float want = left < 0.25f ? 0.f : glm::mix(1.25f, 0.5f, eased(depth / 0.9f));
    b.speed += std::clamp(want - b.speed, -1.5f * dt, 1.5f * dt);
    if (want <= 0.f)
        b.speed = 0.f;
    b.stride = std::clamp(b.speed / 0.9f, 0.6f, 1.6f);
    const auto stands = [&](glm::vec2 p) {
        const float y = water - depthAt(p);
        for (const float h : { 0.6f, 1.2f })
            for (const glm::vec2 o : { glm::vec2(0.25f, 0.f), glm::vec2(-0.25f, 0.f), glm::vec2(0.f, 0.25f), glm::vec2(0.f, -0.25f) })
                if (solid({ p.x + o.x, y + h, p.y + o.y }))
                    return false;
        return true;
    };
    if (left > 1e-3f) {
        const glm::vec2 step = to / left * std::min(left, b.speed * dt);
        for (const glm::vec2 d : { step, glm::vec2(step.x, 0.f), glm::vec2(0.f, step.y) })
            if (stands(here + d) || !stands(here)) {
                her.pos.x += d.x, her.pos.z += d.y;
                break;
            }
    }
    const glm::vec2 look = want > 0.f ? to : him - here;
    if (glm::length(look) > 1e-3f)
        b.heading += std::remainder(std::atan2(look.x, look.y) - b.heading, 6.2831853f) * std::min(1.f, 2.5f * dt);
    b.hasHeadingTarget = false;
    b.command = want > 0.f ? Command::Walk : Command::Stop;
    towards(m.diveFloats, 0.f, dt / 1.2f);
    towards(m.diveLie, 0.f, dt / 1.2f);
    b.followGround = m.diveFloats <= 0.f;
    her.yaw = b.heading;
    her.pos.y = water - vf::game::kDiveSurface;
    motion("");

    if (m.diveStage == Stage::Wades && (depth > kFloats || (lesson && himIn && left < 0.3f))) {
        vf::game::diveBegin(her, her.pos, b.heading);
        m.diveStage = Stage::Dives;
        m.diveUp = 1.f;
        if (!m.swimDipped) {
            m.swimDipped = true;
            for (const vf::game::SophActionDef& a : g.data.sophiaActions)
                if (a.id == m.swim)
                    m.dryIn = 60.f * a.dryMinutes;
        }
        return;
    }
    if (m.diveStage == Stage::Back && left < 0.3f && m.diveFloats <= 0.f)
        sophiaAshore(b);
}

// The lesson she is at, if any.
const vf::game::DiveLessonDef* App::sophiaLesson() const
{
    const SophiaMind& m = m_game.mind;
    if (!m_game.active || m.lessonId.empty() || (m.diveStage != Stage::Wades && m.diveStage != Stage::Dives))
        return nullptr;
    for (const vf::game::DiveLessonDef& def : m_game.data.sophiaDive.lessons)
        if (def.id == m.lessonId)
            return &def;
    return nullptr;
}

void App::sophiaLessonTick(const vf::game::DiveLessonDef& def, bool himIn, float dt)
{
    using vf::game::LessonBeat;
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const glm::vec2 him(g.player.pos.x, g.player.pos.z), her(m.buddy.pos.x, m.buddy.pos.z);
    const glm::vec2 at = m.lesson.beat <= LessonBeat::Breathe ? def.stand : def.duck;
    m.lessonClock += dt;
    m.lessonShaken = std::max(0.f, m.lessonShaken - dt);
    m.lessonShowsFor = std::max(0.f, m.lessonShowsFor - dt);
    vf::game::LessonScene s;
    s.bothThere = glm::distance(him, at) < kThere && glm::distance(her, at) < kThere;
    s.talking = !g.audio.mixer()->speaking().empty() || g.herTurn() || g.chatting || g.talkLine || m.lessonReads > 0.f;
    s.heBreathesIn = g.prevUse;
    s.swell = sophiaLessonSwell();
    s.heIsUnder = g.player.inWater && g.player.eyePos(g.data.player).y < g.data.player.waterLevel - 0.08f;
    s.sheIsUnder = m.diveUnder;
    s.heShowsSign = std::exchange(m.lessonSign, false);
    s.heIsAshore = !himIn;
    s.apart = glm::distance(him, her);
    m.lessonReads = std::max(0.f, m.lessonReads - dt);
    const LessonBeat was = m.lesson.beat;
    m.lessonTurn = vf::game::lessonStep(def, m.lesson, s, dt);
    for (const std::string& line : m.lessonTurn.says) {
        sophiaSaysLine(line);
        if (!g.data.audio.voices.count(line)) // (not recorded yet: time to read it)
            m.lessonReads += kReads;
    }
    if (m.lessonTurn.sign != vf::game::DiveSign::None) {
        m.lessonShows = m.lessonTurn.sign;
        m.lessonShowsFor = vf::game::kSignShown - 0.4f;
    }
    if (m.lesson.beat != was) {
        spdlog::info("game: diving lesson: {}", vf::game::lessonName(m.lesson.beat));
        m.lessonPoint = 0;
    }
    if (m.lesson.beat == LessonBeat::Splutter && m.lessonDown && !m.diveUnder) // up again, with salt in her eyes
        m.lessonShaken = kShaken;
    m.lessonDown = m.diveUnder;
    if (m.lesson.brokenOff)
        spdlog::info("game: diving lesson broken off, he is away");
    if (m.lessonTurn.flag.empty())
        return;
    vf::game::lessonFinished(g.state, def);
    m.lessonId.clear();
    m.lessonTurn = {};
    m.signSince = 0.f;
    gameSave();
}

// Where the lesson has her now.
glm::vec3 App::sophiaLessonPlace(const vf::game::DiveLessonDef& def)
{
    using vf::game::LessonBeat;
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::DiveBuddy& her = m.buddy;
    const float water = g.data.player.waterLevel;
    const glm::vec2 him(g.player.pos.x, g.player.pos.z), here(her.pos.x, her.pos.z);
    glm::vec2 at = m.lesson.beat <= LessonBeat::Breathe ? def.stand : def.duck;
    if (m.lesson.beat == LessonBeat::Proud)
        at = here;
    if (m.lesson.beat == LessonBeat::Round) {
        at = here;
        if (m.lessonTurn.sheDucks) { // round and round, and she does not leave him behind
            if (glm::distance(here, def.round[m.lessonPoint]) < 0.5f)
                m.lessonPoint = (m.lessonPoint + 1) % def.round.size();
            if (glm::distance(here, him) < kKeepsNear)
                at = def.round[m.lessonPoint];
        }
    } else if (const glm::vec2 off = at - him; glm::length(off) < kOpposite) { // he is there already: opposite him
        const glm::vec2 way = here - him;
        at = him + (glm::length(way) > 0.1f ? glm::normalize(way) : glm::vec2(1.f, 0.f)) * kOpposite;
    }
    float y = water;
    if (m.lessonTurn.sheDucks && !m.lessonTurn.sheComesUp)
        y = std::max(terrainTopAt(here.x, here.y) + 0.7f, water - 1.3f);
    return { at.x, y, at.y };
}

// The swell they breathe with: above 0 it lifts them.
float App::sophiaLessonSwell() const
{
    return std::sin(m_game.mind.lessonClock * glm::two_pi<float>() / vf::game::kSwellPeriod);
}

// While they breathe with it the water carries him up and down a little.
float App::gameSwellLift() const
{
    const SophiaMind& m = m_game.mind;
    if (!sophiaLesson() || m.lesson.beat != vf::game::LessonBeat::Breathe)
        return 0.f;
    return -kSwellLifts * std::cos(m.lessonClock * glm::two_pi<float>() / vf::game::kSwellPeriod) * std::min(1.f, 0.5f * m.lesson.t);
}

// What his key and the line under the crosshair mean during a lesson. True: `E` is the lesson's.
bool App::gameLessonKeys(bool useEdge)
{
    using vf::game::LessonBeat;
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::game::DiveLessonDef* def = sophiaLesson();
    if (!def || m.diveStage != Stage::Dives || g.staging)
        return false;
    if (vf::game::lessonTakesSign(*def, m.lesson)) {
        g.hint.clear();
        g.prompt = def->signs[size_t(m.lesson.copied)];
        m.lessonSign = m.lessonSign || useEdge;
        return true;
    }
    const bool tells = m.lesson.said > 0 || m.lesson.beat == LessonBeat::HeFirst || m.lesson.beat == LessonBeat::Round;
    const auto hint = def->hints.find(vf::game::lessonName(m.lesson.beat));
    if (m.lesson.beat >= LessonBeat::Breathe && g.targetInteract == "sophia_livechat") // (no box over her face; `T` talks)
        g.targetInteract.clear(), g.targetPerson.clear(), g.prompt.clear();
    if (!tells || hint == def->hints.end() || (gameHeadUnder() && m.lesson.beat != LessonBeat::Breathe))
        return false;
    g.hint = hint->second;
    if (m.lesson.beat != LessonBeat::Breathe)
        return false;
    g.prompt.clear();
    return true;
}

// The diving course she booked: once she trusts him she asks for it, on the beach in the
// morning; "later", and she asks again some nights on (src/game/dive_course.hpp).
void App::sophiaDiveAskTick(const glm::vec3& her, float dist, float dt)
{
    GameRuntime& g = m_game;
    const vf::game::SophDiveDef& def = g.data.sophiaDive;
    if (def.enabled && vf::game::diveGoneTells(g.mind.buddy, dist, gameHeadUnder()))
        for (const std::string& line : def.gone)
            sophiaSaysLine(line);
    if (!def.enabled || g.state.has("dive:course") || (g.scripted && !g.paced))
        return;
    vf::game::WishScene s;
    s.hour = g.state.clock;
    s.trust = vf::game::regardLevel(g.data.sophiaChat.regard, g.state.regard, "trust");
    s.cool = sophiaCool();
    s.heIsNear = dist < kAsksNear;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions)
        s.onBeach = s.onBeach || (a.dive && glm::distance(a.spot, glm::vec2(her.x, her.z)) < kAsksOnBeach);
    const vf::game::DiveWish wish = vf::game::diveWish(g.data, g.state, s);
    const bool now = wish != vf::game::DiveWish::None && g.mind.dressStage < 0 && sophiaMayAsk(her, dist);
    g.mind.diveAsks = now ? g.mind.diveAsks + dt : 0.f;
    if (g.mind.diveAsks < kAsksAfter)
        return;
    g.mind.diveAsks = 0.f;
    vf::game::diveAsked(g.state);
    spdlog::info("game: sophia asks for her diving course");
    for (const std::string& line : wish == vf::game::DiveWish::Asks ? def.asks : def.asksAgain)
        sophiaSaysLine(line);
    gameSave();
}

void App::gameDiveAnswer(bool yes)
{
    GameRuntime& g = m_game;
    g.state.flags.erase("dive:asked");
    if (yes) {
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.dive) {
                g.state.flags.insert("dive:course");
                if (sophiaRefusal(a).empty())
                    for (const std::string& line : g.data.sophiaDive.onYes)
                        sophiaSaysLine(line);
                sophiaOrder(a.id); // (or she says why not now)
                break;
            }
    } else
        for (const std::string& line : g.data.sophiaDive.onLater)
            sophiaSaysLine(line);
    gameSave();
}

bool App::sophiaWantsToAsk() const
{
    return !sophiaLesson() && m_game.mind.signBoth > kFirstSign && m_game.mind.signSince > kNextSign;
}

// Her hand signs: all right? every now and then, and up when her air is low.
void App::sophiaSignTick(float dt)
{
    using vf::game::DiveSign;
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const bool his = g.player.inWater && g.player.eyePos(g.data.player).y < g.data.player.waterLevel - 0.08f;
    m.signBoth = his && m.diveUnder ? m.signBoth + dt : 0.f;
    m.signSince += dt;
    vf::game::SignScene s;
    s.heAnswers = std::exchange(m.signAnswer, false);
    s.heSees = vf::game::seesSign(m_camera.pos, m_camera.forward(), m.buddy.pos + glm::vec3(0.f, 0.4f, 0.f));
    s.wantsToAsk = sophiaWantsToAsk();
    // (she tells him before she goes)
    s.hersIsLow = his && m.diveUnder &&
                  (m.buddy.phase == vf::game::DivePhase::Up ||
                   (m.buddy.phase == vf::game::DivePhase::Along && m.buddy.air < g.data.sophiaDive.upAt + kTellsUp));
    const vf::game::SignTalk was = m.signs;
    vf::game::signStep(m.signs, s, dt);
    if (!m.diveUnder || (!his && !m.signs.goesUp)) // up there they can talk
        m.signs = {};
    if (was.open() && !m.signs.open())
        m.signSince = 0.f;
    if (was.shows != m.signs.shows && m.signs.shows != DiveSign::None)
        spdlog::info("game: sophia's sign: {}{}", m.signs.shows == DiveSign::Ok ? "ok" : m.signs.shows == DiveSign::Up ? "up" : "look",
                     m.signs.open() ? "?" : "");

    // in a lesson, the one he has just shown her; and her hands go to her face for the salt in her eyes
    const DiveSign now = m.lessonShowsFor > 0.f ? m.lessonShows : m.signs.shows;
    const bool shows = now != DiveSign::None;
    if (shows && m.signShown != now && m.signHand > 0.f) { // the one before goes first
        towards(m.signHand, 0.f, dt / 0.2f);
    } else {
        if (shows && m.signShown != now)
            m.signShown = now, m.signClock = 0.f;
        towards(m.signHand, shows ? 1.f : 0.f, dt / 0.35f);
    }
    m.signClock += dt;
    towards(m.signTurn, shows && !m.diveMoves ? 1.f : 0.f, dt / 0.9f);
}

// The sign over the pose she has: her right arm and its fingers; both hands at her face after her first try.
void App::sophiaSignArm(Behaviour& b)
{
    const SophiaMind& m = m_game.mind;
    const size_t n = b.rig.bones.size();
    if (const float in = gameSwellLift() / kSwellLifts; in != 0.f) // she breathes with the swell
        sophiaBend(b, { { "chest", { -4.f * in, 0.f, 0.f } }, { "neck", { 2.f * in, 0.f, 0.f } } });
    if (b.boneRot.size() != n || b.boneXform.size() != n || m.diveStage == Stage::Off)
        return;
    const float wipes = eased(std::min(m.lessonShaken / 0.6f, (kShaken - m.lessonShaken) / 0.35f));
    const bool shaken = m.lessonShaken > 0.f && wipes > 0.f;
    if (!shaken && (m.signHand <= 0.f || m.signShown == vf::game::DiveSign::None))
        return;
    std::string name = shaken                                  ? "sign_wipe"
                       : m.signShown == vf::game::DiveSign::Ok ? "sign_ok"
                       : m.signShown == vf::game::DiveSign::Up ? "sign_up"
                                                               : "sign_look";
    if (!shaken && !m.diveUnder) // where he sees it: her hand out of the water
        name += "_high";
    std::vector<glm::mat3> local(n);
    for (size_t k = 0; k < n; ++k) {
        const int up = b.rig.bones[k].parent;
        local[k] = up >= 0 ? glm::transpose(b.boneRot[size_t(up)]) * b.boneRot[k] : b.boneRot[k];
    }
    const float w = shaken ? wipes : eased(m.signHand), clock = shaken ? kShaken - m.lessonShaken : m.signClock;
    for (const auto& c : m_microClips[size_t(m_sophiaMicro)]) {
        if (c->name != name)
            continue;
        for (const vf::voxel::BoneTrack& track : c->tracks)
            for (size_t k = 0; k < n; ++k)
                if (b.rig.bones[k].id == track.boneId) {
                    const glm::mat3 pose = vf::voxel::boneEulerMatrix(vf::voxel::sampleTrackEuler(track.keys, std::fmod(clock, c->length)));
                    local[k] = glm::mat3_cast(glm::slerp(glm::normalize(glm::quat_cast(local[k])), glm::normalize(glm::quat_cast(pose)), w));
                }
    }
    vf::voxel::composeBoneChain(b.rig, local, b.boneRot, b.boneXform);
    if (!shaken)
        sophiaTurnHeadTo(b, m_camera.pos, 0.7f * w);
}

// After it: put where she is, on the bottom or in the water.
void App::sophiaDiveShow(Behaviour& b)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (!m.heldDive.clip.empty()) {
        const SophiaMind::HeldDive& held = m.heldDive;
        sophiaDivePlace(b, held.at, glm::radians(held.yaw), glm::radians(held.pitch), held.clip == "hover" ? 0.f : 1.f);
        return;
    }
    if (m.diveStage == Stage::Off)
        return;
    const vf::game::DiveBuddy& her = m.buddy;
    const float water = g.data.player.waterLevel, ground = terrainTopAt(her.pos.x, her.pos.z);
    if (m.diveFloats <= 0.f) {
        const glm::vec3 c = b.toWorld(b.rig.center);
        b.offset.x += her.pos.x - c.x;
        b.offset.z += her.pos.z - c.z;
        m.diveStand = c.y - ground;
        return;
    }
    const float floats = eased(m.diveFloats), lie = eased(m.diveLie), up = eased(m.diveUp);
    const float pitch = glm::mix(her.pitch, glm::radians(kLean), up);
    glm::vec3 middle(her.pos.x, glm::mix(ground + m.diveStand, her.pos.y, floats), her.pos.z);
    // (for a sign she turns to him)
    const glm::vec2 him(m_camera.pos.x - her.pos.x, m_camera.pos.z - her.pos.z);
    const float turned = glm::length(him) > 0.1f ? std::remainder(std::atan2(him.x, him.y) - her.yaw, 6.2831853f) : 0.f;
    sophiaDivePlace(b, middle, her.yaw + eased(m.signTurn) * turned, pitch, lie);

    const auto eyes = m_glbEyes.find(m_sophiaMicro);
    size_t head = 0;
    while (head < b.rig.bones.size() && b.rig.bones[head].name != "head")
        ++head;
    if (eyes == m_glbEyes.end() || head >= b.boneRot.size() || head >= b.boneXform.size())
        return;
    const auto eyesAt = [&] { return b.toWorld(b.boneRot[head] * eyes->second + b.boneXform[head]).y; };
    b.offset.y += up * floats * (water + kEyesUp - eyesAt());
    // upright her feet reach deeper than the way of her middle knows
    const float low = ground + 0.2f + (m.diveStand - 0.15f) * std::cos((glm::half_pi<float>() - pitch) * lie);
    if (const float y = b.toWorld(b.rig.center).y; y < low)
        b.offset.y += (low - y) * floats;

    const bool under = eyesAt() < water - 0.08f;
    if (under != m.diveUnder) {
        m.diveUnder = under;
        g.audio.mixer()->playAt(under ? "dive" : "surface", { glm::vec3(her.pos.x, water, her.pos.z), 3.f, 30.f }, 0.8f);
    }
    if (under && g.state.has("sophia:dry")) { // her hair is wet
        g.state.flags.erase("sophia:dry");
        g.state.flags.insert("sophia:swum");
        g.sophiaDrying = 0.f;
    }
}

// herdive X Y Z YAWDEG PITCHDEG CLIP | off
bool App::sophiaHoldDive(std::istream& is)
{
    SophiaMind& m = m_game.mind;
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microClips.size())
        return false;
    std::string x;
    is >> x;
    Behaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    if (x == "off") {
        m.heldDive = {};
        b.startClip(nullptr);
        b.homeOffset = b.offset;
        b.followGround = true;
        sophiaForgetWay();
        return true;
    }
    SophiaMind::HeldDive held;
    held.at.x = float(std::atof(x.c_str()));
    const auto& clips = m_microClips[size_t(m_sophiaMicro)];
    if (!(is >> held.at.y >> held.at.z >> held.yaw >> held.pitch >> held.clip) ||
        std::none_of(clips.begin(), clips.end(), [&](const auto& c) { return c->name == held.clip; }))
        return false;
    m_game.state.flags.insert("sophia:bikini"); // (she dives in nothing else)
    m.heldDive = held;
    return true;
}

} // namespace app
} // namespace vf
