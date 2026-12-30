// What a mirror shows.
//
// A mirror is a glTF part named "mirror_..." (MicroSvoPass::mirrors()). When
// one is in view, the room is drawn a second time before the frame itself, from
// the eye's image behind the glass, into the same HDR / G-buffer images; the
// result is copied away and the glass reads it back (glb_mesh.frag). Every pass
// draws that view as it draws any other: the camera is a proper right-handed
// one, whose picture has left and right swapped, and what stands between it and
// the glass is cut off by the plane it carries (RaymarchPush, cutPlane).
//
// Only the part of the picture the glass covers is filled, and only by the
// surfel renderer: the ray-marched reference shows the glass plain.
#include "app/app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vf {
namespace app {

namespace {
constexpr float kMirrorReach = 9.f; // m; from farther off the glass is plain
constexpr int kMirrorMargin = 26;   // px round it: the ground edge looks aside
// m; what is nearer to the glass than this leaves no image in it: the frame's
// own beads would, as a dotted line of single pixels along the edge
constexpr float kMirrorGap = 0.015f;
} // namespace

void App::recordMirrorView(VkCommandBuffer cmd, const vf::RaymarchPush& push)
{
    const glm::vec3 eye(push.camPos), right(push.camRight), up(push.camUp), fwd(push.camFwd);
    m_microSvoPass.setMirrorFrame(-1, eye);
    static const bool off = std::getenv("VF_NO_MIRROR") != nullptr;
    static const bool tiles = [] {
        const char* t = std::getenv("VF_TILE");
        return t && std::atoi(t) != 0;
    }();
    if (off || tiles || m_renderMode == RenderMode::Svo || m_studio.active)
        return;

    const int W = int(push.a.z), H = int(push.a.w);
    const auto& mirrors = m_microSvoPass.mirrors();
    int best = -1;
    float bestDist = kMirrorReach;
    VkRect2D area {};
    for (size_t i = 0; i < mirrors.size(); ++i) {
        const auto& m = mirrors[i];
        const float dist = glm::length(m.centre - eye);
        if (dist >= bestDist || glm::dot(m.normal, eye - m.centre) < 0.01f)
            continue; // too far, or seen from behind
        // where the glass lies in the picture; all of it, should it reach
        // behind the eye
        float x0 = 1.f, x1 = -1.f, y0 = 1.f, y1 = -1.f;
        bool behind = false, before = false;
        for (const glm::vec3& p : m.rim) {
            const glm::vec3 d = p - eye;
            const float z = glm::dot(d, fwd);
            if (z < 0.05f) {
                behind = true;
                continue;
            }
            before = true;
            const float x = glm::dot(d, right) / (z * push.a.x * push.a.y);
            const float y = -glm::dot(d, up) / (z * push.a.x);
            x0 = std::min(x0, x), x1 = std::max(x1, x);
            y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
        if (!before)
            continue;
        if (behind)
            x0 = y0 = -1.f, x1 = y1 = 1.f;
        const int px0 = std::max(0, int((std::max(x0, -1.f) * 0.5f + 0.5f) * W) - kMirrorMargin);
        const int py0 = std::max(0, int((std::max(y0, -1.f) * 0.5f + 0.5f) * H) - kMirrorMargin);
        const int px1 = std::min(W, int((std::min(x1, 1.f) * 0.5f + 0.5f) * W) + kMirrorMargin);
        const int py1 = std::min(H, int((std::min(y1, 1.f) * 0.5f + 0.5f) * H) + kMirrorMargin);
        if (x1 < -1.f || x0 > 1.f || y1 < -1.f || y0 > 1.f || px1 <= px0 || py1 <= py0)
            continue;
        best = int(i);
        bestDist = dist;
        // (left and right are swapped in the picture that is drawn)
        area = { { W - px1, py0 }, { uint32_t(px1 - px0), uint32_t(py1 - py0) } };
    }
    if (best < 0)
        return;
    m_microSvoPass.setMirrorFrame(best, eye);

    const glm::vec3 n = mirrors[size_t(best)].normal;
    const float d = -glm::dot(n, mirrors[size_t(best)].centre);
    const auto flip = [&](const glm::vec3& v) { return v - 2.f * glm::dot(n, v) * n; };
    vf::RaymarchPush view = push;
    view.camPos = glm::vec4(eye - 2.f * (glm::dot(n, eye) + d) * n, n.x);
    view.camRight = glm::vec4(-flip(right), n.y); // (turned round: a right-handed camera again)
    view.camUp = glm::vec4(flip(up), n.z);
    view.camFwd = glm::vec4(flip(fwd), d - kMirrorGap);

    for (VkImage img : { m_hdr.img, m_gpos.img, m_gnorm.img })
        vf::transitionImage(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    vf::transitionImage(cmd, m_splatPass.depthImage().img,
                        VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT),
                        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    const auto settle = [&] {
        VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        mb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    };
    const uint32_t slot = uint32_t(m_frameIdx % kMaxFramesInFlight);
    m_splatPass.setWindow(area);
    m_microSvoPass.setWindow(area);
    m_furPass.setWindow(area);
    m_splatPass.setSoftRims(0.f);
    m_splatPass.record(cmd, view, { m_offscreen.extent.width, m_offscreen.extent.height },
                       vf::SplatPass::kMirrorSlot + slot);
    settle();
    m_microSvoPass.record(cmd, view, slot);
    settle();
    m_furPass.record(cmd, view);
    settle();
    m_microSvoPass.recordOverCards(cmd, view);
    m_microSvoPass.takeMirrorPicture(cmd, area);
    m_splatPass.setWindow({});
    m_microSvoPass.setWindow({});
    m_furPass.setWindow({});
}

} // namespace app
} // namespace vf
