#include "render/taa_pass.hpp"

#include <core/paths.hpp>
#include <fstream>
#include <spdlog/spdlog.h>

namespace vf {
namespace {

std::vector<uint8_t> loadSpirv(const std::string& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        spdlog::critical("Cannot open shader '{}'", path);
        return {};
    }
    const size_t n = static_cast<size_t>(f.tellg());
    f.seekg(0);
    std::vector<uint8_t> d(n);
    f.read(reinterpret_cast<char*>(d.data()), static_cast<std::streamsize>(n));
    return d;
}

constexpr uint32_t kImages = 9;

struct PushData { // taa_resolve.comp's PC
    glm::vec4 a, camPos, drawnR, drawnU, drawnF, camR, camU, camF, prevPos, prevR, prevU, prevF;
};

} // namespace

bool TaaPass::init(const Context& ctx)
{
    m_ctx = &ctx;
    VkDevice dev = ctx.device();

    VkDescriptorSetLayoutBinding b[kImages] = {};
    for (uint32_t i = 0; i < kImages; ++i)
        b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT,
                nullptr};

    VkDescriptorSetLayoutCreateInfo li {
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = kImages;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev, &li, nullptr, &m_setLayout) != VK_SUCCESS)
        return false;

    VkPushConstantRange pc {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushData)};
    VkPipelineLayoutCreateInfo pli {
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &m_setLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pc;
    if (vkCreatePipelineLayout(dev, &pli, nullptr, &m_layout) != VK_SUCCESS)
        return false;

    auto spirv = loadSpirv(std::string(vf::shaderDir()) + "/taa_resolve.comp.spv");
    if (spirv.empty())
        return false;

    VkShaderModuleCreateInfo mci {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mci.codeSize = spirv.size();
    mci.pCode = reinterpret_cast<const uint32_t*>(spirv.data());
    VkShaderModule mod;
    vkCreateShaderModule(dev, &mci, nullptr, &mod);

    VkComputePipelineCreateInfo cpi {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpi.layout = m_layout;
    cpi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = mod;
    cpi.stage.pName = "main";
    const VkResult r = vkCreateComputePipelines(dev, ctx.pipelineCache(), 1, &cpi,
                                                nullptr, &m_pipeline);
    vkDestroyShaderModule(dev, mod, nullptr);
    if (r != VK_SUCCESS) {
        spdlog::critical("taa: pipeline failed ({})", int(r));
        return false;
    }

    // A placeholder lets the resolve shader use one layout whether or not a
    // foliage-card position target is currently allocated.
    m_dummyPos = makeImage2D(ctx, 1, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                             VK_IMAGE_USAGE_STORAGE_BIT);
    if (!m_dummyPos.img)
        return false;
    ctx.immediateSubmit([&](VkCommandBuffer cmd) {
        vf::transitionImage(cmd, m_dummyPos.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            VK_ACCESS_2_MEMORY_WRITE_BIT);
    });

    VkDescriptorPoolSize sizes[1] = {
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kImages * SetRing::kSize}};
    VkDescriptorPoolCreateInfo pi {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = SetRing::kSize;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(dev, &pi, nullptr, &m_pool) != VK_SUCCESS)
        return false;
    if (!m_ring.allocate(dev, m_pool, m_setLayout))
        return false;
    m_set = m_ring.current();
    return true;
}

void TaaPass::updateDescriptors(const Images& im)
{
    if (!m_set || !m_ctx || !im.current || !im.history || !im.out || !im.gpos || !im.prevPos ||
        !im.outPos || !im.outHistory)
        return;
    m_set = m_ring.next();
    const VkImageView views[kImages] = { im.current, im.history, im.out, im.gpos,
                                         im.cards ? im.cards : m_dummyPos.view,
                                         im.prevPos, im.outPos, im.outHistory,
                                         im.motion ? im.motion : m_dummyPos.view };
    VkDescriptorImageInfo info[kImages];
    VkWriteDescriptorSet w[kImages];
    for (uint32_t i = 0; i < kImages; ++i) {
        info[i] = { VK_NULL_HANDLE, views[i], VK_IMAGE_LAYOUT_GENERAL };
        w[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, i, 0, 1,
                 VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &info[i], nullptr, nullptr };
    }
    vkUpdateDescriptorSets(m_ctx->device(), kImages, w, 0, nullptr);
}

void TaaPass::record(VkCommandBuffer cmd, uint32_t width, uint32_t height, float historyBlend,
                     bool firstFrame, const TaaView& v, const PrevCam& prev) const
{
    if (!m_pipeline || !m_set || width == 0 || height == 0)
        return;
    const PushData pc { { 1.f / float(width), 1.f / float(height), historyBlend, firstFrame ? 1.f : 0.f },
                        { v.pos, v.tanHalfFov }, { v.drawnRight, v.aspect }, { v.drawnUp, 0.f },
                        { v.drawnFwd, 0.f }, { v.right, 0.f }, { v.up, 0.f }, { v.fwd, 0.f },
                        { prev.pos, prev.tanHalfFov }, { prev.right, prev.aspect }, { prev.up, 0.f },
                        { prev.fwd, 0.f } };

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1,
                            &m_set, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
}

void TaaPass::destroy()
{
    if (!m_ctx)
        return;
    VkDevice dev = m_ctx->device();
    if (m_pool)
        vkDestroyDescriptorPool(dev, m_pool, nullptr);
    if (m_setLayout)
        vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
    if (m_layout)
        vkDestroyPipelineLayout(dev, m_layout, nullptr);
    if (m_pipeline)
        vkDestroyPipeline(dev, m_pipeline, nullptr);
    destroyImage3D(*m_ctx, m_dummyPos);
    m_pool = VK_NULL_HANDLE;
    m_setLayout = VK_NULL_HANDLE;
    m_layout = VK_NULL_HANDLE;
    m_pipeline = VK_NULL_HANDLE;
    m_set = VK_NULL_HANDLE;
}

} // namespace vf
