// micro_svo_pass.cpp - upload and draw the SEPARATE micro-voxel SVO worlds.
#include "render/micro_svo_pass.hpp"
#include "voxel/hair_sim.hpp"
#include "render/micro_world_row.hpp"
#include <bit>
#include <core/paths.hpp>
#include "voxel/micro_rig.hpp"
#include "render/svo_pass.hpp"
#include "voxel/parallel_for.hpp"
#include "voxel/world.hpp"

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <spdlog/spdlog.h>

namespace vf {

namespace {

// The mesh pass's own depth attachment. D32 is a mandatory depth-attachment
// format, and 24 bits of a D24_S8 would clamp a 200 m linear range to 1 cm
// steps - enough to z-fight a 5 mm lattice against itself.
constexpr VkFormat kMicroMeshDepthFormat = VK_FORMAT_D32_SFLOAT;

// Same per-file helper the other passes carry (each render translation unit has
// its own; it is four lines and not worth a header).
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
    f.read(reinterpret_cast<char*>(d.data()), std::streamsize(n));
    return d;
}

} // namespace

bool MicroSvoPass::uploadSsbo(Ssbo& s, const void* data, size_t bytes,
                              VkBufferUsageFlags usage)
{
    destroySsbo(s);
    if (!data || bytes == 0)
        return true;
    VkBufferCreateInfo bi { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = bytes;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | usage;
    VmaAllocationCreateInfo ai {};
    ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    if (vmaCreateBuffer(m_ctx->allocator(), &bi, &ai, &s.buf, &s.alloc, nullptr) !=
        VK_SUCCESS)
        return false;
    s.bytes = bytes;
    Buffer staging = makeBuffer(*m_ctx, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                VMA_MEMORY_USAGE_AUTO_PREFER_HOST, true);
    if (!staging.buf || !staging.mapped) {
        destroyBuffer(*m_ctx, staging); // was leaked on this early return
        return false;
    }
    memcpy(staging.mapped, data, bytes);
    const bool ok = m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
        VkBufferCopy c { 0, 0, bytes };
        vkCmdCopyBuffer(cmd, staging.buf, s.buf, 1, &c);
    });
    destroyBuffer(*m_ctx, staging);
    return ok;
}

void MicroSvoPass::destroySsbo(Ssbo& s)
{
    if (s.buf)
        vmaDestroyBuffer(m_ctx->allocator(), s.buf, s.alloc);
    s.buf = VK_NULL_HANDLE;
    s.alloc = VK_NULL_HANDLE;
    s.bytes = 0;
}

// One decoded GLB texture to a sampled image with a full mip chain (built by
// blits when the format allows linear filtering, one level otherwise).
bool MicroSvoPass::uploadGlbTexture(const voxel::GlbTexture& tex, bool srgb, Image3D& out)
{
    return m_ctx && uploadTexture(*m_ctx, tex, srgb, out);
}

bool MicroSvoPass::uploadTexture(const Context& ctx, const voxel::GlbTexture& tex, bool srgb, Image3D& out)
{
    destroyImage3D(ctx, out);
    out = {};
    if (tex.width <= 0 || tex.height <= 0 ||
        tex.rgba.size() < size_t(tex.width) * size_t(tex.height) * 4)
        return false;
    const VkFormat fmt = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    VkFormatProperties fp {};
    vkGetPhysicalDeviceFormatProperties(ctx.physicalDevice(), fmt, &fp);
    const VkFormatFeatureFlags blitFeatures =
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT;
    const bool blit = (fp.optimalTilingFeatures & blitFeatures) == blitFeatures;
    uint32_t levels = 1;
    if (blit)
        for (uint32_t v = uint32_t(std::max(tex.width, tex.height)); v > 1; v >>= 1)
            ++levels;
    out = makeTexture2DArray(ctx, uint32_t(tex.width), uint32_t(tex.height), 1, levels, fmt,
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (!out.img)
        return false;
    // sampler2D wants a plain 2D view over the whole chain, not the array view.
    vkDestroyImageView(ctx.device(), out.view, nullptr);
    VkImageViewCreateInfo vi { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = out.img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1 };
    if (vkCreateImageView(ctx.device(), &vi, nullptr, &out.view) != VK_SUCCESS) {
        destroyImage3D(ctx, out);
        return false;
    }
    if (!uploadToImage3D(ctx, out, tex.rgba.data(),
                         size_t(tex.width) * size_t(tex.height) * 4))
        return false;
    if (levels <= 1)
        return true;
    const uint32_t w = uint32_t(tex.width), h = uint32_t(tex.height);
    const bool ok = ctx.immediateSubmit([&](VkCommandBuffer cmd) {
        auto trans = [&](uint32_t level, VkImageLayout from, VkImageLayout to,
                         VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                         VkAccessFlags2 da) {
            transitionImage(cmd, out.img, VK_IMAGE_ASPECT_COLOR_BIT, from, to, ss, sa, ds, da,
                            1, 1, level);
        };
        const VkPipelineStageFlags2 readStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        trans(0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              readStage, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
              VK_ACCESS_2_TRANSFER_READ_BIT);
        for (uint32_t level = 1; level < levels; ++level) {
            trans(level, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT);
            const uint32_t sw = std::max(1u, w >> (level - 1));
            const uint32_t sh = std::max(1u, h >> (level - 1));
            VkImageBlit blitInfo {};
            blitInfo.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1 };
            blitInfo.srcOffsets[1] = { int32_t(sw), int32_t(sh), 1 };
            blitInfo.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1 };
            blitInfo.dstOffsets[1] = { int32_t(std::max(1u, sw / 2)), int32_t(std::max(1u, sh / 2)),
                                       1 };
            vkCmdBlitImage(cmd, out.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out.img,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blitInfo, VK_FILTER_LINEAR);
            trans(level - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT, readStage, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            trans(level, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        }
        trans(levels - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
              VK_ACCESS_2_TRANSFER_READ_BIT, readStage, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    });
    if (!ok)
        spdlog::warn("micro: glTF texture mip chain {}x{} failed", w, h);
    return ok;
}

VkDescriptorSet MicroSvoPass::makeGlbTexSet(VkImageView albedo, VkImageView normal,
                                            VkImageView orm)
{
    if (!m_ctx || !m_glbTexPool || albedo == VK_NULL_HANDLE || normal == VK_NULL_HANDLE ||
        orm == VK_NULL_HANDLE)
        return VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo ai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = m_glbTexPool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &m_glbTexLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(m_ctx->device(), &ai, &set) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    const VkDescriptorImageInfo infos[3] = {
        { m_glbSampler, albedo, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { m_glbSampler, normal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { m_glbSampler, orm, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
    };
    VkWriteDescriptorSet writes[3] = {};
    for (uint32_t i = 0; i < 3; ++i)
        writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
                      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &infos[i], nullptr, nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 3, writes, 0, nullptr);
    return set;
}

VkDescriptorSet MicroSvoPass::glbDummyTexSet()
{
    m_glbDummySet = makeGlbTexSet(m_glbDummyAlbedo.view, m_glbDummyNormal.view,
                                  m_glbDummyOrm.view);
    return m_glbDummySet;
}

void MicroSvoPass::clearGlbTextures()
{
    for (GlbTexRes& r : m_glbTexRes) {
        if (m_ctx) {
            destroyImage3D(*m_ctx, r.albedo);
            destroyImage3D(*m_ctx, r.normal);
            destroyImage3D(*m_ctx, r.orm);
        }
    }
    m_glbTexRes.clear();
    m_glbDummySet = VK_NULL_HANDLE;
    if (m_ctx && m_glbTexPool) {
        vkResetDescriptorPool(m_ctx->device(), m_glbTexPool, 0);
        glbDummyTexSet();
    }
}

void MicroSvoPass::bindMicroBuffers()
{
    VkDescriptorBufferInfo infos[7] = {
        { m_grid.buf, 0, VK_WHOLE_SIZE },    { m_childBase.buf, 0, VK_WHOLE_SIZE },
        { m_payload.buf, 0, VK_WHOLE_SIZE }, { m_handles.buf, 0, VK_WHOLE_SIZE },
        { m_bricks.buf, 0, VK_WHOLE_SIZE },  { m_chunkInfo.buf, 0, VK_WHOLE_SIZE },
        { m_field.buf, 0, VK_WHOLE_SIZE },
    };
    const uint32_t bindings[7] = { 1, 2, 3, 4, 5, 6, 10 };
    VkWriteDescriptorSet w[7] = {};
    for (int i = 0; i < 7; ++i)
        w[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, bindings[i], 0, 1,
                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &infos[i], nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 7, w, 0, nullptr);
}

bool MicroSvoPass::setMicroWorlds(const std::vector<voxel::MicroWorld>& worlds)
{
    m_glbWorlds.clear(); // world indices are about to change
    m_worldCount = 0;
    m_waits.clear();
    // The world list is being rebuilt, so every mesh flag dies with it: the
    // app uploads the meshes again after this call, and a world that no longer
    // has one must go back to the tracer rather than draw a stale buffer.
    m_meshWorldCount = 0;
    m_meshWorlds.clear();
    if (worlds.empty()) {
        destroySsbo(m_grid);
        destroySsbo(m_childBase);
        destroySsbo(m_payload);
        destroySsbo(m_handles);
        destroySsbo(m_bricks);
        destroySsbo(m_chunkInfo);
        destroySsbo(m_field);
        if (m_worldTable.mapped)
            memset(m_worldTable.mapped, 0, sizeof(int32_t) * 4);
        return true;
    }
    if (int(worlds.size()) > kMicroMaxWorlds) {
        spdlog::error("micro: {} worlds exceeds the {}-world limit; the extra are "
                      "dropped",
                      worlds.size(), kMicroMaxWorlds);
    }
    const size_t n = std::min(worlds.size(), size_t(kMicroMaxWorlds));

    // Concatenate. Each world's chunk bases are REBASED onto the accumulated
    // arrays here, so the shader reaches every world's nodes/bricks with one
    // flat index and only needs the grid + chunkInfo bases from the table.
    std::vector<int32_t> grid;
    std::vector<voxel::GpuChunkInfo> info;
    std::vector<uint32_t> childBase, payload, handles, bricks;
    std::vector<uint8_t> field;
    std::vector<MicroWorldRow> rows;
    rows.reserve(n);
    for (size_t w = 0; w < n; ++w) {
        const voxel::MicroWorld& s = worlds[w];
        if (s.chunkGrid.empty() && !s.meshOnly)
            continue;
        MicroWorldRow row {};
        row.geo[0] = s.voxel;
        row.geo[1] = float(s.gridN);
        row.geo[2] = s.chunkM;
        row.geo[3] = float(s.fieldDim.y);
        row.base[2] = uint32_t(s.fieldDim.x);
        row.base[3] = uint32_t(s.fieldDim.z);
        row.base[0] = uint32_t(grid.size());
        row.base[1] = uint32_t(info.size());
        // The dense field is one contiguous array; each world's slice starts
        // where the previous one ended. The offset is padded to a multiple of
        // four because the shader reads the field as bytes out of a uint
        // array (std430 packs uints four to a block).
        while (field.size() % 4)
            field.push_back(0);
        // Passed as bits, not as a number: a float counts in steps of 8 past 64
        // million cells, and every object back there read its field up to 7 cells
        // off, which drew square holes in it. The bias keeps the bits a normal float.
        row.lo[3] = std::bit_cast<float>(uint32_t(field.size()) + 0x40000000u);
        field.insert(field.end(), s.field.begin(), s.field.end());
        for (int i = 0; i < 3; ++i) {
            row.lo[i] = s.worldMin[i];
            row.hi[i] = s.worldMax[i];
        }
        // Every world starts TRACED. setMesh() flips this to 1 for the ones
        // whose geometry is a posed mesh; a reload re-runs this loop, so a
        // layer that lost its mesh goes back to the tracer.
        // A mesh-only world is raster-owned from the start, and gridN 0 tells
        // every field lookup that there is nothing to read.
        row.hi[3] = s.meshOnly ? 1.0f : 0.0f;
        if (s.meshOnly)
            row.geo[1] = 0.0f;
        row.preview[3] = 0.0f; // no live preview until one is set
        // The bones: their segments and joints (static) and the identity
        // rotation, which the gait then drives.
        const size_t kMaxBones = sizeof(row.bone) / sizeof(row.bone[0]);
        // [1] = bones the rig has, [0] = bones the shader evaluates: none until
        // a pose moves one, so a lantern or a railing costs no skeleton maths.
        row.bones[0] = 0.0f;
        row.bones[1] = float(std::min(s.rig.bones.size(), kMaxBones));
        for (size_t bi = 0; bi < s.rig.bones.size() && bi < kMaxBones; ++bi) {
            const auto& b = s.rig.bones[bi];
            MicroBoneRow& br = row.bone[bi];
            br.a[0] = b.a.x; br.a[1] = b.a.y; br.a[2] = b.a.z;
            br.a[3] = b.radius; // per-bone capsule radius (for microBoneAt)
            br.b[0] = b.b.x; br.b[1] = b.b.y; br.b[2] = b.b.z;
            br.b[3] = 0.f;
            // The transform starts as the IDENTITY (no rotation, no
            // translation). It must NOT start as "the joint": the slot is
            // the transform's TRANSLATION, and a joint is a world position -
            // putting one there translated every object by metres (the vase
            // and the urn vanished from the scene). The behaviour pushes the
            // real transform every frame, and an object with no behaviour
            // keeps the identity.
            br.xform[0] = 0.f; br.xform[1] = 0.f; br.xform[2] = 0.f;
            br.r0[0] = 1.f;
            br.r1[1] = 1.f;
            br.r2[2] = 1.f;
        }
        // The rotation preview starts as the identity, inactive: pivot.w = 0
        // is what tells the shader there is nothing to rotate.
        row.rot0[0] = row.rot1[1] = row.rot2[2] = 1.0f;
        row.pivot[3] = 0.0f;
        // The behaviour's transform starts as the identity, inactive.
        row.arot0[0] = row.arot1[1] = row.arot2[2] = 1.0f;
        row.anim[3] = 0.0f;
        // The reference projection starts off (mix 0) with an identity map.
        row.refRow0[0] = 1.f; row.refRow0[1] = row.refRow0[2] = row.refRow0[3] = 0.f;
        row.refRow1[1] = 1.f; row.refRow1[0] = row.refRow1[2] = row.refRow1[3] = 0.f;
        row.refRow2[2] = 1.f; row.refRow2[0] = row.refRow2[1] = row.refRow2[3] = 0.f;
        row.refInfo[0] = row.refInfo[1] = row.refInfo[2] = row.refInfo[3] = 0.f;

        const uint32_t nodeOff = uint32_t(payload.size());
        const uint32_t handleOff = uint32_t(handles.size());
        const uint32_t brickOff = uint32_t(bricks.size() / voxel::BRICK_WORDS);
        for (voxel::GpuChunkInfo g : s.chunkInfo) {
            g.nodeBase += nodeOff;
            g.childBase += handleOff;
            g.brickBase += brickOff;
            info.push_back(g);
        }
        grid.insert(grid.end(), s.chunkGrid.begin(), s.chunkGrid.end());
        childBase.insert(childBase.end(), s.childBase.begin(), s.childBase.end());
        payload.insert(payload.end(), s.payload.begin(), s.payload.end());
        handles.insert(handles.end(), s.handles.begin(), s.handles.end());
        bricks.insert(bricks.end(), s.bricks.begin(), s.bricks.end());
        rows.push_back(row);
    }
    m_worldCount = rows.size();

    if (!uploadSsbo(m_grid, grid.data(), grid.size() * 4) ||
        !uploadSsbo(m_childBase, childBase.data(), childBase.size() * 4) ||
        !uploadSsbo(m_payload, payload.data(), payload.size() * 4) ||
        !uploadSsbo(m_handles, handles.data(), handles.size() * 4) ||
        !uploadSsbo(m_bricks, bricks.data(), bricks.size() * 4) ||
        !uploadSsbo(m_chunkInfo, info.data(), info.size() * 16) ||
        !uploadSsbo(m_field, field.data(), field.size())) {
        spdlog::error("micro: failed to upload one of the world buffers");
        m_worldCount = 0;
        return false;
    }
    bindMicroBuffers();

    // world table: rows then the count word
    if (m_worldTable.mapped) {
        std::memset(m_worldTable.mapped, 0, sizeof(MicroWorldRow) * kMicroMaxWorlds);
        memcpy(m_worldTable.mapped, rows.data(), sizeof(MicroWorldRow) * rows.size());
        int32_t* count = reinterpret_cast<int32_t*>(
            static_cast<uint8_t*>(m_worldTable.mapped) +
            sizeof(MicroWorldRow) * kMicroMaxWorlds);
        *count = int32_t(rows.size());
        // the finest voxel size, which the shader needs at every pixel
        float finest = 1e30f;
        for (const MicroWorldRow& r : rows)
            if (r.geo[1] > 0.0f) // a glTF mesh has no voxels
                finest = std::min(finest, r.geo[0]);
        std::memcpy(count + 1, &finest, sizeof(finest));
    }

    size_t totalBricks = 0;
    for (const auto& s : worlds)
        totalBricks += s.brickCount();
    spdlog::info("micro: {} world(s), {} bricks, {} grid chunks, {:.1f} KB gpu",
                 rows.size(), totalBricks, grid.size(),
                 double(gpuBytes()) / 1024.0);
    return true;
}

void MicroSvoPass::setReferenceProjection(size_t worldIndex, const glm::vec4 rows[3],
                                          const glm::vec4& info)
{
    if (!m_worldTable.mapped || worldIndex >= size_t(m_worldCount))
        return;
    auto* rowsW = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
    MicroWorldRow& row = rowsW[worldIndex];
    for (int i = 0; i < 4; ++i) {
        row.refRow0[i] = rows[0][i];
        row.refRow1[i] = rows[1][i];
        row.refRow2[i] = rows[2][i];
        row.refInfo[i] = info[i];
    }
}

void MicroSvoPass::writeGlbRefSet()
{
    if (!m_ctx || !m_glbRefSet || !m_glbSampler)
        return;
    const VkImageView view = m_glbRefView ? m_glbRefView : m_glbRefDummy.view;
    if (!view)
        return;
    VkDescriptorImageInfo ri { m_glbSampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_glbRefSet, 0,
                             0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ri, nullptr,
                             nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 1, &w, 0, nullptr);
    // the own shadows (until there is an image, the reference's view stands in:
    // no tile is ever named then, so it is never read)
    VkDescriptorImageInfo si { m_glbSampler, m_ownShadow.view ? m_ownShadow.view : view,
                               m_ownShadow.view ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w1 { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_glbRefSet, 1,
                              0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &si, nullptr,
                              nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 1, &w1, 0, nullptr);
    // what a mirror shows (until one is loaded the reference stands in, unread)
    VkDescriptorImageInfo mi { m_glbSampler, m_mirrorPicture.view ? m_mirrorPicture.view : view,
                               m_mirrorPicture.view ? VK_IMAGE_LAYOUT_GENERAL
                                                    : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w2 { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_glbRefSet, 2,
                              0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &mi, nullptr,
                              nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 1, &w2, 0, nullptr);
}

bool MicroSvoPass::ensureMirrorPicture()
{
    const uint32_t w = m_meshSceneExtent.width, h = m_meshSceneExtent.height;
    if (!m_ctx || w == 0 || h == 0)
        return false;
    if (m_mirrorPicture.img && m_mirrorPicture.extent.width == w &&
        m_mirrorPicture.extent.height == h)
        return true;
    vkDeviceWaitIdle(m_ctx->device());
    destroyImage3D(*m_ctx, m_mirrorPicture);
    m_mirrorPicture = makeImage2D(*m_ctx, w, h, VK_FORMAT_R16G16B16A16_SFLOAT,
                                  VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (m_mirrorPicture.img &&
        !m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
            vf::transitionImage(cmd, m_mirrorPicture.img, VK_IMAGE_ASPECT_COLOR_BIT,
                                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT |
                                    VK_ACCESS_2_TRANSFER_WRITE_BIT);
        }))
        destroyImage3D(*m_ctx, m_mirrorPicture);
    if (!m_mirrorPicture.img) {
        spdlog::error("micro: no picture for the mirror ({}x{})", w, h);
        return false;
    }
    return true;
}

void MicroSvoPass::takeMirrorPicture(VkCommandBuffer cmd, VkRect2D area)
{
    if (!m_mirrorPicture.img || m_hdrImage == VK_NULL_HANDLE)
        return;
    auto barrier = [&](VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                       VkAccessFlags2 da) {
        VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = ss;
        mb.srcAccessMask = sa;
        mb.dstStageMask = ds;
        mb.dstAccessMask = da;
        VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    };
    barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy cp {};
    cp.srcSubresource = cp.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    cp.srcOffset = cp.dstOffset = { area.offset.x, area.offset.y, 0 };
    cp.extent = { area.extent.width, area.extent.height, 1 };
    vkCmdCopyImage(cmd, m_hdrImage, VK_IMAGE_LAYOUT_GENERAL, m_mirrorPicture.img,
                   VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    // the main view draws into the same images next
    barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
}

void MicroSvoPass::setReferenceTexture(VkImageView view)
{
    if (!m_ctx)
        return;
    if (view == m_glbRefView)
        return;
    // The set may be read by an in-flight frame.
    vkDeviceWaitIdle(m_ctx->device());
    m_glbRefView = view;
    writeGlbRefSet();
}

void MicroSvoPass::setWorldPreview(size_t worldIndex, glm::vec3 offset, bool active)
{
    if (!m_worldTable.mapped || worldIndex >= size_t(m_worldCount))
        return;
    auto* rows = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
    MicroWorldRow& row = rows[worldIndex];
    row.preview[0] = offset.x;
    row.preview[1] = offset.y;
    row.preview[2] = offset.z;
    row.preview[3] = active ? 1.0f : 0.0f;
}

void MicroSvoPass::setWorldRotation(size_t worldIndex, glm::mat3 R, glm::vec3 pivot,
                                    bool active)
{
    if (!m_worldTable.mapped || worldIndex >= size_t(m_worldCount))
        return;
    auto* rows = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
    MicroWorldRow& row = rows[worldIndex];
    // Row-major, like the splat pass's rotate preview (uRotRow0..2).
    row.rot0[0] = R[0][0]; row.rot0[1] = R[0][1]; row.rot0[2] = R[0][2];
    row.rot1[0] = R[1][0]; row.rot1[1] = R[1][1]; row.rot1[2] = R[1][2];
    row.rot2[0] = R[2][0]; row.rot2[1] = R[2][1]; row.rot2[2] = R[2][2];
    row.pivot[0] = pivot.x;
    row.pivot[1] = pivot.y;
    row.pivot[2] = pivot.z;
    row.pivot[3] = active ? 1.0f : 0.0f;
}

void MicroSvoPass::setBoneRotations(size_t worldIndex,
                                    const std::vector<glm::mat3>& rot,
                                    const std::vector<glm::vec3>& xform){
    // The gait rewrites the bones' rotations every frame. Only the matrix
    // part of each bone changes, so the world table is edited in place (the
    // segments and the joints stay as they were uploaded).
    if (!m_worldTable.mapped || worldIndex >= size_t(m_worldCount))
        return;
    auto* rows = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
    MicroWorldRow& row = rows[worldIndex];
    const int count = int(row.bones[1]);
    if (count <= 0 || int(rot.size()) < count)
        return;
    bool posed = false;
    for (int i = 0; i < count; ++i)
        posed = posed || rot[size_t(i)] != glm::mat3(1.0f) ||
                (size_t(i) < xform.size() && xform[size_t(i)] != glm::vec3(0.0f));
    row.bones[0] = posed ? float(count) : 0.0f;
    for (int i = 0; i < count; ++i) {
        const glm::mat3& R = rot[size_t(i)];
        MicroBoneRow& br = row.bone[i];
        br.r0[0] = R[0][0]; br.r0[1] = R[0][1]; br.r0[2] = R[0][2];
        br.r1[0] = R[1][0]; br.r1[1] = R[1][1]; br.r1[2] = R[1][2];
        br.r2[0] = R[2][0]; br.r2[1] = R[2][1]; br.r2[2] = R[2][2];
        if (size_t(i) < xform.size()) {
            br.xform[0] = xform[size_t(i)].x;
            br.xform[1] = xform[size_t(i)].y;
            br.xform[2] = xform[size_t(i)].z;
        }
    }
}

void MicroSvoPass::setBoneSegments(size_t worldIndex,
                                   const std::vector<glm::vec3>& a,
                                   const std::vector<glm::vec3>& b,
                                   const std::vector<float>& radius)
{
    if (!m_worldTable.mapped || worldIndex >= size_t(m_worldCount))
        return;
    auto* rows = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
    MicroWorldRow& row = rows[worldIndex];
    const size_t count = std::min({ a.size(), b.size(), radius.size(),
                                    sizeof(row.bone) / sizeof(row.bone[0]) });
    for (size_t i = 0; i < count; ++i) {
        MicroBoneRow& br = row.bone[i];
        br.a[0] = a[i].x;
        br.a[1] = a[i].y;
        br.a[2] = a[i].z;
        br.a[3] = radius[i]; // per-bone capsule radius (for microBoneAt)
        br.b[0] = b[i].x;
        br.b[1] = b[i].y;
        br.b[2] = b[i].z;
    }
}

void MicroSvoPass::setWorldAnimation(size_t worldIndex, glm::vec3 offset, glm::mat3 R,
                                     glm::vec3 pivot, bool active,
                                     float light)
{
    if (!m_worldTable.mapped || worldIndex >= size_t(m_worldCount))
        return;
    auto* rows = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
    MicroWorldRow& row = rows[worldIndex];
    if (worldIndex < m_waits.size() && m_waits[worldIndex]) {
        const bool rests = glm::dot(offset, offset) < 1e-6f;
        m_waits[worldIndex] = rests ? 2 : 1;
        if (rests) { // (out of the way of the rays that look for shadows, too)
            offset.y = -400.f;
            active = true;
        }
    }
    row.anim[0] = offset.x;
    row.anim[1] = offset.y;
    row.anim[2] = offset.z;
    row.anim[3] = active ? 1.0f : 0.0f;
    row.arot0[0] = R[0][0]; row.arot0[1] = R[0][1]; row.arot0[2] = R[0][2];
    row.arot1[0] = R[1][0]; row.arot1[1] = R[1][1]; row.arot1[2] = R[1][2];
    row.arot2[0] = R[2][0]; row.arot2[1] = R[2][1]; row.arot2[2] = R[2][2];
    row.arot0[3] = light;
    row.apivot[0] = pivot.x;
    row.apivot[1] = pivot.y;
    row.apivot[2] = pivot.z;
}

void MicroSvoPass::setWorldWaits(size_t worldIndex)
{
    if (worldIndex >= size_t(m_worldCount))
        return;
    m_waits.resize(size_t(m_worldCount), 0);
    m_waits[worldIndex] = 1;
    setWorldAnimation(worldIndex, glm::vec3(0.f), glm::mat3(1.f), glm::vec3(0.f), false);
}

void MicroSvoPass::setWorldDark(size_t worldIndex, bool dark)
{
    if (m_worldTable.mapped && worldIndex < size_t(m_worldCount))
        reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped)[worldIndex].bones[2] = dark ? 1.f : 0.f;
}

size_t MicroSvoPass::gpuBytes() const
{
    return m_grid.bytes + m_childBase.bytes + m_payload.bytes + m_handles.bytes +
           m_bricks.bytes + m_chunkInfo.bytes + m_field.bytes + m_meshVertsBuf.bytes +
           m_meshIndexBuf.bytes;
}

void MicroSvoPass::setGlbMeshes(const std::vector<GlbUpload>& meshes)
{
    m_hairHead = glm::uvec4(0u); // (other vertices: nothing follows until bound anew)
    setHairFollowing(false);
    m_glbWorlds.clear();
    m_mirrors.clear();
    m_mirrorNow = -1;
    if (!m_ctx)
        return;
    clearGlbTextures();
    std::vector<voxel::GlbGpuVertex> verts;
    std::vector<uint32_t> indices;
    for (const GlbUpload& g : meshes) {
        if (g.world >= size_t(m_worldCount) || g.verts.empty() || g.indices.empty())
            continue;
        // one model's textures and geometry, appended to the shared buffers
        auto add = [&](const std::vector<voxel::GlbGpuVertex>& v,
                       const std::vector<uint32_t>& ix, const voxel::GlbTexture* albedo,
                       const voxel::GlbTexture* normal, const voxel::GlbTexture* orm,
                       uint32_t& vertexBase, uint32_t& indexBase, uint32_t& indexCount,
                       VkDescriptorSet& set) {
            GlbTexRes res;
            VkImageView albView = m_glbDummyAlbedo.view, nrmView = m_glbDummyNormal.view;
            VkImageView ormView = m_glbDummyOrm.view;
            if (albedo) {
                if (uploadGlbTexture(*albedo, true, res.albedo))
                    albView = res.albedo.view;
                else
                    spdlog::warn("micro: glTF albedo texture of world {} failed to upload",
                                 g.world);
            }
            if (normal) {
                if (uploadGlbTexture(*normal, false, res.normal))
                    nrmView = res.normal.view;
                else
                    spdlog::warn("micro: glTF normal texture of world {} failed to upload",
                                 g.world);
            }
            if (orm) {
                if (uploadGlbTexture(*orm, false, res.orm))
                    ormView = res.orm.view;
                else
                    spdlog::warn("micro: glTF ORM texture of world {} failed to upload",
                                 g.world);
            }
            res.set = makeGlbTexSet(albView, nrmView, ormView);
            if (res.set == VK_NULL_HANDLE)
                res.set = m_glbDummySet;
            set = res.set;
            m_glbTexRes.push_back(std::move(res));
            vertexBase = uint32_t(verts.size());
            indexBase = uint32_t(indices.size());
            indexCount = uint32_t(ix.size());
            verts.insert(verts.end(), v.begin(), v.end());
            indices.insert(indices.end(), ix.begin(), ix.end());
        };
        GlbWorld w {};
        w.world = uint32_t(g.world);
        add(g.verts, g.indices, g.albedo.get(), g.normal.get(), g.orm.get(),
            w.vertexBase, w.indexBase, w.indexCount, w.texSet);
        w.mirrorCount = std::min(g.mirrorIndices, w.indexCount);
        w.indexCount -= w.mirrorCount;
        w.unseenCount = std::min(g.unseenIndices, w.indexCount);
        w.indexCount -= w.unseenCount;
        // the other textures it can show: bump and shine stay the standard ones
        w.standardSet = w.texSet;
        {
            const GlbTexRes& own = m_glbTexRes.back();
            const VkImageView nrm = own.normal.view ? own.normal.view : m_glbDummyNormal.view;
            const VkImageView orm = own.orm.view ? own.orm.view : m_glbDummyOrm.view;
            for (const auto& tex : g.variants) {
                GlbTexRes res;
                if (tex && tex != g.albedo && uploadGlbTexture(*tex, true, res.albedo))
                    res.set = makeGlbTexSet(res.albedo.view, nrm, orm);
                w.variantSets.push_back(res.set ? res.set : w.standardSet);
                m_glbTexRes.push_back(std::move(res));
            }
        }
        w.flameCount = std::min(g.flameIndices, w.indexCount);
        w.indexCount -= w.flameCount;
        w.smoke = g.flameWide < 0.f;
        auto shellIn = [&](uint32_t first, uint32_t count) {
            return std::any_of(g.indices.begin() + first, g.indices.begin() + first + count,
                               [&](uint32_t i) { // a hair shell (glb_mesh.vert's fringe)
                                   return g.verts[i].face[3] == 77 || g.verts[i].face[3] == 140;
                               });
        };
        w.hasShell = shellIn(0, w.indexCount);
        w.unseenShell = shellIn(w.indexCount + w.flameCount, w.unseenCount);
        if (w.mirrorCount > 0) {
            Mirror m;
            glm::vec3 lo(1e9f), hi(-1e9f), n(0.f);
            for (size_t k = g.indices.size() - w.mirrorCount; k < g.indices.size(); ++k) {
                const voxel::GlbGpuVertex& v = g.verts[g.indices[k]];
                lo = glm::min(lo, v.pos);
                hi = glm::max(hi, v.pos);
                n += glm::vec3(v.normal[0], v.normal[1], v.normal[2]);
                m.rim.push_back(v.pos);
            }
            m.centre = 0.5f * (lo + hi);
            m.normal = glm::normalize(n);
            w.mirror = int(m_mirrors.size());
            m_mirrors.push_back(std::move(m));
        }
        for (const GlbUpload::Look& look : g.looks) {
            const uint32_t unseen = std::min(look.unseenIndices, uint32_t(look.indices.size()));
            w.looks.push_back({ uint32_t(verts.size()), uint32_t(indices.size()),
                                uint32_t(look.indices.size()) - unseen, unseen });
            verts.insert(verts.end(), look.verts.begin(), look.verts.end());
            indices.insert(indices.end(), look.indices.begin(), look.indices.end());
        }
        if (g.variant >= 0 && size_t(g.variant) < w.variantSets.size())
            w.texSet = w.variantSets[size_t(g.variant)];
        w.variant = g.variant;
        for (const GlbUpload::Outfit& o : g.outfits) {
            GlbWorld::Dressed d;
            for (const auto& [variant, colour] : o.shows)
                d.variants.push_back(variant);
            for (size_t k = 0; k < o.left.size() && k <= w.looks.size(); ++k) {
                d.runs.push_back({ k == 0 ? w.vertexBase : w.looks[k - 1].vertexBase, uint32_t(indices.size()),
                                   uint32_t(o.left[k].size()), 0 });
                indices.insert(indices.end(), o.left[k].begin(), o.left[k].end());
            }
            w.dressed.push_back(std::move(d));
        }
        m_glbWorlds.push_back(w);
        for (const GlbUpload::Outfit& o : g.outfits) {
            if (o.shows.empty())
                continue;
            GlbWorld c {};
            c.world = uint32_t(g.world);
            add(o.verts, o.indices, o.shows.front().second.get(), o.normal.get(), o.orm.get(), c.vertexBase, c.indexBase,
                c.indexCount, c.texSet);
            c.standardSet = c.texSet;
            c.variant = g.variant;
            // the same clothes in other colours: only that picture is another
            const VkImageView nrm = m_glbTexRes.back().normal.view ? m_glbTexRes.back().normal.view : m_glbDummyNormal.view;
            const VkImageView orm = m_glbTexRes.back().orm.view ? m_glbTexRes.back().orm.view : m_glbDummyOrm.view;
            for (const auto& [variant, colour] : o.shows) {
                c.wornWith.push_back(variant);
                if (variant < 0 || !colour || colour == o.shows.front().second)
                    continue;
                GlbTexRes res;
                if (uploadGlbTexture(*colour, true, res.albedo))
                    res.set = makeGlbTexSet(res.albedo.view, nrm, orm);
                if (res.set) {
                    c.variantSets.resize(std::max(c.variantSets.size(), size_t(variant) + 1), c.standardSet);
                    c.variantSets[size_t(variant)] = res.set;
                }
                m_glbTexRes.push_back(std::move(res));
            }
            if (c.variant >= 0 && size_t(c.variant) < c.variantSets.size())
                c.texSet = c.variantSets[size_t(c.variant)];
            m_glbWorlds.push_back(c);
        }
    }
    if (m_glbWorlds.empty())
        return;
    // where in each run the hair shell lies: its ribbons are drawn by themselves
    const auto findShell = [&](auto& run) {
        uint32_t first = UINT32_MAX, last = 0;
        for (uint32_t i = run.indexBase; i < run.indexBase + run.indexCount; ++i) {
            const uint8_t part = verts[run.vertexBase + indices[i]].face[3];
            if (part == 77 || part == 140) {
                first = std::min(first, i / 3 * 3);
                last = i / 3 * 3 + 3;
            }
        }
        run.shellFirst = last > 0 ? first : 0;
        run.shellCount = last > 0 ? last - first : 0;
    };
    for (GlbWorld& w : m_glbWorlds) {
        findShell(w);
        for (GlbWorld::Run& run : w.looks)
            findShell(run);
        for (GlbWorld::Dressed& d : w.dressed)
            for (GlbWorld::Run& run : d.runs)
                findShell(run);
    }
    if (!uploadSsbo(m_glbVertsBuf, verts.data(), verts.size() * sizeof(voxel::GlbGpuVertex),
                    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !uploadSsbo(m_glbIndexBuf, indices.data(), indices.size() * sizeof(uint32_t),
                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
        spdlog::error("micro: failed to upload the glTF meshes");
        m_glbWorlds.clear();
        return;
    }
    spdlog::info("micro: {} glTF mesh(es), {} vertices, {} triangles", m_glbWorlds.size(),
                 verts.size(), indices.size() / 3);
    if (!m_mirrors.empty() && ensureMirrorPicture())
        writeGlbRefSet();
    // Face anchors (rest centres + radii) for the worlds just uploaded;
    // the anim slot starts at rest and is driven per frame by setFaceAnim.
    if (m_faceTable.mapped) {
        auto* face = static_cast<glm::vec4*>(m_faceTable.mapped);
        for (const GlbUpload& g : meshes) {
            if (g.world >= size_t(kMicroMaxWorlds) || g.verts.empty() ||
                g.indices.empty())
                continue;
            face[g.world * kFaceRows + 0] = glm::vec4(0.f, 0.f, 0.f, 1.f);
            face[g.world * kFaceRows + 1] = g.faceJaw;
            face[g.world * kFaceRows + 2] = g.faceEyeL;
            face[g.world * kFaceRows + 3] = g.faceEyeR;
            face[g.world * kFaceRows + 4] = glm::vec4(0.f);
            face[g.world * kFaceRows + 5] = g.faceHead;
            face[g.world * kFaceRows + 6] = glm::vec4(0.f); // x = the smile, y = the head's bone, z = the sorrow
            face[g.world * kFaceRows + 7] = glm::vec4(g.flameWide, 0.f, 0.f, 0.f);
            face[g.world * kFaceRows + 8] = glm::vec4(0.f);
            face[g.world * kFaceRows + 9] = glm::vec4(0.f); // no own-shadow tile
            face[g.world * kFaceRows + 10] = glm::vec4(0.f); // no hair swing
            face[g.world * kFaceRows + 11] = g.faceLids[0];
            face[g.world * kFaceRows + 12] = g.faceLids[1];
            // (rows 13..15: the worlds its sky test looks through, worldsNear; all until drawn)
            std::memset(&face[g.world * kFaceRows + 13], 0xff, 3 * sizeof(glm::vec4));
        }
    }
}

void MicroSvoPass::patchGlbVertices(size_t world, const std::vector<voxel::GlbGpuVertex>& verts, uint32_t from,
                                    uint32_t to)
{
    const auto g = std::find_if(m_glbWorlds.begin(), m_glbWorlds.end(),
                                [&](const GlbWorld& w) { return w.world == uint32_t(world); });
    if (!m_ctx || g == m_glbWorlds.end() || !m_glbVertsBuf.buf || from >= to || to > verts.size())
        return;
    const VkDeviceSize one = sizeof(voxel::GlbGpuVertex), bytes = (to - from) * one;
    Buffer staging = makeBuffer(*m_ctx, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_AUTO_PREFER_HOST, true);
    if (staging.buf && staging.mapped) {
        memcpy(staging.mapped, verts.data() + from, bytes);
        m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
            // (the frame before may still be reading them)
            VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
            mb.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
            mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
                                 nullptr, 0, nullptr);
            const VkBufferCopy c { 0, (g->vertexBase + from) * one, bytes };
            vkCmdCopyBuffer(cmd, staging.buf, m_glbVertsBuf.buf, 1, &c);
        });
    }
    destroyBuffer(*m_ctx, staging);
}

void MicroSvoPass::setGlbLook(size_t world, int look)
{
    for (GlbWorld& g : m_glbWorlds)
        if (g.world == uint32_t(world))
            g.look = std::clamp(look, 0, int(g.looks.size()));
}

void MicroSvoPass::setGlbVariant(size_t world, int variant)
{
    for (GlbWorld& g : m_glbWorlds)
        if (g.world == uint32_t(world)) {
            g.variant = variant;
            g.texSet = variant >= 0 && size_t(variant) < g.variantSets.size()
                           ? g.variantSets[size_t(variant)]
                           : g.standardSet;
        }
}

void MicroSvoPass::setFaceMood(size_t world, float smile, float sorrow)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    auto* face = static_cast<glm::vec4*>(m_faceTable.mapped);
    face[world * kFaceRows + 6].x = smile;
    face[world * kFaceRows + 6].z = sorrow;
}

void MicroSvoPass::setFaceAnim(size_t world, glm::vec4 anim)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    auto* face = static_cast<glm::vec4*>(m_faceTable.mapped);
    face[world * kFaceRows + 0] = anim;
}

void MicroSvoPass::setFaceHemi(size_t world, glm::vec3 hemi)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    auto* face = static_cast<glm::vec4*>(m_faceTable.mapped);
    glm::vec4& row = face[world * kFaceRows + 7];
    if (glm::vec3(row.y, row.z, row.w) == hemi)
        return;
    row = glm::vec4(row.x, hemi);
}

void MicroSvoPass::setFaceWind(size_t world, glm::vec4 wind)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    auto* face = static_cast<glm::vec4*>(m_faceTable.mapped);
    face[world * kFaceRows + 4] = wind;
}

void MicroSvoPass::setFaceHair(size_t world, int head, glm::vec3 down, float floorAt)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    static_cast<glm::vec4*>(m_faceTable.mapped)[world * kFaceRows + 6].y = float(head);
    setFaceWind(world, glm::vec4(down, 4.f + std::max(floorAt, 0.f)));
}

void MicroSvoPass::setFaceHairHanging(size_t world, int head, glm::vec3 down, float share)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    static_cast<glm::vec4*>(m_faceTable.mapped)[world * kFaceRows + 6].y = float(head);
    setFaceWind(world, glm::vec4(down, 3.2f + 0.2f * share)); // (3.2..3.4: hanging, glb_mesh.vert)
}

void MicroSvoPass::setFaceHairAfloat(size_t world, int head, glm::vec3 up, float share)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    static_cast<glm::vec4*>(m_faceTable.mapped)[world * kFaceRows + 6].y = float(head);
    setFaceWind(world, glm::vec4(up, -share)); // (below 0: afloat, glb_mesh.vert)
}

void MicroSvoPass::setHairSwing(size_t world, glm::vec4 swing)
{
    if (!m_faceTable.mapped || world >= size_t(kMicroMaxWorlds))
        return;
    auto* face = static_cast<glm::vec4*>(m_faceTable.mapped);
    face[world * kFaceRows + 10] = swing;
}

void MicroSvoPass::writeHairLinks()
{
    VkDescriptorBufferInfo info { m_hairLinks.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 17, 0,
                             1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info, nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 1, &w, 0, nullptr);
}

void MicroSvoPass::setHairLinks(size_t world, int look, const std::vector<glm::uvec2>& links, int guides)
{
    m_hairHead = glm::uvec4(0u);
    for (const GlbWorld& g : m_glbWorlds) {
        if (g.world != world || look < 0 || size_t(look) > g.looks.size() || links.empty())
            continue;
        vkDeviceWaitIdle(m_ctx->device());
        if (!uploadSsbo(m_hairLinks, links.data(), links.size() * sizeof(glm::uvec2)))
            return;
        writeHairLinks();
        m_hairHead = { look == 0 ? g.vertexBase : g.looks[size_t(look - 1)].vertexBase,
                       uint32_t(links.size()), uint32_t(std::min(guides, kHairGuides)), 0u };
        return;
    }
}

void MicroSvoPass::setHairFollowing(bool on)
{
    if (!m_hairTable.mapped)
        return;
    const glm::uvec4 head = on ? m_hairHead : glm::uvec4(0u);
    std::memcpy(m_hairTable.mapped, &head, sizeof(head));
}

void MicroSvoPass::setHairOffsets(const std::vector<glm::vec4>& now, const std::vector<glm::vec4>& before)
{
    const size_t most = size_t(kHairGuides) * voxel::kHairPoints;
    if (!m_hairTable.mapped || now.size() > most || before.size() != now.size())
        return;
    auto* rows = static_cast<glm::vec4*>(m_hairTable.mapped) + 1;
    std::memcpy(rows, now.data(), now.size() * sizeof(glm::vec4));
    std::memcpy(rows + most, before.data(), before.size() * sizeof(glm::vec4));
}

int MicroSvoPass::glbLook(size_t world) const
{
    for (const GlbWorld& g : m_glbWorlds)
        if (g.world == world)
            return g.look;
    return 0;
}

void MicroSvoPass::setMeshes(
    const std::vector<std::pair<size_t, std::vector<glm::vec4>>>& meshes)
{
    if (!m_ctx || !m_set)
        return;
    std::vector<std::pair<size_t, const std::vector<glm::vec4>*>> usable;
    for (const auto& [worldIndex, verts] : meshes) {
        if (worldIndex >= size_t(m_worldCount) || verts.empty())
            continue;
        if (m_meshWorlds.size() <= worldIndex)
            m_meshWorlds.resize(worldIndex + 1);
        usable.emplace_back(worldIndex, &verts);
    }
    if (usable.empty())
        return;
    voxel::parallelFor(usable.size(), [&](size_t i) {
        m_meshWorlds[usable[i].first].lods = voxel::buildMeshLods(*usable[i].second);
    });

    // Concatenate and upload once. This runs at LOAD time only (a reload re-runs
    // the whole thing).
    std::vector<glm::vec4> flat;
    std::vector<uint32_t> indices;
    for (MeshWorld& m : m_meshWorlds) {
        m.vertexBase = uint32_t(flat.size());
        m.indexBase = uint32_t(indices.size());
        flat.insert(flat.end(), m.lods.verts.begin(), m.lods.verts.end());
        indices.insert(indices.end(), m.lods.indices.begin(), m.lods.indices.end());
    }
    if (!uploadSsbo(m_meshVertsBuf, flat.data(), flat.size() * sizeof(glm::vec4)) ||
        !uploadSsbo(m_meshIndexBuf, indices.data(), indices.size() * sizeof(uint32_t),
                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
        spdlog::error("micro: failed to upload the object meshes");
        return;
    }
    ++m_meshGeneration;
    VkDescriptorBufferInfo info { m_meshVertsBuf.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 11, 0,
                             1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info,
                             nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 1, &w, 0, nullptr);

    // Flip the worlds to RASTER-OWNED. The tracer skips them (so the rest pose is
    // no longer drawn on top of the posed mesh - the object would be its own
    // ghost) and the field sampler stops un-boning its points.
    m_meshWorldCount = 0;
    if (m_worldTable.mapped) {
        auto* rows = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
        for (const auto& mesh : usable)
            rows[mesh.first].hi[3] = 1.0f;
        for (size_t i = 0; i < m_worldCount; ++i)
            m_meshWorldCount += rows[i].hi[3] > 0.5f ? 1 : 0;
    }
    for (const auto& [worldIndex, verts] : usable) {
        std::string levels;
        for (const voxel::MeshLevel& l : m_meshWorlds[worldIndex].lods.levels)
            levels += fmt::format(" {}@{:.1f}mm", l.count / 3, l.error * 1000.0f);
        spdlog::info("micro: world {} raster-owned, {} corners -> {} vertices, triangles by "
                     "level:{}",
                     worldIndex, verts->size(), m_meshWorlds[worldIndex].lods.verts.size(),
                     levels);
    }
    spdlog::info("micro: {} mesh world(s)", m_meshWorldCount);
}

bool MicroSvoPass::init(const Context& ctx)
{
    m_ctx = &ctx;
#ifdef VF_MOBILE
    // half a pixel: at one, a close animal's coat visibly coarsens
    m_lodPixels = 0.5f;
#endif
    if (const char* px = std::getenv("VF_MESH_LOD_PX"))
        m_lodPixels = std::max(0.0f, float(std::atof(px)));
    VkDevice dev = ctx.device();

    // Binding 0 is intentionally absent (an unwritten binding invalidates the
    // whole set on this driver). b[] count is load-bearing: one more entry than
    // this overflows the array with no error anywhere.
    //
    // Every binding is declared for ALL THREE stages: the raster mesh pipeline
    // shares this set with the compute tracer (that is the point of one shared
    // layout), and a per-stage split would let the two paths drift apart.
    const VkShaderStageFlags gfx = VkShaderStageFlags(
        VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT |
        VK_SHADER_STAGE_FRAGMENT_BIT);
    VkDescriptorSetLayoutBinding b[28] = {};
    int n = 0;
    // 1-6: the micro worlds' own six pools (separate from the world's SVO set).
    for (uint32_t i = 1; i < 7; ++i)
        b[n++] = { i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    // 7: per-world scale table.
    b[n++] = { 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    // 10: the dense signed-distance fields (one byte per cell, all worlds
    // concatenated). Separate from the bricks so the field is continuous
    // across brick boundaries - see MicroWorld::field.
    b[n++] = { 10, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    // 11: the raster mesh worlds' vertices, vec4(rest.xyz, bone + 1), all
    // objects concatenated (the vertex shader indexes it with gl_VertexIndex,
    // so a world's slice is just the draw's firstVertex).
    b[n++] = { 11, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    // 15: per-world face animation anchors + params (glb_mesh.vert).
    b[n++] = { 15, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    // 17/18: simulated hair (glb_mesh.vert).
    b[n++] = { 17, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    b[n++] = { 18, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    // 8/9: terrain height texture + coarse object volume (declared by the
    // fragment/compute shaders themselves, NOT by the vertex stage - see
    // micro_rig.glsl; shared_model includes reference them by name).
    b[n++] = { 8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, gfx, nullptr };
    b[n++] = { 9, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, gfx, nullptr };
    // 12/13/14: the main backend's hdr/gpos/gnorm, read-modify-write. gpos is
    // the depth reference; the others are the composited output.
    b[n++] = { 12, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, gfx, nullptr };
    b[n++] = { 13, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, gfx, nullptr };
    b[n++] = { 14, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, gfx, nullptr };
    // atlas sampler + table (shared detailAlbedo; same binding numbers as the
    // other backends so common_base.glsl's declaration is reused as-is).
    b[n++] = { 22, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, gfx, nullptr };
    b[n++] = { 23, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, gfx, nullptr };
    // explicit point lights (shared with the other backends)
    b[n++] = { 25, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    // coarse irradiance volume (same binding as the other sets)
    b[n++] = { 26, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, gfx, nullptr };
    // 41: the PRE-MESH gpos snapshot, read-only. The raster mesh fragment uses
    // it as its world-depth reference; it must not read the live gpos, which
    // the same draw writes (a read/write hazard made the world/micro verdict
    // depend on fragment completion order).
    b[n++] = { 41, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, gfx, nullptr };
    // 16/42: the scale table one frame ago, and the meshes' motion since then
    b[n++] = { 16, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };
    b[n++] = { 42, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, gfx, nullptr };
    // 46: the sun map (sun_map.glsl)
    b[n++] = { 46, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, gfx, nullptr };
    // 43: the blocks of the picture that hold hair (hair_edge.comp)
    b[n++] = { 43, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, gfx, nullptr };

    VkDescriptorSetLayoutCreateInfo li { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = n;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(dev, &li, nullptr, &m_setLayout) != VK_SUCCESS)
        return false;

    VkPushConstantRange pc { gfx, 0, sizeof(RaymarchPush) };
    VkPipelineLayoutCreateInfo pli { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &m_setLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pc;
    if (vkCreatePipelineLayout(dev, &pli, nullptr, &m_layout) != VK_SUCCESS)
        return false;

    // Set 1 of the shaded GLB pipeline ONLY: the per-world material textures
    // (albedo + normal + optional ORM roughness), bound at draw time. The depth
    // prepass keeps the plain set-0 layout - it has no fragment stage and reads
    // no texture.
    {
        VkDescriptorSetLayoutBinding tb[3] = {
            { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
              nullptr },
            { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
              nullptr },
            { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
              nullptr },
        };
        VkDescriptorSetLayoutCreateInfo tli { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        tli.bindingCount = 3;
        tli.pBindings = tb;
        if (vkCreateDescriptorSetLayout(dev, &tli, nullptr, &m_glbTexLayout) != VK_SUCCESS)
            return false;
        // set 2: the studio's reference picture (one combined image sampler)
        // (binding 1: the figures' own sun shadows; 2: what a mirror shows)
        VkDescriptorSetLayoutBinding rb[3] = {
            { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
        };
        VkDescriptorSetLayoutCreateInfo rli { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        rli.bindingCount = 3;
        rli.pBindings = rb;
        if (vkCreateDescriptorSetLayout(dev, &rli, nullptr, &m_glbRefLayout) != VK_SUCCESS)
            return false;
        VkDescriptorSetLayout layouts[3] = { m_setLayout, m_glbTexLayout, m_glbRefLayout };
        VkPipelineLayoutCreateInfo tpli { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        tpli.setLayoutCount = 3;
        tpli.pSetLayouts = layouts;
        tpli.pushConstantRangeCount = 1;
        tpli.pPushConstantRanges = &pc;
        if (vkCreatePipelineLayout(dev, &tpli, nullptr, &m_glbLayout) != VK_SUCCESS)
            return false;
    }

    auto spirv = loadSpirv(std::string(vf::shaderDir()) + "/micro_overlay.comp.spv");
    if (spirv.empty())
        return false;
    VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    mci.codeSize = spirv.size();
    mci.pCode = reinterpret_cast<const uint32_t*>(spirv.data());
    VkShaderModule mod;
    vkCreateShaderModule(dev, &mci, nullptr, &mod);
    VkComputePipelineCreateInfo cpi { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.layout = m_layout;
    cpi.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = mod;
    cpi.stage.pName = "main";
    const VkResult r =
        vkCreateComputePipelines(dev, m_ctx->pipelineCache(), 1, &cpi, nullptr, &m_pipeline);
    vkDestroyShaderModule(dev, mod, nullptr);
    if (r != VK_SUCCESS) {
        spdlog::critical("micro: pipeline failed ({})", int(r));
        return false;
    }
    // The hair's frayed edge (hair_edge.comp): over the pixels beside a hair
    // shell's edge, after the meshes drew. Without it the edge stays hard.
    {
        auto hs = loadSpirv(std::string(vf::shaderDir()) + "/hair_edge.comp.spv");
        VkShaderModule hm = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo hci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        hci.codeSize = hs.size();
        hci.pCode = reinterpret_cast<const uint32_t*>(hs.data());
        if (!hs.empty() && vkCreateShaderModule(dev, &hci, nullptr, &hm) == VK_SUCCESS) {
            VkComputePipelineCreateInfo hp = cpi;
            hp.stage.module = hm;
            if (vkCreateComputePipelines(dev, m_ctx->pipelineCache(), 1, &hp, nullptr,
                                         &m_hairEdgePipeline) != VK_SUCCESS)
                m_hairEdgePipeline = VK_NULL_HANDLE;
            vkDestroyShaderModule(dev, hm, nullptr);
        }
        if (!m_hairEdgePipeline)
            spdlog::warn("micro: hair edge pass failed - hair keeps its hard edge");
    }

    // ---- the raster MESH pipeline ----------------------------------------
    // Same layout, same descriptor set and the same push block as the tracer -
    // that is the point of one shared set. It is DEPTH-ONLY: the fragment stage
    // writes hdr/gpos/gnorm with imageStore exactly like the compute path, so
    // the world/micro depth comparison and every downstream consumer (fur
    // cards, SSAO, SSR, post) cannot tell which path drew the object.
    //
    // The one attachment is this pass's own depth, which exists so a mesh
    // occludes ITSELF and the other mesh objects; the main backend's depth is
    // never touched. Linear depth (zc / 200 m) in the vertex shader keeps the
    // two trivially in step, and the depth test is what orders two overlapping
    // objects' gpos writes.
    // Runs on mobile too. It used to be compiled out because Adreno's compiler
    // (libllvm-qgl) segfaulted here; the cause was the vertex stage declaring
    // storage images the fragment stage uses (see micro_rig.glsl). VF_MESH=0
    // is the opt-out, and a pipeline the driver still refuses falls back to
    // the traced field (meshAvailable()).
    {
        auto makeModule = [&](const char* file, VkShaderModule* out) {
            auto spirv = loadSpirv(std::string(vf::shaderDir()) + "/" + file);
            if (spirv.empty())
                return false;
            VkShaderModuleCreateInfo smci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
            smci.codeSize = spirv.size();
            smci.pCode = reinterpret_cast<const uint32_t*>(spirv.data());
            return vkCreateShaderModule(dev, &smci, nullptr, out) == VK_SUCCESS;
        };
        VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
        if (!makeModule("micro_mesh.vert.spv", &vs) ||
            !makeModule("micro_mesh.frag.spv", &fs)) {
            spdlog::critical("micro: mesh shader module load failed");
            return false;
        }
        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fs;
        stages[1].pName = "main";

        // No vertex input at all: the whole object is one storage buffer and
        // the vertex shader pulls its record with gl_VertexIndex.
        VkPipelineVertexInputStateCreateInfo vi {
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO
        };
        VkPipelineInputAssemblyStateCreateInfo ia {
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO
        };
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp {
            VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO
        };
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs {
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO
        };
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        // CULLING IS ON, and it is the fix for the flicker this pass had.
        //
        // The mesh writes its G-buffer through `imageStore` from the FRAGMENT
        // stage. A closed shell drawn with culling OFF covers ~40 % of the
        // silhouette's pixels TWICE — the near wall and the far wall — and
        // where the depth test is a near-tie (interpolation noise, not
        // geometry) `LESS` does not settle which fragment survives. Both
        // execute, both store, and the last store wins, so the frame differs
        // run to run. Measured 2026-11-13: two renders of ONE binary with a
        // frozen pose differed on 4,536 px at the flicker camera, and
        // `layout(early_fragment_tests)` is inert on this driver so nothing
        // orders the stores. Culling removes the second writer, and the depth
        // test keeps early-Z: one fragment per pixel, nothing to race.
        //
        // It is only SAFE because `loadMicroMesh` now orients the winding:
        // the shipped alpaca arrived with 7,008 of its 26,897 shared edges
        // (26.1 %) traversed the same way by both neighbours, so a quarter of
        // the body faced inward and culling BACK deleted the outer wall
        // there. The falsifiable half, measured in one session on one binary:
        // the two cull conventions left near-DISJOINT residuals (4,536 px
        // unculled; 2,475 px with the shipping front face; 693 px with the
        // opposite one; Jaccard of the two residual masks 0.002, 5 px of
        // 3,163 overlapping). Every remaining ambiguous pixel was decided by
        // WHICH WALL SURVIVED the cull — the geometric definition of two
        // opposite walls contending, not of a barrier race.
        //
        // VF_MESH_CULL stays as a diagnostic: =0 disables culling (the
        // pre-fix A/B), =2 culls with the OPPOSITE front face (the
        // "orientation is inverted" arm). Neither is a configuration.
        const char* meshCull = std::getenv("VF_MESH_CULL");
        const bool cullOff = meshCull && meshCull[0] == '0';
        const bool flipFront = meshCull && meshCull[0] == '2';
        rs.cullMode = cullOff ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
        rs.frontFace = flipFront ? VK_FRONT_FACE_CLOCKWISE
                                 : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms {
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO
        };
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds {
            VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO
        };
        // The mesh is a closed, consistently outward-wound surface (the loader
        // certifies both), so backface culling plus the depth test leave
        // exactly one fragment per pixel. Keep both enabled: without the depth
        // test the last-drawn triangle wins every pixel regardless of distance.
        ds.depthTestEnable = VK_TRUE;
        // NO depth write here. The depth buffer is owned by the PREPASS below:
        // this pass tests EQUAL against it, so a pixel can only be written by
        // the fragment that is exactly the nearest one. That is the difference
        // between "the nearest wins" and "the last store wins", and it matters
        // because `imageStore` is not suppressed by the depth test.
        ds.depthWriteEnable = VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_EQUAL;
        ds.depthBoundsTestEnable = VK_FALSE;
        ds.stencilTestEnable = VK_FALSE;
        // No colour attachments: the fragment stage's imageStore is the
        // output. Vulkan allows a depth-only dynamic-rendering pass.
        VkPipelineRenderingCreateInfo prc {
            VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO
        };
        prc.colorAttachmentCount = 0;
        prc.pColorAttachmentFormats = nullptr;
        prc.depthAttachmentFormat = kMicroMeshDepthFormat;

        VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dy {
            VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO
        };
        dy.dynamicStateCount = 2;
        dy.pDynamicStates = dyn;

        VkGraphicsPipelineCreateInfo gpi {
            VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO
        };
        gpi.pNext = &prc;
        gpi.stageCount = 2;
        gpi.pStages = stages;
        gpi.pVertexInputState = &vi;
        gpi.pInputAssemblyState = &ia;
        gpi.pViewportState = &vp;
        gpi.pRasterizationState = &rs;
        gpi.pMultisampleState = &ms;
        gpi.pDepthStencilState = &ds;
        gpi.pDynamicState = &dy;
        gpi.layout = m_layout;
        spdlog::info("micro: creating the mesh pipeline (shaded)");
        const VkResult mr =
            vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &gpi, nullptr, &m_meshPipeline);

        // ---- the DEPTH PREPASS ------------------------------------------
        // The vertex stage ALONE. With no fragment shader there is no
        // `imageStore`, so this pass can only write depth — and two contending
        // fragments then resolve by the rasterizer's min-depth rule, which does
        // not depend on the order they arrive in. That is the one property the
        // shaded pass cannot offer, because a shader-side image write is not
        // suppressed by a late depth test (`layout(early_fragment_tests)` is
        // inert on this driver). The shaded pass then tests EQUAL against this
        // pass's depth, so exactly one fragment per pixel survives to write the
        // G-buffer.
        VkPipelineDepthStencilStateCreateInfo dsd = ds;
        dsd.depthWriteEnable = VK_TRUE;
        dsd.depthCompareOp = VK_COMPARE_OP_LESS;
        VkGraphicsPipelineCreateInfo gpd = gpi;
        gpd.stageCount = 1; // vertex only - no fragment stage at all
        gpd.pDepthStencilState = &dsd;
        spdlog::info("micro: creating the mesh pipeline (depth prepass)");
        const VkResult dr = vkCreateGraphicsPipelines(
            dev, m_ctx->pipelineCache(), 1, &gpd, nullptr, &m_meshDepthPipeline);
        vkDestroyShaderModule(dev, fs, nullptr);

        // The glTF meshes: the same state, their own shaders and a real vertex
        // buffer (voxel::GlbGpuVertex).
        VkShaderModule gvs = VK_NULL_HANDLE, gfs = VK_NULL_HANDLE;
        if (makeModule("glb_mesh.vert.spv", &gvs) && makeModule("glb_mesh.frag.spv", &gfs)) {
            const VkVertexInputBindingDescription binding {
                0, sizeof(voxel::GlbGpuVertex), VK_VERTEX_INPUT_RATE_VERTEX
            };
            const VkVertexInputAttributeDescription attrs[9] = {
                { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(voxel::GlbGpuVertex, pos) },
                { 1, 0, VK_FORMAT_R8G8B8A8_SNORM, offsetof(voxel::GlbGpuVertex, normal) },
                { 2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(voxel::GlbGpuVertex, color) },
                { 3, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(voxel::GlbGpuVertex, bone) },
                { 4, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(voxel::GlbGpuVertex, weight) },
                { 5, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(voxel::GlbGpuVertex, uv) },
                { 6, 0, VK_FORMAT_R8G8B8A8_SNORM, offsetof(voxel::GlbGpuVertex, tangent) },
                { 7, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(voxel::GlbGpuVertex, face) },
                { 8, 0, VK_FORMAT_R8G8B8A8_SNORM, offsetof(voxel::GlbGpuVertex, smile) },
            };
            VkPipelineVertexInputStateCreateInfo gvi = vi;
            gvi.vertexBindingDescriptionCount = 1;
            gvi.pVertexBindingDescriptions = &binding;
            gvi.vertexAttributeDescriptionCount = 9;
            gvi.pVertexAttributeDescriptions = attrs;
            VkPipelineShaderStageCreateInfo gstages[2] = { stages[0], stages[1] };
            gstages[0].module = gvs;
            gstages[1].module = gfs;
            VkGraphicsPipelineCreateInfo shaded = gpi;
            shaded.pStages = gstages;
            shaded.pVertexInputState = &gvi;
            shaded.layout = m_glbLayout; // set 0 + the per-world texture set 1
            VkGraphicsPipelineCreateInfo prepass = gpd;
            prepass.pStages = gstages;
            prepass.pVertexInputState = &gvi;
            if (vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &shaded, nullptr,
                                          &m_glbPipeline) != VK_SUCCESS ||
                vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &prepass, nullptr,
                                          &m_glbDepthPipeline) != VK_SUCCESS)
                spdlog::error("micro: glTF mesh pipeline failed - glTF models are not drawn");
            // dry hair's ribbons, seen from both sides
            VkShaderModule hfs = VK_NULL_HANDLE;
            if (makeModule("hair_layer.frag.spv", &hfs)) {
                VkPipelineShaderStageCreateInfo hstages[2] = { gstages[0], gstages[1] };
                hstages[1].module = hfs;
                VkGraphicsPipelineCreateInfo layer = prepass;
                layer.stageCount = 2;
                layer.pStages = hstages;
                VkPipelineRasterizationStateCreateInfo both = rs;
                both.cullMode = VK_CULL_MODE_NONE;
                layer.pRasterizationState = &both;
                VkGraphicsPipelineCreateInfo seen = shaded;
                seen.pRasterizationState = &both;
                if (vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &seen, nullptr,
                                              &m_glbHairShadedPipeline) != VK_SUCCESS ||
                    vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &layer, nullptr,
                                              &m_glbHairPipeline) != VK_SUCCESS)
                    spdlog::error("micro: hair pipelines failed - dry hair is only its shell");
                vkDestroyShaderModule(dev, hfs, nullptr);
            }
            // flames: in front of the solid things' depth, leaving it alone
            VkPipelineDepthStencilStateCreateInfo dsf = ds;
            dsf.depthCompareOp = VK_COMPARE_OP_LESS;
            VkGraphicsPipelineCreateInfo flame = shaded;
            flame.pDepthStencilState = &dsf;
            if (vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &flame, nullptr,
                                          &m_glbFlamePipeline) != VK_SUCCESS)
                spdlog::error("micro: flame pipeline failed - flames are not drawn");
            // the own shadow: the prepass seen along the sun (kShadowPass = 1),
            // both faces (hair cards are one sheet), into the 16-bit tiles
            const VkSpecializationMapEntry se { 0, 0, sizeof(int32_t) };
            const int32_t one = 1;
            const VkSpecializationInfo spec { 1, &se, sizeof(one), &one };
            VkPipelineShaderStageCreateInfo sstage = gstages[0];
            sstage.pSpecializationInfo = &spec;
            VkPipelineRasterizationStateCreateInfo rss = rs;
            rss.cullMode = VK_CULL_MODE_NONE;
            VkPipelineRenderingCreateInfo prs = prc;
            prs.depthAttachmentFormat = VK_FORMAT_D16_UNORM;
            VkGraphicsPipelineCreateInfo shadow = prepass;
            shadow.pNext = &prs;
            shadow.stageCount = 1; // depth only: no fragment stage
            shadow.pStages = &sstage;
            shadow.pRasterizationState = &rss;
            if (vkCreateGraphicsPipelines(dev, m_ctx->pipelineCache(), 1, &shadow, nullptr,
                                          &m_glbShadowPipeline) != VK_SUCCESS) {
                m_glbShadowPipeline = VK_NULL_HANDLE;
                spdlog::warn("micro: own-shadow pipeline failed - figures cast no shadow on themselves");
            }
            if (!createSunMap(shadow, gvs, vs, vi))
                spdlog::warn("micro: sun map pipelines failed - meshes cast no shadow");
        } else {
            spdlog::error("micro: glTF mesh shader load failed - glTF models are not drawn");
        }
        if (gvs)
            vkDestroyShaderModule(dev, gvs, nullptr);
        if (gfs)
            vkDestroyShaderModule(dev, gfs, nullptr);
        if (mr != VK_SUCCESS || dr != VK_SUCCESS) {
            // Not fatal: without the raster path every micro world is drawn
            // from its traced field (meshAvailable() reports it).
            spdlog::error("micro: mesh pipeline failed (shaded {}, prepass {}) - "
                          "mesh layers fall back to the traced field",
                          int(mr), int(dr));
            if (m_meshPipeline)
                vkDestroyPipeline(dev, m_meshPipeline, nullptr);
            if (m_meshDepthPipeline)
                vkDestroyPipeline(dev, m_meshDepthPipeline, nullptr);
            m_meshPipeline = VK_NULL_HANDLE;
            m_meshDepthPipeline = VK_NULL_HANDLE;
        }
    }

    // Pool sizes cover every binding above: STORAGE_IMAGE 8/9/12/13/14/41 (6),
    // STORAGE_BUFFER 1-7 + 10 + 11 + 25 (10), UNIFORM_BUFFER 23 (2 sized),
    // COMBINED_IMAGE_SAMPLER 22/26 (2).
    VkDescriptorPoolSize sizes[4] = { { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 7 },
                                       { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 15 },
                                       { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 },
                                       { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 } };
    VkDescriptorPoolCreateInfo pi { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = 1;
    pi.poolSizeCount = 4;
    pi.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(dev, &pi, nullptr, &m_pool) != VK_SUCCESS)
        return false;

    VkDescriptorSetAllocateInfo ai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = m_pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &m_setLayout;
    if (vkAllocateDescriptorSets(dev, &ai, &m_set) != VK_SUCCESS)
        return false;
    if (!createSunMapImage())
        return false;
    {
        const VkDescriptorImageInfo map = sunMapInfo();
        const VkWriteDescriptorSet w { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 46, 0, 1,
                                       VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &map, nullptr, nullptr };
        vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
    }

    // world table: kMicroMaxWorlds rows + the 16 B count word
    {
        VkPhysicalDeviceProperties props {};
        vkGetPhysicalDeviceProperties(ctx.physicalDevice(), &props);
        const size_t need = sizeof(MicroWorldRow) * kMicroMaxWorlds + 16;
        if (props.limits.maxStorageBufferRange < need) {
            spdlog::error("micro: world table needs {} B of storage range, the device "
                          "offers {}",
                          need, props.limits.maxStorageBufferRange);
            return false;
        }
    }
    if (!m_worldTable.create(ctx, sizeof(MicroWorldRow) * kMicroMaxWorlds + 16))
        return false;
    VkDescriptorBufferInfo wtInfo { m_worldTable.gpu.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wwt { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 7, 0,
                               1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &wtInfo,
                               nullptr };
    vkUpdateDescriptorSets(dev, 1, &wwt, 0, nullptr);
    m_worldsBefore = makeBuffer(ctx, m_worldTable.gpu.size,
                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, false);
    if (!m_worldsBefore.buf)
        return false;
    VkDescriptorBufferInfo wbInfo { m_worldsBefore.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wwb { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 16, 0,
                               1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &wbInfo,
                               nullptr };
    vkUpdateDescriptorSets(dev, 1, &wwb, 0, nullptr);
    // face table: 4 vec4 per world (anim, jaw anchor, eye anchors)
    if (!m_faceTable.create(ctx, sizeof(glm::vec4) * kFaceRows * kMicroMaxWorlds))
        return false;
    VkDescriptorBufferInfo ftInfo { m_faceTable.gpu.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wft { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 15, 0,
                               1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &ftInfo,
                               nullptr };
    vkUpdateDescriptorSets(dev, 1, &wft, 0, nullptr);

    // the simulated hair's tables: empty (nothing follows) until a figure has some
    if (!m_hairTable.create(ctx, sizeof(glm::vec4) * (1 + 2 * kHairGuides * voxel::kHairPoints)))
        return false;
    std::memset(m_hairTable.mapped, 0, sizeof(glm::vec4) * (1 + 2 * kHairGuides * voxel::kHairPoints));
    {
        const uint32_t zero[4] = { 0, 0, 0, 0 };
        if (!uploadSsbo(m_hairLinks, zero, sizeof(zero)))
            return false;
    }
    writeHairLinks();
    VkDescriptorBufferInfo htInfo { m_hairTable.gpu.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wht { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 18, 0,
                               1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &htInfo,
                               nullptr };
    vkUpdateDescriptorSets(dev, 1, &wht, 0, nullptr);

    {
        const std::vector<uint32_t> zero(kHairTiles, 0u);
        if (!uploadSsbo(m_hairTiles, zero.data(), zero.size() * sizeof(uint32_t)))
            return false;
    }
    VkDescriptorBufferInfo tileInfo { m_hairTiles.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wtile { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 43, 0,
                                 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &tileInfo, nullptr };
    vkUpdateDescriptorSets(dev, 1, &wtile, 0, nullptr);

    // Binding 11 must be WRITTEN even when no layer uses a mesh: an unwritten
    // binding in a declared layout is what silently invalidates the whole set
    // on this driver, and that failure looks like "the pass draws nothing".
    // Sixteen zero bytes is a legal empty buffer; no mesh world is drawn, so no
    // shader invocation ever reads it.
    {
        const float zero[4] = { 0.f, 0.f, 0.f, 0.f };
        if (!uploadSsbo(m_meshVertsBuf, zero, sizeof(zero)))
            return false;
    }
    VkDescriptorBufferInfo meshInfo { m_meshVertsBuf.buf, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wmesh { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 11,
                                 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr,
                                 &meshInfo, nullptr };
    vkUpdateDescriptorSets(dev, 1, &wmesh, 0, nullptr);

    // The per-world GLB texture sets (set 1): sampler, pool, and the dummy
    // pair (white / flat normal) untextured models bind so their texture
    // multiplies stay identity. The sets themselves are allocated per upload
    // in setGlbMeshes.
    {
        VkPhysicalDeviceProperties props {};
        vkGetPhysicalDeviceProperties(ctx.physicalDevice(), &props);
        VkSamplerCreateInfo si { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        si.magFilter = VK_FILTER_LINEAR;
        si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        si.anisotropyEnable = props.limits.maxSamplerAnisotropy > 1.f ? VK_TRUE : VK_FALSE;
        si.maxAnisotropy = std::min(8.f, props.limits.maxSamplerAnisotropy);
        si.maxLod = 16.f;
        if (vkCreateSampler(dev, &si, nullptr, &m_glbSampler) != VK_SUCCESS)
            return false;
        VkDescriptorPoolSize ps { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * 384 };
        VkDescriptorPoolCreateInfo pi2 { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        pi2.maxSets = 384; // one per model and one per further texture of it
        pi2.poolSizeCount = 1;
        pi2.pPoolSizes = &ps;
        if (vkCreateDescriptorPool(dev, &pi2, nullptr, &m_glbTexPool) != VK_SUCCESS)
            return false;
        voxel::GlbTexture white, flat, noOrm;
        white.width = white.height = 1;
        white.rgba = { 255, 255, 255, 255 };
        flat.width = flat.height = 1;
        flat.rgba = { 128, 128, 255, 255 };
        // A=0 marks "no ORM map": the mesh shader then keeps its old roughness
        // rule, so models without the texture stay bit-identical.
        noOrm.width = noOrm.height = 1;
        noOrm.rgba = { 255, 133, 0, 0 };
        if (!uploadGlbTexture(white, true, m_glbDummyAlbedo) ||
            !uploadGlbTexture(flat, false, m_glbDummyNormal) ||
            !uploadGlbTexture(noOrm, false, m_glbDummyOrm))
            return false;
        glbDummyTexSet();
        // set 2: the studio reference picture's set + its 1x1 black dummy
        voxel::GlbTexture black;
        black.width = black.height = 1;
        black.rgba = { 0, 0, 0, 255 };
        if (!uploadGlbTexture(black, false, m_glbRefDummy))
            return false;
        // the own-shadow tiles: sampled by texelFetch, so any sampler does
        m_ownShadow = makeImage2D(*m_ctx, kOwnShadowTile * kOwnShadowTiles, kOwnShadowTile,
                                  VK_FORMAT_D16_UNORM,
                                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                      VK_IMAGE_USAGE_SAMPLED_BIT,
                                  VK_IMAGE_ASPECT_DEPTH_BIT);
        if (m_ownShadow.img &&
            !m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
                vf::transitionImage(cmd, m_ownShadow.img, VK_IMAGE_ASPECT_DEPTH_BIT,
                                    VK_IMAGE_LAYOUT_UNDEFINED,
                                    VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                                    VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }))
            destroyImage3D(*m_ctx, m_ownShadow);
        if (!m_ownShadow.img)
            spdlog::warn("micro: no own-shadow image - figures cast no shadow on themselves");
        VkDescriptorPoolSize rps { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 };
        VkDescriptorPoolCreateInfo rpi { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        rpi.maxSets = 1;
        rpi.poolSizeCount = 1;
        rpi.pPoolSizes = &rps;
        if (vkCreateDescriptorPool(dev, &rpi, nullptr, &m_glbRefPool) != VK_SUCCESS)
            return false;
        VkDescriptorSetAllocateInfo rai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        rai.descriptorPool = m_glbRefPool;
        rai.descriptorSetCount = 1;
        rai.pSetLayouts = &m_glbRefLayout;
        if (vkAllocateDescriptorSets(dev, &rai, &m_glbRefSet) != VK_SUCCESS)
            return false;
        writeGlbRefSet();
    }
    return true;
}

void MicroSvoPass::updateDescriptors(const Image3D& hdrImage, const Image3D& gposImage,
                                     const Image3D& gnormImage)
{
    if (!m_set || !m_ctx)
        return;
    // The mesh depth attachment is created lazily in record() from the render
    // extent (m_hdr is not sized yet during init). The SNAPSHOT of the G-buffer
    // is made here instead, while the device is idle: it needs a descriptor, and
    // record() must not rewrite one of a set that frames are using.
    m_gposImage = gposImage.img;
    m_hdrImage = hdrImage.img;
    const uint32_t sw = hdrImage.extent.width, sh = hdrImage.extent.height;
    const bool haveScene = m_meshPipeline != VK_NULL_HANDLE && sw > 0 && sh > 0 &&
                           ensureMeshScene(sw, sh);
    if (haveScene && !m_mirrors.empty() && ensureMirrorPicture())
        writeGlbRefSet();
    VkDescriptorImageInfo ii { VK_NULL_HANDLE, hdrImage.view, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorImageInfo gi { VK_NULL_HANDLE, gposImage.view, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorImageInfo ni { VK_NULL_HANDLE, gnormImage.view, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorImageInfo hi { VK_NULL_HANDLE, m_heightView, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorImageInfo oi { VK_NULL_HANDLE, m_objVolView, VK_IMAGE_LAYOUT_GENERAL };
    ensureMotion(sw, sh);
    VkDescriptorImageInfo mi { VK_NULL_HANDLE, m_motion.view, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet w[7] = {};
    w[6] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 42, 0, 1,
             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &mi, nullptr, nullptr };
    w[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 8, 0, 1,
             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &hi, nullptr, nullptr };
    w[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 9, 0, 1,
             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &oi, nullptr, nullptr };
    w[2] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 12, 0, 1,
             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii, nullptr, nullptr };
    w[3] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 13, 0, 1,
             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &gi, nullptr, nullptr };
    w[4] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 14, 0, 1,
             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ni, nullptr, nullptr };
    // 41 names the snapshot; without one (no mesh pipeline, or no size yet) the
    // live gpos, since an unwritten binding in a declared layout invalidates
    // the whole set on this driver.
    VkDescriptorImageInfo si { VK_NULL_HANDLE, haveScene ? m_meshScene.view : gposImage.view,
                               VK_IMAGE_LAYOUT_GENERAL };
    w[5] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 41, 0, 1,
             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &si, nullptr, nullptr };
    // early in the start-up some of these images do not exist yet; a null view
    // may not be written
    uint32_t have = 0;
    for (const VkWriteDescriptorSet& one : w)
        if (one.pImageInfo->imageView != VK_NULL_HANDLE)
            w[have++] = one;
    if (have)
        vkUpdateDescriptorSets(m_ctx->device(), have, w, 0, nullptr);
}

// Full size while the temporal anti-aliasing asks for it, else a single pixel
// (the binding must name an image).
void MicroSvoPass::ensureMotion(uint32_t w, uint32_t h)
{
    if (!m_motionOn || !w || !h)
        w = h = 1;
    if (m_motion.img && m_motion.extent.width == w && m_motion.extent.height == h)
        return;
    destroyImage3D(*m_ctx, m_motion);
    m_motion = makeImage2D(*m_ctx, w, h, VK_FORMAT_R16G16B16A16_SFLOAT,
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (m_motion.img)
        m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
            vf::transitionImage(cmd, m_motion.img, VK_IMAGE_ASPECT_COLOR_BIT,
                                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT);
        });
}

// The device must be idle.
void MicroSvoPass::setMotionEnabled(bool on, const Image3D& hdr, const Image3D& gpos,
                                    const Image3D& gnorm)
{
    m_motionOn = on;
    updateDescriptors(hdr, gpos, gnorm);
}

// Before the main view is drawn: nothing has moved yet.
void MicroSvoPass::clearMotion(VkCommandBuffer cmd)
{
    if (!m_motion.img)
        return;
    vf::transitionImage(cmd, m_motion.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL,
                        VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkClearColorValue none {};
    const VkImageSubresourceRange all { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(cmd, m_motion.img, VK_IMAGE_LAYOUT_GENERAL, &none, 1, &all);
    vf::transitionImage(cmd, m_motion.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL,
                        VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

bool MicroSvoPass::ensureMeshDepth(uint32_t slot, uint32_t w, uint32_t h)
{
    slot %= kMeshSlots;
    Image3D& depth = m_meshDepth[slot];
    VkExtent2D& extent = m_meshDepthExtent[slot];
    if (!m_ctx) { spdlog::error("ensureMeshDepth: no ctx"); return false; }
    if (w == 0 || h == 0) { spdlog::error("ensureMeshDepth: zero extent {}x{}", w, h); return false; }
    if (depth.img && extent.width == w && extent.height == h)
        return true;
    destroyImage3D(*m_ctx, depth);
    depth = makeImage2D(*m_ctx, w, h, kMicroMeshDepthFormat,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT);
    if (!depth.img) {
        spdlog::critical("micro: mesh depth image {}x{} failed", w, h);
        extent = { 0, 0 };
        return false;
    }
    extent = { w, h };
    // Leave it in DEPTH_ATTACHMENT_OPTIMAL once, here (the same shape the fur
    // accumulators use): the frame path then only needs the write-after-write
    // dependency between frames, never a layout transition.
    const bool ok = m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
        vf::transitionImage(cmd, depth.img, VK_IMAGE_ASPECT_DEPTH_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    });
    if (!ok)
        spdlog::critical("micro: mesh depth transition failed");
    else
        spdlog::info("micro: mesh depth slot {} created {}x{}", slot, w, h);
    return ok;
}

bool MicroSvoPass::ensureMeshScene(uint32_t w, uint32_t h)
{
    if (!m_ctx) { spdlog::error("ensureMeshScene: no ctx"); return false; }
    if (w == 0 || h == 0) { spdlog::error("ensureMeshScene: zero extent {}x{}", w, h); return false; }
    if (m_meshScene.img && m_meshSceneExtent.width == w &&
        m_meshSceneExtent.height == h)
        return true;
    destroyImage3D(*m_ctx, m_meshScene);
    m_meshScene = makeImage2D(*m_ctx, w, h, VK_FORMAT_R16G16B16A16_SFLOAT,
                              VK_IMAGE_USAGE_STORAGE_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (!m_meshScene.img) {
        spdlog::critical("micro: mesh scene snapshot {}x{} failed", w, h);
        m_meshSceneExtent = { 0, 0 };
        return false;
    }
    m_meshSceneExtent = { w, h };
    // Leave it in GENERAL once: a storage-image read AND a transfer
    // destination both accept GENERAL, so the frame only needs access
    // dependencies around the copy, never a layout transition.
    const bool ok = m_ctx->immediateSubmit([&](VkCommandBuffer cmd) {
        vf::transitionImage(cmd, m_meshScene.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                VK_ACCESS_2_TRANSFER_WRITE_BIT);
    });
    if (!ok) {
        spdlog::critical("micro: mesh scene snapshot transition failed");
        return false;
    }
    spdlog::info("micro: mesh scene snapshot {}x{} created", w, h);
    return true;
}

void MicroSvoPass::setTexAtlas(VkImageView view, VkSampler sampler, VkBuffer tableUbo)
{
    if (!m_ctx || view == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE ||
        tableUbo == VK_NULL_HANDLE)
        return;
    const VkDescriptorImageInfo img { sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    const VkDescriptorBufferInfo buf { tableUbo, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w[2] = {};
    w[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 22, 0, 1,
             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img, nullptr, nullptr };
    w[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 23, 0, 1,
             VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &buf, nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 2, w, 0, nullptr);
}

void MicroSvoPass::setIrrVolView(VkImageView view)
{
    if (!m_ctx || view == VK_NULL_HANDLE)
        return;
    m_irrView = view;
    if (!m_irrSampler) {
        VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = 0.0f;
        if (vkCreateSampler(m_ctx->device(), &sci, nullptr, &m_irrSampler) != VK_SUCCESS) {
            spdlog::error("micro: irradiance sampler creation failed (binding 26 unbound)");
            m_irrSampler = VK_NULL_HANDLE;
            return;
        }
    }
    const VkDescriptorImageInfo img { m_irrSampler, view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 26, 0, 1,
                             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img, nullptr,
                             nullptr };
    vkUpdateDescriptorSets(m_ctx->device(), 1, &w, 0, nullptr);
}

void MicroSvoPass::setLights(const vf::voxel::LightUBO& lights)
{
    if (!m_ctx)
        return;
    if (!m_lightsBuf.buf)
        m_lightsBuf = makeBuffer(*m_ctx,
                                 sizeof(vf::voxel::LightUBO) + vf::voxel::LampShadowAtlas::gpuBytes(),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 VMA_MEMORY_USAGE_AUTO_PREFER_HOST, true);
    if (!m_lightsBuf.buf || !m_lightsBuf.mapped)
        return;
    // The mapped lights buffer is read by an in-flight frame; drain the queue
    // before rewriting it (lights change on reload/edit, never per frame).
    vkQueueWaitIdle(m_ctx->graphicsQueue());
    memcpy(m_lightsBuf.mapped, &lights, sizeof(lights));
    vf::voxel::lampShadows().upload(static_cast<uint8_t*>(m_lightsBuf.mapped) + sizeof(lights),
                                    lights.posRadius, lights.count, m_shadowSeen);
    // Bind binding 25 ONCE per set: the buffer never changes after creation,
    // and vkUpdateDescriptorSets on a set that in-flight frames still use is
    // undefined behaviour (no UPDATE_AFTER_BIND). Only the contents change.
    if (m_set && m_lightsBoundSet != m_set) {
        m_lightsBoundSet = m_set;
        VkDescriptorBufferInfo info { m_lightsBuf.buf, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSet w { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_set, 25, 0,
                                 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info,
                                 nullptr };
        vkUpdateDescriptorSets(m_ctx->device(), 1, &w, 0, nullptr);
    }
}

bool MicroSvoPass::FrameTable::create(const Context& ctx, VkDeviceSize size)
{
    gpu = makeBuffer(ctx, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                     VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, false);
    for (Buffer& s : stage) {
        s = makeBuffer(ctx, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VMA_MEMORY_USAGE_AUTO_PREFER_HOST, true);
        if (!s.buf || !s.mapped)
            return false;
    }
    rows.assign(size_t(size + 15) / 16, glm::vec4(0.f));
    mapped = rows.data();
    return gpu.buf != VK_NULL_HANDLE;
}

void MicroSvoPass::FrameTable::destroy(const Context& ctx)
{
    if (gpu.buf)
        destroyBuffer(ctx, gpu);
    for (Buffer& s : stage)
        if (s.buf)
            destroyBuffer(ctx, s);
    rows.clear();
    mapped = nullptr;
}

void MicroSvoPass::FrameTable::upload(const Context& ctx, VkCommandBuffer cmd, uint32_t slot,
                                      VkBuffer before)
{
    Buffer& from = stage[slot];
    std::memcpy(from.mapped, mapped, size_t(gpu.size));
    vmaFlushAllocation(ctx.allocator(), from.alloc, 0, VK_WHOLE_SIZE);
    constexpr VkPipelineStageFlags2 readers = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    const auto barrier = [&](VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                             VkAccessFlags2 da) {
        VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = ss;
        mb.srcAccessMask = sa;
        mb.dstStageMask = ds;
        mb.dstAccessMask = da;
        VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    };
    // The frames before this one have read it first: a barrier covers all that
    // was submitted to the queue earlier, not only this command buffer. (The
    // copy before it too: a mirror's view uploads in the same frame.)
    barrier(readers | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const VkBufferCopy all { 0, 0, gpu.size };
    if (before) {
        barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        vkCmdCopyBuffer(cmd, gpu.buf, before, 1, &all);
        barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    vkCmdCopyBuffer(cmd, from.buf, gpu.buf, 1, &all);
    barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, readers,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

// What the setters wrote since the last frame, whole and only now: the frames
// still being drawn keep the table they were recorded with. (Once a frame: the
// sun map, a mirror's view and the frame itself all draw the same poses.)
void MicroSvoPass::uploadWorldTable(VkCommandBuffer cmd, uint32_t slot)
{
    if (m_tableFresh)
        return;
    m_worldTable.upload(*m_ctx, cmd, slot, m_motionOn && !m_rolled ? m_worldsBefore.buf : VK_NULL_HANDLE);
    m_rolled = m_tableFresh = true;
}

MicroSvoPass::GlbWorld MicroSvoPass::lookOf(GlbWorld g)
{
    if (g.look > 0) {
        const GlbWorld::Run& run = g.looks[size_t(g.look - 1)];
        g.vertexBase = run.vertexBase;
        g.indexBase = run.indexBase;
        g.indexCount = run.indexCount;
        g.shellFirst = run.shellFirst;
        g.shellCount = run.shellCount;
        g.unseenCount = run.unseenCount;
        g.flameCount = g.mirrorCount = 0;
    }
    for (const GlbWorld::Dressed& d : g.dressed)
        if (std::find(d.variants.begin(), d.variants.end(), g.variant) != d.variants.end() && size_t(g.look) < d.runs.size()) {
            const GlbWorld::Run& run = d.runs[size_t(g.look)];
            g.vertexBase = run.vertexBase;
            g.indexBase = run.indexBase;
            g.indexCount = run.indexCount;
            g.shellFirst = run.shellFirst;
            g.shellCount = run.shellCount;
            g.unseenCount = g.flameCount = g.mirrorCount = 0;
        }
    return g;
}

void MicroSvoPass::record(VkCommandBuffer cmd, const RaymarchPush& push,
                          uint32_t frameSlot)
{
    // No micro worlds loaded -> nothing to composite. This is the whole cost of
    // the feature when it is off, and it guarantees the main render path is
    // byte-identical to before.
    if (m_worldCount == 0 || !m_pipeline || !m_set)
        return;
    // Frustum cull: skip the pass if no micro world's AABB intersects the view.
    // Also compute a screen-space bounding rectangle so the dispatch only
    // covers the pixels that can possibly contain a micro object (a full-screen
    // dispatch wastes ~95% of its threads on empty sky for a small vase).
    int rectMinX = (int)push.a.z, rectMinY = (int)push.a.w;
    int rectMaxX = 0, rectMaxY = 0;
    // The same round the figures with a hair shell alone: the edge pass searches every
    // pixel of its rectangle, and a goat across the picture made that nearly all of it.
    int hairBox[4] = { int(push.a.z), int(push.a.w), 0, 0 };
    bool anyVisible = false;
    // the mesh worlds in view, each with the level it is drawn at
    struct MeshDraw {
        uint32_t world;
        voxel::MeshLevel level;
    };
    std::vector<MeshDraw> meshDraws;
    std::vector<GlbWorld> glbDraws;
    // per glbDraws entry: its posed centre, the radius it can reach, posed or not
    struct GlbSphere {
        glm::vec3 c;
        float r;
        bool posed;
    };
    std::vector<GlbSphere> glbSpheres;
    const bool mirrored = isMirrorView(push);
    // The figures that may cast a shadow on themselves. With a mirror in view
    // both views share the tiles and the table, so both must pick the same:
    // those near the eye, whichever of the views they are in.
    std::vector<std::pair<GlbWorld, GlbSphere>> posedNear;
    {
        const float tanHalf = push.a.x;
        const float aspect = push.a.y;
        const uint32_t W = (uint32_t)push.a.z;
        const uint32_t H = (uint32_t)push.a.w;
        auto* rows = reinterpret_cast<MicroWorldRow*>(m_worldTable.mapped);
        // THE RENDERED OBJECT IS NOT AT ITS BAKED AABB. The behaviour (the
        // alpaca's walk) and the live Move/Rotate previews are applied when the
        // FIELD IS SAMPLED, so the object moves while its box stays put. This
        // rectangle CLIPS the dispatch and `anyVisible` can skip the pass
        // entirely, so both must follow the same forward chain the shader
        // applies in microShadeToBaked - rotation preview, then the behaviour
        // (pivot rotation, then offset), then the Move translation.
        //
        // Measured: the box alone put a walking alpaca outside the rectangle,
        // and those pixels were simply never dispatched - the animal went fully
        // or partly transparent while it walked, while the fur pass (which
        // already mirrored this chain) still drew its coat.
        // The edges of what is drawn, as slopes from the view's axis: the whole
        // picture, or the part a mirror's glass covers.
        float x0 = -tanHalf * aspect, x1 = -x0, y0 = -tanHalf, y1 = tanHalf;
        if (m_window.extent.width > 0) {
            const float ox = float(m_window.offset.x), oy = float(m_window.offset.y);
            x1 = x0 + 2.f * tanHalf * aspect * (ox + float(m_window.extent.width)) / float(W);
            x0 += 2.f * tanHalf * aspect * ox / float(W);
            y0 = y1 - 2.f * tanHalf * (oy + float(m_window.extent.height)) / float(H);
            y1 -= 2.f * tanHalf * oy / float(H);
        }
        const auto ballInView = [&](const glm::vec3& at, float radius) {
            const glm::vec3 d = at - glm::vec3(push.camPos);
            const float x = glm::dot(d, glm::vec3(push.camRight));
            const float y = glm::dot(d, glm::vec3(push.camUp));
            const float z = glm::dot(d, glm::vec3(push.camFwd));
            const auto past = [radius](float off, float slope) {
                return off > radius * std::sqrt(1.f + slope * slope);
            };
            if (past(x - x1 * z, x1) || past(x0 * z - x, x0) || past(y - y1 * z, y1) || past(y0 * z - y, y0))
                return false;
            const glm::vec4 cut = cutPlane(push); // (behind the glass)
            return !mirrored || glm::dot(glm::vec3(cut), at) + cut.w > -radius;
        };
        for (int i = 0; i < m_worldCount; ++i) {
            const MicroWorldRow& r = rows[i];
            glm::vec3 mn(r.lo[0], r.lo[1], r.lo[2]);
            glm::vec3 mx(r.hi[0], r.hi[1], r.hi[2]);
            const glm::vec3 c = posedCentre(r);
            const glm::vec3 d = c - glm::vec3(push.camPos);
            const float zc = glm::dot(d, glm::vec3(push.camFwd));
            if (waiting(size_t(i)))
                continue;
            // The rest AABB's half-diagonal, plus the reach of one BONE: a
            // swinging limb carries the surface outside the box it was baked
            // in, and the shader's field answers for it (the field is the rest
            // pose, sampled through the bone's inverse).
            const float radius = 0.5f * glm::length(mx - mn) + 0.30f;
            if (m_mirrorNow >= 0 && r.bones[0] > 0.5f)
                for (const GlbWorld& g : m_glbWorlds)
                    if (g.world == uint32_t(i) && g.worn())
                        posedNear.push_back({ lookOf(g), { c, radius, true } });
            if (zc < -radius)
                continue; // fully behind the camera
            // A mesh world whose bounding sphere meets the view is submitted,
            // with the level its distance calls for. Whether it shows is still
            // decided below: the pass runs only if some micro world is within
            // the horizon below, and draws inside the rectangle of those worlds.
            const bool inView = ballInView(c, radius);
            bool hasHair = false;
            for (const GlbWorld& g : m_glbWorlds)
                if (inView && g.world == uint32_t(i) && g.worn()) {
                    glbDraws.push_back(lookOf(g));
                    hasHair = hasHair || glbDraws.back().hasShell || (mirrored && glbDraws.back().unseenShell);
                    glbSpheres.push_back({ c, radius, r.bones[0] > 0.5f });
                }
            if (inView && size_t(i) < m_meshWorlds.size() &&
                !m_meshWorlds[size_t(i)].lods.levels.empty()) {
                const auto& levels = m_meshWorlds[size_t(i)].lods.levels;
                const float nearest = glm::length(d) - 0.5f * glm::length(mx - mn);
                const float pixelAngle = 2.0f * tanHalf / float(H);
                meshDraws.push_back({ uint32_t(i), levels[voxel::selectMeshLevel(
                                                       levels, nearest, pixelAngle * m_lodPixels)] });
            }
            if (mirrored && !inView)
                continue;
#ifdef VF_MOBILE
            if (zc > 15.0f + radius)
#else
            if (zc > 60.0f + radius)
#endif
                continue; // too far (sub-pixel)
            const float xc = glm::dot(d, glm::vec3(push.camRight));
            const float yc = glm::dot(d, glm::vec3(push.camUp));
            const float halfX = tanHalf * aspect * std::max(zc, 0.1f) + radius;
            const float halfY = tanHalf * std::max(zc, 0.1f) + radius;
            if (std::fabs(xc) > halfX || std::fabs(yc) > halfY)
                continue;
            anyVisible = true;
            // Project the bounding sphere's four screen extremes; the NEAREST
            // depth it can reach is used, so a sphere that straddles the camera
            // does not collapse the rectangle. This mirrors the fur pass, so
            // the coat and the body it covers always agree on the screen area.
            const float zn = std::max(zc - radius, 0.1f);
            for (int s = 0; s < 4; ++s) {
                const float px = xc + ((s & 1) ? radius : -radius);
                const float py = yc + ((s & 2) ? radius : -radius);
                const int sx =
                    (int)((px / (tanHalf * aspect * zn) * 0.5f + 0.5f) * float(W));
                const int sy =
                    (int)((-py / (tanHalf * zn) * 0.5f + 0.5f) * float(H));
                rectMinX = std::min(rectMinX, sx - 16);
                rectMinY = std::min(rectMinY, sy - 16);
                rectMaxX = std::max(rectMaxX, sx + 16);
                rectMaxY = std::max(rectMaxY, sy + 16);
                if (hasHair) {
                    hairBox[0] = std::min(hairBox[0], sx - 16);
                    hairBox[1] = std::min(hairBox[1], sy - 16);
                    hairBox[2] = std::max(hairBox[2], sx + 16);
                    hairBox[3] = std::max(hairBox[3], sy + 16);
                }
            }
        }
        if (!anyVisible)
            return;
        if (m_window.extent.width > 0) {
            rectMinX = std::max(rectMinX, m_window.offset.x);
            rectMinY = std::max(rectMinY, m_window.offset.y);
            rectMaxX = std::min(rectMaxX, m_window.offset.x + int(m_window.extent.width));
            rectMaxY = std::min(rectMaxY, m_window.offset.y + int(m_window.extent.height));
            if (rectMaxX <= rectMinX || rectMaxY <= rectMinY)
                return;
        }
        // clamp
        rectMinX = std::max(0, std::min(rectMinX, (int)W - 1));
        rectMinY = std::max(0, std::min(rectMinY, (int)H - 1));
        rectMaxX = std::max(rectMinX + 1, std::min(rectMaxX, (int)W));
        rectMaxY = std::max(rectMinY + 1, std::min(rectMaxY, (int)H));
        if (const char* dbg = std::getenv("VF_TRACE_MICRO_RECT"); dbg && *dbg) {
            for (int i = 0; i < m_worldCount; ++i) {
                const MicroWorldRow& r = rows[i];
                const glm::vec3 c = posedCentre(r);
                const glm::vec3 d = c - glm::vec3(push.camPos);
                const float z = glm::dot(d, glm::vec3(push.camFwd));
                const float x = glm::dot(d, glm::vec3(push.camRight));
                const float y = glm::dot(d, glm::vec3(push.camUp));
                const float zn = std::max(z, 0.1f);
                const int sx = (int)((x / (tanHalf * aspect * zn) * 0.5f + 0.5f) * float(W));
                const int sy = (int)((-y / (tanHalf * zn) * 0.5f + 0.5f) * float(H));
                spdlog::info("microrect world {} baked ({:.2f},{:.2f},{:.2f}) "
                             "anim ({:.2f},{:.2f},{:.2f}) on {} posed ({:.2f},{:.2f},{:.2f}) "
                             "screen ({},{}) z {:.2f} rect [{},{}..{},{}]",
                             i, 0.5f * (r.lo[0] + r.hi[0]), 0.5f * (r.lo[1] + r.hi[1]),
                             0.5f * (r.lo[2] + r.hi[2]), r.anim[0], r.anim[1], r.anim[2],
                             r.anim[3] > 0.5f ? 1 : 0, c.x, c.y, c.z, sx, sy, z,
                             rectMinX, rectMinY, rectMaxX, rectMaxY);
            }
        }
    }
    uploadWorldTable(cmd, frameSlot % kMeshSlots);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_set, 0,
                            nullptr);
    RaymarchPush pushData = push;
    pushData.b.z = (float)rectMinX;
    pushData.b.w = (float)rectMinY;
    vkCmdPushConstants(cmd, m_layout, kSharedPushStages, 0, sizeof(pushData), &pushData);
    vkCmdDispatch(cmd, uint32_t(rectMaxX - rectMinX + 7) / 8,
                  uint32_t(rectMaxY - rectMinY + 7) / 8, 1);

    // CPU-STATE SPLIT for the mesh worlds. A headless render of a MESH object
    // used to differ from run to run at a fixed pose, so the first question is
    // whether the POSE the CPU uploads is identical: hash the per-world bone
    // table here, once per frame. Same hash in two runs + different pixels
    // means the divergence is on the GPU side (pass ordering / the raster
    // path), not in the rig or the clip clock.
    if (const char* dbg = std::getenv("VF_TRACE_MESH_HASH"); dbg && *dbg) {
        static int traceFrame = 0;
        const uint8_t* tb = reinterpret_cast<const uint8_t*>(m_worldTable.mapped);
        const size_t tn = sizeof(MicroWorldRow) * m_worldCount;
        uint64_t h = 1469598103934665603ull;
        for (size_t k = 0; k < tn; ++k) { h ^= tb[k]; h *= 1099511628211ull; }
        spdlog::info("meshhash frame {} table {:016x} bytes {} worlds {} meshWorlds {}",
                     traceFrame++, h, tn, m_worldCount, m_meshWorldCount);
        const auto* rows = reinterpret_cast<const MicroWorldRow*>(m_worldTable.mapped);
        for (size_t i = 0; i < m_worldCount; ++i) {
            spdlog::info("meshhash   world {} anim {:.6f} {:.6f} {:.6f} {:.3f}",
                         i, rows[i].anim[0], rows[i].anim[1], rows[i].anim[2],
                         rows[i].anim[3]);
        }
    }

    // ---- the RASTER MESH worlds ------------------------------------------
    // Everything above traced a field. A world whose geometry is a MESH is
    // skipped by the tracer (microWorldIsMesh) and drawn here instead, into the
    // same G-buffer, so the object is its surface and never the field's
    // rest-pose invention: no hole, no cut, no ghost. The field still supplies
    // every shaded term (material, texture, normal, AO, self-shadow), read at
    // the REST point the vertex stage passes down.
    // The per-frame resources come from the frame loop's OWN in-flight slot:
    // see the kMeshSlots comment in the header for why an attachment that every
    // frame clears cannot be single-buffered while frames overlap.
    const uint32_t meshSlot = frameSlot % kMeshSlots;
    Image3D& meshDepth = m_meshDepth[meshSlot];
    static bool warnedSceneSize = false;
    if (!meshDraws.empty() && m_meshPipeline != VK_NULL_HANDLE && !warnedSceneSize &&
        (m_meshSceneExtent.width != uint32_t(push.a.z) ||
         m_meshSceneExtent.height != uint32_t(push.a.w))) {
        warnedSceneSize = true;
        spdlog::warn("micro: mesh snapshot is {}x{} but the view {}x{} - meshes not drawn",
                     m_meshSceneExtent.width, m_meshSceneExtent.height,
                     uint32_t(push.a.z), uint32_t(push.a.w));
    }
    if (m_glbPipeline == VK_NULL_HANDLE || m_glbDepthPipeline == VK_NULL_HANDLE)
        glbDraws.clear();
    if ((!meshDraws.empty() || !glbDraws.empty()) && m_meshPipeline != VK_NULL_HANDLE &&
        (meshDraws.empty() || m_meshIndexBuf.buf != VK_NULL_HANDLE) &&
        ensureMeshDepth(meshSlot, uint32_t(push.a.z), uint32_t(push.a.w)) &&
        meshDepth.img && m_meshScene.img &&
        m_meshDepthExtent[meshSlot].width == uint32_t(push.a.z) &&
        m_meshDepthExtent[meshSlot].height == uint32_t(push.a.w) &&
        m_meshSceneExtent.width == uint32_t(push.a.z) &&
        m_meshSceneExtent.height == uint32_t(push.a.w)) {
        // SNAPSHOT the world reference BEFORE any mesh fragment writes.
        // The fragment stage needs gpos (the world's distance along the view
        // ray) but also writes it; reading the image a raster pass writes is a
        // read/write hazard, and a fragment that saw a SIBLING's position got a
        // distance off by up to a pixel footprint - enough to flip the
        // half-voxel boundary test, so a pixel toggled between the world and
        // the coat depending on fragment completion order. A copy of the rect
        // makes the fragment's read a plain, ordered read.
        if (m_gposImage != VK_NULL_HANDLE) {
            {
                VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
                mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                                  VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                // WRITE: the world's gpos - a COLOUR ATTACHMENT in splat mode
                // (oGPos, location 1) and a storage image in the SVO/tile path
                // - plus the tracer's storage stores. READ: a PREVIOUS frame's
                // mesh fragments reading the snapshot (single-buffered across
                // frames in flight, so overwriting it is a write-after-read).
                mb.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                                   VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
                mb.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
                mb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT |
                                   VK_ACCESS_2_TRANSFER_WRITE_BIT;
                VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                di.memoryBarrierCount = 1;
                di.pMemoryBarriers = &mb;
                vkCmdPipelineBarrier2(cmd, &di);
            }
            VkImageCopy crop {};
            crop.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            crop.srcOffset = { int32_t(rectMinX), int32_t(rectMinY), 0 };
            crop.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            crop.dstOffset = { int32_t(rectMinX), int32_t(rectMinY), 0 };
            crop.extent = { uint32_t(rectMaxX - rectMinX),
                            uint32_t(rectMaxY - rectMinY), 1 };
            vkCmdCopyImage(cmd, m_gposImage, VK_IMAGE_LAYOUT_GENERAL,
                           m_meshScene.img, VK_IMAGE_LAYOUT_GENERAL, 1, &crop);
            {
                VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
                mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
                mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                mb.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
                VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                di.memoryBarrierCount = 1;
                di.pMemoryBarriers = &mb;
                vkCmdPipelineBarrier2(cmd, &di);
            }
        }
        // The caller's barrier only makes the dispatch visible to COMPUTE, so
        // without this the mesh's other reads race the tracer.
        {
            VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
            mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
            mb.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                               VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
            VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            di.memoryBarrierCount = 1;
            di.pMemoryBarriers = &mb;
            vkCmdPipelineBarrier2(cmd, &di);
        }
        // No dependency on the previous frame's depth here, and none was ever
        // effective: the same-layout transition this replaced did nothing,
        // because a barrier inside a command buffer orders work inside ITS OWN
        // submission and cannot reach a previous submission at all. The ordering
        // is structural instead — this frame draws into the depth attachment of
        // its own in-flight slot, which the frame loop's fence already proves
        // idle. See kMeshSlots in the header.

        // OWN SHADOWS: the nearest posed figures, each drawn depth-only along
        // the sunlight into its tile, before anything reads the tiles.
        if (m_faceTable.mapped) {
            auto* face = static_cast<glm::vec4*>(m_faceTable.mapped);
            for (const GlbWorld& g : m_glbWorlds)
                face[g.world * kFaceRows + 9] = glm::vec4(0.f);
            std::vector<std::pair<float, size_t>> near;
            static const bool ownShadowOff = std::getenv("VF_NO_OWN_SHADOW") != nullptr;
            const glm::vec3 eye = m_mirrorNow >= 0 ? m_mirrorEye : glm::vec3(push.camPos);
            if (m_mirrorNow < 0)
                for (size_t k = 0; k < glbDraws.size(); ++k)
                    posedNear.push_back({ glbDraws[k], glbSpheres[k] });
            if (m_glbShadowPipeline && m_ownShadow.img && !ownShadowOff)
                for (size_t k = 0; k < posedNear.size(); ++k) {
                    // (a figure and its clothes stand one after the other: one tile for both)
                    if (k > 0 && posedNear[k - 1].first.world == posedNear[k].first.world)
                        continue;
                    const GlbSphere& b = posedNear[k].second;
                    const float dist = glm::length(b.c - eye);
                    // (beyond a few metres the shadow of a strand is under a pixel)
                    if (b.posed && dist - b.r < 12.f)
                        near.push_back({ dist, k });
                }
            std::sort(near.begin(), near.end());
            if (near.size() > kOwnShadowTiles)
                near.resize(kOwnShadowTiles);
            for (size_t t = 0; t < near.size(); ++t) {
                const auto& [g, b] = posedNear[near[t].second];
                face[g.world * kFaceRows + 8] = glm::vec4(b.c, b.r);
                face[g.world * kFaceRows + 9] = glm::vec4(float(t + 1), 0.f, 0.f, 0.f);
            }
            // what each figure's sky test has to look through, so that no pixel walks the whole table
            const auto* rows = reinterpret_cast<const MicroWorldRow*>(m_worldTable.mapped);
            float finest = 0.f; // the voxel size behind the table (micro_rig.glsl uWorldInfo.y)
            std::memcpy(&finest, static_cast<const uint8_t*>(m_worldTable.mapped) +
                                     sizeof(MicroWorldRow) * kMicroMaxWorlds + sizeof(int32_t), sizeof(finest));
            if (finest > 1e29f || finest <= 0.f)
                finest = 0.005f;
            for (size_t k = 0; k < glbDraws.size(); ++k)
                if (k == 0 || glbDraws[k - 1].world != glbDraws[k].world) {
                    // (skyVisibilitySvo: 64 cells from 3 cells off the surface)
                    const WorldBits near = worldsNear(rows, m_worldCount, glbDraws[k].world, 67.f * finest);
                    std::memcpy(&face[glbDraws[k].world * kFaceRows + 13], near.data(), sizeof(near));
                }
            m_faceTable.upload(*m_ctx, cmd, meshSlot);
            m_hairTable.upload(*m_ctx, cmd, meshSlot);
            if (!near.empty() && !(m_ownShadowDrawn && !mirrored)) {
                m_ownShadowDrawn = mirrored;
                auto barrier = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 ss,
                                   VkAccessFlags2 sa, VkPipelineStageFlags2 dst, VkAccessFlags2 da) {
                    VkImageMemoryBarrier2 ib { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2 };
                    ib.srcStageMask = ss;
                    ib.srcAccessMask = sa;
                    ib.dstStageMask = dst;
                    ib.dstAccessMask = da;
                    ib.oldLayout = from;
                    ib.newLayout = to;
                    ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    ib.image = m_ownShadow.img;
                    ib.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 };
                    VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
                    di.imageMemoryBarrierCount = 1;
                    di.pImageMemoryBarriers = &ib;
                    vkCmdPipelineBarrier2(cmd, &di);
                };
                // (the earlier frames' reads come first: same queue, earlier submissions)
                barrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                VkRenderingAttachmentInfo sd { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
                sd.imageView = m_ownShadow.view;
                sd.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                sd.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                sd.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                sd.clearValue.depthStencil = { 1.0f, 0 };
                VkRenderingInfo sri { VK_STRUCTURE_TYPE_RENDERING_INFO };
                sri.renderArea = { { 0, 0 }, { kOwnShadowTile * kOwnShadowTiles, kOwnShadowTile } };
                sri.layerCount = 1;
                sri.pDepthAttachment = &sd;
                vkCmdBeginRendering(cmd, &sri);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_glbShadowPipeline);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 1,
                                        &m_set, 0, nullptr);
                const VkDeviceSize zero = 0;
                vkCmdBindVertexBuffers(cmd, 0, 1, &m_glbVertsBuf.buf, &zero);
                vkCmdBindIndexBuffer(cmd, m_glbIndexBuf.buf, 0, VK_INDEX_TYPE_UINT32);
                for (size_t t = 0; t < near.size(); ++t) {
                    const GlbWorld& g = posedNear[near[t].second].first;
                    const VkViewport tv { float(t * kOwnShadowTile), 0.f, float(kOwnShadowTile),
                                          float(kOwnShadowTile), 0.f, 1.f };
                    const VkRect2D ts { { int32_t(t * kOwnShadowTile), 0 },
                                        { kOwnShadowTile, kOwnShadowTile } };
                    vkCmdSetViewport(cmd, 0, 1, &tv);
                    vkCmdSetScissor(cmd, 0, 1, &ts);
                    RaymarchPush mp = push;
                    mp.b.z = float(g.world);
                    vkCmdPushConstants(cmd, m_layout, kSharedPushStages, 0, sizeof(mp), &mp);
                    for (size_t k = near[t].second; k < posedNear.size() && posedNear[k].first.world == g.world; ++k) {
                        const GlbWorld& piece = posedNear[k].first;
                        vkCmdDrawIndexed(cmd, piece.indexCount, 1, piece.indexBase, int32_t(piece.vertexBase), 0);
                    }
                }
                vkCmdEndRendering(cmd);
                barrier(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
        }
        const VkRect2D rect { { rectMinX, rectMinY },
                              { uint32_t(rectMaxX - rectMinX),
                                uint32_t(rectMaxY - rectMinY) } };
        // (what only mirrors show lies behind the solid part and the flame)
        auto unseenFirst = [](const GlbWorld& g) {
            return g.indexBase + g.indexCount + g.flameCount;
        };
        VkRenderingAttachmentInfo depth {};
        depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depth.imageView = meshDepth.view;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        const bool burning = std::any_of(glbDraws.begin(), glbDraws.end(),
                                         [](const GlbWorld& g) { return g.flameCount > 0; });
        depth.storeOp = burning ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.clearValue.depthStencil = { 1.0f, 0 };
        VkRenderingInfo ri { VK_STRUCTURE_TYPE_RENDERING_INFO };
        ri.renderArea = rect;
        ri.layerCount = 1;
        ri.colorAttachmentCount = 0;
        ri.pColorAttachments = nullptr;
        ri.pDepthAttachment = &depth;

        vkCmdBeginRendering(cmd, &ri);
        const VkViewport gvp { 0.0f, 0.0f, float(push.a.z), float(push.a.w), 0.0f, 1.0f };
        vkCmdSetViewport(cmd, 0, 1, &gvp);
        vkCmdSetScissor(cmd, 0, 1, &rect);
        // One draw per world in view: the indices pick the level of detail,
        // `vertexOffset` the world's slice of the shared vertex buffer, and b.z
        // names the world (the fragment stage needs it for the field lookups).
        // The depth attachment orders the objects, so the order they are drawn
        // in does not change the result.
        auto drawGlbWorlds = [&](VkPipeline pipe) {
            if (glbDraws.empty())
                return;
            const bool ribbons = pipe == m_glbHairPipeline || pipe == m_glbHairShadedPipeline;
            const bool textured = pipe == m_glbPipeline || pipe == m_glbHairShadedPipeline;
            const VkPipelineLayout layout = textured ? m_glbLayout : m_layout;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout,
                                    0, 1, &m_set, 0, nullptr);
            const VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &m_glbVertsBuf.buf, &zero);
            vkCmdBindIndexBuffer(cmd, m_glbIndexBuf.buf, 0, VK_INDEX_TYPE_UINT32);
            for (const GlbWorld& g : glbDraws) {
                if (ribbons && g.shellCount == 0)
                    continue;
                if (textured) {
                    const VkDescriptorSet texSet =
                        g.texSet != VK_NULL_HANDLE ? g.texSet : m_glbDummySet;
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout,
                                            1, 1, &texSet, 0, nullptr);
                    if (m_glbRefSet)
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout,
                                                2, 1, &m_glbRefSet, 0, nullptr);
                }
                RaymarchPush mp = push;
                mp.b.z = float(g.world);
                vkCmdPushConstants(cmd, layout, kSharedPushStages, 0, sizeof(mp), &mp);
                if (ribbons) {
                    vkCmdDrawIndexed(cmd, g.shellCount, 1, g.shellFirst, int32_t(g.vertexBase), kHairCards);
                    continue;
                }
                vkCmdDrawIndexed(cmd, g.indexCount, 1, g.indexBase, int32_t(g.vertexBase), 0);
                if (mirrored && g.unseenCount > 0)
                    vkCmdDrawIndexed(cmd, g.unseenCount, 1, unseenFirst(g),
                                     int32_t(g.vertexBase), 0);
                // the glass; the instance's number tells glb_mesh.vert, and
                // whether the picture of what it shows is this frame's
                if (!mirrored && g.mirrorCount > 0)
                    vkCmdDrawIndexed(cmd, g.mirrorCount, 1, unseenFirst(g) + g.unseenCount,
                                     int32_t(g.vertexBase), g.mirror == m_mirrorNow ? 2 : 1);
            }
        };
        auto drawMeshWorlds = [&](VkPipeline pipe) {
            if (meshDraws.empty())
                return;
            vkCmdBindIndexBuffer(cmd, m_meshIndexBuf.buf, 0, VK_INDEX_TYPE_UINT32);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout,
                                    0, 1, &m_set, 0, nullptr);
            for (const MeshDraw& md : meshDraws) {
                const MeshWorld& m = m_meshWorlds[md.world];
                RaymarchPush mp = push;
                mp.b.z = float(md.world);
                vkCmdPushConstants(cmd, m_layout, kSharedPushStages,
                                   0, sizeof(mp), &mp);
                vkCmdDrawIndexed(cmd, md.level.count, 1, m.indexBase + md.level.first,
                                 int32_t(m.vertexBase), 0);
            }
        };
        static uint32_t traceFrame = 0;
        if (std::getenv("VF_TRACE") && traceFrame++ % 120 == 0) {
            size_t tris = 0;
            for (const MeshDraw& md : meshDraws)
                tris += md.level.count / 3;
            spdlog::info("micro mesh: {} of {} in view, {} triangles", meshDraws.size(),
                         m_meshWorldCount, tris);
        }

        // PREPASS. Depth only - it has no fragment stage, so it cannot write a
        // G-buffer texel even if two fragments cover the same pixel. Its
        // outcome is the nearest depth per pixel, which the rasterizer
        // resolves by comparison, not by arrival order.
        drawMeshWorlds(m_meshDepthPipeline);
        drawGlbWorlds(m_glbDepthPipeline);
        const bool hair = m_glbHairPipeline && m_glbHairShadedPipeline;
        if (hair)
            drawGlbWorlds(m_glbHairPipeline);
        // No barrier between the two draws: depth tests and writes of one
        // rendering happen in the order the draws were recorded.
        // SHADED pass, EQUAL against the prepass depth: only the fragment that
        // IS the nearest one survives, so a pixel has one writer and the
        // frame is deterministic even though `imageStore` is not gated by a
        // late depth test.
        drawMeshWorlds(m_meshPipeline);
        drawGlbWorlds(m_glbPipeline);
        if (hair)
            drawGlbWorlds(m_glbHairShadedPipeline);
        vkCmdEndRendering(cmd);

        // FLAMES. They read what the solid things wrote and lay their light
        // over it, so they wait for it, and go in a rendering of their own: one
        // each. Smoke waits for the grass and leaves behind it (recordSmoke).
        m_hairEdgeRect[0] = rectMinX;
        m_hairEdgeRect[1] = rectMinY;
        m_hairEdgeRect[2] = rectMaxX;
        m_hairEdgeRect[3] = rectMaxY;
        m_hairRect[0] = std::max(hairBox[0], rectMinX);
        m_hairRect[1] = std::max(hairBox[1], rectMinY);
        m_hairRect[2] = std::min(hairBox[2], rectMaxX);
        m_hairRect[3] = std::min(hairBox[3], rectMaxY);
        m_smokeDue.clear();
        m_smokeDepth = meshDepth.view;
        for (const GlbWorld& fire : glbDraws)
            if (fire.flameCount > 0 && fire.smoke)
                m_smokeDue.push_back(fire);
            else if (fire.flameCount > 0)
                drawFlame(cmd, push, fire);

        // The FRAGMENT stage wrote the G-buffer, and the caller's next barrier
        // only names COMPUTE as the source (it was written for the dispatch).
        // Make the fragment writes visible here so the pass is self-contained
        // and the frame files stay agnostic about which path drew a pixel.
        {
            VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
            mb.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
            mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
            VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            di.memoryBarrierCount = 1;
            di.pMemoryBarriers = &mb;
            vkCmdPipelineBarrier2(cmd, &di);
        }
        // THE HAIR'S EDGE is drawn later, after the foliage and fur cards
        // (recordHairEdge): they are drawn behind her hair and would cover it.
        m_hairEdgeDue = std::any_of(glbDraws.begin(), glbDraws.end(),
                                    [&](const GlbWorld& g) {
                                        return g.hasShell || (mirrored && g.unseenShell);
                                    });
        // (one who lies: her hair hangs along `down`, setFaceHair)
        m_hairEdgeWorld = -1;
        if (const auto* face = static_cast<const glm::vec4*>(m_faceTable.mapped))
            for (const GlbWorld& g : glbDraws)
                if (g.hasShell && face[g.world * kFaceRows + 4].w > 3.5f)
                    m_hairEdgeWorld = int(g.world);
    }
}

void MicroSvoPass::drawFlame(VkCommandBuffer cmd, const RaymarchPush& push, const GlbWorld& fire)
{
    if (m_glbFlamePipeline == VK_NULL_HANDLE)
        return;
    VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                       VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                       VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
    const VkRect2D rect { { m_hairEdgeRect[0], m_hairEdgeRect[1] },
                          { uint32_t(m_hairEdgeRect[2] - m_hairEdgeRect[0]),
                            uint32_t(m_hairEdgeRect[3] - m_hairEdgeRect[1]) } };
    VkRenderingAttachmentInfo depth { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    depth.imageView = m_smokeDepth;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri { VK_STRUCTURE_TYPE_RENDERING_INFO };
    ri.renderArea = rect;
    ri.layerCount = 1;
    ri.pDepthAttachment = &depth;
    vkCmdBeginRendering(cmd, &ri);
    const VkViewport vp { 0.0f, 0.0f, float(push.a.z), float(push.a.w), 0.0f, 1.0f };
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &rect);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_glbFlamePipeline);
    const VkDescriptorSet sets[] { m_set, fire.texSet != VK_NULL_HANDLE ? fire.texSet : m_glbDummySet, m_glbRefSet };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_glbLayout, 0, m_glbRefSet ? 3 : 2, sets, 0, nullptr);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &m_glbVertsBuf.buf, &zero);
    vkCmdBindIndexBuffer(cmd, m_glbIndexBuf.buf, 0, VK_INDEX_TYPE_UINT32);
    RaymarchPush mp = push;
    mp.b.z = float(fire.world);
    vkCmdPushConstants(cmd, m_glbLayout, kSharedPushStages, 0, sizeof(mp), &mp);
    vkCmdDrawIndexed(cmd, fire.flameCount, 1, fire.indexBase + fire.indexCount, int32_t(fire.vertexBase), 0);
    vkCmdEndRendering(cmd);
}

void MicroSvoPass::recordOverCards(VkCommandBuffer cmd, const RaymarchPush& push)
{
    recordSmoke(cmd, push);
    recordHairEdge(cmd, push); // (it writes over the scene's positions, which the smoke reads)
}

void MicroSvoPass::recordSmoke(VkCommandBuffer cmd, const RaymarchPush& push)
{
    if (m_smokeDue.empty())
        return;
    for (const GlbWorld& smoke : m_smokeDue)
        drawFlame(cmd, push, smoke);
    m_smokeDue.clear();
    // what follows (the hair's edge, post) reads the picture
    VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}

void MicroSvoPass::recordHairEdge(VkCommandBuffer cmd, const RaymarchPush& push)
{
    if (!m_hairEdgeDue)
        return;
    m_hairEdgeDue = false;
    // THE HAIR'S EDGE: the picture blurred across a hair shell's edge and
    // loose strands drawn beside it (hair_edge.comp). It reads a copy of the
    // picture, made here into the snapshot image (binding 41), which the
    // meshes no longer need by now.
    static const bool hairEdgeOff = std::getenv("VF_NO_HAIR_EDGE") != nullptr;
    const int rectMinX = m_hairRect[0], rectMinY = m_hairRect[1];
    const int rectMaxX = m_hairRect[2], rectMaxY = m_hairRect[3];
    if (m_hairEdgePipeline && !hairEdgeOff && m_hdrImage != VK_NULL_HANDLE &&
        m_meshScene.img && m_meshSceneExtent.width == uint32_t(push.a.z) &&
        m_meshSceneExtent.height == uint32_t(push.a.w) && rectMaxX > rectMinX && rectMaxY > rectMinY) {
        const int reach = 40; // hair_edge.comp: the strands' reach and the blur, in pixels
        const int x0 = std::max(rectMinX - reach, 0), y0 = std::max(rectMinY - reach, 0);
        const int x1 = std::min(rectMaxX + reach, int(push.a.z));
        const int y1 = std::min(rectMaxY + reach, int(push.a.w));
        auto barrier = [&](VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                           VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
            VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
            mb.srcStageMask = ss;
            mb.srcAccessMask = sa;
            mb.dstStageMask = ds;
            mb.dstAccessMask = da;
            VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            di.memoryBarrierCount = 1;
            di.pMemoryBarriers = &mb;
            vkCmdPipelineBarrier2(cmd, &di);
        };
        // (after the fur and foliage cards: raster and compute, storage and colour writes)
        barrier(VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageCopy cp {};
        cp.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        cp.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        // (all the shader can read, not only what it writes: it looks up to 48 px about
        // and works in blocks of 8. Past the copy lie older frames, and they showed as a
        // dark frame round her as she moved)
        const int reads = 64;
        const int cx0 = std::max(x0 - reads, 0), cy0 = std::max(y0 - reads, 0);
        const int cx1 = std::min(x0 + ((x1 - x0 + 7) / 8) * 8 + reads, int(push.a.z));
        const int cy1 = std::min(y0 + ((y1 - y0 + 7) / 8) * 8 + reads, int(push.a.w));
        cp.srcOffset = cp.dstOffset = { cx0, cy0, 0 };
        cp.extent = { uint32_t(cx1 - cx0), uint32_t(cy1 - cy0), 1 };
        vkCmdCopyImage(cmd, m_hdrImage, VK_IMAGE_LAYOUT_GENERAL, m_meshScene.img,
                       VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
        barrier(VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_hairEdgePipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_set,
                                0, nullptr);
        // two runs from the copy: one notes which blocks hold hair, the other draws
        RaymarchPush hp = push;
        hp.b.x = float(x0);
        hp.b.y = float(y0);
        hp.b.z = float(m_hairEdgeWorld);
        for (int run = 0; run < 2; ++run) {
            if (run > 0)
                barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            hp.b.w = run == 0 ? 1.f : 0.f;
            vkCmdPushConstants(cmd, m_layout, kSharedPushStages, 0, sizeof(hp), &hp);
            vkCmdDispatch(cmd, uint32_t(x1 - x0 + 7) / 8, uint32_t(y1 - y0 + 7) / 8, 1);
        }
    }
    // what follows (post) reads the picture
    VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}

void MicroSvoPass::destroy()
{
    if (!m_ctx)
        return;
    VkDevice dev = m_ctx->device();
    destroySsbo(m_grid);
    destroySsbo(m_childBase);
    destroySsbo(m_payload);
    destroySsbo(m_handles);
    destroySsbo(m_bricks);
    destroySsbo(m_chunkInfo);
    destroySsbo(m_field);
    destroySsbo(m_meshVertsBuf);
    destroySsbo(m_hairTiles);
    destroySsbo(m_meshIndexBuf);
    destroySsbo(m_glbVertsBuf);
    destroySsbo(m_glbIndexBuf);
    m_glbWorlds.clear();
    clearGlbTextures();
    if (m_ctx) {
        destroyImage3D(*m_ctx, m_glbDummyAlbedo);
        destroyImage3D(*m_ctx, m_glbDummyNormal);
        destroyImage3D(*m_ctx, m_glbDummyOrm);
        destroyImage3D(*m_ctx, m_glbRefDummy);
    }
    if (m_glbSampler)
        vkDestroySampler(dev, m_glbSampler, nullptr);
    if (m_glbTexPool)
        vkDestroyDescriptorPool(dev, m_glbTexPool, nullptr);
    if (m_glbRefPool)
        vkDestroyDescriptorPool(dev, m_glbRefPool, nullptr);
    if (m_glbLayout)
        vkDestroyPipelineLayout(dev, m_glbLayout, nullptr);
    if (m_glbTexLayout)
        vkDestroyDescriptorSetLayout(dev, m_glbTexLayout, nullptr);
    if (m_glbRefLayout)
        vkDestroyDescriptorSetLayout(dev, m_glbRefLayout, nullptr);
    if (m_irrSampler)
        vkDestroySampler(dev, m_irrSampler, nullptr);
    if (m_pipeline)
        vkDestroyPipeline(dev, m_pipeline, nullptr);
    if (m_meshPipeline)
        vkDestroyPipeline(dev, m_meshPipeline, nullptr);
    if (m_meshDepthPipeline)
        vkDestroyPipeline(dev, m_meshDepthPipeline, nullptr);
    if (m_glbPipeline)
        vkDestroyPipeline(dev, m_glbPipeline, nullptr);
    if (m_glbDepthPipeline)
        vkDestroyPipeline(dev, m_glbDepthPipeline, nullptr);
    if (m_glbFlamePipeline)
        vkDestroyPipeline(dev, m_glbFlamePipeline, nullptr);
    if (m_glbHairPipeline)
        vkDestroyPipeline(dev, m_glbHairPipeline, nullptr);
    if (m_glbHairShadedPipeline)
        vkDestroyPipeline(dev, m_glbHairShadedPipeline, nullptr);
    if (m_glbShadowPipeline)
        vkDestroyPipeline(dev, m_glbShadowPipeline, nullptr);
    if (m_hairEdgePipeline)
        vkDestroyPipeline(dev, m_hairEdgePipeline, nullptr);
    destroyImage3D(*m_ctx, m_ownShadow);
    destroySunMap();
    for (int s = 0; s < kMeshSlots; ++s) {
        destroyImage3D(*m_ctx, m_meshDepth[s]);
        m_meshDepthExtent[s] = { 0, 0 };
    }
    destroyImage3D(*m_ctx, m_meshScene);
    destroyImage3D(*m_ctx, m_mirrorPicture);
    m_mirrors.clear();
    m_meshSceneExtent = { 0, 0 };
    m_gposImage = VK_NULL_HANDLE;
    m_hdrImage = VK_NULL_HANDLE;
    m_meshWorlds.clear();
    m_meshWorldCount = 0;
    m_meshPipeline = VK_NULL_HANDLE;
    m_meshDepthPipeline = VK_NULL_HANDLE;
    m_glbPipeline = VK_NULL_HANDLE;
    m_glbDepthPipeline = VK_NULL_HANDLE;
    m_glbFlamePipeline = VK_NULL_HANDLE;
    m_glbHairPipeline = m_glbHairShadedPipeline = VK_NULL_HANDLE;
    m_glbShadowPipeline = VK_NULL_HANDLE;
    m_hairEdgePipeline = VK_NULL_HANDLE;
    m_glbSampler = VK_NULL_HANDLE;
    m_glbTexPool = VK_NULL_HANDLE;
    m_glbLayout = VK_NULL_HANDLE;
    m_glbTexLayout = VK_NULL_HANDLE;
    m_glbDummySet = VK_NULL_HANDLE;
    m_glbRefLayout = VK_NULL_HANDLE;
    m_glbRefPool = VK_NULL_HANDLE;
    m_glbRefSet = VK_NULL_HANDLE;
    m_glbRefView = VK_NULL_HANDLE;
    if (m_layout)
        vkDestroyPipelineLayout(dev, m_layout, nullptr);
    if (m_setLayout)
        vkDestroyDescriptorSetLayout(dev, m_setLayout, nullptr);
    if (m_pool)
        vkDestroyDescriptorPool(dev, m_pool, nullptr);
    m_worldTable.destroy(*m_ctx);
    if (m_worldsBefore.buf)
        destroyBuffer(*m_ctx, m_worldsBefore);
    destroyImage3D(*m_ctx, m_motion);
    m_faceTable.destroy(*m_ctx);
    m_hairTable.destroy(*m_ctx);
    destroySsbo(m_hairLinks);
    destroyBuffer(*m_ctx, m_lightsBuf);
    m_lightsBoundSet = VK_NULL_HANDLE;
    m_pipeline = VK_NULL_HANDLE;
    m_layout = VK_NULL_HANDLE;
    m_setLayout = VK_NULL_HANDLE;
    m_pool = VK_NULL_HANDLE;
    m_set = VK_NULL_HANDLE;
    m_irrSampler = VK_NULL_HANDLE;
    m_worldCount = 0;
}

} // namespace vf