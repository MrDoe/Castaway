#pragma once
// THE SEA ROUND THE VOXEL SQUARE: a floor, corals, sharp rocks, sea grass and schools of fish,
// as meshes in tiles that are read while the player swims (tools/sea/*.py writes them into
// scenery/<name>/sea/). Nothing here is voxels and nothing knows Vulkan; render/sea_pass.cpp
// draws what `gather` picks.
#include "voxel/mesh_lod.hpp"

#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace vf::voxel {

enum class SeaKind : uint32_t { Coral = 0, Fish = 1, Rock = 2, Grass = 3 };

struct SeaVertex {     // as the vertex buffer holds it
    glm::vec3 pos { 0.f };
    int8_t normal[4] {};
    float a = 0.f;     // coral: how far out it grew; fish: how far along; grass: how high; rock: how open
    int16_t b = 0, c = 0; // fish: height, fin (snorm, times two)
};
static_assert(sizeof(SeaVertex) == 24);

struct SeaFloorVertex {
    glm::vec3 pos { 0.f };
    int8_t normal[4] {}; // w: how much of it is rock
};
static_assert(sizeof(SeaFloorVertex) == 16);

struct SeaInstance {   // one row of the instance buffer
    glm::vec3 pos { 0.f };
    float size = 1.f;
    int16_t turn[4] {};
    uint32_t info = 0; // skin | own chance << 8 | SeaKind << 16
    float beat = 0.f;  // fish: where its tail stands in the stroke
    glm::vec4 before { 0.f }; // from here to where it was one frame ago
};
static_assert(sizeof(SeaInstance) == 48);

struct SeaSkin {       // as the shader reads it
    glm::vec4 low, tip, more; // colour + grain; colour + relief; maze, roughness
};

struct SeaModel {
    std::string name;
    SeaKind kind = SeaKind::Coral;
    glm::vec3 lo { 0.f }, hi { 0.f };
    float reach = 0.f; // radius about its foot
    uint32_t vertexBase = 0;
    std::vector<MeshLevel> levels; // runs of the shared index list
    glm::ivec3 dims { 0 };         // a rock's distances (2 cm steps), for the diver to stand against
    glm::vec3 origin { 0.f };
    float cell = 0.f;
    std::vector<int8_t> cells;
};

struct SeaThing {
    uint16_t model = 0;
    uint8_t skin = 0, own = 0;
    glm::vec3 pos { 0.f };
    float size = 1.f;
    int16_t turn[4] {};
};
static_assert(sizeof(SeaThing) == 28);

struct SeaSchool {
    uint16_t model = 0;
    uint8_t paint = 0, own = 0;
    uint32_t count = 0;
    glm::vec3 centre { 0.f };
    float radius = 0.f, speed = 0.f, length = 0.f, beat = 0.f, across = 0.f, up = 0.f, lowest = 0.f;
};
static_assert(sizeof(SeaSchool) == 48);

struct SeaTile {
    int x = 0, z = 0;
    std::vector<int16_t> heights; // (cells + 3)^2 millimetres, kNone = no floor; empty = none at all
    std::vector<SeaFloorVertex> verts;
    std::vector<uint32_t> indices;
    struct Patch { glm::vec3 lo, hi; uint32_t first = 0, count = 0; };
    std::vector<Patch> patches;
    std::vector<SeaThing> things; // sorted by cell
    struct Cell { glm::vec3 lo, hi; uint32_t first = 0, count = 0; };
    std::vector<Cell> grid;
    std::vector<uint32_t> rocks;  // those of `things` that stop a diver
    std::vector<SeaSchool> schools;
    uint64_t serial = 0;          // new for every read: the renderer's key
};

struct SeaView {
    glm::vec3 eye { 0.f }, right { 1.f, 0.f, 0.f }, up { 0.f, 1.f, 0.f }, fwd { 0.f, 0.f, -1.f };
    float tanHalf = 0.6f, aspect = 1.78f, height = 1080.f;
};

struct SeaDraws {
    std::vector<SeaInstance> instances;
    struct Run { uint32_t model = 0, level = 0, first = 0, count = 0; };
    std::vector<Run> runs;
    struct Floor { const SeaTile* tile = nullptr; uint32_t first = 0, count = 0; };
    std::vector<Floor> floors;
    uint64_t triangles = 0;
};

class SeaWorld {
public:
    static constexpr int16_t kNone = -32768;
    static constexpr float kSight = 36.f; // the water swallows what lies farther (sea_light.glsl: kSeaMurk)

    ~SeaWorld() { close(); }
    // `dir` holds models.bin and tiles.bin. False (and nothing loaded) where there is none.
    bool open(const std::string& dir);
    void close();
    bool loaded() const { return !m_index.empty(); }
    float half() const { return m_half; }

    // Call once a frame: takes in what was read, asks for what is near, lets go of what is far.
    // `wait`: read what `at` needs now (start of the game, a leap to another place).
    void update(const glm::vec3& at, bool wait);
    // The floor or a rock, at a place outside the voxels or over them.
    bool solidAt(const glm::vec3& p) const;
    // Height of the floor; `none` where there is no tile or no floor.
    float floorAt(float x, float z, float none) const;
    void gather(const SeaView& view, float time, float step, SeaDraws& out) const;

    const std::vector<SeaModel>& models() const { return m_models; }
    const std::vector<SeaSkin>& skins() const { return m_skins; }
    const std::vector<SeaVertex>& vertices() const { return m_vertices; }
    const std::vector<uint32_t>& indices() const { return m_indices; }
    const std::map<std::pair<int, int>, std::unique_ptr<SeaTile>>& tiles() const { return m_tiles; }

private:
    struct Entry { int32_t x, z; uint32_t at, ground, things, schools; float lo, hi; };
    static_assert(sizeof(Entry) == 32);
    std::unique_ptr<SeaTile> read(const Entry& e) const;
    bool readModels(const std::string& path);
    void work();
    const SeaTile* tileAt(float x, float z) const;

    std::string m_path;
    std::map<std::pair<int, int>, Entry> m_index;
    float m_tile = 0.f, m_half = 0.f, m_step = 0.f;
    int m_cells = 0;
    std::vector<SeaModel> m_models;
    std::vector<SeaSkin> m_skins;
    std::vector<SeaVertex> m_vertices;
    std::vector<uint32_t> m_indices;
    std::map<std::pair<int, int>, std::unique_ptr<SeaTile>> m_tiles;
    uint64_t m_serial = 0;

    std::thread m_reader;
    std::mutex m_lock;
    std::condition_variable m_wake;
    std::vector<Entry> m_wanted;                 // guarded by m_lock, as the next three
    std::vector<std::unique_ptr<SeaTile>> m_done;
    std::vector<std::pair<int, int>> m_underway;
    bool m_stop = false;
};

} // namespace vf::voxel
