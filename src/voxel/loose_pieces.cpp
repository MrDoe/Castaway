#include "voxel/loose_pieces.hpp"

#include "voxel/chunk_store.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>

namespace vf::voxel {

std::vector<LoosePiece> loosePieces(const std::vector<GlbGpuVertex>& verts, const std::vector<uint32_t>& indices)
{
    std::vector<uint32_t> of(verts.size());
    std::iota(of.begin(), of.end(), 0u);
    const auto root = [&](uint32_t i) {
        while (of[i] != i)
            i = of[i] = of[of[i]];
        return i;
    };
    const auto join = [&](uint32_t a, uint32_t b) {
        a = root(a), b = root(b);
        of[std::max(a, b)] = std::min(a, b); // (a piece's root is its first vertex)
    };
    std::map<std::tuple<float, float, float>, uint32_t> at;
    for (uint32_t i = 0; i < verts.size(); ++i)
        join(i, at.try_emplace({ verts[i].pos.x, verts[i].pos.y, verts[i].pos.z }, i).first->second);
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
        join(indices[t], indices[t + 1]);
        join(indices[t], indices[t + 2]);
    }
    std::vector<uint32_t> last(verts.size(), 0);
    for (uint32_t i = 0; i < verts.size(); ++i)
        last[root(i)] = i;
    std::vector<LoosePiece> out;
    for (uint32_t i = 0; i < verts.size();) {
        uint32_t end = last[root(i)]; // (runs that reach into each other are one piece)
        for (uint32_t k = i; k <= end; ++k)
            end = std::max(end, last[root(k)]);
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (uint32_t k = i; k <= end; ++k) {
            lo = glm::min(lo, verts[k].pos);
            hi = glm::max(hi, verts[k].pos);
        }
        out.push_back({ i, end - i + 1, { 0.5f * (lo.x + hi.x), lo.y, 0.5f * (lo.z + hi.z) } });
        i = end + 1;
    }
    return out;
}

float groundGone(const ChunkStore& store, float x, float z)
{
    const int cx = int(std::floor((x + 0.5f * WORLD) / VOXEL)), cz = int(std::floor((z + 0.5f * WORLD) / VOXEL));
    const int turf = store.turfAt(cx, cz);
    if (turf < 0 || !store.dugAt(cx, turf, cz))
        return 0.f;
    for (int y = turf; y >= 0; --y)
        if (const StoreCell c = store.drawnAt(cx, y, cz); c.solid && !c.obj)
            return float(turf - y) * VOXEL;
    return 0.f;
}

std::pair<uint32_t, uint32_t> settle(std::vector<LoosePiece>& pieces, std::vector<GlbGpuVertex>& verts,
                                     glm::vec2 lo, glm::vec2 hi, const std::function<float(float, float)>& gone)
{
    const auto inside = [&](glm::vec3 p) { return p.x >= lo.x && p.z >= lo.y && p.x <= hi.x && p.z <= hi.y; };
    uint32_t from = uint32_t(verts.size()), to = 0;
    for (LoosePiece& p : pieces) {
        if (!inside(p.foot) && !inside(p.foot + p.moved))
            continue;
        glm::vec3 at = p.foot;
        float down = gone(at.x, at.z);
        for (int roll = 0; roll < 8; ++roll) { // to the deepest place beside it, as long as that is a step down
            constexpr int kBeside = 2;
            glm::vec3 next = at;
            float deepest = down + 1.5f * VOXEL;
            for (int z = -kBeside; z <= kBeside; ++z)
                for (int x = -kBeside; x <= kBeside; ++x) {
                    const glm::vec3 q = at + glm::vec3(x, 0, z) * VOXEL;
                    const float d = gone(q.x, q.z);
                    if (d > deepest)
                        deepest = d, next = q;
                }
            if (next == at)
                break;
            at = next, down = deepest;
        }
        const glm::vec3 moved(at.x - p.foot.x, -down, at.z - p.foot.z);
        if (glm::length(moved - p.moved) < 1e-4f)
            continue;
        for (uint32_t k = p.first; k < p.first + p.count; ++k)
            verts[k].pos += moved - p.moved;
        p.moved = moved;
        from = std::min(from, p.first);
        to = std::max(to, p.first + p.count);
    }
    return to > from ? std::pair { from, to } : std::pair { 0u, 0u };
}

} // namespace vf::voxel
