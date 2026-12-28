#pragma once
// Draws the sea round the voxel square (voxel/sea_world.hpp): floor, corals, sharp rocks, grass,
// fish. Only from under water: from above, the surface hides it. Runs after the voxel world and
// before the micro objects, reads their set 0 (lights, G-buffer) and brings its own set 1.
#include "render/micro_svo_pass.hpp"
#include "voxel/sea_world.hpp"

#include <array>

namespace vf {

class SeaPass {
public:
    bool init(const Context& ctx, VkDescriptorSetLayout shared);
    void destroy();
    // The models and pictures of `dir` (scenery/<name>/sea). Blocking; the device must be idle.
    bool setWorld(const voxel::SeaWorld& sea, const std::string& dir);
    void record(VkCommandBuffer cmd, const RaymarchPush& push, uint32_t frameSlot, VkDescriptorSet shared,
                const voxel::SeaWorld& sea, float step);
    const voxel::SeaDraws& last() const { return m_draws; }

private:
    static constexpr uint32_t kSlots = 3;     // frames under way (App's kMaxFramesInFlight)
    static constexpr uint32_t kTiles = 16;
    static constexpr uint32_t kMost = 60000;  // instances in one frame
    struct Tile {
        Buffer verts, indices;
        uint64_t serial = 0, used = 0;
    };
    bool upload(Buffer& out, const void* data, size_t bytes, VkBufferUsageFlags usage);
    bool picture(const std::string& file, bool colour, Image3D& out);
    bool pipelines();
    Tile* place(const voxel::SeaTile& t);
    void drop();

    const Context* m_ctx = nullptr;
    VkDescriptorSetLayout m_layout1 = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;
    std::array<VkPipeline, 4> m_pipes {};     // floor depth, floor, things depth, things
    std::array<Image3D, 6> m_pictures {};
    Buffer m_skins, m_verts, m_indices;
    std::array<Buffer, kSlots> m_instances {};
    std::array<Image3D, kSlots> m_depth {};
    std::array<VkExtent2D, kSlots> m_extent {};
    std::array<Tile, kTiles> m_tiles {};
    uint64_t m_frame = 0;
    bool m_ready = false;
    voxel::SeaDraws m_draws;
};

} // namespace vf
