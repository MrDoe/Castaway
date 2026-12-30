#pragma once
// WHAT LIES LOOSE ON THE GROUND: the stones and shells of a beach are one model for a whole stretch, but
// each is a piece of its own. Where the ground under one is dug away, that one goes down with it.
#include "voxel/glb_mesh.hpp"

#include <cstdint>
#include <functional>
#include <vector>

#include <glm/glm.hpp>

namespace vf::voxel {

class ChunkStore;

struct LoosePiece {
    uint32_t first = 0, count = 0; // its run of vertices
    glm::vec3 foot { 0.f };        // the middle of its underside, as it was laid down
    glm::vec3 moved { 0.f };       // where it has gone since, from there (m)
};

// The pieces of a model whose triangles hang together (points at one place count as one).
std::vector<LoosePiece> loosePieces(const std::vector<GlbGpuVertex>& verts, const std::vector<uint32_t>& indices);

// How far the ground at (x, z) has gone down since the world was made: 0 under whole turf, even over a tunnel.
float groundGone(const ChunkStore& store, float x, float z);

// Puts every piece that lies inside lo..hi (x, z) on its ground again, and lets one at the edge of a hole
// roll down into it. `gone`: groundGone at a place. Returns the first and one past the last vertex
// moved, both 0 when none was.
std::pair<uint32_t, uint32_t> settle(std::vector<LoosePiece>& pieces, std::vector<GlbGpuVertex>& verts,
                                     glm::vec2 lo, glm::vec2 hi, const std::function<float(float, float)>& gone);

} // namespace vf::voxel
