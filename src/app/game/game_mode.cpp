// Game mode: start-up, the per-frame update that replaces the editor's camera
// and input slices, interaction and the effects on the world. Every rule comes
// from src/game/; every scenery fact comes from <scenery>/game.json.
#include "voxel/glb_mesh.hpp"
#include "app/app.hpp"
#include "app/game/player_work.hpp"

#include "app/sun_angles.hpp"
#include "app/ui/sun_time.hpp"
#include "app/world/store_overlay.hpp"
#include "game/gamepad.hpp"
#include "game/dig.hpp"
#include "game/well.hpp"
#include "voxel/micro_field.hpp"
#include "voxel/picking.hpp"
#include "voxel/worldfile.hpp"

#include <imgui.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "app/game/game_helpers.hpp"

namespace vf {
namespace app {


using namespace game_detail;

bool App::initGame()
{
    if (!m_args.game)
        return true;
    GameRuntime& g = m_game;
    g.root = vf::voxel::scenery::root();
    std::string err;
    if (!vf::game::loadGameData(g.root + "/game.json", g.data, err)) {
        spdlog::critical("game: {} (try ./play.sh or --scenery LighthouseIsle)", err);
        return false;
    }
    if (g.data.felling.enabled && !vf::game::loadWood(g.root + "/" + g.data.felling.trees, g.wood)) {
        spdlog::critical("game: cannot read the trees in '{}'", g.data.felling.trees);
        return false;
    }
    g.headless = m_args.selftest || m_args.smokeFrames > 0 || !m_args.shot.empty() ||
                 !m_args.shots.empty();
    const char* dir = getenv("VF_SAVE_DIR");
    const bool ownDir = dir && *dir;
    // the settings sit beside the slots and say which one is played
    g.saveBase = ownDir ? std::string(dir) : g.root + "/saves";
    g.settingsFile = g.saveBase + "/settings.json";
    vf::game::Settings chosen = g.settings;
    vf::game::loadSettings(g.settingsFile, chosen);
    // free the persistent embedding group before any GPU/world work
    gameUnloadEmbeddingModels();
    g.slot = chosen.saveSlot;
    g.saveDir = gameSlotDir(g.slot);

    if (m_args.newGame && !vf::game::retireSave(g.saveDir, "old")) {
        spdlog::critical("game: cannot set the old save aside - not starting over it");
        return false;
    }
    bool fresh = false;
    if (!gameReadSlot(g.saveDir, g.state, fresh))
        return false;
    // The startup load never reaches gameEnterState/sophiaMindReset, so take
    // the undigested-lines snapshot here too (sophiaKnows injects them until
    // the memory tick has made facts of them).
    g.mind.loadedUnread = g.state.sophiaUnread;
    g.prepareWorld = fresh;
    std::error_code ec;
    std::filesystem::create_directories(g.saveDir, ec);
    if (ec) {
        spdlog::critical("game: cannot create '{}': {}", g.saveDir, ec.message());
        return false;
    }
    // terrain edits of this game live in the save slot, never in the editor's
    // runtime_edits.vxw
    setOverlayPathOverride(g.saveDir + "/" + vf::game::kEditsFile);
    if (!gameRefreshProps())
        return false;
    g.state.advanceClock(g.data.clock, 0.f); // pull an odd saved time into the day
    // the player's own time of day, if any, before the first load bakes the
    // shadows (the other settings are applied once the engine is up)
    vf::game::Settings saved = g.settings;
    vf::game::loadSettings(g.settingsFile, saved);
    g.settings.timeOfDay = saved.timeOfDay;
    g.sceneryPrompt = g.data.sophiaChat.system;
    g.settings.sophiaPrompt = saved.sophiaPrompt;
    sophiaPromptApply();
    if (g.data.clock.enabled)
        gameApplyClock(); // before the first load, which bakes the shadows
    else if (g.state.night)
        setSunAngles(kSunNightElev, kSunNightAzim);
    g.scripted = getenv("VF_GAME_SCRIPT") != nullptr;
    if (g.scripted && !gameLoadScript(getenv("VF_GAME_SCRIPT")))
        return false;
    // test hook: VF_TEST_CONSOLE="commands; ..." as if typed into the open console
    if (const char* typed = getenv("VF_TEST_CONSOLE"); typed && !g.scripted) {
        g.console = true;
        gameConsoleRun(typed);
    }
    g.active = true;
    g.started = !fresh;
    g.screen = g.scripted ? GameScreen::Playing : GameScreen::Title;
    if (g.console) // (the console's test hook plays at once)
        g.screen = GameScreen::Playing;
    m_editActive = false;
    if (!gameLoadAudio())
        return false;
    if (!g.headless)
        g.audio.init();
    return true;
}

// Slot 1 is where the only save has always been; VF_SAVE_DIR is that folder
// itself, with the other slots inside it.

void App::gameApplyClock()
{
    if (!m_game.data.clock.enabled || m_args.sunSet)
        return;
    float elev = 0.f, azim = 0.f;
    sunAnglesForTime(m_game.settings.shownTime(m_game.state.clock), elev, azim);
    setSunAngles(elev, azim);
    // Where the shadows do not follow the sun (frame/relight.cpp), say how
    // stale the baked ones are: 1 at the bake's sun, 0 from 12 degrees off.
    if (sunShadowsMove()) {
        m_splatPass.setShadowFade(1.f);
        return;
    }
    const float off = glm::dot(glm::vec3(m_sunDir), m_surfelBakeSun);
    m_splatPass.setShadowFade(glm::smoothstep(std::cos(glm::radians(12.f)),
                                              std::cos(glm::radians(2.f)), off));
}

// The props that are still lying around become extra micro layers. game.json
// places a prop by its BASE CENTRE; the loader wants the min corner.

bool App::gameRefreshProps()
{
    GameRuntime& g = m_game;
    std::vector<vf::voxel::worldfile::WorldLayer> layers;
    for (const vf::game::PropDef& p : g.data.props) {
        // every prop is loaded, taken or not: gameSyncProps hides the taken ones
        glm::vec3 ext(0.f);
        if (p.file.ends_with(".glb")) {
            if (!vf::voxel::glbSize(g.root + "/" + p.file, ext)) {
                spdlog::critical("game: prop '{}': cannot load '{}'", p.id, p.file);
                return false;
            }
            ext *= p.scale > 0.f ? p.scale : 1.f;
            if (p.yawDeg != 0.f || p.tiltDeg != 0.f) { // the box of the turned model
                const glm::mat3 R = vf::voxel::worldfile::placementRotation(p.yawDeg, p.tiltDeg, 0.f);
                ext = glm::abs(R[0]) * ext.x + glm::abs(R[1]) * ext.y + glm::abs(R[2]) * ext.z;
            }
        } else {
            vf::voxel::WorldFileData file;
            vf::voxel::MicroField field;
            std::string err;
            if (!vf::voxel::worldfile::read(g.root + "/" + p.file, file) ||
                !vf::voxel::buildMicroField(file.voxels, file.meta, field, &err)) {
                spdlog::critical("game: prop '{}': cannot load '{}' {}", p.id, p.file, err);
                return false;
            }
            ext = field.extent();
        }
        const glm::vec3 corner = p.pos - glm::vec3(0.5f * ext.x, 0.0f, 0.5f * ext.z);
        vf::voxel::worldfile::WorldLayer l;
        l.file = p.file;
        l.role = "micro";
        l.name = "game:" + p.id;
        for (int c = 0; c < 3; ++c)
            l.pos[c] = corner[c];
        l.rotDeg = p.yawDeg;
        l.rotX = p.tiltDeg;
        l.scale = p.scale;
        if (p.decor)
            l.behaviour = "decor";
        layers.push_back(std::move(l));
    }
    for (const vf::game::ItemDef& item : g.data.items) {
        if (item.held.empty())
            continue;
        vf::voxel::worldfile::WorldLayer l;
        l.file = item.held;
        l.role = "micro";
        l.name = "game:held:" + item.id;
        for (int c = 0; c < 3; ++c)
            l.pos[c] = kHeldParking[c];
        layers.push_back(std::move(l));
    }
    if (!g.data.animals.hayHeld.empty()) { // the wisp he holds out to the animals
        vf::voxel::worldfile::WorldLayer l;
        l.file = g.data.animals.hayHeld;
        l.role = "micro";
        l.name = "game:held:hay";
        for (int c = 0; c < 3; ++c)
            l.pos[c] = kHeldParking[c];
        layers.push_back(std::move(l));
    }
    // What Sophia has in her hand, parked apart from the player's things (they
    // are the same models): one waiting instance per use, each in its slot.
    {
        int slot = 0;
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            for (const std::string* file : sophiaThings(a)) {
                if (file->empty())
                    continue;
                vf::voxel::worldfile::WorldLayer l;
                l.file = *file;
                l.role = "micro";
                l.name = "game:sophia_hand:" + a.id;
                for (int c = 0; c < 3; ++c)
                    l.pos[c] = kHeldParking[c] + (c == 2 ? sophiaSlotZ(slot) : 0.f);
                layers.push_back(std::move(l));
                ++slot;
            }
    }
    // Her bag, wherever it is: its bones take it there (sophia_bag.cpp).
    if (g.data.sophiaBag.enabled) {
        vf::voxel::worldfile::WorldLayer l;
        l.file = g.data.sophiaBag.model;
        l.role = "micro";
        l.name = "game:sophia_bag";
        for (const vf::voxel::worldfile::WorldLayer& her : m_layers.layers())
            if (her.name == "sophia" && her.scale > 0.f)
                l.scale = sophiaSize(her.scale);
        for (int c = 0; c < 3; ++c)
            l.pos[c] = kHeldParking[c] + (c == 2 ? kSophiaBagRow : 0.f);
        layers.push_back(std::move(l));
    }
    // What gets chopped open, parked the same way (player_work.cpp): each
    // model once, its halves twice.
    {
        const vf::game::ChoppingDef& c = g.data.chopping;
        const vf::game::FireDef::Roast& r = g.data.fire.roast; // (and the cob on its stick)
        const std::string* files[] = { &c.round, &c.roundHalf, &c.roundHalf,
                                       &c.coconut, &c.coconutHalf, &c.coconutHalf, &r.raw, &r.done,
                                       &r.stick, &r.cob, &r.bitten };
        for (int slot = 0; slot < int(std::size(files)); ++slot) {
            if (files[slot]->empty())
                continue;
            vf::voxel::worldfile::WorldLayer l;
            l.file = *files[slot];
            l.role = "micro";
            l.name = "game:chop:" + std::to_string(slot);
            for (int k = 0; k < 3; ++k)
                l.pos[k] = kHeldParking[k] + (k == 2 ? vf::app::chopSlotZ(slot) : 0.f);
            layers.push_back(std::move(l));
        }
    }
    // the fire's and the stove's flames, and the stove's chimney smoke: shown while they burn
    struct Shown { const std::string* file; glm::vec3 pos; const char* name; };
    const vf::game::FireDef& pit = g.data.fire;
    for (const Shown& sh : { Shown { &pit.flame, pit.flamePos, "game:fireflame" },
                             Shown { &pit.smoke, pit.smokePos, "game:firesmoke" },
                             Shown { &pit.pot.flame, pit.flamePos, "game:potflame" },
                             Shown { &pit.pot.model, pit.pot.pos, "game:pot" },
                             Shown { &pit.pot.full, pit.pot.pos, "game:potfull" },
                             Shown { &pit.pot.steam, pit.pot.steamPos, "game:potsteam" },
                             Shown { &g.data.stove.flame, g.data.stove.flamePos, "game:stoveflame" },
                             Shown { &g.data.stove.smoke, g.data.stove.smokePos, "game:stovesmoke" } }) {
        if (sh.file->empty())
            continue;
        glm::vec3 ext(0.f);
        if (!vf::voxel::glbSize(g.root + "/" + *sh.file, ext)) {
            spdlog::critical("game: cannot load '{}'", *sh.file);
            return false;
        }
        const glm::vec3 corner = sh.pos - glm::vec3(0.5f * ext.x, 0.f, 0.5f * ext.z);
        vf::voxel::worldfile::WorldLayer l;
        l.file = *sh.file;
        l.role = "micro";
        l.name = sh.name;
        for (int c = 0; c < 3; ++c)
            l.pos[c] = corner[c];
        l.enabled = true;
        layers.push_back(std::move(l));
    }
    {
        // The first-person body: arms and legs seen from the player's own
        // view. Parked like a held item; the behaviour feed in
        // updateMicroBehaviours pins it to the player every frame.
        vf::voxel::worldfile::WorldLayer l;
        l.file = "../../assets/models/player_body.glb";
        l.role = "micro";
        l.name = "game:playerbody";
        for (int c = 0; c < 3; ++c)
            l.pos[c] = kHeldParking[c];
        l.scale = playerSize(g.data.player.eye);
        l.behaviour = "grazer 2.2 1.2 1.0";
        // player_work.cpp, HandsLook
        // dressed, then the same six in his swim shorts
        for (const char* body : { "player_body", "player_swim" })
            for (const char* hands : { "left_open+right_open", "left_grip+right_grip", "left_open+right_grip",
                                       "left_hold+right_hold", "left_lace+right_open", "left_lace+right_grip" })
                l.looks.push_back(std::string(body) + "+" + hands);
        l.enabled = true;
        layers.push_back(std::move(l));
    }
    if (!gameOuthouseLayers(layers))
        return false;
    g.houseParts.clear();
    g.care.t = -1.f; // (the worlds are renumbered)
    g.heldWorld.clear(); // the worlds are renumbered by the reload
    g.propWorld.clear();
    m_extraMicroLayers = std::move(layers);
    m_microOverrides.clear();
    for (const vf::game::MachineDef& m : g.data.machines)
        if (!g.state.has(m.runsWhen))
            m_microOverrides[m.layer] = { m.brokenFile, "" };
    return true;
}

// Rebuild the micro objects after the set of props or machines changed. The
// frames in flight still read the old buffers, hence the wait.

void App::gameReloadMicro()
{
    vkDeviceWaitIdle(m_ctx.device());
    gameRefreshProps();
    loadMicroObjects();
    uploadLightSources(); // a lamp among the micro objects may have changed
}


vf::game::CellQuery App::gameCellQuery()
{
    auto& store = m_layers.store();
    const int n = store.latN();
    return [&store, n](int x, int y, int z) {
        vf::game::DigCell out;
        if (x < 0 || y < 0 || z < 0 || x >= n || y >= n || z >= n)
            return out;
        const vf::voxel::StoreCell c = store.cellAt(x, y, z);
        out.solid = c.solid;
        out.object = c.obj;
        out.mat = c.mat;
        return out;
    };
}

// World + the micro objects near `feet` (the full micro list is too much to
// test at every sample point).

bool App::dugRound(glm::vec3 feet)
{
    if (!m_layers.loaded())
        return false;
    constexpr float kStep = 0.2f, kReach = 0.6f; // (his half width and the next step)
    for (float y = 0.1f; y < m_game.data.player.height; y += kStep)
        for (float x = -kReach; x <= kReach + 1e-3f; x += kStep)
            for (float z = -kReach; z <= kReach + 1e-3f; z += kStep) {
                const glm::ivec3 c = vf::game::cellOf(feet + glm::vec3(x, y, z));
                if (m_layers.store().dugAt(c.x, c.y, c.z))
                    return true;
            }
    return false;
}

vf::voxel::SolidTest App::gameSolid(glm::vec3 feet)
{
    std::vector<size_t> near;
    const glm::vec3 lo = feet - glm::vec3(2.0f, 1.5f, 2.0f);
    const glm::vec3 hi = feet + glm::vec3(2.0f, 3.5f, 2.0f);
    for (size_t i = 0; i < m_microFields.size(); ++i) {
        // what swims gets out of a diver's way: solid, the shark crossing the
        // channel counted as ground grown around the body and lifted it out
        if (i < m_microBehaviours.size() && m_microBehaviours[i].active &&
            m_microBehaviours[i].kind == vf::voxel::MicroBehaviour::Kind::Swim)
            continue;
        // whoever is searching their own way is not in it
        if (int(i) == m_solidSkip)
            continue;
        if (m_solidSkipDoors && i < m_microBehaviours.size() && m_microBehaviours[i].active &&
            m_microBehaviours[i].kind == vf::voxel::MicroBehaviour::Kind::Hinge &&
            !m_microBehaviours[i].open && !doorLocked(int(i)))
            continue;
        // the first-person body rides at the player's own position: solid,
        // it would unstick-ratchet the player into the sky every frame
        if (i < m_microOccluders.size() &&
            m_microOccluders[i].layerFile == "../../assets/models/player_body.glb")
            continue;
        glm::vec3 a, b;
        if (microWorldBounds(i, a, b) && glm::all(glm::lessThanEqual(a, hi)) &&
            glm::all(glm::greaterThanEqual(b, lo)))
            near.push_back(i);
    }
    // An animal stands as a wall as high as the player, so nobody climbs or
    // jumps onto it. Where one has turned into the player, only the way further
    // towards its middle stays shut: stepping back out is always possible.
    struct Animal {
        size_t index;
        glm::vec2 centre;
        float keep; // nothing of the animal nearer its middle than this is entered
    };
    std::vector<Animal> animals;
    const float r = m_game.data.player.radius;
    for (const size_t i : near) {
        glm::vec3 a, b;
        if (!microWorldBounds(i, a, b))
            continue;
        const glm::vec2 centre(0.5f * (a.x + b.x), 0.5f * (a.z + b.z));
        bool inside = false;
        // (the -0.4 sample: feet hovering just above her top still count as
        // over her, so the keep-out shrinks instead of floating the player
        // at the animal test's height cap)
        // (on the same cell centres the body's own collision tests,
        // boxBlocked: three points a side missed her where she had walked
        // into a corner of his box, and the lift out of it carried him up
        // over her head and through the loft roof)
        const float V = vf::voxel::VOXEL;
        const int x0 = int(std::floor((feet.x - r) / V)), x1 = int(std::floor((feet.x + r) / V));
        const int z0 = int(std::floor((feet.z - r) / V)), z1 = int(std::floor((feet.z + r) / V));
        for (const float dy : { -0.4f, 0.1f, 0.9f, 1.6f })
            for (int x = x0; x <= x1 && !inside; ++x)
                for (int z = z0; z <= z1 && !inside; ++z)
                    inside = microAnimalAt(i, glm::vec3((float(x) + 0.5f) * V, feet.y + dy,
                                                        (float(z) + 0.5f) * V));
        const glm::vec2 own = glm::clamp(centre, glm::vec2(feet.x, feet.z) - r,
                                         glm::vec2(feet.x, feet.z) + r);
        animals.push_back({ i, centre,
                            inside ? glm::distance(own, centre) - 0.02f : 1e9f });
    }
    return [this, near, animals](const glm::vec3& p) {
        if (worldSolidAt(p))
            return true;
        for (const size_t i : near) {
            // Sophia is wall, never floor: her plain field solidity made the
            // player land and stand on her head/shoulders. She enters
            // through the animal wall below instead (keep-out cylinder at
            // her centre), so he can neither climb nor stand on her.
            if (int(i) == m_sophiaMicro)
                continue;
            if (microFieldSolidAt(i, p))
                return true;
        }
        for (const Animal& a : animals)
            if (glm::distance(glm::vec2(p.x, p.z), a.centre) < a.keep &&
                microAnimalAt(a.index, p))
                return true;
        return false;
    };
}


void App::gamePlacePlayer()
{
    GameRuntime& g = m_game;
    g.player = {};
    g.player.pos = g.state.pos;
    followSea(g.player.pos);
    if (!g.player.unstick(gameSolid(g.player.pos), g.data.player, 12.f, dugRound(g.player.pos))) {
        spdlog::warn("game: the saved position is inside solid ground - back to the start");
        g.player.pos = g.data.spawn;
        g.player.unstick(gameSolid(g.player.pos), g.data.player);
    }
    if (!m_args.camSet) {
        m_camera.pos = g.player.eyePos(g.data.player);
        m_camera.yaw = g.state.yaw;
        m_camera.pitch = g.state.pitch;
    }
    // The start: both still sitting where the sea left them, talking before anyone
    // gets up. (A move key stands the player, as at the fire.)
    if (g.data.openingSits && !m_args.camSet && !g.state.has("done:sophia_talk") &&
        glm::distance(glm::vec2(g.player.pos.x, g.player.pos.z), g.data.openingSeat) < 3.f) {
        const vf::voxel::SolidTest solid = gameSolid(g.player.pos);
        glm::vec3 seat(g.data.openingSeat.x, g.player.pos.y + 1.f, g.data.openingSeat.y);
        while (seat.y > g.player.pos.y - 2.f && !solid({ seat.x, seat.y - 0.05f, seat.z }))
            seat.y -= 0.05f;
        g.player.pos = g.sitPos = seat;
        g.sitYaw = glm::radians(g.data.openingYawDeg);
        g.sitting = true;
        g.player.settleView();
        m_camera.pos = seat + glm::vec3(0.f, g.data.player.eye * seatedEye(false), 0.f);
        m_camera.yaw = g.sitYaw;
        m_camera.pitch = -0.2f;
        g.openingTalkIn = g.data.openingTalkAfter;
        spdlog::info("game: the story opens with both sitting where the sea left them");
    }
    g.worldReady = true;
    spdlog::info("game: player at {:.2f} {:.2f} {:.2f}", g.player.pos.x,
                 g.player.pos.y, g.player.pos.z);
}

// One batch of voxel edits through the brush's own path, then persisted.

void App::gameCommit(std::vector<vf::voxel::StoreEdit>& edits)
{
    if (edits.empty())
        return;
    glm::vec2 lo(1e30f), hi(-1e30f);
    for (const vf::voxel::StoreEdit& e : edits) {
        const glm::vec3 w = vf::game::cellCentre({ e.x, e.y, e.z });
        lo = glm::min(lo, glm::vec2(w.x, w.z));
        hi = glm::max(hi, glm::vec2(w.x, w.z));
    }
    // ground foliage follows the new materials
    m_foliagePaintDirty = true;
    m_foliageRegion = glm::vec4(lo - 0.2f, hi + 0.2f);
    commitStoreEdits(edits, 2, " game");
    finishStroke();
    queueOverlaySave();
}

namespace {


std::vector<vf::voxel::StoreEdit> paintEdits(const std::vector<glm::ivec3>& cells, int mat)
{
    std::vector<vf::voxel::StoreEdit> out;
    out.reserve(cells.size());
    for (const glm::ivec3& c : cells) {
        vf::voxel::StoreEdit e;
        e.x = c.x;
        e.y = c.y;
        e.z = c.z;
        e.mode = vf::voxel::StoreEdit::Mode::Paint;
        e.mat = uint8_t(mat);
        out.push_back(e);
    }
    return out;
}

} // namespace

// Swap a region between its unlit and lit material.

void App::gamePaintRegion(const std::string& id, bool lit)
{
    const vf::game::RegionDef* r = m_game.data.region(id);
    if (!r)
        return;
    const auto cells = vf::game::planRegion(gameCellQuery(), vf::game::cellOf(r->min),
                                            vf::game::cellOf(r->max),
                                            lit ? r->unlit : r->lit);
    if (cells.empty())
        spdlog::warn("game: region '{}' holds no voxel of material {}", id,
                     lit ? r->unlit : r->lit);
    else
        spdlog::info("game: region '{}' {} ({} voxels)", id, lit ? "lit" : "dark",
                     cells.size());
    auto edits = paintEdits(cells, lit ? r->lit : r->unlit);
    gameCommit(edits);
}

// The game's changes to the authored world: lamps dark (or lit, when the save
// says so) and marks painted.

void App::gamePrepareWorld()
{
    GameRuntime& g = m_game;
    for (const vf::game::RegionDef& r : g.data.regions)
        gamePaintRegion(r.id, g.state.litRegions.count(r.id) != 0);
    for (const vf::game::MarkDef& m : g.data.marks) {
        const glm::ivec3 centre = vf::game::cellOf(m.center);
        const int half = std::max(1, int(std::lround(m.half / vf::voxel::VOXEL)));
        const int width = std::max(1, int(std::lround(m.width / vf::voxel::VOXEL)));
        const auto cells =
            m.shape == vf::game::MarkDef::Shape::Disk
                ? vf::game::planDisk(gameCellQuery(), centre, half)
                : vf::game::planCross(gameCellQuery(), centre, half, width);
        spdlog::info("game: mark at {:.1f} {:.1f} {:.1f} ({} voxels)", m.center.x,
                     m.center.y, m.center.z, cells.size());
        auto edits = paintEdits(cells, m.mat);
        gameCommit(edits);
    }
    g.prepareWorld = false;
    gameSave();
}


void App::gameMessage(const std::string& text)
{
    // What a voice says is not written on the screen (but for the subtitles); hers stands in the
    // chat window. His own lines he says right here.
    if (const std::string line = m_game.data.lineOf(text); !line.empty()) {
        if (m_game.data.sophiaSpeaks(line)) {
            m_game.chatLog.push_back({ "Sophia", m_game.data.words(text) });
            sophiaFeels({}, m_game.data.words(text));
            return;
        }
        const auto who = m_game.data.audio.lines.find(line);
        if (who != m_game.data.audio.lines.end() && who->second.speaker == "player")
            gameSpeak(line);
        if (const auto hint = m_game.data.audio.hints.find(line); hint != m_game.data.audio.hints.end())
            gameMessage(hint->second);
        return;
    }
    const float ttl = std::max(kMessageTime, 0.06f * float(text.size()));
    for (GameMessage& m : m_game.messages) {
        if (m.text == text) {
            m.ttl = ttl;
            return;
        }
    }
    m_game.messages.push_back({ text, ttl });
    if (m_game.messages.size() > 3)
        m_game.messages.erase(m_game.messages.begin());
    spdlog::info("game: message \"{}\"", text);
}


void App::gameApply(const std::vector<vf::game::Effect>& effects)
{
    using Kind = vf::game::Effect::Kind;
    GameRuntime& g = m_game;
    bool sunChanged = false, lampsChanged = false;
    for (const vf::game::Effect& e : effects) {
        if ((!e.when.empty() && !g.state.has(e.when)) ||
            (!e.unless.empty() && g.state.has(e.unless)))
            continue;
        switch (e.kind) {
        case Kind::Sound: g.audio.play(e.arg); break;
        case Kind::Message: gameMessage(e.arg); break;
        case Kind::Light:
        case Kind::Dark:
            gamePaintRegion(e.arg, e.kind == Kind::Light);
            lampsChanged = true;
            break;
        case Kind::Sun: sunChanged = true; break;
        case Kind::Win:
            g.winText += (g.winText.empty() ? "" : " ") + e.arg; // several: one after the other
            g.winDelay = 3.0f;
            spdlog::info("game: won");
            break;
        case Kind::Voice: gameSpeak(e.arg); break;
        case Kind::Flag:
        case Kind::Drink: // the meters are the state's own
        case Kind::Eat: break;
        case Kind::Stage: break; // staged in gameUse, which knows the layer
        case Kind::Order: sophiaOrder(e.arg); break;
        }
    }
    gameSave();
    if (lampsChanged) { // the bounced light of the lamps just switched on
        vkDeviceWaitIdle(m_ctx.device());
        uploadLightSources();
    }
    // With a day clock the night simply comes on (advanceClock). Without one
    // the sun jumps, which rebuilds the world to rebake its shadows. Last: the
    // reload re-reads the overlay the effects above just queued.
    if (sunChanged && !g.data.clock.enabled) {
        setSunPhase(g.state.night);
        g.reloadPending = true;
    }
}

// What the crosshair is on, within reach and not behind geometry.

void App::gameDig()
{
    GameRuntime& g = m_game;
    const glm::vec3 ro = m_camera.pos, rd = m_camera.forward();
    if (g.nailing.on() || gameKnock(ro, rd))
        return;
    const vf::voxel::PickHit hit = vf::voxel::rayPickStore(m_layers.store(), ro, rd, g.data.reach);
    const bool inReach = hit.hit && hit.dist <= g.data.reach;
    // A tool is never used on an animal, nor on her: he says so and does not strike.
    const float upTo = inReach ? hit.dist : g.data.reach;
    const float her = figureOnRay(m_sophiaFile, ro, rd);
    const bool atHer = her >= 0.f && her <= upTo;
    if (atHer || animalOnRay(ro, rd, upTo)) {
        const char* const no = atHer ? "refuse_her" : "refuse";
        if (!g.data.audio.say.count(no))
            gameMessage(g.data.animalRefusal);
        spdlog::info("game: no stroke, {} is in the way", atHer ? "she" : "an animal");
        gameSay(no, 25.f);
        return;
    }
    if (g.swing > 0.8f * kStrokeSeconds) {
        g.swing = 0.f; // the tool in the hand swings
        std::vector<vf::game::Effect> warnings;
        g.state.tireStroke(g.data.needs, warnings);
        for (const vf::game::Effect& e : warnings)
            gameMessage(e.arg);
    }
    const std::string tool = g.state.heldTool(g.data);
    if (tool.empty()) {
        gameMessage(g.state.tools(g.data).empty() ? "You have nothing to work with yet."
                                                  : "Your hands are empty. Open the bag (I) "
                                                    "or press 1 to take a tool.");
        return;
    }
    if (tool == "chop") { // the axe works at a chopping block and in the wood
        if (gameChop(ro, rd) || gameFell(ro, rd))
            g.digCooldown = kStrokeSeconds; // one log blow per swing
        else
            g.audio.play("click");
        return;
    }
    if (!g.data.felling.saw.empty() && tool == g.data.felling.saw) { // the saw at a trunk that lies
        if (gameFell(ro, rd))
            g.digCooldown = kStrokeSeconds;
        else
            g.audio.play("click");
        return;
    }
    if (!inReach)
        return;
    // The spade takes the soft ground; the pickaxe that and the rock.
    const bool pick = tool == "pick";
    std::set<int> diggable;
    for (const vf::game::SurfaceDef& s : g.data.surfaces)
        if (s.diggable || (pick && s.hard))
            diggable.insert(s.mat);
    const vf::game::DigPlan plan = vf::game::planDig(
        gameCellQuery(), hit.voxel, pick ? g.data.pickDiameter : g.data.digDiameter, diggable,
        g.data.digRough);
    // He digs in silence: what he has to say about it he says once in the whole game.
    const auto remark = [&](const char* what) {
        if (g.state.tellOnce(what))
            gameSay(what, 0.f);
    };
    if (plan.cells.empty()) {
        g.audio.playOr(plan.refused > 0 ? (pick ? "pick_stone" : "dig_blocked") : "click", "click");
        if (plan.refused > 0 && pick)
            remark("too_hard");
        else if (plan.refused > 0)
            gameMessage("The spade can't dig this. Rock needs a pickaxe.");
        return;
    }
    std::vector<vf::voxel::StoreEdit> edits;
    edits.reserve(plan.cells.size());
    for (const glm::ivec3& c : plan.cells) {
        vf::voxel::StoreEdit e;
        e.x = c.x;
        e.y = c.y;
        e.z = c.z;
        e.mode = vf::voxel::StoreEdit::Mode::Clear;
        edits.push_back(e);
    }
    gameCommit(edits);
    for (const auto& [mat, n] : plan.removed)
        if (const vf::game::SurfaceDef* s = g.data.surface(mat))
            g.state.resources[s->name] += n;
    // the ground that most of it was says how the stroke sounds
    int most = 0;
    std::string ground = "grass";
    for (const auto& [mat, n] : plan.removed)
        if (const vf::game::SurfaceDef* s = g.data.surface(mat); s && n > most)
            most = n, ground = s->sound;
    g.audio.playOr((pick ? "pick_" : "dig_") + ground, pick && ground == "stone" ? "stone" : "dig");
    // rock broken loose gives stones: every few blows one
    bool rock = false;
    for (const auto& [mat, n] : plan.removed)
        rock |= n > 0 && std::find(g.data.quarry.mats.begin(), g.data.quarry.mats.end(), mat) !=
                             g.data.quarry.mats.end();
    if (pick && rock) {
        int mat = -1;
        for (const auto& [m, n] : plan.removed)
            if (n > 0 && std::find(g.data.quarry.mats.begin(), g.data.quarry.mats.end(), m) !=
                             g.data.quarry.mats.end())
                mat = m;
        if (g.state.strikeRock(g.data.quarry, mat)) {
            g.audio.play("pickup");
            gameMessage("A stone breaks loose (" + std::to_string(g.state.stones) + " of " +
                        std::to_string(g.data.quarry.need) + ").");
        }
        if (g.state.stones >= g.data.quarry.need)
            remark("stones_enough");
    }
    spdlog::info("game: dug {} voxels with the {}", plan.cells.size(), tool);
    gameCheckWell(hit.voxel, plan.removed);
    gameCheckPit(hit.voxel);
    gameSave();
}


void App::gameDrink()
{
    GameRuntime& g = m_game;
    if (g.state.drinkBottle()) {
        g.audio.playOr("drink", "click");
        gameMessage(sophiaSharedDrink() ? "Cool, fresh water. You hand Sophia the bottle, and she drinks too."
                                        : "Cool, fresh water.");
        sophiaWitness("he drank from his bottle", g.player.pos);
        gameSave();
    } else if (g.state.has("item:bottle")) {
        gameMessage(g.state.bottleHers() ? "Sophia has the bottle. Ask her for it." : g.state.emptyBottle(g.data));
    }
}

// He holds a cob into the flames on his stick; `forHer`: the item he means for her.
void App::gameHoldCob(const std::string& forHer)
{
    GameRuntime& g = m_game;
    g.roastT = 0.f;
    g.offerT = -1.f;
    g.offered = g.offerWalk = false;
    g.offerStep = 0.f;
    g.roastFor = forHer;
    g.audio.play("pickup");
    gameMessage(g.data.fire.roast.message);
    spdlog::info("game: holding a cob into the fire{}", forHer.empty() ? "" : " for sophia");
}

// F: break open a coconut with the pickaxe, or grill a cob at the burning fire.

void App::gameBite(const std::string& id)
{
    GameRuntime& g = m_game;
    const std::string eaten = g.state.hunger < 0.97f ? g.state.bite(g.data, id) : std::string();
    if (eaten.empty()) {
        gameMessage("You are not hungry.");
        return;
    }
    const vf::game::ItemDef* item = g.data.item(eaten);
    g.audio.playOr("eat", "pickup");
    gameMessage(item && !item->eatMessage.empty() ? item->eatMessage : "You eat it raw.");
    spdlog::info("game: he eats '{}' raw, food {:.2f}", eaten, g.state.hunger);
    gameSyncProps();
    gameSave();
}

void App::gameEat()
{
    GameRuntime& g = m_game;
    const vf::game::FireDef& fire = g.data.fire;
    const bool atFire =
        fire.enabled && glm::distance(g.player.pos, fire.pos) <= fire.radius + 1.2f;
    std::string eaten;
    if (g.nutT >= 0.f || g.roastT >= 0.f || (!g.player.onTrunk && playerBreakNut()))
        return;
    if (atFire && !fire.roast.raw.empty() && !g.player.onTrunk && !g.player.inWater && g.state.fireBurns()) {
        const bool cob = std::any_of(g.state.inventory.begin(), g.state.inventory.end(), [&](const std::string& id) {
            const vf::game::ItemDef* item = g.data.item(id);
            return item && item->meal && item->cook;
        });
        if (cob && !g.state.canRoast(g.data)) { // a stick to hold it with
            g.audio.play("click");
            gameMessage(fire.roast.missing);
            return;
        }
        if (cob) {
            gameHoldCob();
            return;
        }
    }
    if (!g.player.onTrunk && g.state.openMeal(g.data, atFire, &eaten)) {
        const vf::game::ItemDef* item = g.data.item(eaten);
        g.audio.playOr("eat", item && item->cook ? "pickup" : "step_stone");
        gameMessage(item && !item->eatMessage.empty() ? item->eatMessage : "You eat it.");
        gameSay("eat_" + eaten, 20.f); // e.g. eat_corn: the grilled cob
        sophiaSharedMeal();
        gameSave();
    } else if (!g.player.onTrunk && g.state.bites(g.data) > 0) {
        gameBite();
    } else if (!g.player.onTrunk) {
        bool corn = false, nut = false;
        for (const std::string& id : g.state.inventory)
            if (const vf::game::ItemDef* item = g.data.item(id); item && item->meal)
                (item->cook ? corn : nut) = true;
        if (corn && !atFire)
            gameMessage("Grill the corn over a fire first.");
        else if (nut && !g.state.can("pick"))
            gameMessage("You need the pickaxe to break the coconut open.");
        else if (!corn && !nut)
            gameMessage("You carry nothing to eat.");
    }
}


// Other clothes, another condition: each model that has several textures shows
// the one the last entry of game.json's "variants" with a holding flag names.
void App::gameSyncVariants()
{
    for (MicroVariants& m : m_microVariants) {
        // "game:axe" is the prop "axe", "game:held:axe" the axe in the hand,
        // "game:playerbody" the player ("player")
        std::string_view layer = m.layer;
        for (const std::string_view prefix : { std::string_view("game:held:"), std::string_view("game:") })
            if (layer.starts_with(prefix)) {
                layer.remove_prefix(prefix.size());
                break;
            }
        if (m.layer == "game:playerbody")
            layer = "player";
        const std::string* name = vf::game::pickVariant(m_game.data, m_game.state, layer);
        int want = m.standing;
        if (name) {
            const auto it = std::find(m.names.begin(), m.names.end(), *name);
            if (it == m.names.end()) {
                // A game.json entry can name a texture the model does not
                // carry (a variant shipped in the manifest before the GLB
                // that has it): fall back to the standing one, but SAY so
                // once - silently dressing her in standard cost a review.
                static std::vector<std::string> warned;
                if (std::find(warned.begin(), warned.end(), m.layer + ":" + *name) == warned.end()) {
                    warned.push_back(m.layer + ":" + *name);
                    spdlog::warn("game: '{}' should wear '{}' but its model has no texture "
                                 "of that name - showing the standard one (compare game.json "
                                 "\"variants\" with the file's KHR_materials_variants)",
                                 m.layer, *name);
                }
                want = m.standing;
            } else
                want = int(it - m.names.begin());
        }
        if (want == m.shown)
            continue;
        m.shown = want;
        m_microSvoPass.setGlbVariant(m.world, want);
        spdlog::info("game: '{}' wears '{}' (world {}, sophia {})", m.layer,
                     want >= 0 ? m.names[size_t(want)] : std::string("its standard texture"),
                     m.world, m_sophiaMicro);
    }
}

void App::gameSyncProps()
{
    GameRuntime& g = m_game;
    if (g.propWorld.empty()) {
        for (const vf::game::PropDef& p : g.data.props) {
            if (!g.data.itemForProp(p.id) && !p.held)
                continue;
            for (size_t i = 0; i < m_microOccluders.size(); ++i) {
                const vf::voxel::MicroOccluder& o = m_microOccluders[i];
                const glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                                     0.5f * (o.aabbMin.z + o.aabbMax.z));
                if (o.layerFile == p.file && glm::distance(base, p.pos) <= 0.5f)
                    g.propWorld[p.id] = i;
            }
        }
        if (g.propWorld.empty())
            return;
    }
    for (const auto& [id, index] : g.propWorld) {
        const vf::game::ItemDef* item = g.data.itemForProp(id);
        const vf::game::PropDef* prop = g.data.prop(id);
        const bool held = prop && prop->held;
        if ((!item && !held) || index >= m_microOccluders.size())
            continue;
        if (m_microHidden.size() <= index)
            m_microHidden.resize(m_microOccluders.size(), 0);
        const bool hide = held ? !g.mind.towelUp
                               : gameItemGone(*item) || (!item->until.empty() && !g.state.has(item->until));
        if (bool(m_microHidden[index]) == hide)
            continue;
        m_microHidden[index] = hide;
        // its shadow goes with it: leave it out of the sun test and test again
        // (what is only ever held up has none where it is kept)
        if (const bool casts = !hide && !held; !held || m_microOccluders[index].castsBaked != casts) {
            m_furnitureCells.reset();
            m_microOccluders[index].castsBaked = casts;
            m_relightOccludersStale = true;
            m_sunSweep.invalidate();
            m_meshSweep.invalidate();
        }
        const vf::voxel::MicroOccluder& o = m_microOccluders[index];
        const glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                             0.5f * (o.aabbMin.z + o.aabbMax.z));
        m_microSvoPass.setWorldAnimation(index, hide ? glm::vec3(0.f, -400.f, 0.f) : glm::vec3(0.f),
                                         glm::mat3(1.f), base, hide);
    }
}

// The lamps on the island's wires are dark until there is power, their light with them.
void App::gameSyncPower()
{
    const vf::game::PowerDef& power = m_game.data.power;
    const bool off = !power.when.empty() && !m_game.state.has(power.when);
    if (m_microOccluders.empty() || int(off) == m_powerOff)
        return;
    m_powerOff = off;
    m_microDark.assign(m_microOccluders.size(), 0);
    size_t lamps = 0;
    for (size_t i = 0; i < m_microOccluders.size(); ++i) {
        const bool lamp = std::find(power.lamps.begin(), power.lamps.end(), m_microOccluders[i].layerFile) !=
                          power.lamps.end();
        m_microDark[i] = lamp && off;
        lamps += lamp;
        m_microSvoPass.setWorldDark(i, m_microDark[i] != 0);
    }
    spdlog::info("game: {} lamps {}", lamps, off ? "dark, there is no power" : "lit");
    if (!lamps)
        return;
    vkDeviceWaitIdle(m_ctx.device());
    uploadLightSources();
}

// The tool in the right hand and the torch in the left: each a micro object
// parked high over the sea and moved in front of the camera by its animation
// transform (the same one that walks the animals). A blow swings it.
// What her job puts in her right hand. The tool swings with the arm, gripped
// near the end of its haft; what she brings back stays level.

} // namespace app
} // namespace vf
