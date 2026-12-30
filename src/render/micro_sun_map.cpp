// The sun map: what the meshes (figures, animals, tools, things) keep of the
// sun, seen along its light and drawn once a frame before the world. The ground,
// the grass and the meshes look into it (shaders/sun_map.glsl). The voxel world
// is not in it: its shadows are baked, or relit (sun_relight.comp).
//
// Two pictures side by side, both round the eye: a near fine one, a far coarse one.
#include "render/micro_svo_pass.hpp"
#include "render/micro_world_row.hpp"
#include "voxel/common.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <spdlog/spdlog.h>

namespace vf {

namespace {
// micro_rig.glsl ownShadowFrame, line by line
glm::mat3 sunFrame(glm::vec3 sun)
{
    const glm::vec3 f = -glm::normalize(sun);
    const glm::vec3 r = glm::normalize(
        glm::cross(std::abs(f.y) < 0.99f ? glm::vec3(0.f, 1.f, 0.f) : glm::vec3(1.f, 0.f, 0.f), f));
    return glm::mat3(r, glm::cross(f, r), f);
}
} // namespace

bool MicroSvoPass::createSunMap(const VkGraphicsPipelineCreateInfo& likeOwnShadow, VkShaderModule glbVert,
                                VkShaderModule meshVert, const VkPipelineVertexInputStateCreateInfo& noInput)
{
    VkDevice dev = m_ctx->device();
    const VkSpecializationMapEntry se { 0, 0, sizeof(int32_t) };
    const int32_t two = 2; // kShadowPass
    const VkSpecializationInfo spec { 1, &se, sizeof(two), &two };
    VkPipelineShaderStageCreateInfo stage = likeOwnShadow.pStages[0];
    stage.pSpecializationInfo = &spec;
    stage.module = glbVert;
    VkGraphicsPipelineCreateInfo gp = likeOwnShadow;
    gp.pStages = &stage;
    const bool glb = vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &gp, nullptr,
                                               &m_glbSunPipeline) == VK_SUCCESS;
    stage.module = meshVert;
    gp.pVertexInputState = &noInput;
    const bool mesh = vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &gp, nullptr,
                                                &m_meshSunPipeline) == VK_SUCCESS;
    if (!glb)
        m_glbSunPipeline = VK_NULL_HANDLE;
    if (!mesh)
        m_meshSunPipeline = VK_NULL_HANDLE;
    return glb && mesh;
}

bool MicroSvoPass::createSunMapImage()
{
    m_sunMap = makeImage2D(*m_ctx, kSunMapSize * kSunMaps, kSunMapSize, VK_FORMAT_D16_UNORM,
                           VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           VK_IMAGE_ASPECT_DEPTH_BIT);
    VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return m_sunMap.img &&
           vkCreateSampler(m_ctx->device(), &sci, nullptr, &m_sunMapSampler) == VK_SUCCESS &&
           m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
               vf::transitionImage(cmd, m_sunMap.img, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                                   VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                                   VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
           });
}

void MicroSvoPass::destroySunMap()
{
    VkDevice dev = m_ctx->device();
    for (VkPipeline* p : { &m_glbSunPipeline, &m_meshSunPipeline }) {
        if (*p)
            vkDestroyPipeline(dev, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    if (m_sunMapSampler)
        vkDestroySampler(dev, m_sunMapSampler, nullptr);
    m_sunMapSampler = VK_NULL_HANDLE;
    destroyImage3D(*m_ctx, m_sunMap);
}

bool MicroSvoPass::recordSunMap(VkCommandBuffer cmd, const RaymarchPush& push, uint32_t frameSlot,
                                glm::vec4 maps[kSunMaps])
{
    for (uint32_t k = 0; k < kSunMaps; ++k)
        maps[k] = glm::vec4(0.f);
    const glm::vec3 sun(push.sunDir);
    static const bool off = std::getenv("VF_NO_SUN_MAP") != nullptr;
    if (off || m_worldCount == 0 || !m_set || !m_glbSunPipeline || !m_meshSunPipeline || !m_sunMap.img || sun.y <= 0.f)
        return false;

    const uint32_t slot = frameSlot % kMeshSlots;
    uploadWorldTable(cmd, slot);
    m_faceTable.upload(*m_ctx, cmd, slot);

    const auto turn = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                          VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
        vf::transitionImage(cmd, m_sunMap.img, VK_IMAGE_ASPECT_DEPTH_BIT, from, to, ss, sa, ds, da);
    };
    constexpr VkPipelineStageFlags2 readers =
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    turn(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, readers, VK_ACCESS_2_NONE,
         VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo depth { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    depth.imageView = m_sunMap.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil = { 1.0f, 0 };
    VkRenderingInfo ri { VK_STRUCTURE_TYPE_RENDERING_INFO };
    ri.renderArea = { { 0, 0 }, { kSunMapSize * kSunMaps, kSunMapSize } };
    ri.layerCount = 1;
    ri.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &ri);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1, &m_set, 0, nullptr);

    const glm::mat3 frame = sunFrame(sun);
    const auto* rows = reinterpret_cast<const MicroWorldRow*>(m_worldTable.mapped);
    struct Ball {
        glm::vec3 c;
        float r;
    };
    std::vector<Ball> balls(m_worldCount);
    for (size_t i = 0; i < m_worldCount; ++i) { // (as record() bounds them)
        const MicroWorldRow& r = rows[i];
        const glm::vec3 size(r.hi[0] - r.lo[0], r.hi[1] - r.lo[1], r.hi[2] - r.lo[2]);
        balls[i] = { posedCentre(r), 0.5f * glm::length(size) + (r.bones[0] > 0.5f ? 0.30f : 0.02f) };
    }
    size_t drawn = 0, triangles = 0;
    for (uint32_t k = 0; k < kSunMaps; ++k) {
        const float half = kSunMapHalf[k];
        // round what the eye sees; whole texels, or the edges crawl as he walks
        const float texel = 2.f * half / float(kSunMapSize);
        glm::vec3 c = glm::transpose(frame) * (glm::vec3(push.camPos) + glm::vec3(push.camFwd) * (0.55f * half));
        c.x = std::round(c.x / texel) * texel;
        c.y = std::round(c.y / texel) * texel;
        const glm::vec3 centre = frame * c;
        maps[k] = glm::vec4(centre, half);

        const VkViewport vp { float(k * kSunMapSize), 0.f, float(kSunMapSize), float(kSunMapSize), 0.f, 1.f };
        const VkRect2D sc { { int32_t(k * kSunMapSize), 0 }, { kSunMapSize, kSunMapSize } };
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &sc);
        const auto within = [&](size_t world) {
            if (waiting(world))
                return false;
            const glm::vec3 d = glm::transpose(frame) * (balls[world].c - centre);
            const float r = balls[world].r;
            // wholly in the near picture, and so is its shadow: that is the one looked into
            if (k > 0) {
                const glm::vec3 nearer = glm::transpose(frame) * (balls[world].c - glm::vec3(maps[k - 1]));
                if (std::max(std::abs(nearer.x), std::abs(nearer.y)) + r + 0.5f < kSunMapHalf[k - 1])
                    return false;
            }
            // (seen from the air nothing wholly in the sea casts one; a thing below a few texels neither)
            return std::abs(d.x) < half + r && std::abs(d.y) < half + r && std::abs(d.z) < kSunMapDepth + r &&
                   (balls[world].c.y + r > voxel::WATER_LEVEL || push.camPos.y < voxel::WATER_LEVEL) && r > 2.f * texel;
        };
        const auto place = [&](size_t world) {
            RaymarchPush mp = push;
            mp.camPos = maps[k]; // (glb_mesh.vert, micro_mesh.vert: kShadowPass 2)
            mp.b.z = float(world);
            vkCmdPushConstants(cmd, m_layout, kSharedPushStages, 0, sizeof(mp), &mp);
            ++drawn;
        };
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_glbSunPipeline);
        if (m_glbVertsBuf.buf) {
            const VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &m_glbVertsBuf.buf, &zero);
            vkCmdBindIndexBuffer(cmd, m_glbIndexBuf.buf, 0, VK_INDEX_TYPE_UINT32);
            for (const GlbWorld& all : m_glbWorlds) {
                if (!all.worn() || !within(all.world))
                    continue;
                const GlbWorld g = lookOf(all);
                place(g.world);
                vkCmdDrawIndexed(cmd, g.indexCount, 1, g.indexBase, int32_t(g.vertexBase), 0);
                // the head he does not see of himself has a shadow all the same
                if (g.unseenCount > 0)
                    vkCmdDrawIndexed(cmd, g.unseenCount, 1, g.indexBase + g.indexCount + g.flameCount,
                                     int32_t(g.vertexBase), 0);
                triangles += (g.indexCount + g.unseenCount) / 3;
            }
        }
        // the voxel animals and what moves of the voxel things; those that stand
        // still are in the relit shadows already
        if (m_meshIndexBuf.buf) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_meshSunPipeline);
            vkCmdBindIndexBuffer(cmd, m_meshIndexBuf.buf, 0, VK_INDEX_TYPE_UINT32);
            for (size_t i = 0; i < m_worldCount && i < m_meshWorlds.size(); ++i) {
                const MeshWorld& m = m_meshWorlds[i];
                if (m.lods.levels.empty() || !(rows[i].bones[0] > 0.5f || rows[i].anim[3] > 0.5f) || !within(i))
                    continue;
                const voxel::MeshLevel& level = m.lods.levels[std::min<size_t>(k, m.lods.levels.size() - 1)];
                place(i);
                vkCmdDrawIndexed(cmd, level.count, 1, m.indexBase + level.first, int32_t(m.vertexBase), 0);
                triangles += level.count / 3;
            }
        }
    }
    vkCmdEndRendering(cmd);
    turn(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
         VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, readers,
         VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    static bool told = false;
    if (!told) {
        told = true;
        spdlog::info("sun map: {} draws, {} triangles", drawn, triangles);
    }
    return true;
}

} // namespace vf
