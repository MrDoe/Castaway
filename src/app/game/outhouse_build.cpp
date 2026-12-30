// The outhouse: Sophia asks for one, he digs the pit where he likes and she agrees, the logs
// of felled trees go up as its parts, and then she uses it, too. The rules (the place, the
// pit, the level ground) are in game/outhouse.hpp; here they meet the world. Its parts wait
// with the other spare models and are stood up at the pit as they are built
// (MicroBehaviour::standAt), so that what is seen is also what one bumps into.
#include "app/app.hpp"

#include "app/game/game_helpers.hpp"
#include "game/outhouse.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace vf {
namespace app {

using namespace game_detail;
using vf::game::OuthouseDef;
using Behaviour = vf::voxel::MicroBehaviour;

namespace {

const glm::vec3 kParked = kHeldParking + glm::vec3(0.f, 0.f, 80.f); // the middle of its floor, while it waits
constexpr char kDoor[] = "outhouse"; // the group of its hinge
constexpr float kHears = 14.f;       // m: she sees where he digs and says what she thinks of it
constexpr float kAsksNear = 7.f, kAsksAfter = 20.f; // m from him; s of quiet between them first
constexpr float kSaysAgain = 25.f;   // s before she says no to the same kind of place again
constexpr float kKnockLasts = 25.f;  // s a knock counts for
constexpr float kAnswers = 0.9f;     // s until she answers it
constexpr float kBefore = 0.95f;     // m before the door she waits, clear of its swing
constexpr float kArrive = 0.14f;

} // namespace

// Its models, one for each log and the door, waiting (startup and every world load).
bool App::gameOuthouseLayers(std::vector<vf::voxel::worldfile::WorldLayer>& layers)
{
    const OuthouseDef& def = m_game.data.outhouse;
    if (!def.enabled)
        return true;
    const auto add = [&](const OuthouseDef::Part& part, const std::string& behaviour) {
        glm::vec3 ext(0.f);
        if (!vf::voxel::glbSize(m_game.root + "/" + part.file, ext)) {
            spdlog::critical("game: cannot load '{}'", part.file);
            return false;
        }
        const glm::vec3 corner = kParked + part.at - glm::vec3(0.5f * ext.x, 0.f, 0.5f * ext.z);
        vf::voxel::worldfile::WorldLayer l;
        l.file = part.file;
        l.role = "micro";
        l.name = "game:" + part.file;
        for (int c = 0; c < 3; ++c)
            l.pos[c] = corner[c];
        l.behaviour = behaviour;
        l.hollow = true;
        layers.push_back(std::move(l));
        return true;
    };
    for (const OuthouseDef::Part& part : def.stages)
        if (!add(part, "stand"))
            return false;
    const glm::vec2 hinge = glm::vec2(kParked.x, kParked.z) + def.hinge;
    return add(def.door, std::string("hinge ") + kDoor + " " + std::to_string(hinge.x) + " " +
                             std::to_string(hinge.y) + " " + std::to_string(def.swing) + " 0.9");
}

bool App::outhouseStands() const
{
    const OuthouseDef& def = m_game.data.outhouse;
    return def.enabled && m_game.state.hasPit && m_game.state.houseLogs >= int(def.stages.size());
}

// Every frame, cheaply: each part is where it belongs.
void App::gameStandOuthouse()
{
    GameRuntime& g = m_game;
    const OuthouseDef& def = g.data.outhouse;
    if (!def.enabled)
        return;
    if (g.houseParts.empty())
        for (size_t i = 0; i < m_microBehaviours.size() && i < m_microOccluders.size(); ++i) {
            const std::string& file = m_microOccluders[i].layerFile;
            int log = file == def.door.file ? int(def.stages.size()) - 1 : -1;
            for (size_t k = 0; k < def.stages.size(); ++k)
                if (file == def.stages[k].file)
                    log = int(k);
            if (log >= 0)
                g.houseParts.emplace_back(i, log);
        }
    const glm::vec3 at = g.state.hasPit ? vf::game::outhouseAt(g.state.pit, def) : kParked;
    for (const auto& [i, log] : g.houseParts) {
        if (i >= m_microBehaviours.size())
            continue;
        const bool up = g.state.hasPit && g.state.houseLogs > log;
        m_microBehaviours[i].standAt(kParked, up ? at : kParked, up ? g.state.pit.yaw : 0.f);
    }
    if (g.state.hasPit) // where she goes for it
        for (vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.id == def.action) {
                const glm::vec3 out = vf::game::houseToWorld(g.state.pit, def, { 0.f, 0.f, -def.half - kBefore });
                a.spot = { out.x, out.z };
                a.face = { at.x, at.z };
            }
}

vf::voxel::MicroBehaviour* App::outhouseDoor()
{
    if (outhouseStands())
        for (const auto& [i, log] : m_game.houseParts)
            if (i < m_microBehaviours.size() && m_microBehaviours[i].kind == Behaviour::Kind::Hinge)
                return &m_microBehaviours[i];
    return nullptr;
}

bool App::outhouseDoorAimed(int door) const
{
    return door >= 0 && size_t(door) < m_microBehaviours.size() && m_microBehaviours[size_t(door)].group == kDoor;
}

bool App::sophiaMayAsk(const glm::vec3& her, float dist)
{
    GameRuntime& g = m_game;
    const float hour = g.state.clock;
    return dist < kAsksNear && hour >= 7.f && hour < 20.f && !g.inTalk() && !g.staging && !g.sitting && !sophiaLying() &&
           !sophiaInWater() && (g.mind.order == "none" || g.mind.order == "follow") && g.screen == GameScreen::Playing &&
           std::abs(her.y - g.player.pos.y) < 1.5f && g.audio.mixer()->speaking().empty();
}

// She brings it up herself, once they have slept here and it is quiet between them; and what
// she thinks of a place, and her answer to a knock, are said when their time has come.
void App::gameOuthouseTick(const glm::vec3& her, float dist, float dt)
{
    GameRuntime& g = m_game;
    const OuthouseDef& def = g.data.outhouse;
    if (!def.enabled)
        return;
    g.knocked = std::max(0.f, g.knocked - dt);
    if (g.mind.order != def.action) // (called away: she comes out by herself)
        g.mind.house.on = g.mind.house.shut = false;
    if (g.houseAnswer > 0.f && (g.houseAnswer -= dt) <= 0.f && g.mind.house.shut && !def.occupied.empty())
        sophiaUtter(def.occupied[g.mind.house.answers++ % def.occupied.size()], "");
    const bool quiet = g.audio.mixer()->speaking().empty();
    if (!g.houseSays.empty() && quiet) {
        sophiaUtter(g.houseSays, "", g.houseFeel);
        g.houseSays.clear();
        g.houseFeel.clear();
    }
    if (g.state.has(def.wanted) || g.state.nights < 1 || (g.scripted && !g.paced))
        return;
    const bool now = sophiaMayAsk(her, dist) &&
                     std::all_of(def.after.begin(), def.after.end(), [&](const std::string& f) { return g.state.has(f); });
    g.houseAsks = now ? g.houseAsks + dt : 0.f;
    if (g.houseAsks < kAsksAfter)
        return;
    g.state.flags.insert(def.wanted);
    sophiaUtter(def.asks, "");
    spdlog::info("game: sophia wants an outhouse");
    gameSave();
}

// What she says to a place he has begun to dig at. Far off, he can hear her all the same.
void App::gameOuthouseWords(const std::string& words, const std::string& feel)
{
    GameRuntime& g = m_game;
    if (words.empty())
        return;
    const bool here = m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size() && !sophiaLying() &&
                      glm::distance(g.player.pos, sophiaFeet(m_microBehaviours[size_t(m_sophiaMicro)])) < kHears;
    if (here) {
        g.houseSays = words;
        g.houseFeel = feel;
    } else
        gameMessage("You know what Sophia would say. " + words);
}

// After a spade stroke, while she waits for it: is this the pit?
void App::gameCheckPit(glm::ivec3 dug)
{
    GameRuntime& g = m_game;
    const OuthouseDef& def = g.data.outhouse;
    if (!def.enabled || !g.state.has(def.wanted) || (g.state.hasPit && g.state.houseLogs > 0))
        return;
    const vf::game::CellQuery query = gameCellQuery();
    OuthouseDef begun = def; // (she does not let him dig all of it before she says no)
    begun.depth = 0.5f * def.depth;
    const auto hole = vf::game::findPit(query, dug, begun);
    if (!hole)
        return;
    vf::game::PitJudged judged = vf::game::judgePlace(query, hole->centre, def);
    const glm::vec3 at = vf::game::cellCentre(hole->centre);
    const float reach = def.half + def.back + 0.3f;
    for (const vf::game::WoodTree& t : g.wood) // (a stump is in the way as well)
        if (glm::distance(glm::vec2(t.foot.x, t.foot.z), glm::vec2(at.x, at.z)) < reach + t.radius)
            judged = { vf::game::PitPlace::Cramped };
    std::string no = vf::game::placeWords(def, judged);
    if (g.state.hasWell && glm::distance(glm::vec2(g.state.wellCentre.x, g.state.wellCentre.z),
                                         glm::vec2(hole->centre.x, hole->centre.z)) * vf::voxel::VOXEL < 6.f)
        no = def.well;
    if (!no.empty()) {
        if (no != g.houseNo || g.time - g.houseNoAt > kSaysAgain) {
            g.houseNo = no;
            g.houseNoAt = g.time;
            gameOuthouseWords(no, "");
            spdlog::info("game: no outhouse here ({})", int(judged.place));
        }
        return;
    }
    const auto pit = vf::game::findPit(query, dug, def);
    if (!pit) {
        if (!g.state.hasPit && g.state.tellOnce("outhouse_deeper"))
            gameMessage(def.deeper);
        return;
    }
    const bool first = !g.state.hasPit;
    g.state.hasPit = true;
    g.state.pit = *pit;
    if (!first)
        return;
    g.state.flags.insert("done:outhouse_pit");
    g.audio.play("pickup");
    gameMessage("The pit is deep enough. Now for the wood.");
    gameOuthouseWords(def.good, "");
    spdlog::info("game: outhouse pit found");
}

// The pit or the unfinished hut in view: offer to build in the next log.
void App::gameFindPit(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const OuthouseDef& def = g.data.outhouse;
    if (!def.enabled || !g.state.hasPit || outhouseStands() || g.nailing.on())
        return;
    const int laid = g.state.houseLogs, all = int(def.stages.size());
    glm::vec3 at = laid > 0 ? vf::game::outhouseAt(g.state.pit, def) : vf::game::cellCentre(g.state.pit.centre);
    const float high = laid < 1 ? 0.f : laid < 2 ? 0.2f : 1.f;
    if (!spotInView(at + glm::vec3(0.f, high, 0.f), 0.9f, ro, rd, g.data.reach + 0.6f))
        return;
    if (g.state.wholeLogs() > 0 && !g.state.canBuild(def))
        g.hint = g.state.missingFor(def);
    else if (g.state.wholeLogs() > 0) {
        g.targetSpot = 15;
        g.prompt = "Build in a log (" + std::to_string(laid + 1) + " of " + std::to_string(all) + ")";
    } else if (g.state.rounds > 0)
        g.hint = def.shortLogs;
    else
        g.hint = "The outhouse needs " + std::to_string(all - laid) + (all - laid == 1 ? " more log" : " more logs") +
                 " from the wood.";
}

void App::gameLayLog()
{
    GameRuntime& g = m_game;
    if (g.nailing.on() || !g.state.hasPit || outhouseStands() || !g.state.canBuild(g.data.outhouse) || !gameRaiseHouse(g.player.pos, false))
        return;
    g.nailing.t = 0.f;
    sophiaWitness("he built on the outhouse", g.player.pos);
}

// It is in its place: the hammer comes down on the nails.
void App::gameNailTick(float dt)
{
    GameRuntime& g = m_game;
    const bool leaves = glm::length(glm::vec2(g.player.vel.x, g.player.vel.z)) > 0.5f || g.player.inWater || g.staging || g.sitting;
    switch (vf::game::nailBlow(g.nailing, g.data.outhouse.blows, dt, leaves)) {
    case vf::game::NailBlow::Swings:
        g.swing = 0.f;
        break;
    case vf::game::NailBlow::Hits:
        g.audio.playOr("nail", "chop");
        break;
    case vf::game::NailBlow::None:
        break;
    }
}

// The next log goes into it, from `by`: his out of the backpack, or the one she has brought.
bool App::gameRaiseHouse(glm::vec3 by, bool hers)
{
    GameRuntime& g = m_game;
    const OuthouseDef& def = g.data.outhouse;
    if (!g.state.hasPit || outhouseStands())
        return false;
    if (g.state.houseLogs == 0) // its door looks at who lays the first
        g.state.pit.yaw = vf::game::doorTowards(g.state.pit, { by.x, by.z });
    const auto inside = [&](glm::vec3 feet, float room) {
        const glm::vec3 p = vf::game::worldToHouse(g.state.pit, def, feet);
        return std::max(std::abs(p.x), std::abs(p.z)) < def.half + room;
    };
    if (inside(g.player.pos, g.data.player.radius)) {
        if (!hers || g.time - g.building.told > 6.f)
            gameMessage(hers ? "You stand where Sophia wants to build." : "Step out of the way first.");
        g.building.told = g.time;
        return false;
    }
    if (!hers && m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size() &&
        inside(sophiaFeet(m_microBehaviours[size_t(m_sophiaMicro)]), 0.25f)) {
        gameMessage("Sophia stands in the way.");
        return false;
    }
    if (g.state.houseLogs == 0) {
        const vf::game::PitLevel level = vf::game::levelPit(gameCellQuery(), g.state.pit, def);
        std::vector<vf::voxel::StoreEdit> edits;
        const auto put = [&](const std::vector<glm::ivec3>& cells, vf::voxel::StoreEdit::Mode mode) {
            for (const glm::ivec3& c : cells) {
                vf::voxel::StoreEdit e;
                e.x = c.x, e.y = c.y, e.z = c.z;
                e.mode = mode;
                e.mat = 2; // earth
                e.terrain = true;
                edits.push_back(e);
            }
        };
        put(level.clear, vf::voxel::StoreEdit::Mode::Clear);
        put(level.fill, vf::voxel::StoreEdit::Mode::Set);
        gameCommit(edits);
    }
    if (!hers && !g.state.layWholeLog())
        return false;
    const OuthouseDef::Part& part = def.stages[size_t(g.state.houseLogs++)];
    gameStandOuthouse();
    const bool near = glm::distance(by, g.player.pos) < kHears;
    if (!hers || near) {
        g.audio.playOr("log", "pickup");
        if (part.tied)
            g.audio.playOr("rope", "chop");
    }
    std::string words = hers ? def.herWork : part.says;
    for (const int n : { g.state.houseLogs, int(def.stages.size()) })
        if (const size_t at = words.find("{}"); hers && at != std::string::npos)
            words.replace(at, 2, std::to_string(n));
    gameMessage(words);
    spdlog::info("game: outhouse log {} of {}{}", g.state.houseLogs, def.stages.size(), hers ? ", hers" : "");
    if (outhouseStands()) {
        g.state.flags.insert("done:outhouse");
        gameOuthouseWords(hers ? part.hers : def.thanks, "glad");
        g.mind.again[def.action] = 60.f; // and in a minute she tries it
    } else if (hers && near)
        gameOuthouseWords(part.hers, "");
    gameSave();
    return true;
}

// A knock at its shut door, in place of a stroke with what he holds.
bool App::gameKnock(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const Behaviour* door = outhouseDoor();
    if (!door || door->open || door->swing > 0.05f || !outhouseDoorAimed(aimedDoor(ro, rd, g.data.reach)))
        return false;
    if (g.knocked > kKnockLasts - 0.6f)
        return true; // (a knock, not a drum)
    g.audio.play("knock");
    g.knocked = kKnockLasts;
    if (g.mind.house.shut && g.houseAnswer <= 0.f && g.audio.mixer()->speaking().empty())
        g.houseAnswer = kAnswers;
    return true;
}

// He pulls at the door while she is in there. False when it opens like any other.
bool App::gameOuthouseTaken()
{
    GameRuntime& g = m_game;
    Behaviour* door = outhouseDoor();
    if (!door || !g.mind.house.shut || !outhouseDoorAimed(g.targetDoor))
        return false;
    door->shake = 0.7f;
    g.audio.play("rattle");
    const OuthouseDef& def = g.data.outhouse;
    const std::vector<std::string>& lines = g.knocked > 0.f && !def.again.empty() ? def.again : def.barges;
    if (!lines.empty() && g.audio.mixer()->speaking().empty()) {
        sophiaUtter(lines[g.mind.house.barged++ % lines.size()], "", "angry");
        sophiaNoteEvent(g.knocked > 0.f ? "he pulled at the door of the outhouse although she had answered his knock"
                                        : "he pulled at the door of the outhouse while she was in there, without knocking");
    }
    return true;
}

// Her visit: to the door, in, shut, a while, out again and shut. True when she is done.
bool App::sophiaOuthouse(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    const OuthouseDef& def = g.data.outhouse;
    SophiaMind::House& h = g.mind.house;
    Behaviour* door = outhouseDoor();
    if (!door)
        return true;
    if (!h.on) { // a new visit
        h.on = true;
        h.waited = h.shut = false;
        h.step = SophiaMind::House::Step::Going;
        h.t = 0.f;
    }
    using Step = SophiaMind::House::Step;
    const auto at = [&](float z) { return vf::game::houseToWorld(g.state.pit, def, { 0.f, 0.f, z }); };
    const glm::vec3 before = at(-def.half - kBefore), in = at(-0.28f);
    const glm::vec3 feet = sophiaFeet(b);
    const auto to = [&](Step s) { h.step = s, h.t = 0.f; };
    const auto stand = [&](glm::vec3 look) { // still, turned that way: how far she still is from it (rad)
        b.command = Behaviour::Command::Stop;
        b.hasHeadingTarget = false;
        const glm::vec2 way(look.x - feet.x, look.z - feet.z);
        b.converse(way);
        g.mind.lost = 0.f;
        return std::abs(std::remainder(std::atan2(way.x, way.y) - b.heading, 6.2831853f));
    };
    const glm::vec3 his = vf::game::worldToHouse(g.state.pit, def, g.player.pos);
    const bool hisIn = std::max(std::abs(his.x), std::abs(his.z)) < def.half && std::abs(his.y) < 1.f;
    h.t += dt;
    switch (h.step) {
    case Step::Going:
        if (sophiaWalkTo(i, b, dt, { before.x, before.z }, 0.3f, true, at(0.f).y - 0.05f))
            to(Step::Before);
        break;
    case Step::Before:
        stand(in);
        if (hisIn) { // he was quicker
            if (!h.waited && h.t > 1.f) {
                h.waited = true;
                sophiaUtter(def.waits, "");
            }
            break;
        }
        door->open = true;
        if (h.t > 0.4f && door->swing > 0.96f)
            to(Step::In);
        break;
    case Step::In:
        door->open = true;
        if (sophiaWalkTo(i, b, dt, { in.x, in.z }, kArrive, true, at(0.f).y + 0.12f))
            to(Step::Turning);
        break;
    case Step::Turning:
        if (stand(before) < 0.15f || h.t > 3.f) {
            door->open = false;
            if (door->swing <= 0.f) {
                h.shut = true;
                to(Step::Within);
                spdlog::info("game: sophia is in the outhouse");
            }
        }
        break;
    case Step::Within:
        stand(before);
        if (h.t > def.stays && g.audio.mixer()->speaking().empty()) {
            h.shut = false;
            to(Step::Opening);
        }
        break;
    case Step::Opening:
        stand(before);
        door->open = true;
        if (door->swing > 0.96f)
            to(Step::Out);
        break;
    case Step::Out:
        door->open = true;
        if (sophiaWalkTo(i, b, dt, { before.x, before.z }, 0.3f, true, at(0.f).y - 0.05f))
            to(Step::Shutting);
        break;
    case Step::Shutting:
        stand(in);
        door->open = false;
        if (door->swing <= 0.f || h.t > 4.f) {
            h.on = false;
            spdlog::info("game: sophia comes out of the outhouse");
            return true;
        }
        break;
    }
    return false;
}

} // namespace app
} // namespace vf
