#include "game/dig.hpp"

#include "voxel/common.hpp"

#include <algorithm>
#include <cmath>

namespace vf::game {

namespace {
constexpr int kSearchUp = 10;   // cells above the mark centre to look for ground
constexpr int kSearchDown = 20;
} // namespace

glm::ivec3 cellOf(glm::vec3 world)
{
    const glm::vec3 c =
        (world + glm::vec3(0.5f * vf::voxel::WORLD)) / vf::voxel::VOXEL;
    return glm::ivec3(glm::floor(c));
}

glm::vec3 cellCentre(glm::ivec3 cell)
{
    return (glm::vec3(cell) + 0.5f) * vf::voxel::VOXEL -
           glm::vec3(0.5f * vf::voxel::WORLD);
}

namespace {

// What a stroke leaves too thin to hold falls with it: sheets and ridges of one or two cells
// between two strokes, and pieces that hang on nothing. (They stayed in the air as chips.)
void crumble(const CellQuery& query, glm::ivec3 centre, int n, const std::set<int>& diggable, DigPlan& plan)
{
    const int kRound = n + 2, kBox = kRound + 5, kSide = 2 * kBox + 1;
    enum : uint8_t { Air, Stays, Loose };
    std::vector<uint8_t> grid(size_t(kSide) * size_t(kSide) * size_t(kSide));
    std::vector<int> mats(grid.size());
    const auto at = [&](glm::ivec3 d) {
        return (size_t(d.y + kBox) * size_t(kSide) + size_t(d.z + kBox)) * size_t(kSide) + size_t(d.x + kBox);
    };
    const auto each = [](int reach, auto&& what) {
        for (int y = -reach; y <= reach; ++y)
            for (int z = -reach; z <= reach; ++z)
                for (int x = -reach; x <= reach; ++x)
                    what(glm::ivec3(x, y, z));
    };
    each(kBox, [&](glm::ivec3 d) {
        const DigCell cell = query(centre.x + d.x, centre.y + d.y, centre.z + d.z);
        grid[at(d)] = !cell.solid ? Air : cell.object || !diggable.count(cell.mat) ? Stays : Loose;
        mats[at(d)] = cell.mat;
    });
    for (const glm::ivec3& c : plan.cells)
        grid[at(c - centre)] = Air;
    const auto fall = [&](glm::ivec3 d) {
        grid[at(d)] = Air;
        plan.cells.push_back(centre + d);
        ++plan.removed[mats[at(d)]];
    };
    const auto step = [](int k) {
        glm::ivec3 d(0);
        d[k / 2] = k % 2 ? 1 : -1;
        return d;
    };
    const auto thin = [&](glm::ivec3 d) {
        for (int axis = 0; axis < 6; axis += 2) {
            const bool a = grid[at(d + step(axis))] == Air, b = grid[at(d + step(axis + 1))] == Air;
            if ((a && (b || grid[at(d + 2 * step(axis + 1))] == Air)) ||
                (b && grid[at(d + 2 * step(axis))] == Air))
                return true;
        }
        return false;
    };
    for (int pass = 0; pass < 4; ++pass) {
        std::vector<glm::ivec3> falls;
        each(kRound, [&](glm::ivec3 d) {
            if (d.x * d.x + d.y * d.y + d.z * d.z <= kRound * kRound && grid[at(d)] == Loose && thin(d))
                falls.push_back(d);
        });
        if (falls.empty())
            break;
        for (const glm::ivec3& d : falls)
            fall(d);
    }
    // what still hangs together with the ground outside the box is held
    std::vector<uint8_t> held(grid.size(), 0);
    std::vector<glm::ivec3> open;
    each(kBox, [&](glm::ivec3 d) {
        const glm::ivec3 far = glm::abs(d);
        if (grid[at(d)] == Stays || (grid[at(d)] == Loose && std::max({ far.x, far.y, far.z }) == kBox)) {
            held[at(d)] = 1;
            open.push_back(d);
        }
    });
    while (!open.empty()) {
        const glm::ivec3 d = open.back();
        open.pop_back();
        for (int k = 0; k < 6; ++k) {
            const glm::ivec3 e = d + step(k), far = glm::abs(e);
            if (std::max({ far.x, far.y, far.z }) > kBox || held[at(e)] || grid[at(e)] == Air)
                continue;
            held[at(e)] = 1;
            open.push_back(e);
        }
    }
    each(kBox, [&](glm::ivec3 d) {
        if (grid[at(d)] == Loose && !held[at(d)])
            fall(d);
    });
}

// How firm the ground is at a cell, about -1..1: lumps of some three cells, the same for ever.
float lumps(glm::ivec3 cell)
{
    constexpr int kLump = 3;
    const auto fixed = [](glm::ivec3 p) {
        uint32_t h = uint32_t(p.x) * 73856093u ^ uint32_t(p.y) * 19349663u ^ uint32_t(p.z) * 83492791u;
        h = (h ^ (h >> 15)) * 2246822519u;
        h = (h ^ (h >> 13)) * 3266489917u;
        return float((h ^ (h >> 16)) & 0xffffu) / 32767.5f - 1.f;
    };
    const glm::ivec3 at = glm::ivec3(glm::floor(glm::vec3(cell) / float(kLump)));
    glm::vec3 f = glm::vec3(cell - at * kLump) / float(kLump);
    f = f * f * (3.f - 2.f * f);
    float sum = 0.f;
    for (int k = 0; k < 8; ++k) {
        const glm::ivec3 o(k & 1, (k >> 1) & 1, k >> 2);
        const glm::vec3 w = glm::mix(1.f - f, f, glm::vec3(o));
        sum += w.x * w.y * w.z * fixed(at + o);
    }
    return std::clamp(1.5f * sum, -1.f, 1.f);
}

} // namespace

DigPlan planDig(const CellQuery& query, glm::ivec3 centre, float diameterM,
                const std::set<int>& diggable, float rough)
{
    DigPlan plan;
    const float r = std::max(0.5f, 0.5f * diameterM / vf::voxel::VOXEL);
    const int n = int(std::ceil(r * (1.f + rough)));
    for (int dy = -n; dy <= n; ++dy) {
        for (int dx = -n; dx <= n; ++dx) {
            for (int dz = -n; dz <= n; ++dz) {
                const glm::ivec3 c = centre + glm::ivec3(dx, dy, dz);
                const float far = std::sqrt(float(dx * dx + dy * dy + dz * dz));
                if (far > r * (rough > 0.f ? 1.f + rough * lumps(c) : 1.f))
                    continue;
                const DigCell cell = query(c.x, c.y, c.z);
                if (!cell.solid)
                    continue;
                if (cell.object || diggable.count(cell.mat) == 0) {
                    ++plan.refused;
                    continue;
                }
                plan.cells.push_back(c);
                ++plan.removed[cell.mat];
            }
        }
    }
    if (!plan.cells.empty())
        crumble(query, centre, n, diggable, plan);
    return plan;
}

namespace {

// The highest solid cell with air above it in each column, near `centreY`;
// columns whose top belongs to an object are left out.
std::vector<glm::ivec3> surfaceCells(const CellQuery& query,
                                     const std::set<std::pair<int, int>>& columns,
                                     int centreY)
{
    std::vector<glm::ivec3> out;
    for (const auto& [x, z] : columns) {
        bool airAbove = !query(x, centreY + kSearchUp + 1, z).solid;
        for (int y = centreY + kSearchUp; y >= centreY - kSearchDown; --y) {
            const DigCell c = query(x, y, z);
            if (c.solid && airAbove) {
                if (!c.object)
                    out.emplace_back(x, y, z);
                break;
            }
            airAbove = !c.solid;
        }
    }
    return out;
}

} // namespace

float coveredShare(const CellQuery& query, glm::vec3 lo, glm::vec3 hi)
{
    // cells whose centre lies in the footprint and above the box
    const glm::ivec3 first = cellOf({ lo.x, hi.y, lo.z });
    const glm::ivec3 last = cellOf(hi + glm::vec3(0.f, 0.4f, 0.f));
    int columns = 0, covered = 0;
    for (int x = first.x; x <= last.x; ++x) {
        const float cx = cellCentre({ x, 0, 0 }).x;
        if (cx < lo.x || cx > hi.x)
            continue;
        for (int z = first.z; z <= last.z; ++z) {
            const float cz = cellCentre({ 0, 0, z }).z;
            if (cz < lo.z || cz > hi.z)
                continue;
            ++columns;
            for (int y = first.y; y <= last.y; ++y) {
                if (cellCentre({ 0, y, 0 }).y <= hi.y)
                    continue;
                const DigCell c = query(x, y, z);
                if (c.solid && !c.object) {
                    ++covered;
                    break;
                }
            }
        }
    }
    return columns ? float(covered) / float(columns) : 0.f;
}

bool clearView(const CellQuery& query, glm::vec3 from, glm::vec3 to)
{
    const float length = glm::length(to - from);
    const int steps = int(length / 0.025f) + 1;
    for (int i = 0; i <= steps; ++i) {
        const glm::ivec3 c = cellOf(glm::mix(from, to, float(i) / float(steps)));
        if (query(c.x, c.y, c.z).solid)
            return false;
    }
    return true;
}

std::vector<glm::ivec3> planDisk(const CellQuery& query, glm::ivec3 centre, int radiusCells)
{
    std::set<std::pair<int, int>> columns;
    for (int dx = -radiusCells; dx <= radiusCells; ++dx)
        for (int dz = -radiusCells; dz <= radiusCells; ++dz)
            if (dx * dx + dz * dz <= radiusCells * radiusCells)
                columns.insert({ centre.x + dx, centre.z + dz });
    return surfaceCells(query, columns, centre.y);
}

std::vector<glm::ivec3> planCross(const CellQuery& query, glm::ivec3 centre, int halfCells,
                                  int widthCells)
{
    std::set<std::pair<int, int>> columns;
    for (int i = -halfCells; i <= halfCells; ++i) {
        for (int w = 0; w < widthCells; ++w) {
            columns.insert({ centre.x + i + w, centre.z + i });
            columns.insert({ centre.x + i + w, centre.z - i });
        }
    }
    return surfaceCells(query, columns, centre.y);
}

std::vector<glm::ivec3> planRegion(const CellQuery& query, glm::ivec3 lo, glm::ivec3 hi,
                                   int mat)
{
    std::vector<glm::ivec3> out;
    for (int y = lo.y; y <= hi.y; ++y)
        for (int x = lo.x; x <= hi.x; ++x)
            for (int z = lo.z; z <= hi.z; ++z) {
                const DigCell c = query(x, y, z);
                if (c.solid && c.mat == mat)
                    out.emplace_back(x, y, z);
            }
    return out;
}

} // namespace vf::game
