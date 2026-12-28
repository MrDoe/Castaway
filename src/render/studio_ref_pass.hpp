#pragma once
#include "rhi/context.hpp"
#include "rhi/resources.hpp"

#include <glm/glm.hpp>

#include <cstdint>

namespace vf {

// The animation studio's REFERENCE COMPARE pass: composites a reference
// photograph over the finished studio frame (m_offscreen, LDR 8-bit) as an
// overlay, a wipe or an absolute difference, in one compute dispatch after
// the post pass. Only the studio dispatches it; with the compare mode off the
// frame is never touched.
class StudioRefPass {
public:
    bool init(const Context& ctx);
    void destroy();
    bool valid() const { return m_pipeline != VK_NULL_HANDLE; }

    // The image post writes (storage read+write), and the G-buffer mask (sampled by texelFetch in mode 4:
    // alpha > 0.5 = subject; layout GENERAL, the micro pass writes it with imageStore). Call when they are
    // made anew, with both: one at a time, the set was written once with the other's destroyed view, and
    // the driver crashed on it as the player changed the resolution. Drains the queue first.
    void setImages(VkImageView out, VkImageView mask, VkImageLayout maskLayout);
    // The reference picture (null = the dummy).
    void setReferenceImage(VkImageView view);

    // mode: 1 overlay, 2 difference, 3 wipe, 4 match (photo over the subject,
    // post-tonemap, exact display sRGB). `scale`/`offset`: picture pixel
    // = screen pixel * scale + offset; picSize in pixels; wipe as a fraction
    // of the view width; alpha for the overlay; gain for the difference;
    // `region` (picture pixels x0,y0,x1,y1; all zero = the whole picture) is
    // the only part of the picture the pass draws.
    void record(VkCommandBuffer cmd, uint32_t extentW, uint32_t extentH, int mode,
                float gain, glm::vec2 scale, glm::vec2 offset, glm::vec2 picSize,
                float wipe, float alpha, glm::vec4 region) const;

private:
    const Context* m_ctx = nullptr;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;
    Image3D m_dummy {};
    VkImageView m_outView = VK_NULL_HANDLE;
    VkImageView m_refView = VK_NULL_HANDLE; // null = dummy
    VkImageView m_maskView = VK_NULL_HANDLE; // null = black dummy (alpha 0)
    VkImageLayout m_maskLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    void writeSet();
};

} // namespace vf
