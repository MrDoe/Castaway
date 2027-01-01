// One half of the frame-recording pair. The two paths are siblings, not halves
// of one function: the headless path renders to m_offscreen and reads back with
// no window interaction, the interactive path acquires a swapchain image and
// presents. Both return kFrameDone to say "frame finished, go round again", or
// a non-negative exit status to end the run; see frame/frame.hpp.
#include "voxel/heightmap.hpp"
#include "app/app.hpp"

#include "app/frame/frame.hpp"
#include "app/rhi/present_probe.hpp"
#include "app/ui/gizmo_math.hpp"
#include "app/ui/ui_primitives.hpp"

#include <chrono>
#include <thread>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <spdlog/spdlog.h>

namespace vf {
namespace app {

int App::frameRenderFlags() const
{
    constexpr float kSea = -0.9f; // kWaterLevel in the shaders
    // 131072: a world with a sea. All that lies below its level is in it (seaAt in the shaders), also
    // a cave under the land, and past the edge it goes on, so nothing is to fade there.
    const bool inSea = m_camera.pos.y < kSea &&
                       (m_sea.loaded() || vf::voxel::sharedHeightmap().sample(m_camera.pos.x, m_camera.pos.z) < kSea);
    // 262144: in a cave, the ground well over the eye all round. No grass and no leaves are drawn then: they
    // stand on the land over it, and showed where a look slipped between two stones.
    const auto over = [&](float dx, float dz) {
        return vf::voxel::sharedHeightmap().sample(m_camera.pos.x + dx, m_camera.pos.z + dz) > m_camera.pos.y + 1.2f;
    };
    const bool inCave = m_sea.loaded() && over(0.7f, 0.0f) && over(-0.7f, 0.0f) && over(0.0f, 0.7f) && over(0.0f, -0.7f);
    return m_renderFlags | (inSea ? 65536 : 0) | (m_sea.loaded() ? 131072 : 0) | (inCave ? 262144 : 0);
}

bool App::presentInteractiveFrame(FrameSync& fr, VkSemaphore acquired, uint32_t imgIdx)
{
    if (m_screenshotPending)
        recordScreenshotCopy(fr.cmd, m_swapchain.image(imgIdx));

    vf::transitionImage(fr.cmd, m_swapchain.image(imgIdx), VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    vkEndCommandBuffer(fr.cmd);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &acquired;
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &fr.cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &m_presentSems[imgIdx];
    waitPreviousSubmit();
    if (vkQueueSubmit(m_ctx.graphicsQueue(), 1, &si, fr.inFlight) != VK_SUCCESS) {
        spdlog::critical("vkQueueSubmit failed");
        return false;
    }
    m_lastSubmitSlot = int32_t(m_frameIdx % kMaxFramesInFlight);

    if (getenv("VF_TRACE")) fprintf(stderr, "[f%llu] submitted\n", (unsigned long long)m_frameIdx);
    if (m_screenshotPending)
        saveScreenshot();
    VkPresentInfoKHR pi { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &m_presentSems[imgIdx];
    pi.swapchainCount = 1;
    pi.pSwapchains = m_swapchain.handlePtr();
    pi.pImageIndices = &imgIdx;
    VkResult pres = vkQueuePresentKHR(m_ctx.graphicsQueue(), &pi);
    reportFrameResult(pres, "present", m_frameIdx);
    forceFrameResults(m_frameIdx);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR)
        handleResize();
    return true;
}

// Interactive mode: acquire a swapchain image, record the visible scene, run
// TAA, draw the HUD, submit and present. Dedicated acquire semaphore per
// swapchain image: avoids the NVIDIA/X11 present deadlock seen with per-frame-
// slot reuse. The body stays one function because acquire, the command buffer,
// the TAA history and the present info share a dozen locals that would each
// have to be threaded through a seam.
int App::recordInteractiveFrame(FrameSync& fr, const FrameInputs& fx)
{
    const Args& args = m_args;
    const float tanHalfFov = viewTanHalfFov();
    // Only reached on an interactive frame, but the TAA guard below still reads
    // the flag, so bind it rather than silently dropping the condition.
    const bool headlessRun = fx.headlessRun;
    if (getenv("VF_TRACE")) fprintf(stderr, "[f%llu] pre-acquire\n", (unsigned long long)m_frameIdx);
    uint32_t imgIdx = 0;
    // Acquire semaphores come from their own pool, not from the frame slot:
    // that avoids the NVIDIA/X11 present deadlock seen with per-slot reuse.
    // The pool is walked in order. (Picking by the previous image's index
    // reused a semaphore still in use whenever that index came up again.)
    VkSemaphore acquireSem = !m_acquireSems.empty()
                                 ? m_acquireSems[m_nextAcquire % m_acquireSems.size()]
                                 : fr.imageAvailable;
    VkResult acq = vkAcquireNextImageKHR(m_ctx.device(), m_swapchain.handle(),
                                         UINT64_MAX, acquireSem, VK_NULL_HANDLE,
                                         &imgIdx);
    if (acq == VK_SUCCESS || acq == VK_SUBOPTIMAL_KHR)
        ++m_nextAcquire; // this semaphore now has a wait coming; use the next one
    if (getenv("VF_TRACE")) fprintf(stderr, "[f%llu] acquired %u\n", (unsigned long long)m_frameIdx, imgIdx);
    // a persistent failure here skips the rest of the frame body every
    // iteration, so the app keeps running and keeps consuming input while
    // nothing is ever drawn
    reportFrameResult(acq, "acquire", m_frameIdx);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        handleResize();
            return kFrameDone;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR)
            return kFrameDone;

    vkResetFences(m_ctx.device(), 1, &fr.inFlight);
    vkResetCommandBuffer(fr.cmd, 0);

    VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    vkBeginCommandBuffer(fr.cmd, &bi);
    const uint32_t profBase = uint32_t(m_frameIdx % kMaxFramesInFlight) * kProfMarks;
    if (m_profPool)
        vkCmdResetQueryPool(fr.cmd, m_profPool, profBase, kProfMarks);
    auto profMark = [&](uint32_t mark) {
        if (m_profPool)
            vkCmdWriteTimestamp2(fr.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                 m_profPool, profBase + mark);
    };
    profMark(0);

    if (m_game.active && m_game.screen == GameScreen::Film) {
        recordFilmFrame(fr.cmd, imgIdx);
        for (uint32_t mark = 1; mark < kProfMarks; ++mark)
            profMark(mark); // (or its times would be read without having been written)
        if (!presentInteractiveFrame(fr, acquireSem, imgIdx))
            return 1;
        ++m_frameIdx;
        // nothing here changes more than 24 times a second
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        return kFrameDone;
    }

    glm::vec3 camR = m_camera.right(), camU = m_camera.up(), camF = m_camera.forward();
    // TAA sub-pixel jitter: the Halton (2, 3) sequence of eight points, within
    // half a pixel, as a small TURN of the whole camera. A turn rather than a
    // shift of one vector keeps the basis orthonormal, so the rays, the vertex
    // projections and the reprojection all agree. Headless captures and the
    // studio stay unjittered: reference shots must remain deterministic and
    // byte-reproducible.
    m_taaActive = m_taaEnabled && (!headlessRun || m_taaInTests) && !m_studio.active &&
                  m_taaResolved.img && m_taaHistory[0].img && m_taaHistory[1].img;
    m_taaJitterOn = m_taaActive;
    m_furPass.setWindStep(m_taaActive ? std::clamp(m_animTime - m_prevAnimTime, 0.0f, 0.1f) : 0.0f);
    if (m_taaJitterOn) {
        const auto halton = [](uint32_t i, uint32_t base) {
            float f = 1.0f, r = 0.0f;
            for (; i > 0; i /= base) {
                f /= float(base);
                r += f * float(i % base);
            }
            return r;
        };
        const uint32_t k = uint32_t(m_frameIdx % 8) + 1u;
        const float jx = halton(k, 2) - 0.5f, jy = halton(k, 3) - 0.5f;
        const float aspect = float(m_swapchain.extent().width) / float(m_swapchain.extent().height);
        const float ax = 2.0f * jx / float(m_offscreen.extent.width) * tanHalfFov * aspect;
        const float ay = 2.0f * jy / float(m_offscreen.extent.height) * tanHalfFov;
        const glm::vec3 f = glm::normalize(camF + camR * ax + camU * ay);
        const glm::vec3 r = glm::normalize(camR - f * glm::dot(camR, f));
        m_taaFwd = f;
        m_taaRight = r;
        m_taaUp = glm::normalize(glm::cross(r, f)); // engine convention: up = right x forward
        camF = m_taaFwd;
        camR = m_taaRight;
        camU = m_taaUp;
    }
    vf::RaymarchPush push {};
    push.camPos = glm::vec4(m_camera.pos, 0);
    push.camRight = glm::vec4(camR, 0);
    push.camUp = glm::vec4(camU, 0);
    push.camFwd = glm::vec4(camF, 0);
    push.a = glm::vec4(tanHalfFov,
                       float(m_swapchain.extent().width) / float(m_swapchain.extent().height),
                       float(m_offscreen.extent.width), float(m_offscreen.extent.height));
    push.b = glm::vec4(m_pushB.x, m_pushB.y, m_pushB.z, float(m_frameIdx % 1024));
    push.sunDir = m_sunDir;
    if (m_game.active) // (w: the storm's cloud, common_base.glsl)
        push.sunDir.w = m_game.state.stormLeft(m_game.data.storm);
    // Bit 15 = "TAA card-position write": the fur/grass/leaf composite emits
    // its TAA-only position target only under this bit, so headless and TAA-off
    // frames keep their exact old cost and output.
    push.misc = glm::vec4(float(frameRenderFlags() |
                                 (m_taaActive ? (1 << 15) : 0)),
                          m_animTime, float(m_tonemapLook), m_exposure);
    // buried camera (inside solid): render shells two-sided this frame.
    // The interactive camera is ejected from deep inside the heightfield here;
    // headless --cam placement stays untouched (tests rely on exact cams).
    updateBuriedProbe(!headlessRun);
    placeFigureShade(fr.cmd, push);

    // splat raster or ray-march -> HDR + G-buffer --------------------
    // The STUDIO is its own path: no world backend, no water, no
    // photorealism. It shares one implementation with the headless path
    // (frame/record_studio.cpp), so the window shows exactly what a --shot
    // of the studio renders.
    if (m_studio.active) {
        recordStudioFrame(fr.cmd, push);
        profMark(3); // no photorealism in the studio
        for (uint32_t mark = kProfParts; mark < kProfMarks; ++mark)
            profMark(mark);
    } else {
    // Dgs shares the splat raster's G-buffer + depth + culled draw list; it
    // then re-draws the surfels into the OIT targets and composites over HDR.
    if (m_renderMode != RenderMode::Svo) {

        profMark(12);
        relightShadows(fr.cmd, push);
        profMark(6);
        recordMirrorView(fr.cmd, push);
        profMark(7);
        vf::transitionImage(fr.cmd, m_hdr.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        vf::transitionImage(fr.cmd, m_gpos.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        vf::transitionImage(fr.cmd, m_gnorm.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        vf::transitionImage(fr.cmd, m_splatPass.depthImage().img,
                            VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT |
                                               VK_IMAGE_ASPECT_STENCIL_BIT),
                            VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        m_splatPass.setSoftRims(softRimMode(m_renderMode) &&
                                         vf::dgsEdges().support
                                     ? m_oitEdgeOpacity
                                     : 0.0f);
        m_splatPass.record(fr.cmd, push,
                           { m_offscreen.extent.width, m_offscreen.extent.height },
                           uint32_t(m_frameIdx % kMaxFramesInFlight));
    } else {
    vf::transitionImage(fr.cmd, m_hdr.img, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vf::transitionImage(fr.cmd, m_gpos.img, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vf::transitionImage(fr.cmd, m_gnorm.img, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    profMark(12), profMark(6), profMark(7);
    m_svoPass.record(fr.cmd, push, uint32_t(m_frameIdx % kMaxFramesInFlight));
    }
    profMark(8);
    // --mode 3dgs: accumulate all surfels (no depth rejection) into the OIT
    // targets, then composite into m_hdr with transmittance. The standard
    // record() above already filled the G-buffer + depth, which the FX chain
    // and micro overlay still read.
    if (softRimMode(m_renderMode) && vf::dgsEdges().oit) {
        const VkExtent2D shotExtent { m_offscreen.extent.width, m_offscreen.extent.height };
        auto toAtt = [&](VkImage img) {
            vf::transitionImage(fr.cmd, img, VK_IMAGE_ASPECT_COLOR_BIT,
                                VK_IMAGE_LAYOUT_UNDEFINED,
                                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        };
        toAtt(m_oitAccum.img);
        toAtt(m_oitReveal.img);
        toAtt(m_oitBackdrop.img);
        m_splatPass.recordOit(fr.cmd, push, shotExtent);
        // OIT targets -> GENERAL for the composite's storage-image reads.
        auto toStorage = [&](VkImage img) {
            vf::transitionImage(fr.cmd, img, VK_IMAGE_ASPECT_COLOR_BIT,
                                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                VK_IMAGE_LAYOUT_GENERAL,
                                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        };
        toStorage(m_oitAccum.img);
        toStorage(m_oitReveal.img);
        toStorage(m_oitBackdrop.img);
        // record() wrote m_hdr as a colour attachment. Copy it to m_oitBase so
        // the composite can keep solid interiors pixel-identical to the shipped
        // frame; the copy reads m_hdr and the composite overwrites it.
        VkMemoryBarrier2 hb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        hb.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        hb.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        hb.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        hb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT |
                           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                       VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        VkDependencyInfo hdi { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        hdi.memoryBarrierCount = 1;
        hdi.pMemoryBarriers = &hb;
        vkCmdPipelineBarrier2(fr.cmd, &hdi);
        vf::transitionImage(fr.cmd, m_oitBase.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageCopy ic {};
        ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        ic.extent = { shotExtent.width, shotExtent.height, 1 };
        vkCmdCopyImage(fr.cmd, m_hdr.img, VK_IMAGE_LAYOUT_GENERAL,
                       m_oitBase.img, VK_IMAGE_LAYOUT_GENERAL, 1, &ic);
        VkMemoryBarrier2 cb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        cb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        cb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        cb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        cb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        VkDependencyInfo cdi { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        cdi.memoryBarrierCount = 1;
        cdi.pMemoryBarriers = &cb;
        vkCmdPipelineBarrier2(fr.cmd, &cdi);
        m_oitPass.record(fr.cmd, shotExtent.width, shotExtent.height, m_sunDir.y,
                               m_oitEdgeOpacity,
                               0.5f * float(shotExtent.height) / push.a.x,
                               glm::vec3(push.camPos));
    }
    profMark(1);
    // barrier: HDR/G-buffer written -> read by post pass
    VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    if (m_renderMode == RenderMode::Splats) {
        // forward raster writes attachments; the tile path (VF_TILE)
        // writes HDR/G-buffer from compute instead - cover both
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                          VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                           VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    } else {
        mb.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    }
    // The micro pass is no longer compute-only: its raster half (the mesh
    // worlds) writes hdr/gpos/gnorm from the FRAGMENT stage, so the barrier
    // must order those writes against the world's colour-attachment stores
    // too. With COMPUTE alone the mesh fragment could land its store while the
    // world pass's store was still in flight - a write-after-write hazard on
    // the very pixels the mesh covers, which read as run-to-run flicker on the
    // object's outline.
    mb.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    mb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                       VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(fr.cmd, &di);
    // ---- micro-voxel overlay (SEPARATE SVO worlds) --------------------
    // Composites high-detail objects that live on their own fine lattice (a 30
    // cm vase at 5 mm) into the G-buffer the main backend just resolved. It
    // reads gpos as its depth reference - sky writes zero and the water pass
    // writes the plane - so a micro object standing in the shallows wins
    // against the lake plane in front of it and one sunk on the bed loses to
    // it, with no depth attachment and no change to either pass. Runs for both
    // render modes, after the barrier above has made the images readable.
    if (m_taaActive)
        m_microSvoPass.clearMotion(fr.cmd);
    recordSea(fr.cmd, push);
    profMark(9);
    if (!m_microSvoPass.empty()) {
        m_microSvoPass.record(fr.cmd, push, uint32_t(m_frameIdx % kMaxFramesInFlight));
        // Src must include FRAGMENT: the mesh worlds' raster fragments write
        // the G-buffer, and the next stage (the fur draw, then post) reads it.
        VkMemoryBarrier2 mb2 { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb2.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        mb2.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mb2.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        mb2.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        VkDependencyInfo di2 { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        di2.memoryBarrierCount = 1;
        di2.pMemoryBarriers = &mb2;
        vkCmdPipelineBarrier2(fr.cmd, &di2);
    }
    profMark(10);
    // The FUR cards: the translucent hair-card layer over the micro
    // objects. It reads the G-buffer the micro overlay just wrote (the
    // depth reference) and composites into the same HDR image, so it
    // runs after the overlay and before the post pass. A no-op when
    // no object carries fur - EXCEPT on a TAA frame, where the pass must
    // still run to clear the card-position target (stale positions would
    // reproject into the resolve).
    if (!m_furPass.empty() || m_taaActive) {
        m_furPass.record(fr.cmd, push);
        // The cards are a RASTER draw and the composite is a dispatch, so both
        // stages can have pending stores here.
        VkMemoryBarrier2 mb3 { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb3.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        mb3.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                            VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb3.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mb3.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        VkDependencyInfo di3 { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        di3.memoryBarrierCount = 1;
        di3.pMemoryBarriers = &mb3;
        vkCmdPipelineBarrier2(fr.cmd, &di3);
    }
    // smoke and her hair's edge, over the fur and foliage cards drawn behind them
    if (!m_microSvoPass.empty())
        m_microSvoPass.recordOverCards(fr.cmd, push);
    profMark(11);
    // post pass reads HDR/G-buffer, writes LDR offscreen ---------------
    vf::transitionImage(fr.cmd, m_offscreen.img, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    // See record_headless.cpp: one flag chooses the order, and post.comp's input
    // is uHdr, so the linear path is a reorder rather than a second pipeline.
    feedHaze();
    if (m_linearFx) {
        // photorealism on the linear HDR target, then the tone map
        recordPhotorealism(fr.cmd, push, true);
        profMark(2);
        if (m_autoExposure)
            m_expoPass.record(fr.cmd, uint32_t(push.a.z), uint32_t(push.a.w), push);
        m_postPass.record(fr.cmd, push, uint32_t(m_frameIdx % kMaxFramesInFlight),
                          m_skyHdrGain);
    } else {
        if (m_autoExposure)
            m_expoPass.record(fr.cmd, uint32_t(push.a.z), uint32_t(push.a.w), push);
        m_postPass.record(fr.cmd, push, uint32_t(m_frameIdx % kMaxFramesInFlight),
                          m_skyHdrGain);
        profMark(2);
        // photorealism toggles (G/H/K/L) run here so they affect what you see
        recordPhotorealism(fr.cmd, push);
    }
    profMark(3);
    }

    // ---- TAA resolve (interactive only) --------------------------------
    // The post pass and the LDR photorealism effects have written the final
    // frame into m_offscreen; the resolve reprojects it against last frame's
    // RESOLVED image (history ping-pong) with the previous frame's jittered
    // camera basis, and blends the sub-pixel jittered samples of 8 frames
    // into one antialiased image. Everything after this blits the resolved
    // image instead of the raw post-pass output.
    VkImage blitSrc = m_offscreen.img;
    if (m_taaActive) {
        // post/fx compute wrote offscreen; TAA compute reads it.
        VkMemoryBarrier2 mbT { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mbT.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mbT.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        mbT.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mbT.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        VkDependencyInfo diT { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        diT.memoryBarrierCount = 1;
        diT.pMemoryBarriers = &mbT;
        vkCmdPipelineBarrier2(fr.cmd, &diT);
        const uint32_t hidx = uint32_t(m_taaHistoryIdx);
        const uint32_t widx = 1u - hidx;
        // The slots written now were read by the last frame, the ones read now
        // written by it (a barrier also covers what was submitted earlier).
        for (VkImage img : { m_taaPosHistory[0].img, m_taaPosHistory[1].img, m_taaHistory[0].img,
                             m_taaHistory[1].img })
            vf::transitionImage(fr.cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL,
                                VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        m_taaPass.updateDescriptors({ m_offscreen.view, m_taaHistory[hidx].view, m_taaResolved.view,
                                      m_gpos.view, m_furPass.taaPositionView(),
                                      m_taaPosHistory[hidx].view, m_taaPosHistory[widx].view,
                                      m_taaHistory[widx].view, m_microSvoPass.motionView() });
        vf::PrevCam before = m_prevCam;
        before.right = m_taaPrevRight;
        before.up = m_taaPrevUp;
        before.fwd = m_taaPrevFwd;
        m_taaPass.record(fr.cmd, m_offscreen.extent.width, m_offscreen.extent.height, m_taaBlend,
                         m_taaFirstFrame,
                         { m_camera.pos, m_taaRight, m_taaUp, m_taaFwd, m_camera.right(),
                           m_camera.up(), m_camera.forward(), push.a.x, push.a.y },
                         before);
        m_taaFirstFrame = false;
        // resolved -> TRANSFER_SRC for the swapchain blit (it wrote the history itself)
        vf::transitionImage(fr.cmd, m_taaResolved.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_GENERAL,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                                VK_PIPELINE_STAGE_2_BLIT_BIT,
                            VK_ACCESS_2_TRANSFER_READ_BIT);
        m_taaHistoryIdx = int(widx);
        blitSrc = m_taaResolved.img;
    }

    // offscreen (post-pass LDR) -> TRANSFER_SRC for the swapchain blit below.
    // (In the TAA branch the blit reads the resolved image; offscreen still
    // ends in TRANSFER_SRC because the scene-preview ImGui path expects it.)
    vf::transitionImage(fr.cmd, m_offscreen.img, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkImageLayout taaSrcLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    // Remember this frame's camera for NEXT frame's reprojection: the
    // opt-in motion blur (K) reprojects against m_prevCam, so it must
    // advance every interactive frame.
    advancePrevCam();
    profMark(4);
    // swapchain -> transfer-dst, blit ----------
    vf::transitionImage(fr.cmd, m_swapchain.image(imgIdx), VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_BLIT_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkOffset3D b0 { 0, 0, 0 };
    VkOffset3D b1 { int(m_offscreen.extent.width), int(m_offscreen.extent.height), 1 };
    VkOffset3D s1 { int(m_swapchain.extent().width), int(m_swapchain.extent().height), 1 };
    VkImageBlit blit {};
    blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    blit.srcOffsets[0] = b0;
    blit.srcOffsets[1] = b1;
    blit.dstOffsets[0] = b0;
    blit.dstOffsets[1] = s1;
    vkCmdBlitImage(fr.cmd, blitSrc, taaSrcLayout,
                   m_swapchain.image(imgIdx), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &blit, VK_FILTER_LINEAR);

    // The resolved image is a STORAGE image for the dispatch: after serving as
    // the blit source it must be back in GENERAL, or next frame's resolve
    // reads and writes it in the wrong layout.
    if (m_taaActive)
        vf::transitionImage(fr.cmd, m_taaResolved.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT |
                                VK_PIPELINE_STAGE_2_BLIT_BIT,
                            VK_ACCESS_2_TRANSFER_READ_BIT,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    drawHud();
    drawTimeline();
    ImGui::Render();
    if (getenv("VF_IMGUI_DEBUG") && m_frameIdx == 5) {
        ImDrawData* dd = ImGui::GetDrawData();
        spdlog::warn("imgui dbg: valid={} display=({:.0f},{:.0f}) idxcount={} cmdlists={}",
                     dd ? 1 : 0, dd ? dd->DisplaySize.x : -1.f,
                     dd ? dd->DisplaySize.y : -1.f,
                     dd ? dd->TotalIdxCount : -1, dd ? dd->CmdListsCount : -1);
    }
    ImDrawData* dd = ImGui::GetDrawData();
    if (dd && dd->TotalIdxCount > 0) {
        // swapchain -> color attachment for ImGui (LOAD keeps the blitted world)
        vf::transitionImage(fr.cmd, m_swapchain.image(imgIdx), VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        if (m_scenePreview) {
            // offscreen is TRANSFER_SRC after the blit; make it shader-readable for ImGui
            vf::transitionImage(fr.cmd, m_offscreen.img, VK_IMAGE_ASPECT_COLOR_BIT,
                                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                VK_PIPELINE_STAGE_2_BLIT_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        }
        // With UseDynamicRendering we must open the render pass ourselves and
        // target the swapchain view; LOAD keeps the blitted world underneath.
        VkRenderingAttachmentInfo att { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        att.imageView = m_swapchain.imageViews()[imgIdx];
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri { VK_STRUCTURE_TYPE_RENDERING_INFO };
        VkRect2D area { { 0, 0 }, m_swapchain.extent() };
        ri.renderArea = area;
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &att;
        vkCmdBeginRendering(fr.cmd, &ri);
        ImGui_ImplVulkan_RenderDrawData(dd, fr.cmd);
        vkCmdEndRendering(fr.cmd);
    }

    // VF_HUD_SHOT: blit the composed frame (HUD included) back to offscreen
    if (fx.hudShotFrame && m_frameIdx + 1 >= fx.hudShotFrame) {
        VkImageCopy region {};
        region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.extent = { m_swapchain.extent().width, m_swapchain.extent().height, 1 };
        vf::transitionImage(fr.cmd, m_swapchain.image(imgIdx),
                            VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            VK_ACCESS_2_MEMORY_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_READ_BIT);
        vf::transitionImage(fr.cmd, m_offscreen.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            m_scenePreview ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                           : VK_IMAGE_LAYOUT_GENERAL,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdCopyImage(fr.cmd, m_swapchain.image(imgIdx),
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_offscreen.img,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        vf::transitionImage(fr.cmd, m_swapchain.image(imgIdx),
                            VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_READ_BIT,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        vf::transitionImage(fr.cmd, m_offscreen.img, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    }

    profMark(5);
    if (!presentInteractiveFrame(fr, acquireSem, imgIdx))
        return 1;

    ++m_frameIdx;
    if (fx.hudShotFrame && m_frameIdx >= fx.hudShotFrame) {
        vkQueueWaitIdle(m_ctx.graphicsQueue());
        std::vector<uint8_t> px;
        vf::readbackImage2D(m_ctx, m_offscreen.img, m_swapchain.extent().width,
                            m_swapchain.extent().height, px);
        FILE* fp = fopen(fx.hudShotPath.c_str(), "wb");
        if (fp) {
            fprintf(fp, "P6\n%u %u\n255\n", m_swapchain.extent().width,
                    m_swapchain.extent().height);
            for (size_t i = 0; i < px.size(); i += 4)
                fwrite(&px[i], 3, 1, fp);
            fclose(fp);
            spdlog::info("hud shot written: {}", fx.hudShotPath);
        }
        return 0;
    }
    if (args.smokeFrames > 0 && m_frameIdx % 200 == 0)
        spdlog::info("smoke progress: {} frames, avg {:.2f} ms", m_frameIdx, m_avgMs);

    if (args.selftest && m_frameIdx == 30)
        return runSelftest() ? 0 : 1;
    if (args.smokeFrames > 0 && m_frameIdx >= uint64_t(args.smokeFrames)) {
        spdlog::info("smoke: {} frames, avg {:.2f} ms, min {:.2f}, max {:.2f}",
                     m_frameIdx, m_avgMs, m_minMs, m_maxMs);
            return 0;
    }
    return kFrameDone;
}

} // namespace app
} // namespace vf
