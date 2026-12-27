// THE SURROUNDINGS AS THEY ARE HEARD. A few rays a frame go out from his ears:
// together they tell how large and how hard the room is that he stands in (the
// mixer answers with its echo), and whether walls stand between him and what
// makes a sound (it is heard dull). Walls are the world's voxels of a surface
// listed in game.json `audio.absorb`, and doors, which open and shut.
#include "app/app.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace vf {
namespace app {

namespace {

constexpr int kWays = 64;        // directions round his ears
constexpr int kWaysAFrame = 4;
constexpr float kReach = 14.f;   // no room of the game is larger
constexpr float kStep = 0.07f;   // finer than a voxel, so no wall is stepped over
constexpr float kMoved = 2.5f;   // set down elsewhere: everything is looked at anew

} // namespace

void App::gameHearRoom(const vf::audio::Place* her, std::vector<vf::audio::Place>& places,
                       const std::vector<bool>& present)
{
    GameRuntime& g = m_game;
    GameEars& e = g.ears;
    const glm::vec3 ear = m_camera.pos;
    const std::map<std::string, float>& absorb = g.data.audio.absorb;
    if (absorb.empty())
        return; // a scenery without them sounds as in the open

    std::array<float, 256> swallows; // by material, < 0: lets the sound through
    swallows.fill(-1.f);
    for (const vf::game::SurfaceDef& s : g.data.surfaces)
        if (const auto it = absorb.find(s.sound);
            it != absorb.end() && s.mat >= 0 && size_t(s.mat) < swallows.size())
            swallows[size_t(s.mat)] = it->second;
    const auto wood = absorb.find("wood");
    const float door = wood != absorb.end() ? wood->second : 0.2f;

    struct Door {
        size_t index;
        glm::vec3 lo, hi;
    };
    std::vector<Door> doors;
    for (size_t i = 0; i < m_microBehaviours.size(); ++i) {
        Door d { i, {}, {} };
        if (m_microBehaviours[i].active &&
            m_microBehaviours[i].kind == vf::voxel::MicroBehaviour::Kind::Hinge &&
            microWorldBounds(i, d.lo, d.hi))
            doors.push_back(d);
    }
    auto& store = m_layers.store();
    const int n = store.latN();
    // how far to the first wall along `way`; < 0 when there is none
    const auto look = [&](glm::vec3 from, glm::vec3 way, float reach) {
        vf::audio::RoomRay ray;
        for (float t = 0.2f; t < reach; t += kStep) {
            const glm::vec3 p = from + way * t;
            const glm::ivec3 c = vf::game::cellOf(p);
            if (c.x >= 0 && c.y >= 0 && c.z >= 0 && c.x < n && c.y < n && c.z < n) {
                const vf::voxel::StoreCell cell = store.cellAt(c.x, c.y, c.z);
                if (cell.solid && size_t(cell.mat) < swallows.size() && swallows[size_t(cell.mat)] >= 0.f) {
                    ray = { t, swallows[size_t(cell.mat)] };
                    return ray;
                }
            }
            for (const Door& d : doors)
                if (glm::all(glm::lessThanEqual(d.lo, p)) && glm::all(glm::greaterThanEqual(d.hi, p)) &&
                    microFieldSolidAt(d.index, p)) {
                    ray = { t, door };
                    return ray;
                }
        }
        return ray;
    };
    const auto blocked = [&](glm::vec3 to) {
        const glm::vec3 rel = to - ear;
        const float far = glm::length(rel);
        // (not the last bit: a sound may come out of the thing that makes it)
        return far > 0.5f && look(ear, rel / far, far - 0.25f).distance >= 0.f;
    };

    if (e.ways.empty()) {
        e.ways = vf::audio::roomDirections(kWays);
        e.rays.assign(e.ways.size(), {});
        e.walls.assign(places.size(), 0.f);
    }
    const bool anew = glm::distance(ear, e.at) > kMoved;
    e.at = ear;

    // (neighbours in the list are far apart in direction: 27 has no factor in common with 64)
    for (int i = 0; i < (anew ? kWays : kWaysAFrame); ++i) {
        e.nextRay = (e.nextRay + 27) % e.ways.size();
        e.rays[e.nextRay] = look(ear, e.ways[e.nextRay], kReach);
    }
    e.room = vf::audio::roomFrom(e.rays);

    // Inside, the sea comes in by an open door and else not at all. (A doorway is
    // where the door's leaf is when shut; free there and beyond, it is open.)
    const float inside = glm::smoothstep(0.25f, 0.7f, e.room.shelter);
    e.wayOut = false;
    for (size_t i = 0; inside > 0.f && i < doors.size() && !e.wayOut; ++i) {
        const vf::voxel::MicroOccluder& o = m_microOccluders[doors[i].index];
        const glm::vec3 rel = 0.5f * (o.aabbMin + o.aabbMax) - ear;
        const float far = glm::length(rel);
        e.wayOut = far > 0.01f && far < kReach && look(ear, rel / far, far + 1.2f).distance < 0.f;
    }
    e.outdoors = 1.f - inside * (e.wayOut ? 0.6f : 1.f);

    for (size_t i = 0; i < (anew ? places.size() : size_t(1)) && !places.empty(); ++i) {
        e.nextSource = (e.nextSource + 1) % places.size();
        const vf::audio::Place& p = places[e.nextSource];
        if (present[e.nextSource] && glm::distance(p.pos, ear) < p.farDist)
            e.walls[e.nextSource] = blocked(p.pos) ? 1.f : 0.f;
    }
    for (size_t i = 0; i < places.size(); ++i)
        places[i].wall = e.walls[i];

    // Her voice comes round a post or a door left ajar: five ways, not one.
    if (!her || glm::distance(her->pos, ear) > her->farDist) {
        e.herWall = 0.f;
        return;
    }
    const glm::vec3 to = her->pos - ear;
    const glm::vec3 side = glm::length(glm::vec2(to.x, to.z)) > 1e-3f
                               ? glm::normalize(glm::vec3(-to.z, 0.f, to.x))
                               : glm::vec3(1.f, 0.f, 0.f);
    const std::array<glm::vec3, 5> round { glm::vec3(0.f), 0.45f * side, -0.45f * side,
                                           glm::vec3(0.f, 0.4f, 0.f), glm::vec3(0.f, -0.5f, 0.f) };
    for (size_t i = 0; i < (anew ? round.size() : size_t(1)); ++i) {
        e.nextHer = (e.nextHer + 1) % round.size();
        e.herBlocked[e.nextHer] = blocked(her->pos + round[e.nextHer]);
    }
    e.herWall = float(std::count(e.herBlocked.begin(), e.herBlocked.end(), true)) / float(round.size());
}

} // namespace app
} // namespace vf
