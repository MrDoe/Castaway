#pragma once

#include "render/motion_blur_pass.hpp" // PrevCam
#include "render/set_ring.hpp"
#include "rhi/context.hpp"
#include "rhi/resources.hpp"

namespace vf {

// The camera a frame was drawn with, turned by a part of a pixel, and the same
// without that.
struct TaaView {
    glm::vec3 pos, drawnRight, drawnUp, drawnFwd, right, up, fwd;
    float tanHalfFov = 1.f, aspect = 1.f;
};

// Temporal anti-aliasing resolve (taa_resolve.comp): the frame after tone
// mapping and the last resolved one, each pixel of that fetched from where its
// surface was. The foliage-card pass can add the positions of its cards, so
// that grass, leaves and fur go with the surface seen; the meshes say how far
// they have moved by themselves (MicroSvoPass::motionView).
class TaaPass {
public:
    bool init(const Context& ctx);
    void destroy();

    // All in GENERAL. No cards or motion: a null view, a 1x1 image in its place.
    struct Images {
        VkImageView current, history, out, gpos, cards, prevPos, outPos, outHistory, motion;
    };
    void updateDescriptors(const Images& images);

    // `prev`: last frame's camera, without its jitter
    void record(VkCommandBuffer cmd, uint32_t width, uint32_t height, float historyBlend,
                bool firstFrame, const TaaView& view, const PrevCam& prev) const;

    bool ready() const { return m_pipeline != VK_NULL_HANDLE; }

private:
    const Context* m_ctx = nullptr;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    SetRing m_ring;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
    Image3D m_dummyPos {};
};

} // namespace vf
