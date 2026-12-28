#include "render/sea_pass.hpp"

#include "core/paths.hpp"
#include <stb_image.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <spdlog/spdlog.h>

namespace vf {

namespace {
constexpr VkFormat kDepth = VK_FORMAT_D32_SFLOAT;

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
             VkAccessFlags2 da)
{
    VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = ss;
    mb.srcAccessMask = sa;
    mb.dstStageMask = ds;
    mb.dstAccessMask = da;
    VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}
} // namespace

bool SeaPass::init(const Context& ctx, VkDescriptorSetLayout shared)
{
    m_ctx = &ctx;
    VkDevice dev = ctx.device();
    VkDescriptorSetLayoutBinding b[7] {};
    for (uint32_t i = 0; i < 7; ++i)
        b[i] = { i, i < 6 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
    VkDescriptorSetLayoutCreateInfo li { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 7;
    li.pBindings = b;
    const VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6 },
                                            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo pi { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = 1;
    pi.poolSizeCount = 2;
    pi.pPoolSizes = sizes;
    if (vkCreateDescriptorSetLayout(dev, &li, nullptr, &m_layout1) != VK_SUCCESS ||
        vkCreateDescriptorPool(dev, &pi, nullptr, &m_pool) != VK_SUCCESS)
        return false;
    VkDescriptorSetAllocateInfo ai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = m_pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &m_layout1;
    const VkDescriptorSetLayout layouts[2] = { shared, m_layout1 };
    const VkPushConstantRange range { kSharedPushStages, 0, sizeof(RaymarchPush) };
    VkPipelineLayoutCreateInfo pl { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pl.setLayoutCount = 2;
    pl.pSetLayouts = layouts;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &range;
    VkSamplerCreateInfo si { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.maxLod = VK_LOD_CLAMP_NONE;
    return vkAllocateDescriptorSets(dev, &ai, &m_set) == VK_SUCCESS &&
           vkCreatePipelineLayout(dev, &pl, nullptr, &m_layout) == VK_SUCCESS &&
           vkCreateSampler(dev, &si, nullptr, &m_sampler) == VK_SUCCESS;
}

bool SeaPass::pipelines()
{
    if (m_pipes[0])
        return true;
    VkDevice dev = m_ctx->device();
    const auto module = [&](const char* file) {
        VkShaderModule m = VK_NULL_HANDLE;
        std::ifstream f(std::string(vf::shaderDir()) + "/" + file, std::ios::binary | std::ios::ate);
        if (!f)
            return m;
        std::vector<uint32_t> code(size_t(f.tellg()) / 4);
        f.seekg(0);
        f.read(reinterpret_cast<char*>(code.data()), std::streamsize(code.size() * 4));
        VkShaderModuleCreateInfo ci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        ci.codeSize = code.size() * 4;
        ci.pCode = code.data();
        vkCreateShaderModule(dev, &ci, nullptr, &m);
        return m;
    };
    const VkShaderModule floor = module("sea_floor.vert.spv"), thing = module("sea_thing.vert.spv"),
                         frag = module("sea.frag.spv");
    using V = voxel::SeaVertex;
    using I = voxel::SeaInstance;
    const VkVertexInputBindingDescription floorBinding { 0, sizeof(voxel::SeaFloorVertex), VK_VERTEX_INPUT_RATE_VERTEX };
    const VkVertexInputAttributeDescription floorAttrs[2] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R8G8B8A8_SNORM, 12 }
    };
    const VkVertexInputBindingDescription bindings[2] = { { 0, sizeof(V), VK_VERTEX_INPUT_RATE_VERTEX },
                                                          { 1, sizeof(I), VK_VERTEX_INPUT_RATE_INSTANCE } };
    const VkVertexInputAttributeDescription attrs[9] = {
        { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(V, pos) },
        { 1, 0, VK_FORMAT_R8G8B8A8_SNORM, offsetof(V, normal) },
        { 2, 0, VK_FORMAT_R32_SFLOAT, offsetof(V, a) },
        { 3, 0, VK_FORMAT_R16G16_SNORM, offsetof(V, b) },
        { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(I, pos) },
        { 5, 1, VK_FORMAT_R16G16B16A16_SNORM, offsetof(I, turn) },
        { 6, 1, VK_FORMAT_R32_UINT, offsetof(I, info) },
        { 7, 1, VK_FORMAT_R32_SFLOAT, offsetof(I, beat) },
        { 8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(I, before) },
    };
    bool ok = floor && thing && frag;
    for (int k = 0; ok && k < 4; ++k) {
        const bool things = k >= 2, shaded = k & 1;
        VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                                      { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = things ? thing : floor;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = frag;
        stages[0].pName = stages[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vi.vertexBindingDescriptionCount = things ? 2 : 1;
        vi.pVertexBindingDescriptions = things ? bindings : &floorBinding;
        vi.vertexAttributeDescriptionCount = things ? 9 : 2;
        vi.pVertexAttributeDescriptions = things ? attrs : floorAttrs;
        VkPipelineInputAssemblyStateCreateInfo ia { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        vp.viewportCount = vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rs.cullMode = VK_CULL_MODE_NONE; // (fins, fans and blades are one sheet)
        rs.lineWidth = 1.f;
        VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        // depth first, then EQUAL: one writer to a pixel (see micro_svo_pass.cpp)
        VkPipelineDepthStencilStateCreateInfo ds { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        ds.depthTestEnable = VK_TRUE;
        ds.depthWriteEnable = shaded ? VK_FALSE : VK_TRUE;
        ds.depthCompareOp = shaded ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_LESS;
        VkPipelineRenderingCreateInfo prc { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
        prc.depthAttachmentFormat = kDepth;
        const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dy.dynamicStateCount = 2;
        dy.pDynamicStates = dyn;
        VkGraphicsPipelineCreateInfo gp { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        gp.pNext = &prc;
        gp.stageCount = shaded ? 2 : 1;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pDepthStencilState = &ds;
        gp.pDynamicState = &dy;
        gp.layout = m_layout;
        ok = vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &gp, nullptr, &m_pipes[size_t(k)]) == VK_SUCCESS;
    }
    for (const VkShaderModule m : { floor, thing, frag })
        if (m)
            vkDestroyShaderModule(dev, m, nullptr);
    return ok;
}

bool SeaPass::upload(Buffer& out, const void* data, size_t bytes, VkBufferUsageFlags usage)
{
    destroyBuffer(*m_ctx, out);
    Buffer from = makeBuffer(*m_ctx, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_CPU_ONLY, true);
    out = makeBuffer(*m_ctx, bytes, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_ONLY, false);
    bool ok = from.mapped && out.buf;
    if (ok) {
        std::memcpy(from.mapped, data, bytes);
        ok = m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
            const VkBufferCopy c { 0, 0, bytes };
            vkCmdCopyBuffer(cmd, from.buf, out.buf, 1, &c);
        });
    }
    destroyBuffer(*m_ctx, from);
    return ok;
}

bool SeaPass::picture(const std::string& file, bool colour, Image3D& out)
{
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load(file.c_str(), &w, &h, &comp, 4);
    if (!px) {
        spdlog::error("sea: no picture '{}'", file);
        return false;
    }
    voxel::GlbTexture t;
    t.width = w;
    t.height = h;
    t.rgba.assign(px, px + size_t(w) * size_t(h) * 4);
    stbi_image_free(px);
    return MicroSvoPass::uploadTexture(*m_ctx, t, colour, out);
}

void SeaPass::drop()
{
    m_ready = false;
    for (Image3D& i : m_pictures)
        destroyImage3D(*m_ctx, i);
    for (Buffer* b : { &m_skins, &m_verts, &m_indices })
        destroyBuffer(*m_ctx, *b);
    for (Tile& t : m_tiles) {
        destroyBuffer(*m_ctx, t.verts);
        destroyBuffer(*m_ctx, t.indices);
        t = {};
    }
}

bool SeaPass::setWorld(const voxel::SeaWorld& sea, const std::string& dir)
{
    if (!m_ctx)
        return false;
    drop();
    if (!sea.loaded())
        return true;
    const char* files[6] = { "reef_colour", "reef_normal", "seabed_colour", "seabed_normal", "rock_colour", "rock_normal" };
    bool ok = pipelines();
    for (int i = 0; ok && i < 6; ++i)
        ok = picture(dir + "/" + files[i] + ".jpg", i % 2 == 0, m_pictures[size_t(i)]);
    ok = ok && upload(m_skins, sea.skins().data(), sea.skins().size() * sizeof(voxel::SeaSkin), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
         upload(m_verts, sea.vertices().data(), sea.vertices().size() * sizeof(voxel::SeaVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) &&
         upload(m_indices, sea.indices().data(), sea.indices().size() * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    for (Buffer& b : m_instances)
        if (ok && !b.buf) {
            b = makeBuffer(*m_ctx, kMost * sizeof(voxel::SeaInstance), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU, true);
            ok = b.mapped != nullptr;
        }
    if (!ok) {
        spdlog::error("sea: cannot be drawn");
        drop();
        return false;
    }
    VkDescriptorImageInfo ii[6] {};
    const VkDescriptorBufferInfo bi { m_skins.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w[7] {};
    for (uint32_t i = 0; i < 7; ++i) {
        w[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        w[i].dstSet = m_set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        if (i < 6) {
            ii[i] = { m_sampler, m_pictures[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[i].pImageInfo = &ii[i];
        } else {
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi;
        }
    }
    vkUpdateDescriptorSets(m_ctx->device(), 7, w, 0, nullptr);
    m_ready = true;
    return true;
}

SeaPass::Tile* SeaPass::place(const voxel::SeaTile& t)
{
    Tile* free = nullptr;
    for (Tile& s : m_tiles) {
        if (s.serial == t.serial)
            return &s;
        if (s.serial == 0 || s.used + kSlots < m_frame) // (no frame under way reads it any more)
            if (!free || s.used < free->used)
                free = &s;
    }
    if (!free)
        return nullptr;
    const auto fill = [&](Buffer& b, const void* data, size_t bytes, VkBufferUsageFlags usage) {
        if (b.size < bytes) {
            destroyBuffer(*m_ctx, b);
            b = makeBuffer(*m_ctx, bytes, usage, VMA_MEMORY_USAGE_CPU_TO_GPU, true);
        }
        if (!b.mapped)
            return false;
        std::memcpy(b.mapped, data, bytes);
        vmaFlushAllocation(m_ctx->allocator(), b.alloc, 0, VK_WHOLE_SIZE);
        return true;
    };
    free->serial = 0;
    if (!fill(free->verts, t.verts.data(), t.verts.size() * sizeof(voxel::SeaFloorVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !fill(free->indices, t.indices.data(), t.indices.size() * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
        return nullptr;
    free->serial = t.serial;
    return free;
}

void SeaPass::record(VkCommandBuffer cmd, const RaymarchPush& push, uint32_t frameSlot, VkDescriptorSet shared,
                     const voxel::SeaWorld& sea, float step)
{
    ++m_frame;
    m_draws.runs.clear();
    m_draws.floors.clear();
    m_draws.triangles = 0;
    if (!m_ready || !shared || !(uint32_t(push.misc.x + 0.5f) & 65536u) || isMirrorView(push))
        return;
    voxel::SeaView view;
    view.eye = push.camPos;
    view.right = push.camRight;
    view.up = push.camUp;
    view.fwd = push.camFwd;
    view.tanHalf = push.a.x;
    view.aspect = push.a.y;
    view.height = push.a.w;
    sea.gather(view, push.misc.y, step, m_draws);
    if (m_draws.runs.empty() && m_draws.floors.empty())
        return;
    const uint32_t slot = frameSlot % kSlots;
    const VkExtent2D size { uint32_t(push.a.z), uint32_t(push.a.w) };
    Image3D& depth = m_depth[slot];
    if (!depth.img || m_extent[slot].width != size.width || m_extent[slot].height != size.height) {
        destroyImage3D(*m_ctx, depth);
        depth = makeImage2D(*m_ctx, size.width, size.height, kDepth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                            VK_IMAGE_ASPECT_DEPTH_BIT);
        m_extent[slot] = size;
        if (!depth.img)
            return;
    }
    const size_t count = std::min<size_t>(m_draws.instances.size(), kMost);
    if (count < m_draws.instances.size())
        spdlog::warn("sea: {} things in view, {} drawn", m_draws.instances.size(), count);
    std::memcpy(m_instances[slot].mapped, m_draws.instances.data(), count * sizeof(voxel::SeaInstance));
    vmaFlushAllocation(m_ctx->allocator(), m_instances[slot].alloc, 0, VK_WHOLE_SIZE);
    std::vector<Tile*> floors;
    for (const auto& f : m_draws.floors) {
        floors.push_back(place(*f.tile));
        if (floors.back())
            floors.back()->used = m_frame;
    }

    vf::transitionImage(cmd, depth.img, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
    VkRenderingAttachmentInfo at { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    at.imageView = depth.view;
    at.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    at.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    at.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    at.clearValue.depthStencil = { 1.f, 0 };
    VkRenderingInfo ri { VK_STRUCTURE_TYPE_RENDERING_INFO };
    ri.renderArea.extent = size;
    ri.layerCount = 1;
    ri.pDepthAttachment = &at;
    vkCmdBeginRendering(cmd, &ri);
    const VkViewport vp { 0.f, 0.f, float(size.width), float(size.height), 0.f, 1.f };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &ri.renderArea);
    const VkDescriptorSet sets[2] = { shared, m_set };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, kSharedPushStages, 0, sizeof(push), &push);
    for (size_t pass = 0; pass < 2; ++pass) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipes[pass]);
        for (size_t i = 0; i < floors.size(); ++i) {
            if (!floors[i])
                continue;
            const VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &floors[i]->verts.buf, &zero);
            vkCmdBindIndexBuffer(cmd, floors[i]->indices.buf, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, m_draws.floors[i].count, 1, m_draws.floors[i].first, 0, 0);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipes[2 + pass]);
        const VkBuffer bufs[2] = { m_verts.buf, m_instances[slot].buf };
        const VkDeviceSize zeros[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, bufs, zeros);
        vkCmdBindIndexBuffer(cmd, m_indices.buf, 0, VK_INDEX_TYPE_UINT32);
        for (const auto& r : m_draws.runs) {
            if (r.first + r.count > count)
                continue;
            const voxel::SeaModel& m = sea.models()[r.model];
            const voxel::MeshLevel& l = m.levels[r.level];
            vkCmdDrawIndexed(cmd, l.count, r.count, l.first, int32_t(m.vertexBase), r.first);
        }
    }
    vkCmdEndRendering(cmd);
    // the micro objects copy the G-buffer and write into it; the rest of the chain reads it
    barrier(cmd, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
}

void SeaPass::destroy()
{
    if (!m_ctx)
        return;
    VkDevice dev = m_ctx->device();
    drop();
    for (Buffer& b : m_instances)
        destroyBuffer(*m_ctx, b);
    for (Image3D& d : m_depth)
        destroyImage3D(*m_ctx, d);
    for (VkPipeline& p : m_pipes)
        if (p)
            vkDestroyPipeline(dev, p, nullptr);
    if (m_layout)
        vkDestroyPipelineLayout(dev, m_layout, nullptr);
    if (m_sampler)
        vkDestroySampler(dev, m_sampler, nullptr);
    if (m_pool)
        vkDestroyDescriptorPool(dev, m_pool, nullptr);
    if (m_layout1)
        vkDestroyDescriptorSetLayout(dev, m_layout1, nullptr);
    *this = {};
}

} // namespace vf
