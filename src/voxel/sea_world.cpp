#include "voxel/sea_world.hpp"

#include "voxel/common.hpp"
#include "voxel/parallel_for.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <spdlog/spdlog.h>

namespace vf::voxel {

namespace {

constexpr int kGrid = 16;  // cells of things to a side of a tile
constexpr int kPatch = 32; // floor cells to a side of a patch
constexpr float kUnder = 0.8f, kDown = 3.f; // m: how far the floor goes on under the voxels, and how deep it ends there
constexpr float kNear = 34.f, kFar = 46.f; // a tile is read within the first and let go beyond the second

struct Bytes {
    const std::vector<char>& data;
    size_t at = 0;
    bool ok = true;
    void take(void* to, size_t n)
    {
        if (!ok || n > data.size() - at) {
            ok = false;
            return;
        }
        std::memcpy(to, data.data() + at, n);
        at += n;
    }
    template <class T>
    T get()
    {
        T v {};
        take(&v, sizeof v);
        return v;
    }
};

glm::quat turnOf(const int16_t t[4])
{
    return glm::normalize(glm::quat(float(t[3]), float(t[0]), float(t[1]), float(t[2])));
}

void packTurn(const glm::quat& q, int16_t out[4])
{
    const float v[4] = { q.x, q.y, q.z, q.w };
    for (int i = 0; i < 4; ++i)
        out[i] = int16_t(std::lround(std::clamp(v[i], -1.f, 1.f) * 32767.f));
}

float apart(const glm::vec3& lo, const glm::vec3& hi, const glm::vec3& p)
{
    return glm::length(glm::max(glm::max(lo - p, p - hi), glm::vec3(0.f)));
}

// a fixed chance 0..1 for fish `i` of a school
float chance(uint32_t school, uint32_t i, uint32_t what)
{
    uint32_t h = school * 374761393u + i * 668265263u + what * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xFFFFu) / 65535.f;
}

float bell(uint32_t school, uint32_t i, uint32_t what)
{
    return (chance(school, i, what) + chance(school, i, what + 1) + chance(school, i, what + 2) - 1.5f) * 2.f;
}

std::vector<char> slurp(const std::string& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return {};
    std::vector<char> data(size_t(std::max<std::streamoff>(f.tellg(), 0)));
    f.seekg(0);
    f.read(data.data(), std::streamsize(data.size()));
    return f ? data : std::vector<char> {};
}

} // namespace

bool SeaWorld::readModels(const std::string& path)
{
    const std::vector<char> data = slurp(path);
    Bytes in { data };
    char magic[8] {};
    in.take(magic, 8);
    const uint32_t models = in.get<uint32_t>(), skins = in.get<uint32_t>();
    if (!in.ok || std::memcmp(magic, "VFSEA1\0\0", 8) != 0 || models > 4096 || skins > 256)
        return false;
    m_skins.resize(skins);
    in.take(m_skins.data(), skins * sizeof(SeaSkin));
    struct Raw {
        std::vector<glm::vec3> pos;
        std::vector<uint32_t> tris;
        std::vector<SimplifiedMesh> levels;
    };
    std::vector<Raw> raw(models);
    m_models.resize(models);
    for (uint32_t k = 0; k < models && in.ok; ++k) {
        SeaModel& m = m_models[k];
        char name[17] {};
        in.take(name, 16);
        m.name = name;
        m.kind = SeaKind(in.get<uint32_t>());
        m.lo = in.get<glm::vec3>();
        m.hi = in.get<glm::vec3>();
        const uint32_t verts = in.get<uint32_t>(), idx = in.get<uint32_t>();
        m.dims = in.get<glm::ivec3>();
        m.origin = in.get<glm::vec3>();
        m.cell = in.get<float>();
        struct Packed { uint16_t p[3]; int16_t a; int8_t n[4]; int16_t b, c; };
        static_assert(sizeof(Packed) == 16);
        const uint64_t solid = uint64_t(uint32_t(m.dims.x)) * uint32_t(m.dims.y) * uint32_t(m.dims.z);
        if (!in.ok || uint64_t(verts) * sizeof(Packed) + uint64_t(idx) * 4 + solid > data.size())
            return false;
        std::vector<Packed> packed(verts);
        in.take(packed.data(), verts * sizeof(Packed));
        raw[k].tris.resize(idx);
        in.take(raw[k].tris.data(), idx * 4);
        m.cells.resize(solid);
        in.take(m.cells.data(), solid);
        in.at += size_t(-int64_t(solid) & 3);
        m.vertexBase = uint32_t(m_vertices.size());
        for (const uint32_t i : raw[k].tris)
            if (i >= verts)
                return false;
        for (const Packed& p : packed) {
            SeaVertex v;
            v.pos = m.lo + (m.hi - m.lo) * (glm::vec3(p.p[0], p.p[1], p.p[2]) / 65535.f);
            std::memcpy(v.normal, p.n, 4);
            v.a = float(p.a) / 32767.f * 2.f;
            v.b = p.b;
            v.c = p.c;
            m.reach = std::max(m.reach, glm::length(v.pos));
            m_vertices.push_back(v);
            raw[k].pos.push_back(v.pos);
        }
    }
    if (!in.ok)
        return false;
    // Levels of detail. The film's table coral has 120,000 triangles; from an arm's length a
    // fifth of them looks the same.
    parallelFor(models * 4, [&](size_t j) {
        static std::mutex lock;
        const size_t k = j / 4, step = j % 4;
        const SeaModel& m = m_models[k];
        const Raw& r = raw[k];
        SimplifiedMesh s;
        const float start = std::min(1.f, 3.f * 26000.f / float(r.tris.size()));
        const float share = start * std::array { 1.f, 0.36f, 0.12f, 0.035f }[step];
        if (m.kind == SeaKind::Grass || share >= 1.f) {
            if (step == 0)
                s.indices = r.tris;
        } else {
            s = simplifyMesh(r.pos, r.tris, share, 1e3f);
        }
        const std::lock_guard<std::mutex> hold(lock);
        raw[k].levels.resize(4);
        raw[k].levels[step] = std::move(s);
    });
    for (uint32_t k = 0; k < models; ++k)
        for (const SimplifiedMesh& s : raw[k].levels) {
            if (s.indices.empty() ||
                (!m_models[k].levels.empty() && s.indices.size() * 10 > m_models[k].levels.back().count * 9))
                continue; // no smaller than the one before
            m_models[k].levels.push_back({ uint32_t(m_indices.size()), uint32_t(s.indices.size()), s.error });
            m_indices.insert(m_indices.end(), s.indices.begin(), s.indices.end());
        }
    return true;
}

bool SeaWorld::open(const std::string& dir)
{
    close();
    std::ifstream f(dir + "/tiles.bin", std::ios::binary);
    if (!f)
        return false; // a scenery without a sea of this kind
    char magic[8] {};
    uint32_t count = 0, cells = 0;
    float tile = 0.f, sea = 0.f, half = 0.f, spare = 0.f;
    f.read(magic, 8);
    for (uint32_t* v : { &count, &cells })
        f.read(reinterpret_cast<char*>(v), 4);
    for (float* v : { &tile, &sea, &half, &spare })
        f.read(reinterpret_cast<char*>(v), 4);
    if (!f || std::memcmp(magic, "VFSEAT1\0", 8) != 0 || count == 0 || count > 65536 || cells < 8 ||
        cells > 1024 || !(tile > 1.f)) {
        spdlog::error("sea: '{}/tiles.bin' is not a file of sea tiles", dir);
        return false;
    }
    std::vector<Entry> entries(count);
    f.read(reinterpret_cast<char*>(entries.data()), std::streamsize(count * sizeof(Entry)));
    if (!f || !readModels(dir + "/models.bin")) {
        spdlog::error("sea: '{}' cannot be read", dir);
        m_models.clear();
        m_skins.clear();
        m_vertices.clear();
        m_indices.clear();
        return false;
    }
    m_path = dir + "/tiles.bin";
    m_tile = tile;
    m_half = half;
    m_cells = int(cells);
    m_step = tile / float(cells);
    for (const Entry& e : entries)
        m_index[{ e.x, e.z }] = e;
    m_stop = false;
    m_reader = std::thread([this] { work(); });
    spdlog::info("sea: {} tiles of {:.1f} m, {} models, {} triangles in their levels", count, tile,
                 m_models.size(), m_indices.size() / 3);
    return true;
}

void SeaWorld::close()
{
    if (m_reader.joinable()) {
        {
            const std::lock_guard<std::mutex> hold(m_lock);
            m_stop = true;
        }
        m_wake.notify_all();
        m_reader.join();
    }
    m_index.clear();
    m_tiles.clear();
    m_wanted.clear();
    m_done.clear();
    m_underway.clear();
    m_models.clear();
    m_skins.clear();
    m_vertices.clear();
    m_indices.clear();
}

void SeaWorld::work()
{
    std::unique_lock<std::mutex> hold(m_lock);
    for (;;) {
        m_wake.wait(hold, [this] { return m_stop || !m_wanted.empty(); });
        if (m_stop)
            return;
        const Entry e = m_wanted.front();
        m_wanted.erase(m_wanted.begin());
        hold.unlock();
        std::unique_ptr<SeaTile> t = read(e);
        hold.lock();
        if (t)
            m_done.push_back(std::move(t)); // (a tile that cannot be read stays under way: asked for once)
    }
}

std::unique_ptr<SeaTile> SeaWorld::read(const Entry& e) const
{
    const size_t side = size_t(m_cells) + 3;
    std::ifstream f(m_path, std::ios::binary);
    f.seekg(e.at);
    auto t = std::make_unique<SeaTile>();
    t->x = e.x;
    t->z = e.z;
    std::vector<char> ground(e.ground);
    f.read(ground.data(), std::streamsize(ground.size()));
    if (e.things > 1000000 || e.schools > 10000)
        return nullptr;
    std::vector<SeaThing> things(e.things);
    f.read(reinterpret_cast<char*>(things.data()), std::streamsize(things.size() * sizeof(SeaThing)));
    t->schools.resize(e.schools);
    f.read(reinterpret_cast<char*>(t->schools.data()), std::streamsize(e.schools * sizeof(SeaSchool)));
    bool good = bool(f) && (ground.empty() || ground.size() >= side * side * 3);
    for (const SeaThing& s : things)
        good = good && s.model < m_models.size() && s.skin < m_skins.size();
    for (const SeaSchool& s : t->schools)
        good = good && s.model < m_models.size() && s.count < 10000;
    if (!good) {
        spdlog::error("sea: tile {} {} cannot be read", e.x, e.z);
        return nullptr;
    }
    const glm::vec2 corner { float(e.x) * m_tile, float(e.z) * m_tile };
    if (!ground.empty()) {
        t->heights.resize(side * side);
        std::memcpy(t->heights.data(), ground.data(), side * side * 2);
        const auto* rock = reinterpret_cast<const uint8_t*>(ground.data()) + side * side * 2;
        const auto at = [&](int i, int j) { return t->heights[size_t(j + 1) * side + size_t(i + 1)]; };
        const int n = m_cells + 1;
        t->verts.resize(size_t(n) * size_t(n));
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                SeaFloorVertex& v = t->verts[size_t(j) * size_t(n) + size_t(i)];
                const int16_t here = at(i, j);
                const auto h = [&](int a, int b) { return float(at(a, b) == kNone ? here : at(a, b)) * 0.001f; };
                v.pos = { corner.x + float(i) * m_step, float(here) * 0.001f, corner.y + float(j) * m_step };
                const glm::vec3 nrm = glm::normalize(glm::vec3(h(i - 1, j) - h(i + 1, j), 2.f * m_step,
                                                               h(i, j - 1) - h(i, j + 1)));
                for (int k = 0; k < 3; ++k)
                    v.normal[k] = int8_t(std::lround(nrm[k] * 127.f));
                v.normal[3] = int8_t(rock[size_t(j + 1) * side + size_t(i + 1)] / 2);
            }
        for (int pz = 0; pz < m_cells; pz += kPatch)
            for (int px = 0; px < m_cells; px += kPatch) {
                SeaTile::Patch p { glm::vec3(1e9f), glm::vec3(-1e9f), uint32_t(t->indices.size()), 0 };
                for (int j = pz; j < std::min(pz + kPatch, m_cells); ++j)
                    for (int i = px; i < std::min(px + kPatch, m_cells); ++i) {
                        if (at(i, j) == kNone || at(i + 1, j) == kNone || at(i, j + 1) == kNone ||
                            at(i + 1, j + 1) == kNone)
                            continue;
                        const uint32_t a = uint32_t(j * n + i), b = a + 1, c = a + uint32_t(n), d = c + 1;
                        for (const uint32_t k : { a, c, b, b, c, d }) {
                            t->indices.push_back(k);
                            p.lo = glm::min(p.lo, t->verts[k].pos);
                            p.hi = glm::max(p.hi, t->verts[k].pos);
                        }
                    }
                p.count = uint32_t(t->indices.size()) - p.first;
                if (p.count > 0)
                    t->patches.push_back(p);
            }
        // Where the tile meets the voxels it goes on under them, first as a ramp and
        // then straight down: two grounds that only touch would leave a gap to look
        // through, however well their heights agree.
        const auto voxels = [&](int x, int z) { // (is that tile the isle's own ground?)
            const glm::vec2 mid = (glm::vec2(float(x), float(z)) + 0.5f) * m_tile;
            return std::max(std::abs(mid.x), std::abs(mid.y)) < 0.5f * WORLD;
        };
        struct Side { int x, z, i, j, di, dj; };
        for (const Side& s : { Side { 0, -1, 0, 0, 1, 0 }, Side { 0, 1, 0, m_cells, 1, 0 },
                               Side { -1, 0, 0, 0, 0, 1 }, Side { 1, 0, m_cells, 0, 0, 1 } }) {
            if (voxels(e.x, e.z) || !voxels(e.x + s.x, e.z + s.z))
                continue;
            for (int from = 0; from < m_cells; from += kPatch) {
                SeaTile::Patch p { glm::vec3(1e9f), glm::vec3(-1e9f), uint32_t(t->indices.size()), 0 };
                const uint32_t first = uint32_t(t->verts.size());
                for (int k = from; k <= std::min(from + kPatch, m_cells); ++k) {
                    SeaFloorVertex v = t->verts[size_t(s.j + k * s.dj) * size_t(n) + size_t(s.i + k * s.di)];
                    for (const glm::vec2 way : { glm::vec2(0.f, 0.f), glm::vec2(kUnder, -0.4f), glm::vec2(kUnder, -kDown) }) {
                        SeaFloorVertex w = v;
                        w.pos += glm::vec3(float(s.x) * way.x, way.y, float(s.z) * way.x);
                        t->verts.push_back(w);
                        p.lo = glm::min(p.lo, w.pos);
                        p.hi = glm::max(p.hi, w.pos);
                    }
                }
                for (uint32_t a = first; a + 3 < uint32_t(t->verts.size()); a += 3)
                    for (const uint32_t r : { 0u, 1u })
                        for (const uint32_t q : { 0u, 1u, 3u, 3u, 1u, 4u })
                            t->indices.push_back(a + r + q);
                p.count = uint32_t(t->indices.size()) - p.first;
                t->patches.push_back(p);
            }
        }
    }
    // things in cells, so that a frame looks at some hundred boxes and not at thousands of corals
    std::vector<std::vector<uint32_t>> cells(size_t(kGrid) * kGrid);
    for (uint32_t i = 0; i < things.size(); ++i) {
        const glm::vec2 q = (glm::vec2(things[i].pos.x, things[i].pos.z) - corner) / m_tile * float(kGrid);
        const int cx = std::clamp(int(q.x), 0, kGrid - 1), cz = std::clamp(int(q.y), 0, kGrid - 1);
        cells[size_t(cz) * kGrid + size_t(cx)].push_back(i);
    }
    for (const auto& c : cells) {
        if (c.empty())
            continue;
        SeaTile::Cell cell { glm::vec3(1e9f), glm::vec3(-1e9f), uint32_t(t->things.size()), uint32_t(c.size()) };
        for (const uint32_t i : c) {
            const SeaThing& s = things[i];
            const float r = m_models[s.model].reach * s.size;
            cell.lo = glm::min(cell.lo, s.pos - r);
            cell.hi = glm::max(cell.hi, s.pos + r);
            if (!m_models[s.model].cells.empty())
                t->rocks.push_back(uint32_t(t->things.size()));
            t->things.push_back(s);
        }
        t->grid.push_back(cell);
    }
    return t;
}

void SeaWorld::update(const glm::vec3& at, bool wait)
{
    if (!loaded())
        return;
    const glm::vec3 p(at.x, 0.f, at.z);
    const auto far = [&](int x, int z) {
        const glm::vec3 lo(float(x) * m_tile, 0.f, float(z) * m_tile);
        return apart(lo, lo + glm::vec3(m_tile, 0.f, m_tile), p);
    };
    std::vector<Entry> want;
    std::erase_if(m_tiles, [&](const auto& t) { return far(t.first.first, t.first.second) > kFar; });
    {
        const std::lock_guard<std::mutex> hold(m_lock);
        for (auto& t : m_done) {
            const std::pair<int, int> key { t->x, t->z };
            std::erase(m_underway, key);
            if (far(t->x, t->z) <= kFar && !m_tiles.count(key)) {
                t->serial = ++m_serial;
                m_tiles[key] = std::move(t);
            }
        }
        m_done.clear();
        const int cx = int(std::floor(at.x / m_tile)), cz = int(std::floor(at.z / m_tile));
        const int reach = int(std::ceil(kNear / m_tile));
        for (int z = cz - reach; z <= cz + reach; ++z)
            for (int x = cx - reach; x <= cx + reach; ++x) {
                const auto e = m_index.find({ x, z });
                if (e == m_index.end() || far(x, z) > kNear || m_tiles.count({ x, z }))
                    continue;
                if (wait)
                    want.push_back(e->second);
                else if (std::find(m_underway.begin(), m_underway.end(), std::pair { x, z }) == m_underway.end()) {
                    m_underway.push_back({ x, z });
                    m_wanted.push_back(e->second);
                }
            }
        std::sort(m_wanted.begin(), m_wanted.end(),
                  [&](const Entry& a, const Entry& b) { return far(a.x, a.z) < far(b.x, b.z); });
    }
    m_wake.notify_one();
    for (const Entry& e : want)
        if (auto t = read(e)) {
            t->serial = ++m_serial;
            m_tiles[{ e.x, e.z }] = std::move(t);
        }
}

const SeaTile* SeaWorld::tileAt(float x, float z) const
{
    const auto t = m_tiles.find({ int(std::floor(x / m_tile)), int(std::floor(z / m_tile)) });
    return t == m_tiles.end() ? nullptr : t->second.get();
}

float SeaWorld::floorAt(float x, float z, float none) const
{
    const SeaTile* t = loaded() ? tileAt(x, z) : nullptr;
    if (!t || t->heights.empty())
        return none;
    const float u = std::clamp((x - float(t->x) * m_tile) / m_step, 0.f, float(m_cells) - 1e-3f);
    const float v = std::clamp((z - float(t->z) * m_tile) / m_step, 0.f, float(m_cells) - 1e-3f);
    const int i = int(u), j = int(v);
    const size_t side = size_t(m_cells) + 3;
    float h[4];
    for (int k = 0; k < 4; ++k) {
        const int16_t q = t->heights[size_t(j + 1 + (k >> 1)) * side + size_t(i + 1 + (k & 1))];
        if (q == kNone)
            return none;
        h[k] = float(q) * 0.001f;
    }
    const float f = u - float(i), g = v - float(j);
    return glm::mix(glm::mix(h[0], h[1], f), glm::mix(h[2], h[3], f), g);
}

bool SeaWorld::solidAt(const glm::vec3& p) const
{
    if (!loaded())
        return false;
    if (p.y < floorAt(p.x, p.z, -1e9f))
        return true;
    // (a rock at a tile's rim reaches into the next one)
    constexpr float kRim = 9.f;
    const int x0 = int(std::floor((p.x - kRim) / m_tile)), x1 = int(std::floor((p.x + kRim) / m_tile));
    const int z0 = int(std::floor((p.z - kRim) / m_tile)), z1 = int(std::floor((p.z + kRim) / m_tile));
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            const auto t = m_tiles.find({ x, z });
            if (t == m_tiles.end())
                continue;
            for (const uint32_t i : t->second->rocks) {
                const SeaThing& s = t->second->things[i];
                const SeaModel& m = m_models[s.model];
                const glm::vec3 d = p - s.pos;
                const float r = m.reach * s.size;
                if (glm::dot(d, d) > r * r)
                    continue;
                const glm::vec3 q = (glm::inverse(turnOf(s.turn)) * d / s.size - m.origin) / m.cell;
                const glm::ivec3 c(glm::floor(q + 0.5f));
                if (glm::any(glm::lessThan(c, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(c, m.dims)))
                    continue;
                if (m.cells[(size_t(c.z) * size_t(m.dims.y) + size_t(c.y)) * size_t(m.dims.x) + size_t(c.x)] < 0)
                    return true;
            }
        }
    return false;
}

void SeaWorld::gather(const SeaView& v, float time, float step, SeaDraws& out) const
{
    out.instances.clear();
    out.runs.clear();
    out.floors.clear();
    out.triangles = 0;
    if (!loaded())
        return;
    const float tx = v.tanHalf * v.aspect, ty = v.tanHalf;
    const float sx = std::sqrt(1.f + tx * tx), sy = std::sqrt(1.f + ty * ty);
    const auto seen = [&](const glm::vec3& at, float r) {
        const glm::vec3 d = at - v.eye;
        const float z = glm::dot(d, v.fwd);
        return z > -r && std::abs(glm::dot(d, v.right)) - tx * z < r * sx &&
               std::abs(glm::dot(d, v.up)) - ty * z < r * sy;
    };
    const float pixel = 2.f * v.tanHalf / std::max(v.height, 1.f);
    std::vector<std::vector<SeaInstance>> buckets(m_models.size() * 4);
    const auto put = [&](uint32_t model, const SeaInstance& one, float distance) {
        const SeaModel& m = m_models[model];
        const size_t level = selectMeshLevel(m.levels, std::max(distance, 0.f) / one.size, pixel);
        buckets[size_t(model) * 4 + std::min<size_t>(level, 3)].push_back(one);
    };
    for (const auto& [key, t] : m_tiles) {
        for (const SeaTile::Patch& p : t->patches)
            if (apart(p.lo, p.hi, v.eye) < kSight + 6.f && seen(0.5f * (p.lo + p.hi), 0.5f * glm::length(p.hi - p.lo))) {
                out.floors.push_back({ t.get(), p.first, p.count });
                out.triangles += p.count / 3;
            }
        for (const SeaTile::Cell& c : t->grid) {
            if (apart(c.lo, c.hi, v.eye) > kSight || !seen(0.5f * (c.lo + c.hi), 0.5f * glm::length(c.hi - c.lo)))
                continue;
            for (uint32_t i = c.first; i < c.first + c.count; ++i) {
                const SeaThing& s = t->things[i];
                const SeaModel& m = m_models[s.model];
                const float r = m.reach * s.size, d = glm::length(s.pos - v.eye) - r;
                // small things are lost in the water sooner
                if (d > std::min(kSight, 13.f + 14.f * r) || !seen(s.pos, r))
                    continue;
                SeaInstance one;
                one.pos = s.pos;
                one.size = s.size;
                std::memcpy(one.turn, s.turn, sizeof one.turn);
                one.info = uint32_t(s.skin) | uint32_t(s.own) << 8 | uint32_t(m.kind) << 16;
                put(s.model, one, d);
            }
        }
        for (const SeaSchool& s : t->schools) {
            const float wide = s.radius + 3.f * s.across;
            if (glm::length(s.centre - v.eye) - wide > kSight || !seen(s.centre, wide + 3.f * s.up))
                continue;
            const uint32_t id = uint32_t(s.centre.x * 53.f) * 31u + uint32_t(s.centre.z * 53.f) + s.own;
            const float turn = s.speed / std::max(s.radius, 0.05f);
            for (uint32_t i = 0; i < s.count; ++i) {
                // Round the bank together, each a little for itself (tools/film/reef.py: flock).
                const float size = s.length * (0.8f + 0.4f * chance(id, i, 0));
                const float ahead = bell(id, i, 1) * s.across / std::max(s.radius, 0.05f) * (s.count < 6 ? 6.f : 1.f);
                const float out_ = s.radius + bell(id, i, 4) * s.across * 0.8f, up = bell(id, i, 7) * s.up;
                const float w0 = 6.28f * chance(id, i, 10), w1 = 6.28f * chance(id, i, 11);
                const auto place = [&](float at) {
                    const float a = float(std::fmod(double(turn) * double(at), 6.283185307179586)) + ahead + s.own * 0.0246f;
                    const float r = out_ + 0.10f * s.radius * std::sin(0.31f * at + w1) + 0.2f * s.across * std::sin(0.9f * at + w0);
                    glm::vec3 q = s.centre + glm::vec3(r * std::cos(a), up + 0.10f * std::sin(0.5f * at + w1) * (s.radius > 1.f ? 1.f : 0.2f), r * std::sin(a));
                    q.y = std::clamp(q.y, s.lowest, -1.15f);
                    const glm::vec3 off = q - v.eye; // nor into the eye
                    const float near = glm::length(off);
                    if (near < 0.75f)
                        q += off / std::max(near, 1e-3f) * (0.75f - near);
                    return q;
                };
                const glm::vec3 q = place(time);
                if (!seen(q, size))
                    continue;
                const glm::vec3 way = place(time + 0.08f) - q;
                if (glm::dot(way, way) < 1e-10f)
                    continue;
                const glm::vec3 f = glm::normalize(way * glm::vec3(1.f, 0.6f, 1.f));
                const glm::vec3 side = glm::normalize(glm::cross(f, glm::vec3(0.f, 1.f, 0.f)));
                SeaInstance one;
                one.pos = q;
                one.size = size;
                packTurn(glm::quat_cast(glm::mat3(side, glm::cross(side, f), -f)), one.turn); // (its nose looks along -z)
                one.info = uint32_t(s.paint) | uint32_t(255.f * chance(id, i, 12)) << 8 | uint32_t(SeaKind::Fish) << 16;
                one.beat = float(std::fmod(6.283185307179586 * double(s.beat) * double(time) + double(w0), 6.283185307179586));
                one.before = glm::vec4(place(time - step) - q, 0.f);
                put(s.model, one, glm::length(q - v.eye) - size);
            }
        }
    }
    for (size_t k = 0; k < buckets.size(); ++k) {
        if (buckets[k].empty())
            continue;
        const uint32_t model = uint32_t(k / 4), level = uint32_t(k % 4);
        out.runs.push_back({ model, level, uint32_t(out.instances.size()), uint32_t(buckets[k].size()) });
        out.instances.insert(out.instances.end(), buckets[k].begin(), buckets[k].end());
        out.triangles += uint64_t(m_models[model].levels[level].count / 3) * buckets[k].size();
    }
}

} // namespace vf::voxel
