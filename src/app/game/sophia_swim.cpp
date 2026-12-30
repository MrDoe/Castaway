// Sophia swims (game.json sophia.actions, an action with `swim`): down the beach
// from its spot, wading until the water carries her, breaststroke along the
// points (micro/sophia_swim.anim) and back on to the beach. Called away in the
// middle of it she first comes ashore, by the shorter way.
#include "app/app.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace vf {
namespace app {
namespace {

using Behaviour = vf::voxel::MicroBehaviour;

constexpr float kFloats = 1.0f;     // m of water in which she lets go of the bottom,
constexpr float kStands = 0.85f;    // and in which she puts her feet down again
constexpr float kLayDown = 1.5f;    // s from standing to swimming
constexpr float kLean = 66.f;       // degrees she lies forward (tools/sophia_swim LEAN)
constexpr float kEyesUp = 0.13f;    // m her eyes are above the water
constexpr float kDip = 0.34f;       // m she ducks under as she starts
constexpr float kSwimSpeed = 0.72f; // m/s
constexpr float kFirstStroke = 0.55f; // where in the stroke she begins: hands before her chest

// A swim, or lying down on her towel without one.
const vf::game::SophActionDef* beachAction(const vf::game::GameData& d, const std::string& id)
{
    for (const vf::game::SophActionDef& a : d.sophiaActions)
        if (a.id == id && (a.intoWater() || !a.sun.towel.empty()))
            return &a;
    return nullptr;
}

// The points as one smooth line (Catmull-Rom), a point every ten centimetres or so.
std::vector<glm::vec2> smoothLine(glm::vec2 from, const std::vector<glm::vec2>& points)
{
    std::vector<glm::vec2> p { from };
    p.insert(p.end(), points.begin(), points.end());
    std::vector<glm::vec2> line { from };
    for (size_t i = 0; i + 1 < p.size(); ++i) {
        const glm::vec2 a = p[i ? i - 1 : 0], b = p[i], c = p[i + 1], d = p[std::min(i + 2, p.size() - 1)];
        const int n = std::max(1, int(std::ceil(glm::distance(b, c) / 0.1f)));
        for (int k = 1; k <= n; ++k) {
            const float t = float(k) / float(n);
            line.push_back(0.5f * (2.f * b + (c - a) * t + (2.f * a - 5.f * b + 4.f * c - d) * t * t +
                                   (3.f * b - a - 3.f * c + d) * t * t * t));
        }
    }
    return line;
}

float eased(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

} // namespace

bool App::sophiaSwimming() const { return m_game.active && m_game.mind.swimAt >= 0.f; }

void App::sophiaSwimStart(const vf::game::SophActionDef& action, glm::vec2 here)
{
    SophiaMind& m = m_game.mind;
    m.swimLine = smoothLine(here, action.swim);
    m.swimLength.assign(m.swimLine.size(), 0.f);
    for (size_t k = 1; k < m.swimLine.size(); ++k)
        m.swimLength[k] = m.swimLength[k - 1] + glm::distance(m.swimLine[k - 1], m.swimLine[k]);
    m.swim = action.id;
    m.swimAt = 0.f;
    m.swimLie = 0.f;
    m.swimDipped = false;
    m.swimBack = false;
    spdlog::info("game: sophia goes into the water ({:.0f} m)", m.swimLength.back());
}

// Before the behaviour's own step: where to, how fast, walking or swimming.
void App::sophiaSwimSteer(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    using Command = Behaviour::Command;
    const float whole = m.swimLength.back();
    // called away: ashore by whichever end is nearer (a new order for a swim is this one)
    m.swimBack = m.order != m.swim && m.swimAt < 0.5f * whole;
    const float to = m.swimBack ? -1.f : 1.f;
    const auto at = [&](float s) {
        s = std::clamp(s, 0.f, whole);
        const size_t k = std::clamp(size_t(std::lower_bound(m.swimLength.begin(), m.swimLength.end(), s) -
                                           m.swimLength.begin()),
                                    size_t(1), m.swimLength.size() - 1);
        const float len = std::max(m.swimLength[k] - m.swimLength[k - 1], 1e-4f);
        return glm::mix(m.swimLine[k - 1], m.swimLine[k], (s - m.swimLength[k - 1]) / len);
    };
    const glm::vec2 p = at(m.swimAt);
    const float water = g.data.player.waterLevel;
    const float ground = terrainTopAt(p.x, p.y);
    m.swimDepth = ground > -1e8f ? water - ground : 0.f;

    m.navDriving = m.navWantWalk = m.navOnRoute = true; // (no second opinion on the way)
    b.escapeValid = false;
    const vf::voxel::MicroClip* stroke = nullptr;
    if (i < m_microClips.size())
        for (const auto& c : m_microClips[i])
            if (c->name == "swim")
                stroke = c.get();
    const bool carried = stroke && m.swimDepth > (m.swimLie > 0.f ? kStands : kFloats);
    m.swimLie = std::clamp(m.swimLie + (carried ? dt : -dt) / kLayDown, 0.f, 1.f);
    float want = 0.f;
    if (m.swimLie > 0.f) {
        if (!(b.clip && b.clipActive && b.clip->name == "swim") && carried) {
            b.startClip(stroke);
            b.clipTime = kFirstStroke * stroke->length;
        }
        else if (!carried && b.clip && b.clipActive && m.swimLie < 0.6f)
            b.startClip(nullptr);
        // the kick drives her, the glide lets her slow down
        const float phase = stroke ? std::fmod(b.clipTime, stroke->length) / stroke->length : 0.f;
        want = kSwimSpeed * glm::mix(0.75f, 1.f + 0.35f * std::cos(6.2831853f * (phase - 0.92f)), m.swimLie);
        const bool pull = phase > 0.35f && phase < 0.8f;
        if (pull && !m.swimPull && m.swimLie > 0.8f)
            g.audio.mixer()->playAt("swim", { glm::vec3(p.x, water, p.y), 2.f, 24.f }, 0.6f);
        m.swimPull = pull;
        b.command = Command::Stop;
        b.followGround = false;
    } else {
        // the deeper, the slower
        want = glm::mix(1.25f, 0.5f, eased(m.swimDepth / 0.9f));
        b.command = Command::Walk;
        b.followGround = true;
        if (b.clip && b.clipActive)
            b.startClip(nullptr);
    }
    const float dv = want - b.speed;
    b.speed += std::clamp(dv, -1.5f * dt, 1.5f * dt);
    b.stride = std::clamp(b.speed / 0.9f, 0.6f, 1.6f);
    m.swimAt = std::clamp(m.swimAt + to * b.speed * dt, 0.f, whole);

    const glm::vec2 way = at(m.swimAt + to * 0.5f) - at(m.swimAt - to * 0.1f);
    if (glm::length(way) > 1e-3f) {
        const float yaw = std::atan2(way.x, way.y);
        b.hasHeadingTarget = true;
        b.headingTarget = yaw;
        if (m.swimLie > 0.f) // (nothing else turns her while she does not walk)
            b.heading += std::remainder(yaw - b.heading, 6.2831853f) * std::min(1.f, 2.5f * dt);
    }

    // under she goes, and her hair is wet
    if (!m.swimDipped && m.swimLie > 0.72f) {
        m.swimDipped = true;
        if (g.state.has("sophia:dry")) {
            g.state.flags.erase("sophia:dry");
            g.state.flags.insert("sophia:swum");
        }
        g.sophiaDrying = 0.f;
        g.state.her.warmth = std::max(0.f, g.state.her.warmth - 0.3f); // the sea is cold in the morning
        const vf::game::SophActionDef* a = beachAction(g.data, m.swim);
        m.dryIn = a ? 60.f * a->dryMinutes : 0.f;
        g.audio.mixer()->playAt("surface", { glm::vec3(p.x, water, p.y), 3.f, 30.f }, 0.8f);
    }

    if (m.swimBack ? m.swimAt > 0.f : m.swimAt < whole)
        return;
    sophiaAshore(b);
}

// Out of the sea: to her towel, to change back, or on with her day.
void App::sophiaAshore(Behaviour& b)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    using Command = Behaviour::Command;
    const std::string swum = m.swim;
    m.diveStage = SophiaMind::DiveStage::Off;
    m.swimAt = -1.f;
    m.swimLie = 0.f;
    b.command = Command::Stop;
    b.hasHeadingTarget = false;
    b.speed = m.baseSpeed;
    b.homeOffset = b.offset;
    sophiaForgetWay();
    m.best = 1e9f;
    m.lost = 0.f;
    // her towel lies there: on to it, to dry in the sun (sunbathe.cpp)
    if (g.state.has("sophia:bikini") && g.state.has("beach:towel")) {
        const vf::game::SophActionDef *a = beachAction(g.data, swum), *sun = sunAction();
        if (a && sun && a->sun.towel.empty()) { // a dive from off her towel: back to what she was at
            if (m.swimDipped) {
                sophiaTires(a->tires);
                m.again[a->id] = 60.f * a->againMinutes;
                m.swimDipped = false;
            }
            m.swim = sun->id;
            if (m.order == swum)
                m.order = sun->id;
        }
        m.dressStage = 5;
        m.dressT = m.dressHeld = 0.f;
        spdlog::info("game: sophia comes ashore to her towel ('{}')", swum);
        return;
    }
    // in her bikini (a swim with a dressItem): changing back behind the towel
    // he holds, before the swim's tail runs (sophiaDressSteer, stage 3)
    if (g.state.has("sophia:bikini")) {
        if (const vf::game::SophActionDef* a = beachAction(g.data, swum);
            a && !a->dressItem.empty()) {
            m.dressStage = 3;
            m.dressT = 0.f;
            m.dressHeld = 0.f;
            if (g.state.has("item:" + a->dressItem) && m.holds != a->dressItem) {
                m.holds = a->dressItem; // borrowed again from his backpack
                m.holdsHis = true;
            }
            spdlog::info("game: sophia comes ashore and changes back behind the towel ('{}')", swum);
            return;
        }
        g.state.flags.erase("sophia:bikini"); // no changing for this swim: clothes again
    }
    m.swim.clear();
    sophiaSwimFinish(swum);
}

// "Come", called out of the water while she is in her bikini: into the sea with him,
// not dressed first. Empty: the order stands as it is.
std::string App::sophiaWetOrder(const std::string& id)
{
    const GameRuntime& g = m_game;
    if ((id != "come" && id != "follow") || g.staging || !g.state.has("sophia:bikini"))
        return {};
    const glm::vec3 him = g.player.pos;
    const float ground = terrainTopAt(him.x, him.z), water = g.data.player.waterLevel;
    if (!g.player.inWater && (ground < -1e8f || water - ground < 0.3f || him.y > water))
        return {};
    if (sophiaInWater())
        return g.mind.swim;
    std::string swims;
    for (const vf::game::SophActionDef& a : g.data.sophiaActions) {
        if (!a.intoWater() || !vf::game::sophiaActionAvailable(a, g.data, g.state))
            continue;
        if (a.dive && sophiaRefusal(a).empty())
            return a.id;
        if (!a.dive && swims.empty())
            swims = a.id;
    }
    return swims;
}

// From her towel, or from where she was about to dress: as she is. Her clothes and a
// spread towel stay on the sand, one in her hands goes into his pack.
void App::sophiaIntoSea(Behaviour& b, glm::vec2 here)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    m.intoSea = false;
    const vf::game::SophActionDef *a = beachAction(g.data, m.order), *was = beachAction(g.data, m.swim);
    if (!a || !a->intoWater())
        return;
    if (was && m.swimDipped) {
        sophiaTires(was->tires);
        m.again[was->id] = 60.f * was->againMinutes;
    }
    if (m.holds == a->dressItem) {
        m.holds.clear();
        m.holdsHis = false;
    }
    if (b.clip && b.clipActive)
        b.startClip(nullptr);
    m.towelUp = false;
    m.dressStage = -1;
    m.dressT = m.dressHeld = 0.f;
    sophiaForgetWay();
    m.best = 1e9f;
    m.lost = 0.f;
    if (a->dive)
        sophiaDiveStart(*a, here);
    else
        sophiaSwimStart(*a, here);
}

void App::sophiaSwimFinish(const std::string& swum)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (const vf::game::SophActionDef* a = beachAction(g.data, swum)) {
        spdlog::info("game: sophia finished '{}'", a->id);
        if (m.swimDipped)
            sophiaTires(a->tires);
        if (m.swimDipped)
            m.again[a->id] = 60.f * a->againMinutes;
        if (m.order != swum)
            return; // on to what she was called away for
        m.order = "none";
        m.phase = SophiaMind::Phase::Idle;
        m.attention = 3.f;
        if (!a->arrived.empty())
            sophiaMeans(a->arrived);
        m.wave = 0.f;
        if (!a->then.empty())
            sophiaOrder(a->then);
    }
}

// Changing for a swim (an action with `dressItem`): the towel out of his
// backpack, he holds it up at the spot while she changes into her bikini
// (the "sophia:bikini" flag, game.json "variants"), and the same behind the
// towel coming ashore. Without the towel in his pack there is no swim.
bool App::sophiaDressSteer(size_t i, Behaviour& b, float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    using Command = Behaviour::Command;
    const glm::vec3 centre =
        0.5f * (m_microOccluders[i].aabbMin + m_microOccluders[i].aabbMax) + b.offset;
    const glm::vec2 here(centre.x, centre.z);
    const glm::vec2 him(g.player.pos.x, g.player.pos.z);
    const float toHim = glm::length(him - here);
    const float feetY = b.pivot.y + b.renderOffset().y;
    const vf::game::SophActionDef* const place = beachAction(g.data, m.dressStage >= 3 ? m.swim : m.order);
    // (only on the beach, where she changes, and on his feet)
    const bool himNear = toHim < 5.f && std::abs(feetY - g.player.pos.y) < 2.f && !g.sitting && place &&
                         glm::distance(him, place->spot) < 7.f && glm::distance(here, place->spot) < 4.f;
    // the towel he holds up between them: its prop world, mid-way at chest
    // height, turned to face him (authored bottom-centre origin, centre +0.36)
    const auto towelScreen = [&](const vf::game::SophActionDef& a) {
        const auto at = g.propWorld.find(a.dressShow.empty() ? a.dressItem : a.dressShow);
        if (at == g.propWorld.end() || at->second >= m_microOccluders.size())
            return;
        const size_t idx = at->second;
        const auto& o = m_microOccluders[idx];
        glm::vec3 base(0.5f * (o.aabbMin.x + o.aabbMax.x), o.aabbMin.y,
                       0.5f * (o.aabbMin.z + o.aabbMax.z));
        if (const auto box = m_glbBoxes.find(int(idx)); box != m_glbBoxes.end())
            base = box->second.first + box->second.second * glm::vec3(0.5f, 0.f, 0.5f);
        glm::vec2 dir = here - him;
        if (glm::length(dir) < 1e-3f)
            dir = glm::vec2(1.f, 0.f);
        dir = glm::normalize(dir);
        const float yaw = std::atan2(dir.x, dir.y);
        const glm::mat3 R(glm::vec3(std::cos(yaw), 0.f, -std::sin(yaw)), glm::vec3(0.f, 1.f, 0.f),
                          glm::vec3(std::sin(yaw), 0.f, std::cos(yaw)));
        const glm::vec3 mid = 0.5f * (glm::vec3(him.x, g.player.pos.y + 1.02f, him.y) +
                                      glm::vec3(here.x, feetY + 1.02f, here.y));
        m_microSvoPass.setWorldAnimation(idx, mid - base - R * glm::vec3(0.f, 0.36f, 0.f), R,
                                         base, true);
    };
    const auto standBackToHim = [&]() {
        b.command = Command::Stop;
        b.hasHeadingTarget = false;
        b.converse(here - him); // her back to him, behind the towel
    };
    const auto done = [&]() { // towel back in his pack, dressing over
        m.towelUp = false;
        m.dressStage = -1;
        m.dressT = 0.f;
        m.dressHeld = 0.f;
    };

    sophiaSunAsked(b);
    if (m.dressStage > 3)
        return sophiaSunSteer(i, b, dt);
    if (m.dressStage == 3 && m.intoSea && m.dressHeld <= 0.f) {
        sophiaIntoSea(b, here);
        return true;
    }
    // changing back ashore (entered from the swim's ashore above)
    if (m.dressStage == 3) {
        const vf::game::SophActionDef* a = beachAction(g.data, m.swim);
        const std::string item = a ? a->dressItem : std::string();
        m.dressT += dt;
        m.towelUp = !item.empty() && m.holds == item && himNear;
        if (m.towelUp) {
            m.dressHeld += dt;
            standBackToHim();
            towelScreen(*a);
        }
        if (!m.towelUp) { // she waits for him to come and hold it
            b.command = Command::Stop;
            b.hasHeadingTarget = false;
        }
        if (m.dressHeld >= 2.5f || m.dressT > (m.order == m.swim ? 20.f : 6.f)) {
            const bool behind = m.dressHeld >= 2.5f;
            g.state.flags.erase("sophia:bikini");
            if (!item.empty() && m.holds == item) {
                m.holds.clear();
                m.holdsHis = false;
            }
            sophiaBeachCleared(); // her clothes are on her again
            const std::string swum = m.swim;
            done();
            m.swim.clear();
            spdlog::info("game: sophia changes back{} ('{}')",
                         behind ? " behind the towel" : "", swum);
            sophiaSwimFinish(swum);
            gameSave();
        }
        return true;
    }

    const vf::game::SophActionDef* a = beachAction(g.data, m.order);
    if (!a || a->dressItem.empty() || g.state.has("sophia:bikini"))
        return false;
    const std::string& item = a->dressItem;
    const auto noSwim = [&](const char* why) {
        spdlog::info("game: sophia gives up '{}': {}", a->id, why);
        done();
        m.again[a->id] = 600.f;
        b.command = Command::Auto;
        b.hasHeadingTarget = false;
        b.speed = m.baseSpeed;
        m.order = "none";
        m.phase = SophiaMind::Phase::Idle;
    };
    m.dressT += dt;
    if (m.dressStage < 0) {
        m.dressStage = 0;
        m.dressT = 0.f;
        m.dressHeld = 0.f;
    }
    // he has spread the towels already: nothing to hold up, she turns her back
    const bool laid = g.towelsSpread && g.state.has("beach:towel");
    if (m.dressStage == 0 && laid && m.holds != item) {
        m.dressStage = 1;
        m.dressT = 0.f;
    }
    if (m.dressStage == 0) { // the towel out of his backpack
        if (m.holds != item) {
            if (!g.state.has("item:" + item)) {
                if (!a->dressMissing.empty())
                    sophiaUtter(a->dressMissing, "");
                noSwim("no towel in his backpack");
                return true;
            }
            if (toHim > 1.7f || std::abs(feetY - g.player.pos.y) > 0.6f) {
                sophiaWalkTo(i, b, dt, him, 1.3f, false);
                if (m.dressT > 120.f) {
                    if (!a->dressMissing.empty())
                        sophiaUtter(a->dressMissing, "");
                    noSwim("she cannot reach him for the towel");
                }
                return true;
            }
            m.holds = item;
            m.holdsHis = true;
            g.audio.play("pickup");
            if (!a->dressAsk.empty())
                sophiaUtter(a->dressAsk, "");
            spdlog::info("game: sophia takes the {} from his backpack", item);
            sophiaForgetWay();
            m.best = 1e9f;
            m.lost = 0.f;
            m.dressStage = 1;
            m.dressT = 0.f;
            return true;
        }
        m.dressStage = 1; // already hers (a swim again)
        m.dressT = 0.f;
    }
    if (m.dressStage == 1) { // to the spot
        if (sophiaWalkTo(i, b, dt, a->spot, 0.9f, true)) {
            if (sophiaBagPutDown(b)) // not into the sea with it; and her bikini is in it
                return true;
            if (g.data.sophiaBag.enabled && g.state.has(g.data.sophiaBag.flag) && !a->dressFinds.empty())
                sophiaUtter(a->dressFinds, "");
            m.dressStage = 2;
            m.dressT = 0.f;
            m.dressHeld = 0.f;
            sophiaForgetWay();
            m.best = 1e9f;
            m.lost = 0.f;
        }
        return true;
    }
    // changing, behind the towel he holds up (or, after long waiting, with
    // her back turned and nobody holding it)
    m.towelUp = m.holds == item && himNear;
    standBackToHim();
    if (m.towelUp) {
        m.dressHeld += dt;
        towelScreen(*a);
    }
    if (m.dressHeld < 2.5f && m.dressT <= (laid ? 5.f : 30.f))
        return true;
    const bool behind = m.dressHeld >= 2.5f;
    g.state.flags.insert("sophia:bikini");
    spdlog::info("game: sophia changes into her bikini{} ('{}')",
                 behind ? " behind the towel he holds" : " with her back turned", a->id);
    done();
    if (!a->sun.towel.empty()) { // her clothes on the sand, and beside them her towel
        g.state.flags.insert("beach:clothes");
        m.swim = a->id;
        m.dressStage = 4;
        sophiaForgetWay();
        m.best = 1e9f;
        m.lost = 0.f;
        gameSave();
        return true;
    }
    m.holds.clear(); // the towel back in his pack
    m.holdsHis = false;
    if (a->dive)
        sophiaDiveStart(*a, here);
    else
        sophiaSwimStart(*a, here);
    gameSave();
    return true;
}

// After it: put where the way has her, upright on the bottom or lying in the water.
void App::sophiaSwimPlace(Behaviour& b)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    const vf::voxel::MicroOccluder& oc = m_microOccluders[size_t(m_sophiaMicro)];
    const size_t k = std::clamp(size_t(std::lower_bound(m.swimLength.begin(), m.swimLength.end(), m.swimAt) -
                                       m.swimLength.begin()),
                                size_t(1), m.swimLength.size() - 1);
    const float len = std::max(m.swimLength[k] - m.swimLength[k - 1], 1e-4f);
    const glm::vec2 p = glm::mix(m.swimLine[k - 1], m.swimLine[k],
                                 std::clamp((m.swimAt - m.swimLength[k - 1]) / len, 0.f, 1.f));
    const glm::vec3 middle = 0.5f * (oc.aabbMin + oc.aabbMax);
    const auto eyesIt = m_glbEyes.find(m_sophiaMicro);
    size_t head = 0;
    while (head < b.rig.bones.size() && b.rig.bones[head].name != "head")
        ++head;
    const bool posed = eyesIt != m_glbEyes.end() && head < b.boneRot.size() && head < b.boneXform.size();
    const auto eyesNow = [&] { return b.toWorld(b.boneRot[head] * eyesIt->second + b.boneXform[head]); };
    const float ground = terrainTopAt(p.x, p.y);
    if (m.swimLie <= 0.f || !posed) {
        b.offset.x = p.x - middle.x;
        b.offset.z = p.y - middle.z;
        if (posed) // how high she carries her eyes, for letting go of the bottom
            m.swimEyes = eyesNow().y - ground;
        return;
    }
    const float lie = eased(m.swimLie);
    const glm::vec3 up = glm::normalize(b.rig.up), ahead = glm::normalize(b.rig.forward);
    const glm::vec3 side = glm::normalize(glm::cross(up, ahead));
    const float h = b.heading;
    const glm::mat3 yaw(glm::vec3(std::cos(h), 0.f, -std::sin(h)), glm::vec3(0.f, 1.f, 0.f),
                        glm::vec3(std::sin(h), 0.f, std::cos(h)));
    b.bodyRot = glm::mat3(1.f);
    b.rot = yaw * glm::mat3_cast(glm::angleAxis(glm::radians(kLean) * lie, side));
    const float water = g.data.player.waterLevel;
    const float stroke = b.clip && b.clipActive ? b.clipTime / std::max(b.clip->length, 0.1f) : 0.f;
    float eyes = water + kEyesUp + 0.03f * std::sin(6.2831853f * (stroke - 0.28f));
    // (she ducks under only going in, not coming out)
    if (m.swimDepth > kStands)
        eyes -= kDip * std::sin(3.1415927f * std::clamp((m.swimLie - 0.45f) / 0.55f, 0.f, 1.f));
    const glm::vec3 want(p.x, glm::mix(ground + m.swimEyes, eyes, lie), p.y);
    b.offset += want - eyesNow();
}

// Out of the water her hair dries in the air (sooner by the fire).
void App::sophiaDryTick(float dt)
{
    GameRuntime& g = m_game;
    SophiaMind& m = g.mind;
    if (!g.state.has("sophia:swum") || sophiaInWater())
        return;
    if (m.dryIn <= 0.f) // a saved game: from the start again
        for (const vf::game::SophActionDef& a : g.data.sophiaActions)
            if (a.intoWater() && a.dryMinutes > 0.f)
                m.dryIn = 60.f * a.dryMinutes;
    if (m.dryIn <= 0.f)
        return;
    m.dryIn -= dt;
    if (m.dryIn > 0.f && !g.state.has("sophia:dry"))
        return;
    m.dryIn = 0.f;
    g.state.flags.insert("sophia:dry");
    g.state.flags.erase("sophia:swum");
    spdlog::info("game: sophia's hair has dried in the air");
}

} // namespace app
} // namespace vf
