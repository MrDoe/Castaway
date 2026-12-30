// The animals: hay from the barn's first floor, stroked and fed from the hand; he may try to
// milk one, but that is Sophia's work (milking.cpp). What they think of him is game/animals.hpp; here it meets the world: who is under
// the crosshair, what his hand does, and that a tame one stays (MicroBehaviour::tame).
#include "app/app.hpp"

#include "app/game/game_helpers.hpp"
#include "game/animals.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace vf {
namespace app {

using namespace game_detail;
using vf::game::AnimalBond;
using vf::game::AnimalDef;
using vf::game::AnimalsDef;
using Care = GameRuntime::Care;

namespace {
constexpr float kNear = 2.1f; // m from his eyes to its coat
} // namespace

// Which of them the micro world `i` is, or null.
const AnimalDef* App::animalOf(int i) const
{
    if (i < 0 || size_t(i) >= m_microOccluders.size() || size_t(i) >= m_microBehaviours.size() ||
        !m_microBehaviours[size_t(i)].active)
        return nullptr;
    const std::string& file = m_microOccluders[size_t(i)].layerFile;
    for (const AnimalDef& a : m_game.data.animals.all)
        if (file.starts_with("micro/" + a.layer + "."))
            return &a;
    return nullptr;
}

// Every frame, before they move: who knows him, and whom the hay in his bag brings over.
void App::gameAnimalsTick(float dt, bool walks)
{
    GameRuntime& g = m_game;
    const AnimalsDef& def = g.data.animals;
    if (!def.enabled)
        return;
    const float now = g.state.hoursLived();
    for (size_t i = 0; i < m_microBehaviours.size(); ++i)
        if (const AnimalDef* a = animalOf(int(i))) {
            const auto at = g.state.animals.find(a->layer);
            const AnimalBond bond = at == g.state.animals.end() ? AnimalBond {} : at->second;
            m_microBehaviours[i].tame = bond.tame();
            m_microBehaviours[i].lured = g.state.hay > 0 && bond.trust >= def.shy && vf::game::takesHay(def, bond, now);
        }
    gameStrayTick(dt);
    gameMilkTick(dt);
    sophiaBuildTick();
    gameNailTick(dt);
    gameYoungTick(dt);
    Care& c = g.care;
    if (c.t < 0.f)
        return;
    c.t += dt;
    const bool there = animalOf(c.animal) != nullptr;
    if (there) {
        vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(c.animal)];
        const bool over = c.t >= c.seconds;
        if (c.kind == Care::Kind::Feed) { // it turns to his hand and puts its head down to it
            const glm::vec3 to = m_camera.pos - (b.pivot + b.offset);
            b.converse({ to.x, to.z });
            b.lookEye = c.hand;
            b.hasLook = !over;
        } else // it stands still under his hand
            b.converse({ std::sin(b.heading), std::cos(b.heading) });
        // he turns to it, and goes the last step
        const glm::vec3 to = b.toWorld(c.at) - m_camera.pos;
        const float level = std::hypot(to.x, to.z), k = 1.f - std::exp(-4.f * dt);
        m_camera.yaw += std::remainder(std::atan2(to.z, to.x) - m_camera.yaw, 6.2831853f) * k;
        m_camera.pitch += (std::atan2(to.y - 0.12f, level) - m_camera.pitch) * k;
        c.walk = c.t < 1.2f && level > (c.kind == Care::Kind::Feed ? 0.95f : 0.62f);
    }
    if (c.t >= c.seconds || !there || walks)
        c.t = -1.f;
    if (c.t < 0.f && there)
        m_microBehaviours[size_t(c.animal)].hasLook = false;
}

vf::voxel::MicroBehaviour* App::strayAnimal()
{
    const std::string& layer = m_game.data.animals.stray.layer;
    for (size_t i = 0; i < m_microBehaviours.size() && !layer.empty(); ++i)
        if (const AnimalDef* a = animalOf(int(i)); a && a->layer == layer)
            return &m_microBehaviours[i];
    return nullptr;
}

// One morning she counts one too few. Not while he can see it, nor the place where it will stand:
// it is moved as soon as she has said so.
void App::gameStrayMissed(const glm::vec3& her, float dist, float dt)
{
    GameRuntime& g = m_game;
    const AnimalsDef::Stray& s = g.data.animals.stray;
    if (!s.layer.empty() && g.state.has("done:stray") && !g.state.has("stray:told")) { // back with her: she has counted
        g.strayAsks = sophiaMayAsk(her, dist) ? g.strayAsks + dt : 0.f;
        if (g.strayAsks < 2.f)
            return;
        g.state.flags.insert("stray:told");
        sophiaUtter(s.thanks, "glad");
        gameSave();
        return;
    }
    if (s.layer.empty() || g.state.has("stray:gone") || g.state.nights < s.nights || (g.scripted && !g.paced))
        return;
    const vf::voxel::MicroBehaviour* b = strayAnimal();
    if (!b)
        return;
    constexpr float kSees = 14.f; // m
    const glm::vec3 is = b->pivot + b->offset, him = g.player.pos;
    const bool unseen = std::min(glm::distance(glm::vec2(is.x, is.z), glm::vec2(him.x, him.z)),
                                 glm::distance(glm::vec2(s.at.x, s.at.z), glm::vec2(him.x, him.z))) > kSees;
    const bool now = unseen && sophiaMayAsk(her, dist) && g.state.clock < 12.f &&
                     std::all_of(s.after.begin(), s.after.end(), [&](const std::string& f) { return g.state.has(f); });
    g.strayAsks = now ? g.strayAsks + dt : 0.f;
    if (g.strayAsks < 20.f)
        return;
    g.state.flags.insert("stray:gone");
    sophiaUtter(s.asks, "");
    spdlog::info("game: a sheep has strayed");
    gameSave();
}

void App::gameStrayTick(float dt)
{
    using At = GameRuntime::StrayAt;
    using Behaviour = vf::voxel::MicroBehaviour;
    GameRuntime& g = m_game;
    const AnimalsDef::Stray& s = g.data.animals.stray;
    Behaviour* b = strayAnimal();
    if (!b)
        return;
    const auto flat = [](glm::vec3 v) { return glm::vec2(v.x, v.z); };
    const glm::vec2 him = flat(g.player.pos);
    const bool out = g.state.has("stray:gone") && !g.state.has("done:stray");
    if (g.strayAt != (out ? At::Out : At::Home)) {
        if (out)
            b->offset = b->homeOffset = s.at - b->pivot;
        else if (glm::length(flat(b->homeOffset)) > 6.f) // (another saved game, in which it never left)
            b->offset = b->homeOffset = glm::vec3(0.f);
        b->command = out ? Behaviour::Command::Graze : Behaviour::Command::Auto;
        g.strayAt = out ? At::Out : At::Home;
    }
    if (!out)
        return;
    const glm::vec2 is = flat(b->pivot + b->offset);
    const float dist = glm::distance(is, him);
    const auto bond = g.state.animals.find(s.layer);
    const bool follows = vf::game::strayFollows(bond == g.state.animals.end() ? AnimalBond {} : bond->second, g.state.hay);
    if (!g.state.has("stray:found")) {
        if (dist > 5.f)
            return;
        g.state.flags.insert("stray:found");
        b->converse(him - is); // (it turns to him)
        g.audio.play("sheep");
        gameMessage(s.found);
        spdlog::info("game: the stray is found");
        gameSave();
    }
    b->command = follows ? Behaviour::Command::Auto
                 : dist < 6.f ? Behaviour::Command::Stop // (its head up, and looks at him)
                              : Behaviour::Command::Graze;
    b->lured = follows;
    b->lureRange = 18.f;
    b->slim = true;
    // On his way, not as the crow flies: there the wood is open.
    std::vector<glm::vec2>& trail = g.strayTrail;
    if (!follows || dist < 2.f || dist > b->lureRange)
        trail.clear();
    else if (trail.empty() || glm::distance(trail.back(), him) > 0.5f)
        trail.push_back(him);
    for (size_t i = trail.size(); i-- > 0;)
        if (glm::distance(trail[i], is) < 1.f) { // (so far it has come; a loop of his is cut short)
            trail.erase(trail.begin(), trail.begin() + long(i) + 1);
            break;
        }
    b->lureWay = trail.empty() ? glm::vec2(0.f) : trail.front() - is;
    if (follows) // (its place goes along, or it would turn back)
        b->homeOffset = b->offset;
    g.strayHint -= dt;
    if (!follows && dist < 5.f)
        b->converse(him - is);
    if (!follows && dist < 3.f && g.strayHint <= 0.f) {
        g.strayHint = 40.f;
        gameMessage(s.needs);
    }
    if (glm::distance(is, s.home) > s.radius)
        return;
    g.state.flags.insert("done:stray");
    b->homeOffset = glm::vec3(0.f);
    b->lureRange = 10.f;
    b->slim = false;
    b->lureWay = glm::vec2(0.f);
    g.strayAt = At::Home;
    AnimalBond& known = g.state.animals[s.layer]; // it will not forget that
    known.trust = std::min(1.f, known.trust + 0.5f);
    g.audio.play("sheep");
    gameMessage(s.back);
    spdlog::info("game: the stray is home");
    gameSave();
}

// The heap of hay or one of the animals in view: what he can do with it.
void App::gameFindAnimal(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const AnimalsDef& def = g.data.animals;
    if (!def.enabled || g.care.t >= 0.f)
        return;
    if (spotInView(def.hay, 0.6f, ro, rd, def.hayRadius + 0.6f)) {
        g.prompt = def.takeHay + " (" + std::to_string(g.state.hay) + " / " + std::to_string(def.carry) + ")";
        g.targetSpot = 16;
        return;
    }
    glm::vec3 at;
    const int i = animalUnder(ro, rd, kNear, &at);
    const AnimalDef* a = animalOf(i);
    if (!a)
        return;
    const auto known = g.state.animals.find(a->layer);
    const AnimalBond bond = known == g.state.animals.end() ? AnimalBond {} : known->second;
    const float now = g.state.hoursLived();
    g.targetSpot = 17;
    g.careWants.animal = i;
    g.careWants.at = m_microBehaviours[size_t(i)].toLocal(at);
    if (milkLessonHis(i)) {
        g.careWants.kind = Care::Kind::Milk;
        g.prompt = def.lesson.attempt;
    } else if (vf::game::givesMilk(def, *a, bond, now) &&
               (bond.tame() || std::all_of(def.milkNeeds.begin(), def.milkNeeds.end(), [&](const std::string& n) { return g.state.has(n); })) && !(sophiaMilks() && g.milking.animal == i)) {
        g.careWants.kind = Care::Kind::Milk;
        g.prompt = vf::game::aboutAnimal(def.milk, *a);
    } else if (g.state.hay > 0 && vf::game::takesHay(def, bond, now)) {
        g.careWants.kind = Care::Kind::Feed;
        g.prompt = vf::game::aboutAnimal(def.feed, *a);
    } else {
        g.careWants.kind = Care::Kind::Stroke;
        g.prompt = vf::game::aboutAnimal(def.stroke, *a);
    }
}

void App::gameTakeHay()
{
    GameRuntime& g = m_game;
    const AnimalsDef& def = g.data.animals;
    if (g.state.hay >= def.carry) {
        gameMessage(def.hayFull);
        return;
    }
    ++g.state.hay;
    g.audio.playOr("step_grass", "pickup");
    gameMessage(def.hayTaken);
    gameSave();
}

// He leaves the milking to her, if she is about. False: she is not.
bool App::sophiaMilksFor(int animal)
{
    GameRuntime& g = m_game;
    constexpr float kCalls = 30.f; // m
    if (!g.state.has("done:sophia_talk") || m_sophiaMicro < 0 || size_t(m_sophiaMicro) >= m_microBehaviours.size() ||
        sophiaLying() || sophiaInWater() || g.sophiaBrings())
        return false;
    const vf::voxel::MicroBehaviour& her = m_microBehaviours[size_t(m_sophiaMicro)];
    if (glm::distance(her.pivot + her.offset, g.player.pos) > kCalls)
        return false;
    if (g.mind.order != g.data.animals.milkAction)
        sophiaOrder(g.data.animals.milkAction); // (or says why not)
    if (g.mind.order == g.data.animals.milkAction && g.mind.phase == SophiaMind::Phase::Going) {
        g.milking = {};
        g.milking.animal = animal;
    }
    return true;
}

void App::gameCareFor()
{
    GameRuntime& g = m_game;
    const AnimalsDef& def = g.data.animals;
    const AnimalDef* a = animalOf(g.careWants.animal);
    if (!a)
        return;
    AnimalBond& bond = g.state.animals[a->layer];
    const float now = g.state.hoursLived();
    Care c = g.careWants;
    c.t = 0.f;
    c.seconds = c.kind == Care::Kind::Stroke ? 3.4f : 4.f;
    const auto call = [&] { g.audio.play(a->layer.find("goat") != std::string::npos ? "goat" : "sheep"); };
    bool tame = false;
    std::string words;
    switch (c.kind) {
    case Care::Kind::Milk:
        if (milkLessonHis(g.careWants.animal)) { // she sits beside him and watches
            c.at = m_microBehaviours[size_t(c.animal)].toLocal(animalUdder(c.animal));
            g.audio.play("milk");
            words = def.lesson.tried;
            break;
        }
        for (const std::string& n : def.milkNeeds)
            if (!g.state.has(n)) {
                g.audio.play("click");
                gameMessage(def.milkMissing);
                return;
            }
        if (sophiaMilksFor(g.careWants.animal))
            return;
        g.audio.play("milk"); // he tries it himself
        words = g.state.has(def.lesson.flag) && !def.lesson.alone.empty() ? def.lesson.alone : def.milkAlone;
        break;
    case Care::Kind::Feed:
        --g.state.hay;
        tame = vf::game::feedAnimal(def, bond, now);
        g.audio.playOr("eat", "pickup");
        words = def.fed;
        break;
    case Care::Kind::Stroke: {
        const vf::game::Petted p = vf::game::strokeAnimal(def, bond, now);
        if (p == vf::game::Petted::Shies) {
            gameMessage(def.shies);
            call();
            return;
        }
        tame = p == vf::game::Petted::GrewTame;
        words = g.state.hay > 0         ? def.sated // (offered first, or it would be fed now)
                : a->milk && bond.tame() ? def.dry
                                         : def.stroked;
        g.audio.playOr("step_grass", "pickup");
        break;
    }
    }
    g.care = c;
    if (tame) {
        words = def.tame;
        call();
        sophiaWitness("he has tamed " + a->name, g.player.pos);
    }
    gameMessage(vf::game::aboutAnimal(words, *a));
    spdlog::info("game: {} trusts him {:.2f}, hay {}", a->layer, double(bond.trust), g.state.hay);
    gameSave();
}

} // namespace app
} // namespace vf
