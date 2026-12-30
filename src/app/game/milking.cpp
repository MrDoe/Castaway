// The milking: Sophia goes to an animal that has milk, squats at its flank with the bucket under
// it, and brings him the milk (her action game.json "animals"."milkAction"; the errand itself runs in
// sophia_mind.cpp). And the young ones, which keep near their mothers and drink for themselves.
#include "app/app.hpp"

#include "app/game/game_helpers.hpp"
#include "game/animals.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace vf {
namespace app {

using namespace game_detail;
using vf::game::AnimalDef;
using vf::game::Young;
using vf::voxel::MicroBehaviour;
using Phase = SophiaMind::Phase;

namespace {

constexpr float kFlank = 0.33f;    // m from the coat of the animal to her middle as she squats beside it
constexpr float kPulls = 1.15f;    // pulls of each hand a second
constexpr float kSlow = 0.3f;      // and as she shows it
constexpr float kSettles = 1.0f;   // s until she is down beside it

glm::vec2 flat(const glm::vec3& v) { return { v.x, v.z }; }
glm::vec2 facing(float yaw) { return { std::sin(yaw), std::cos(yaw) }; }
glm::vec3 facing3(float yaw) { return { std::sin(yaw), 0.f, std::cos(yaw) }; }

} // namespace

int App::animalAt(const std::string& layer) const
{
    for (size_t i = 0; i < m_microBehaviours.size(); ++i)
        if (const AnimalDef* a = animalOf(int(i)); a && a->layer == layer)
            return int(i);
    return -1;
}

bool App::animalHasMilk(int i) const
{
    const AnimalDef* a = animalOf(i);
    if (!a)
        return false;
    const auto known = m_game.state.animals.find(a->layer);
    return vf::game::givesMilk(m_game.data.animals, *a, known == m_game.state.animals.end() ? vf::game::AnimalBond {} : known->second,
                               m_game.state.hoursLived());
}

// Between its teats, as it stands now.
glm::vec3 App::animalUdder(int i) const
{
    const MicroBehaviour& b = m_microBehaviours[size_t(i)];
    const AnimalDef* a = animalOf(i);
    glm::vec3 hind(0.f);
    float most = 1e9f;
    int n = 0;
    for (int pass = 0; pass < 2; ++pass) // (the pair of legs furthest back)
        for (const vf::voxel::MicroBone& q : b.rig.bones) {
            if (q.role != vf::voxel::BoneRole::Leg || (q.parent >= 0 && b.rig.bones[size_t(q.parent)].role == vf::voxel::BoneRole::Leg))
                continue;
            const float along = glm::dot(q.a, b.rig.forward);
            if (pass == 0)
                most = std::min(most, along);
            else if (along < most + 0.05f)
                hind += q.a, ++n;
        }
    glm::vec3 at = n > 0 ? hind / float(n) : b.pivot;
    at.y = b.pivot.y;
    if (a)
        at += b.scale * (a->udder.x * b.rig.up + a->udder.y * b.rig.forward);
    return b.toWorld(at);
}

// While she is on her way to it or at it: the action, or null.
const vf::game::SophActionDef* App::sophiaMilks() const
{
    const SophiaMind& m = m_game.mind;
    if (m.order != m_game.data.animals.milkAction || (m.phase != Phase::Going && m.phase != Phase::Working))
        return nullptr;
    for (const vf::game::SophActionDef& a : m_game.data.sophiaActions)
        if (a.id == m.order)
            return &a;
    return nullptr;
}

// Which one, and her place beside it: it walks about, so her errand's place goes with it.
void App::gameMilkTick(float dt)
{
    GameRuntime& g = m_game;
    GameRuntime::Milking& w = g.milking;
    if (m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size())
        return;
    const auto action = std::find_if(g.data.sophiaActions.begin(), g.data.sophiaActions.end(),
                                     [&](const vf::game::SophActionDef& a) { return a.id == g.data.animals.milkAction; });
    if (action == g.data.sophiaActions.end())
        return;
    const MicroBehaviour& her = m_microBehaviours[size_t(m_sophiaMicro)];
    const glm::vec2 here = flat(her.pivot + her.offset);
    const bool at = sophiaMilks() != nullptr;
    if (!at || !animalHasMilk(w.animal)) {
        w = {};
        float best = 1e9f;
        for (size_t i = 0; i < m_microBehaviours.size(); ++i)
            if (animalHasMilk(int(i)))
                if (const float d = glm::distance(flat(m_microBehaviours[i].pivot + m_microBehaviours[i].offset), here); d < best) {
                    best = d;
                    w.animal = int(i);
                }
    }
    // she is so close to it that each would be in the other's way
    int& close = m_microBehaviours[size_t(m_sophiaMicro)].kin[1];
    if (close >= 0 && size_t(close) < m_microBehaviours.size() && !(at && close == w.animal) &&
        glm::distance(flat(m_microBehaviours[size_t(close)].pivot + m_microBehaviours[size_t(close)].offset), here) > 1.4f) {
        m_microBehaviours[size_t(close)].kin[1] = -1;
        close = -1;
    }
    if (w.animal < 0)
        return;
    MicroBehaviour& b = m_microBehaviours[size_t(w.animal)];
    const glm::vec3 udder = animalUdder(w.animal);
    const glm::vec2 along = facing(b.heading), across(along.y, -along.x), off = here - flat(udder);
    if (w.side == 0.f || (g.mind.phase == Phase::Going && glm::length(off) > 1.6f && g.mind.lost < 6.f))
        w.side = glm::dot(off, across) >= 0.f ? 1.f : -1.f; // from the side she comes from
    else if (g.mind.phase == Phase::Going && g.mind.lost >= 6.f && !w.round) { // (no way there: the other one)
        w.side = -w.side;
        w.round = true;
    }
    action->face = flat(udder);
    float legs = 0.f; // how far they stand out: its belly is about twice as wide
    for (const vf::voxel::MicroBone& q : b.rig.bones)
        if (q.role == vf::voxel::BoneRole::Leg)
            legs = std::max(legs, std::abs(glm::dot(q.a - b.pivot, glm::cross(b.rig.up, b.rig.forward))));
    action->spot = action->face + across * (w.side * (kFlank + 2.f * legs));
    w.stands = at && glm::length(off) < 7.f;
    if (w.stands && close < 0) {
        close = w.animal;
        b.kin[1] = m_sophiaMicro;
    }
    w.at = g.mind.phase == Phase::Working && at ? w.at + dt : 0.f;
    if (w.at <= 0.f)
        w.udder = udder;
    w.udder += (udder - w.udder) * std::min(1.f, 6.f * dt); // (it breathes and shifts: her hands go along)
    // one that does not know her yet: first a carrot, and a hand on its side
    const vf::game::AnimalsDef& def = g.data.animals;
    const AnimalDef* kind = animalOf(w.animal);
    vf::game::AnimalBond* bond = w.at > 0.f && kind ? &g.state.animals[kind->layer] : nullptr;
    const bool woos = bond && !bond->knowsHer();
    if (woos) {
        w.at = std::min(w.at, kSettles - 0.01f); // (the milking waits)
        if (w.woo <= 0.f && !def.wooLines.empty())
            sophiaSaysLine(def.wooLines[size_t(g.state.nights) % def.wooLines.size()]);
        w.woo += dt;
        if (vf::game::wooAnimal(def, *bond, dt)) {
            if (!def.wooDone.empty())
                sophiaSaysLine(def.wooDone);
            sophiaNoteEvent("you won over " + kind->name + " with a carrot and a hand on its side: it trusts you now");
            spdlog::info("game: {} trusts sophia", kind->layer);
            gameSave();
        }
    }
    const bool eats = woos && bond->hers < 0.75f;
    if (w.at > 0.f)
        gameMilkLesson(dt);
    w.left = w.at <= 0.f || woos ? action->seconds : !w.teaches ? w.left - dt : w.lesson.over(g.data.animals.lesson) ? 0.f : 1.f;
    // what her hands do now
    const vf::game::AnimalsDef::Lesson::Step* step = w.teaches ? w.lesson.now(g.data.animals.lesson) : nullptr;
    const bool his = w.teaches && w.lesson.is == vf::game::MilkLesson::Is::His;
    const std::string hands = woos ? "flank" : w.at < kSettles ? "ring" : step ? step->hands : his ? "off" : "milk";
    w.looksUp = his || (step && step->toHim);
    const auto near = [dt](float& x, float to, float s) { x += std::clamp(to - x, -dt / s, dt / s); };
    near(w.flank, hands == "flank" ? 1.f : 0.f, 0.7f);
    near(w.off, hands == "off" ? 1.f : 0.f, 0.7f);
    near(w.squeeze, hands == "milk" || hands == "slow" ? 1.f : 0.f, 0.5f);
    near(w.rate, hands == "milk" ? kPulls : hands == "slow" ? kSlow : 0.f, 0.6f);
    w.turn += w.rate * dt;
    w.coat = b.toWorld(b.rig.center + b.scale * 0.06f * b.rig.forward);
    w.coat += glm::vec3(across.x, 0.f, across.y) * (w.side * 2.f * legs);
    near(w.offer, eats ? 1.f : 0.f, 0.7f);
    if (woos) // (she strokes it, slowly)
        w.coat += glm::vec3(along.x, 0.f, along.y) * (0.07f * std::sin(2.f * w.woo) - 0.10f);
    if (w.offer > 0.f) {
        w.carrot = udder + glm::vec3(along.x, 0.f, along.y) * 0.58f + glm::vec3(across.x, 0.f, across.y) * (w.side * (2.f * legs + 0.20f)) +
                   glm::vec3(0.f, 0.36f, 0.f);
        w.mouth = w.carrot + glm::vec3(along.x, 0.35f, along.y);
        for (size_t k = 0; k < b.rig.bones.size() && k < b.boneRot.size() && k < b.boneXform.size(); ++k)
            if (b.rig.bones[k].role == vf::voxel::BoneRole::Head)
                w.mouth = b.toWorld(b.boneRot[k] * b.rig.bones[k].b + b.boneXform[k]);
        b.lookEye = w.carrot;
        b.hasLook = eats;
    }
    const int pull = int(std::floor(w.turn * 2.f));
    if (w.at > kSettles + 0.3f && pull != w.pulls && w.squeeze > 0.5f && w.left > 0.8f)
        g.audio.mixer()->playAt("milk", vf::audio::Place { w.udder, 1.2f, 14.f }, 0.8f);
    w.pulls = pull;
}

// Her head stays out of the animal: she leans back from the hips as far as that takes.
void App::sophiaLeanClear(MicroBehaviour& b, float much)
{
    GameRuntime::Milking& w = m_game.milking;
    const MicroBehaviour& it = m_microBehaviours[size_t(w.animal)];
    const std::vector<vf::voxel::MicroBone>& bones = b.rig.bones;
    if (b.boneRot.size() != bones.size() || b.boneXform.size() != bones.size() || it.boneRot.size() != it.rig.bones.size())
        return;
    int head = -1;
    for (size_t k = 0; k < bones.size(); ++k)
        if (bones[k].name == "head")
            head = int(k);
    int hips = head; // the lowest of her back that is not the root
    while (hips >= 0 && bones[size_t(hips)].parent >= 0 && bones[size_t(bones[size_t(hips)].parent)].parent >= 0)
        hips = bones[size_t(hips)].parent;
    if (head < 0 || hips == head)
        return;
    constexpr float kHead = 0.15f, kMost = 0.9f, kStep = 0.03f; // m round the middle of her head, with the hair; radians
    float legs = 0.f; // (half as far out as its belly)
    glm::vec3 rear(1e9f), front(-1e9f);
    float least = 1e9f, most = -1e9f;
    for (const vf::voxel::MicroBone& q : it.rig.bones) {
        if (q.role != vf::voxel::BoneRole::Leg)
            continue;
        legs = std::max(legs, std::abs(glm::dot(q.a - it.pivot, glm::cross(it.rig.up, it.rig.forward))));
        const float along = glm::dot(q.a - it.pivot, it.rig.forward);
        least = std::min(least, along), most = std::max(most, along);
    }
    float back = 0.f; // how high its back is
    for (const vf::voxel::MicroBone& q : it.rig.bones)
        if (q.role == vf::voxel::BoneRole::Spine)
            back = std::max({ back, glm::dot(q.a - it.pivot, it.rig.up), glm::dot(q.b - it.pivot, it.rig.up) });
    const float belly = 2.f * legs;
    rear = it.toWorld(it.pivot + it.rig.forward * (least - 0.10f) + it.rig.up * (back - 0.5f * belly));
    front = it.toWorld(it.pivot + it.rig.forward * (most + 0.10f) + it.rig.up * (back - 0.5f * belly));
    const auto posed = [&](int k, const glm::vec3& p) { return b.boneRot[size_t(k)] * p + b.boneXform[size_t(k)]; };
    const glm::vec3 joint = posed(hips, bones[size_t(hips)].a);
    const glm::vec3 skull = posed(head, glm::mix(bones[size_t(head)].a, bones[size_t(head)].b, 0.5f));
    const auto turned = [](float by) { return glm::mat3(glm::rotate(glm::mat4(1.f), -by, glm::vec3(1.f, 0.f, 0.f))); };
    float need = 0.f;
    for (; need < kMost; need += kStep) {
        const glm::vec3 at = b.toWorld(joint + turned(need) * (skull - joint)), line = front - rear;
        const float t = std::clamp(glm::dot(at - rear, line) / glm::dot(line, line), 0.f, 1.f);
        if (glm::distance(at, rear + t * line) > belly + kHead)
            break;
    }
    w.lean += (need * much - w.lean) * 0.2f;
    const glm::mat3 q = turned(w.lean);
    for (size_t k = 0; k < bones.size(); ++k) {
        int up = int(k);
        while (up >= 0 && up != hips)
            up = bones[size_t(up)].parent;
        if (up != hips)
            continue;
        b.boneRot[k] = q * b.boneRot[k];
        b.boneXform[k] = q * (b.boneXform[k] - joint) + joint;
    }
}

// Her hands at it, one pulling while the other opens.
void App::sophiaMilkHands(MicroBehaviour& b)
{
    GameRuntime::Milking& w = m_game.milking;
    const vf::game::SophActionDef* a = sophiaMilks();
    if (!a || m_game.mind.phase != Phase::Working || w.animal < 0 || w.at <= 0.f)
        return;
    const auto ease = [](float x) { x = std::clamp(x, 0.f, 1.f); return x * x * (3.f - 2.f * x); };
    const float much = ease((w.at - 0.4f) / 0.8f) * ease(w.left / 0.6f);
    sophiaLeanClear(b, much);
    const glm::vec2 to = glm::normalize(a->face - a->spot);
    const glm::vec3 in(to.x, 0.f, to.y), up(0.f, 1.f, 0.f), left = glm::cross(up, in);
    for (const bool isLeft : { false, true }) {
        const float turn = 6.2831853f * w.turn + (isLeft ? 3.14159265f : 0.f);
        const float pull = w.squeeze * (0.5f - 0.5f * std::cos(turn));
        const glm::vec3 aside = left * (isLeft ? 1.f : -1.f);
        const glm::vec3 ahead = facing3(m_microBehaviours[size_t(w.animal)].heading);
        const bool fore = glm::dot(aside, ahead) > 0.f; // the hand nearer to its head
        if (fore && w.offer > 0.f) {
            w.offersLeft = isLeft; // (thumb up: its tip comes out there, up to the mouth)
            sophiaHandTo(b, isLeft, w.carrot, glm::normalize(in + up * 0.2f), glm::normalize(up * 0.4f - ahead * 0.9f),
                         much * ease(w.offer), { 0.5f, -0.6f, 0.1f });
            continue;
        }
        if (w.flank > 0.f && (w.offer > 0.f || fore)) { // the hand nearer to its head, flat on its side
            sophiaHandTo(b, isLeft, w.coat - in * 0.02f, glm::normalize(ahead + up * 0.35f), in, much * ease(w.flank), { 0.5f, -0.6f, 0.1f });
            continue;
        }
        sophiaHandTo(b, isLeft, w.udder + aside * 0.045f - in * 0.02f + up * (0.035f - 0.055f * pull),
                     glm::normalize(in - up * 0.25f), -aside, much * (1.f - ease(w.off)), { 0.5f, -0.6f, 0.1f });
    }
}

// She shows him how it is done, the first time he stands by (the course of it: game/animals.hpp).
void App::gameMilkLesson(float dt)
{
    GameRuntime& g = m_game;
    GameRuntime::Milking& w = g.milking;
    const vf::game::AnimalsDef::Lesson& def = g.data.animals.lesson;
    const float away = glm::distance(flat(w.udder), flat(g.player.pos));
    if (!w.teaches) {
        if (w.at > 2.f * kSettles || def.steps.empty() || g.state.has(def.flag) || away > def.near)
            return;
        w.teaches = true;
    }
    if (w.at < kSettles)
        return;
    const auto was = w.lesson.is;
    const bool speaks = g.audio.mixer()->speakerTalks() || g.herTurn() || g.chatting;
    const bool tries = g.care.t >= 0.f && g.care.kind == GameRuntime::Care::Kind::Milk && g.care.animal == w.animal;
    const std::string line = vf::game::lessonAdvance(w.lesson, def, away, speaks, tries, dt);
    if (!line.empty())
        sophiaSaysLine(line);
    if (w.lesson.is == was)
        return;
    if (w.lesson.is == vf::game::MilkLesson::Is::Ends) {
        g.state.flags.insert(def.flag);
        sophiaNoteEvent("you showed him how to milk, as your grandparents taught you on their farm");
    }
    spdlog::info("game: the milking lesson: {}", int(w.lesson.is));
}

// His turn at the teats of this one?
bool App::milkLessonHis(int animal) const
{
    const GameRuntime::Milking& w = m_game.milking;
    return w.teaches && w.animal == animal && w.lesson.is == vf::game::MilkLesson::Is::His && w.lesson.step >= 0;
}

// The carrot in her closed hand, as she holds one to eat it (that action's grip; mirrored in the left).
bool App::milkCarrotAt(const vf::game::SophActionDef& a, glm::vec3& at, glm::mat3& turn) const
{
    const GameRuntime::Milking& w = m_game.milking;
    if (!sophiaMilks() || m_game.mind.phase != Phase::Working || w.offer < 0.5f)
        return false;
    const auto held = std::find_if(m_game.data.sophiaActions.begin(), m_game.data.sophiaActions.end(),
                                   [&](const vf::game::SophActionDef& o) { return o.tool == a.offers && o.hasGrip; });
    if (held == m_game.data.sophiaActions.end())
        return false;
    const MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
    const glm::mat3 mirror = glm::mat3(glm::scale(glm::mat4(1.f), glm::vec3(w.offersLeft ? -1.f : 1.f, 1.f, 1.f)));
    for (size_t k = 0; k < b.rig.bones.size() && k < b.boneRot.size() && k < b.boneXform.size(); ++k)
        if (const vf::voxel::MicroBone& q = b.rig.bones[k]; q.name.rfind("hand", 0) == 0 && (q.a.x > b.rig.center.x) == w.offersLeft) {
            at = b.toWorld(b.boneRot[k] * (q.a + sophiaSize(b.scale) * (mirror * held->gripAt)) + b.boneXform[k]);
            turn = b.renderRot() * b.boneRot[k] * mirror * vf::voxel::boneEulerMatrix(held->gripTurn) * mirror;
            return true;
        }
    return false;
}

// Where the bucket stands while she milks: under the teats, on the ground.
bool App::milkBucketAt(glm::vec3& foot, glm::mat3& turn)
{
    const GameRuntime::Milking& w = m_game.milking;
    const vf::game::SophActionDef* a = sophiaMilks();
    if (!a || m_game.mind.phase != Phase::Working || w.animal < 0 || w.at <= 0.f)
        return false;
    if (w.offer > 0.f)
        return false;
    const glm::vec2 to = glm::normalize(a->face - a->spot), at = flat(w.udder) - 0.03f * to;
    foot = { at.x, terrainTopAt(at.x, at.y), at.y };
    turn = glm::mat3(glm::vec3(to.y, 0.f, -to.x), glm::vec3(0.f, 1.f, 0.f), glm::vec3(to.x, 0.f, to.y));
    return true;
}

// The young: home is where the mother is. For a meal one goes to her flank, stands there beside
// her with its head towards her tail and its nose at the udder, and she waits for it.
void App::gameYoungTick(float dt)
{
    using Command = MicroBehaviour::Command;
    GameRuntime& g = m_game;
    const vf::game::AnimalsDef& def = g.data.animals;
    std::vector<int> still;
    if (g.milking.stands)
        still.push_back(g.milking.animal);
    for (size_t i = 0; i < m_microBehaviours.size(); ++i) {
        const AnimalDef* a = animalOf(int(i));
        const int mother = a && !a->of.empty() ? animalAt(a->of) : -1;
        if (mother < 0)
            continue;
        MicroBehaviour& b = m_microBehaviours[i];
        MicroBehaviour& her = m_microBehaviours[size_t(mother)];
        const glm::vec3 is = b.pivot + b.offset;
        const glm::vec2 udder = flat(animalUdder(mother)), off = flat(is) - udder;
        const glm::vec2 along = facing(her.heading), across(along.y, -along.x);
        const float apart = glm::length(off);
        Young& y = g.young.try_emplace(a->layer, Young { Young::Is::Roams, def.drinkEvery * (0.15f + 0.3f * float(g.young.size())) }).first->second;
        if (y.is == Young::Is::Roams)
            y.side = glm::dot(off, across) >= 0.f ? 1.f : -1.f;
        const float side = y.side;
        const glm::vec2 way = glm::normalize(-0.72f * along - side * 0.70f * across);
        float nose = 0.f; // m from its middle to its mouth
        for (const vf::voxel::MicroBone& q : b.rig.bones)
            if (q.role == vf::voxel::BoneRole::Head)
                nose = std::max(nose, std::max(glm::dot(q.a - b.pivot, b.rig.forward), glm::dot(q.b - b.pivot, b.rig.forward)));
        const glm::vec2 place = udder + across * (side * 0.05f) - way * nose;
        const glm::vec2 at(glm::dot(off, across), glm::dot(off, along));
        const glm::vec2 goal(glm::dot(place - udder, across), glm::dot(place - udder, along));
        const glm::vec2 step = vf::game::youngWay(at, goal, side); // round her, not through her
        const bool round = step != goal;
        const glm::vec2 to = across * (step.x - at.x) + along * (step.y - at.y);
        const float turn = std::remainder(std::atan2(way.x, way.y) - b.heading, 6.2831853f);

        const Young::Is was = y.is;
        const bool busy = (g.milking.stands && g.milking.animal == mother) ||
                          (g.care.t >= 0.f && (g.care.animal == mother || g.care.animal == int(i)));
        const bool free = !busy && her.fleeLeft <= 0.f && b.fleeLeft <= 0.f && (y.is != Young::Is::Roams || apart < 6.f);
        g.youngSeed = g.youngSeed * 1664525u + 1013904223u;
        vf::game::youngAdvance(y, def, glm::length(to) + (round ? 1.f : 0.f) + 0.2f * std::abs(turn), free, dt, float(g.youngSeed >> 8) / 16777216.f);
        if (y.is != was)
            spdlog::info("game: {} {}", a->layer, y.is == Young::Is::Comes ? "goes to drink" : y.is == Young::Is::Drinks ? "drinks" : "has done drinking");

        b.slim = true;
        b.homeOffset = her.pivot + her.offset - b.pivot;
        her.kin[0] = int(i); // (it never bars her way)
        if (y.is == Young::Is::Roams) {
            if (was != y.is) {
                b.command = Command::Auto;
                b.grazeOverride = -1.f;
                b.tailWag = 0.f;
                b.headingTarget = std::atan2(off.x, off.y); // away from her
                b.hasHeadingTarget = true;
            }
            if (apart > 1.1f)
                b.kin[0] = -1;
            continue;
        }
        if (glm::length(to) < 2.5f)
            still.push_back(mother);
        b.kin[0] = mother;
        if ((round || glm::length(to) > 0.30f) && y.is == Young::Is::Comes) {
            b.command = Command::Walk;
            b.headingTarget = std::atan2(to.x, to.y);
            b.hasHeadingTarget = std::abs(std::remainder(b.headingTarget - b.heading, 6.2831853f)) > 0.05f;
            continue;
        }
        b.command = Command::Stop; // the last of the way, eased, and round to her
        const float k = std::min(1.f, 3.f * dt);
        b.offset.x += to.x * k;
        b.offset.z += to.y * k;
        b.converse(way);
        if (y.is == Young::Is::Drinks) { // now and then it butts her, and the tail never rests
            const float t = def.drinkSeconds - y.left;
            const float in = std::clamp(t / 0.8f, 0.f, 1.f) * std::clamp(y.left / 0.6f, 0.f, 1.f);
            const float butt = std::max(0.f, std::sin(2.1f * t)) * std::max(0.f, std::sin(13.f * t));
            b.grazeOverride = in * (def.drinkBow - 0.10f * butt + 0.02f * std::sin(9.f * t));
            b.tailWag = in;
        }
    }
    for (const AnimalDef& a : def.all)
        if (a.milk)
            if (const int i = animalAt(a.layer); i >= 0)
                m_microBehaviours[size_t(i)].command = std::count(still.begin(), still.end(), i) ? Command::Stop : Command::Auto;
}

} // namespace app
} // namespace vf
