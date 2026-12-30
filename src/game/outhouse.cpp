#include "game/outhouse.hpp"

#include "voxel/common.hpp"

#include <algorithm>
#include <cmath>
#include <climits>

namespace vf::game {

namespace {

constexpr int kUp = 25, kDown = 40; // cells looked through for the ground
constexpr int kReach = 7;           // columns searched round the dug cell
constexpr int kOpen = 20;           // columns that make a pit and not a post hole
constexpr float kPit = 0.28f;       // m: the pit that stays open under the seat

// The ground's top cell in a column, or INT_MIN.
int groundTop(const CellQuery& query, int x, int z, int near, int* mat = nullptr)
{
    for (int y = near + kUp; y >= near - kDown; --y) {
        const DigCell c = query(x, y, z);
        if (!c.solid || c.object)
            continue;
        if (mat)
            *mat = c.mat;
        return y;
    }
    return INT_MIN;
}

int cells(float m) { return int(std::lround(m / vf::voxel::VOXEL)); }

// The ground round the hut's place, just outside its walls: a hole he has dug lies inside.
struct Round {
    std::vector<int> tops;
    int grass = 0;
    int middle() const
    {
        std::vector<int> t = tops;
        std::nth_element(t.begin(), t.begin() + long(t.size() / 2), t.end());
        return t[t.size() / 2];
    }
};
Round roundAbout(const CellQuery& query, glm::ivec3 at, const OuthouseDef& def)
{
    Round out;
    const int r = cells(def.half + def.back) + 1;
    for (int k = 0; k < 24; ++k) {
        const float a = float(k) * 6.2831853f / 24.f;
        int mat = -1;
        const int top = groundTop(query, at.x + int(std::lround(std::cos(a) * float(r))),
                                  at.z + int(std::lround(std::sin(a) * float(r))), at.y, &mat);
        if (top == INT_MIN)
            continue;
        out.tops.push_back(top);
        out.grass += std::find(def.ground.begin(), def.ground.end(), mat) != def.ground.end();
    }
    return out;
}

} // namespace

PitJudged judgePlace(const CellQuery& query, glm::ivec3 at, const OuthouseDef& def)
{
    const glm::vec3 p = cellCentre(at);
    for (size_t i = 0; i < def.off.size(); ++i)
        if (glm::distance(glm::vec2(p.x, p.z), def.off[i].at) < def.off[i].radius)
            return { PitPlace::Off, int(i) };
    const Round round = roundAbout(query, at, def);
    if (round.tops.empty() || round.grass * 2 <= int(round.tops.size()))
        return { PitPlace::Sand };
    const auto [lo, hi] = std::minmax_element(round.tops.begin(), round.tops.end());
    if (float(*hi - *lo) * vf::voxel::VOXEL > def.slope + 1e-3f)
        return { PitPlace::Steep };
    const int top = round.middle(), n = cells(def.half + def.back);
    for (int dx = -n; dx <= n; ++dx)
        for (int dz = -n; dz <= n; ++dz)
            for (int y = top + 5; y <= top + 24; y += 2) { // (above undergrowth and stones)
                const DigCell c = query(at.x + dx, y, at.z + dz);
                if (c.solid && c.object)
                    return { PitPlace::Cramped };
            }
    return {};
}

const std::string& placeWords(const OuthouseDef& def, const PitJudged& judged)
{
    static const std::string none;
    switch (judged.place) {
    case PitPlace::Sand: return def.sand;
    case PitPlace::Steep: return def.steep;
    case PitPlace::Cramped: return def.cramped;
    case PitPlace::Off: return judged.off >= 0 && judged.off < int(def.off.size()) ? def.off[size_t(judged.off)].says : none;
    case PitPlace::Good: break;
    }
    return none;
}

std::optional<PitSite> findPit(const CellQuery& query, glm::ivec3 dug, const OuthouseDef& def)
{
    const Round round = roundAbout(query, dug, def);
    if (round.tops.empty())
        return std::nullopt;
    const int top = round.middle(), deep = cells(def.depth);
    glm::ivec2 sum(0);
    int open = 0;
    for (int dx = -kReach; dx <= kReach; ++dx)
        for (int dz = -kReach; dz <= kReach; ++dz) {
            bool air = true;
            for (int y = top - deep + 1; air && y <= top; ++y)
                air = !query(dug.x + dx, y, dug.z + dz).solid;
            if (air) {
                sum += glm::ivec2(dug.x + dx, dug.z + dz);
                ++open;
            }
        }
    if (open < kOpen)
        return std::nullopt;
    return PitSite { { int(std::lround(float(sum.x) / float(open))), top, int(std::lround(float(sum.y) / float(open))) } };
}

PitLevel levelPit(const CellQuery& query, const PitSite& site, const OuthouseDef& def)
{
    PitLevel out;
    const int n = cells(1.5f * (def.half + def.back)) + 1, top = site.centre.y;
    for (int dx = -n; dx <= n; ++dx)
        for (int dz = -n; dz <= n; ++dz) {
            const int x = site.centre.x + dx, z = site.centre.z + dz;
            const glm::vec3 local = worldToHouse(site, def, cellCentre({ x, top, z }));
            if (std::max(std::abs(local.x), std::abs(local.z)) > def.half + vf::voxel::VOXEL)
                continue;
            const bool pit = std::sqrt(float(dx * dx + dz * dz)) * vf::voxel::VOXEL < kPit;
            for (int y = top + 1; y <= top + kUp; ++y) // (and what undergrowth there is)
                if (query(x, y, z).solid)
                    out.clear.emplace_back(x, y, z);
            for (int y = top; y > top - kDown; --y) {
                const bool solid = query(x, y, z).solid;
                if (pit && y > top - cells(def.depth)) {
                    if (solid)
                        out.clear.emplace_back(x, y, z);
                } else if (!pit && y == top) {
                    out.fill.emplace_back(x, y, z); // (bare: no grass grows through the boards)
                } else if (solid) {
                    break;
                } else {
                    out.fill.emplace_back(x, y, z);
                }
            }
        }
    return out;
}

glm::vec3 houseToWorld(const PitSite& site, const OuthouseDef& def, glm::vec3 local)
{
    const float c = std::cos(site.yaw), s = std::sin(site.yaw), z = local.z - def.back;
    return cellCentre(site.centre) +
           glm::vec3(c * local.x + s * z, 0.5f * vf::voxel::VOXEL + local.y, -s * local.x + c * z);
}

glm::vec3 worldToHouse(const PitSite& site, const OuthouseDef& def, glm::vec3 world)
{
    const float c = std::cos(site.yaw), s = std::sin(site.yaw);
    const glm::vec3 d = world - cellCentre(site.centre);
    return { c * d.x - s * d.z, d.y - 0.5f * vf::voxel::VOXEL, s * d.x + c * d.z + def.back };
}

glm::vec3 outhouseAt(const PitSite& site, const OuthouseDef& def)
{
    return houseToWorld(site, def, glm::vec3(0.f));
}

float doorTowards(const PitSite& site, glm::vec2 him)
{
    const glm::vec3 pit = cellCentre(site.centre);
    return std::atan2(pit.x - him.x, pit.z - him.y);
}

NailBlow nailBlow(Nailing& n, int blows, float dt, bool leaves)
{
    if (!n.on())
        return NailBlow::None;
    if (leaves) {
        n.t = -1.f;
        return NailBlow::None;
    }
    const bool first = n.t == 0.f;
    const float was = n.t / kNailStroke, now = (n.t + dt) / kNailStroke;
    n.t += dt;
    if (now >= float(blows)) {
        n.t = -1.f;
        return NailBlow::None;
    }
    if (std::floor(now - kNailHit) > std::floor(was - kNailHit))
        return NailBlow::Hits;
    return first || std::floor(now) > std::floor(was) ? NailBlow::Swings : NailBlow::None;
}

} // namespace vf::game
