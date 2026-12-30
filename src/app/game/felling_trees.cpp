// Felling the trees of the wood: the blows, the fall, the logs he takes. The rules are in
// game/felling.hpp; here they meet the world (its cells, the leaf cards, who stands about).
#include "app/app.hpp"

#include "game/dig.hpp"
#include "voxel/micro_field.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include "app/game/game_helpers.hpp"

namespace vf {
namespace app {

using namespace game_detail;
using vf::game::FelledTree;
using vf::game::WoodCell;
using vf::game::WoodTree;

namespace {

const WoodTree* treeOf(const std::vector<WoodTree>& wood, int id)
{
    const auto it = std::find_if(wood.begin(), wood.end(), [id](const WoodTree& t) { return t.id == id; });
    return it == wood.end() ? nullptr : &*it;
}

FelledTree* felledOf(std::vector<FelledTree>& felled, int id)
{
    const auto it = std::find_if(felled.begin(), felled.end(), [id](const FelledTree& f) { return f.tree == id; });
    return it == felled.end() ? nullptr : &*it;
}

} // namespace

void App::gameDressTree(const FelledTree& f, float fall)
{
    const WoodTree* t = treeOf(m_game.wood, f.tree);
    if (!t || size_t(t->first + t->cards) > m_treeCardsMade.size() || m_treeCards.size() != m_treeCardsMade.size())
        return;
    std::vector<vf::voxel::GrassCard> cards = vf::game::dressTree(
        m_game.data.felling, *t, std::span(m_treeCardsMade).subspan(size_t(t->first), size_t(t->cards)), f, fall,
        m_game.state.hoursLived());
    m_game.dressed.insert(f.tree);
    std::copy(cards.begin(), cards.end(), m_treeCards.begin() + t->first);
    m_furPass.updateLeafCards(size_t(t->first), std::move(cards));
}

void App::gameDressWood()
{
    std::set<int> touched;
    for (const FelledTree& f : m_game.state.felled) {
        gameDressTree(f, 1.f);
        touched.insert(f.tree);
    }
    for (const int id : m_game.dressed) // of another game: here it still stands
        if (!touched.count(id))
            gameDressTree({ .tree = id }, 0.f);
    m_game.dressed = std::move(touched);
    m_game.sprouted = m_game.state.hoursLived();
}

// The tree's wood in the world: from one set of cells to another.
void App::gameWoodCells(const std::vector<WoodCell>& was, const std::vector<WoodCell>& now)
{
    const auto less = [](const glm::ivec3& a, const glm::ivec3& b) {
        return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
    };
    std::map<glm::ivec3, int, decltype(less)> old(less), next(less);
    for (const WoodCell& c : was)
        old.emplace(c.at, c.mat);
    for (const WoodCell& c : now)
        next.emplace(c.at, c.mat);
    const vf::game::CellQuery query = gameCellQuery();
    std::vector<vf::voxel::StoreEdit> edits;
    for (const auto& [at, mat] : old) {
        const vf::game::DigCell c = query(at.x, at.y, at.z);
        if (next.count(at) || !c.solid || !c.object || c.mat != mat)
            continue;
        vf::voxel::StoreEdit e;
        e.x = at.x, e.y = at.y, e.z = at.z;
        e.mode = vf::voxel::StoreEdit::Mode::Clear;
        edits.push_back(e);
    }
    for (const auto& [at, mat] : next) {
        if (old.count(at) || query(at.x, at.y, at.z).solid) // (what lies in the ground stays out of it)
            continue;
        vf::voxel::StoreEdit e;
        e.x = at.x, e.y = at.y, e.z = at.z;
        e.mat = uint8_t(mat);
        edits.push_back(e);
    }
    gameCommit(edits);
}

std::string App::gameInTheWay(const WoodTree& tree, float yaw) const
{
    using Kind = vf::voxel::MicroBehaviour::Kind;
    const glm::vec2 from(tree.foot.x, tree.foot.z), way(std::sin(yaw), std::cos(yaw));
    for (size_t i = 0; i < m_microBehaviours.size() && i < m_microOccluders.size(); ++i) {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[i];
        if (!b.active || b.kind != Kind::Grazer || m_microOccluders[i].layerFile == "../../assets/models/player_body.glb")
            continue;
        const glm::vec3 at = b.toWorld(b.rig.center);
        const glm::vec2 to = glm::vec2(at.x, at.z) - from;
        const float along = glm::dot(to, way);
        if (at.y > tree.foot.y + 4.f || along < -0.3f || along > tree.height + 0.5f ||
            glm::length(to - way * along) > (along > 0.4f * tree.height ? 2.0f : 1.0f))
            continue;
        const std::string& say = int(i) == m_sophiaMicro ? m_game.data.felling.her : m_game.data.felling.animal;
        return say.empty() ? "Not now." : say;
    }
    return {};
}

bool App::gameFell(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const vf::game::FellingDef& def = g.data.felling;
    const std::string held = g.state.heldTool(g.data);
    if (!def.enabled || (held != def.ability && (def.saw.empty() || held != def.saw)))
        return false;
    const vf::game::TreeAim aim = vf::game::aimAtTree(def, g.wood, g.state.felled, ro, rd, g.data.reach);
    if (aim.tree < 0)
        return false;
    const WoodTree& tree = g.wood[size_t(aim.tree)];
    if (std::any_of(g.falling.begin(), g.falling.end(), [&](const auto& k) { return k.tree == tree.id; }))
        return true;
    FelledTree* f = felledOf(g.state.felled, tree.id);
    if (const std::string wants = vf::game::toolFor(def, f ? *f : FelledTree {}); wants != held) {
        if (wants == def.saw && !def.saw.empty() && !g.state.can(def.saw))
            gameMessage(def.sawMissing);
        return false; // (what it wants stands under the crosshair: gameFindTree)
    }
    const vf::game::CellQuery query = gameCellQuery();
    const auto leafOrWood = [&](int mat) {
        return std::any_of(tree.cells.begin(), tree.cells.end(), [mat](const WoodCell& c) { return c.mat == mat; });
    };
    const auto ground = [&](float x, float z) { // under the trees
        glm::ivec3 c = vf::game::cellOf({ x, tree.foot.y + 4.f, z });
        for (; c.y > 0; --c.y)
            if (const vf::game::DigCell k = query(c.x, c.y, c.z); k.solid && !(k.object && leafOrWood(k.mat)))
                return vf::game::cellCentre(c).y + 0.05f;
        return tree.foot.y;
    };
    if (!f) { // the first blow settles which way it will go
        std::vector<WoodTree> standing;
        for (const WoodTree& t : g.wood)
            if (const FelledTree* other = felledOf(g.state.felled, t.id); !other || !other->down)
                standing.push_back(t);
        std::vector<size_t> near; // the solid things about it
        for (size_t i = 0; i < m_microFields.size(); ++i) {
            glm::vec3 a, b;
            const bool alive = i < m_microBehaviours.size() && m_microBehaviours[i].active;
            if (!alive && microWorldBounds(i, a, b) && a.x < tree.foot.x + tree.height && b.x > tree.foot.x - tree.height &&
                a.z < tree.foot.z + tree.height && b.z > tree.foot.z - tree.height)
                near.push_back(i);
        }
        const auto blocked = [&](glm::vec3 p) {
            const glm::ivec3 c = vf::game::cellOf(p);
            const vf::game::DigCell k = query(c.x, c.y, c.z);
            return (k.solid && !(k.object && leafOrWood(k.mat))) ||
                   std::any_of(near.begin(), near.end(), [&](size_t i) { return microFieldSolidAt(i, p); });
        };
        const glm::vec2 from(ro.x - tree.foot.x, ro.z - tree.foot.z);
        g.state.felled.push_back({ .tree = tree.id,
                                   .away = vf::game::fallAway(tree, std::atan2(-from.x, -from.y), standing, ground, blocked) });
        f = &g.state.felled.back();
    }
    if (!f->down && f->blows + 1 >= def.blows) // look before the last one
        if (const std::string way = gameInTheWay(tree, f->away); !way.empty()) {
            gameMessage(way);
            return false;
        }
    const std::vector<WoodCell> was = vf::game::cellsNow(def, tree, *f, false);
    const vf::game::Blow blow = vf::game::strikeTree(def, *f);
    if (blow == vf::game::Blow::None)
        return false;
    spdlog::info("game: tree {}: blow {}, {} cuts", tree.id, f->blows, f->cuts);
    if (held == def.saw)
        g.audio.playOr("saw", "chop");
    else
        g.audio.play("chop");
    if (blow == vf::game::Blow::Falls) {
        vf::game::layDown(def, tree, f->away, ground, *f);
        f->at = g.state.hoursLived();
        g.falling.push_back({ tree.id, 0.f });
        g.audio.playOr("tree_fall", "log");
        spdlog::info("game: tree {} falls towards {:.0f} deg", tree.id, double(glm::degrees(f->away)));
    }
    gameDressTree(*f, blow == vf::game::Blow::Falls ? 0.f : 1.f);
    const std::vector<WoodCell> now = vf::game::cellsNow(def, tree, *f, blow == vf::game::Blow::Falls);
    if (now.size() != was.size())
        gameWoodCells(was, now);
    if (blow == vf::game::Blow::Parted)
        g.audio.playOr("log", "step_wood");
    gameSave();
    return true;
}

void App::gameWoodTick(float dt)
{
    GameRuntime& g = m_game;
    const vf::game::FellingDef& def = g.data.felling;
    for (auto it = g.falling.begin(); it != g.falling.end();) {
        it->t += dt;
        const WoodTree* tree = treeOf(g.wood, it->tree);
        const FelledTree* f = felledOf(g.state.felled, it->tree);
        if (!tree || !f) {
            it = g.falling.erase(it);
            continue;
        }
        gameDressTree(*f, vf::game::fallen(def, it->t));
        if (it->t < def.fallSeconds) {
            ++it;
            continue;
        }
        it = g.falling.erase(it); // it lies: its wood is in the world again
        gameWoodCells(vf::game::cellsNow(def, *tree, *f, true), vf::game::cellsNow(def, *tree, *f, false));
        sophiaWitness("he felled a tree in the wood with the axe", tree->foot);
        gameSave();
    }
    // the shoots of the stumps, a little every hour
    if (g.falling.empty() && std::abs(g.state.hoursLived() - g.sprouted) > 1.f)
        gameDressWood();
}

void App::gameFindTree(glm::vec3 ro, glm::vec3 rd)
{
    GameRuntime& g = m_game;
    const vf::game::FellingDef& def = g.data.felling;
    if (!def.enabled || !g.falling.empty())
        return;
    const vf::game::TreeAim aim = vf::game::aimAtTree(def, g.wood, g.state.felled, ro, rd, g.data.reach);
    if (aim.tree < 0)
        return;
    const int id = g.wood[size_t(aim.tree)].id;
    if (aim.log >= 0) {
        g.prompt = def.prompt + " (" + std::to_string(g.state.rounds) + " / " + std::to_string(g.data.chop.carry) + ")";
        g.targetSpot = 14;
        g.targetTree = id;
        g.targetLog = aim.log;
    } else if (const std::string held = g.state.heldTool(g.data); held == def.ability || (!def.saw.empty() && held == def.saw)) {
        const FelledTree* f = felledOf(g.state.felled, id);
        const std::string wants = vf::game::toolFor(def, f ? *f : FelledTree {});
        if (wants.empty())
            return;
        if (wants != held)
            g.hint = wants == def.ability    ? "This is work for the axe."
                     : g.state.can(def.saw) ? "Take the saw to it."
                                            : def.sawMissing;
        else
            g.hint = !f || !f->down               ? "Hold the left mouse button to fell the tree."
                     : !vf::game::limbed(def, *f) ? "Hold the left mouse button to clear off the branches."
                                                  : "Hold the left mouse button to cut the trunk into logs.";
    }
}

// A log of a felled tree is carried off, or lies where it was again.
void App::gameMoveLog(int id, int log, bool away)
{
    const vf::game::FellingDef& def = m_game.data.felling;
    FelledTree* f = felledOf(m_game.state.felled, id);
    const WoodTree* tree = treeOf(m_game.wood, id);
    if (!f || !tree || log < 0 || log >= def.logs)
        return;
    const std::vector<WoodCell> was = vf::game::cellsNow(def, *tree, *f, false);
    f->taken = away ? f->taken | 1 << log : f->taken & ~(1 << log);
    gameDressTree(*f, 1.f);
    gameWoodCells(was, vf::game::cellsNow(def, *tree, *f, false));
}

// The middle of that log, and the way it lies.
bool App::gameLogAt(int id, int log, glm::vec3& mid, glm::vec3& along)
{
    const vf::game::FellingDef& def = m_game.data.felling;
    const FelledTree* f = felledOf(m_game.state.felled, id);
    const WoodTree* tree = treeOf(m_game.wood, id);
    if (!f || !tree || !vf::game::logLoose(def, *f, log))
        return false;
    const vf::game::Stem s = vf::game::lyingStem(def, *tree, *f);
    mid = glm::mix(s.a, s.b, (float(log) + 0.5f) / float(def.logs));
    along = glm::normalize(s.b - s.a);
    return true;
}

// A tree felled and sawn up at once, for the scripts.
bool App::gameSawnTree(int id)
{
    const vf::game::FellingDef& def = m_game.data.felling;
    const WoodTree* tree = treeOf(m_game.wood, id);
    if (!def.enabled || !tree || felledOf(m_game.state.felled, id))
        return false;
    FelledTree f { .tree = id };
    const std::vector<WoodCell> was = vf::game::cellsNow(def, *tree, f, false);
    for (int k = 0; k < 200 && !vf::game::toolFor(def, f).empty(); ++k)
        if (vf::game::strikeTree(def, f) == vf::game::Blow::Falls)
            vf::game::layDown(def, *tree, f.away, [&](float x, float z) { return terrainTopAt(x, z); }, f);
    f.at = m_game.state.hoursLived();
    m_game.state.felled.push_back(f);
    gameDressTree(f, 1.f);
    gameWoodCells(was, vf::game::cellsNow(def, *tree, f, false));
    return true;
}

void App::gameTakeLog()
{
    GameRuntime& g = m_game;
    const vf::game::FellingDef& def = g.data.felling;
    const vf::game::ChopDef& chop = g.data.chop;
    FelledTree* f = felledOf(g.state.felled, g.targetTree);
    const WoodTree* tree = treeOf(g.wood, g.targetTree);
    if (!f || !tree || !vf::game::logLoose(def, *f, g.targetLog))
        return;
    for (const std::string& n : chop.pileNeeds)
        if (!g.state.has(n)) {
            g.audio.play("click");
            gameMessage(chop.pileMissing);
            return;
        }
    if (g.state.rounds >= chop.carry) {
        gameMessage(chop.pileFull);
        return;
    }
    gameMoveLog(g.targetTree, g.targetLog, true);
    g.state.takeWholeLog();
    g.audio.playOr("log", "pickup");
    gameMessage("You load a log into your backpack (" + std::to_string(g.state.rounds) + " of " +
                std::to_string(chop.carry) + ").");
    gameSave();
}

} // namespace app
} // namespace vf
