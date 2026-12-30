// What the meshes keep of the light this frame: the sun map is drawn (all of them,
// render/micro_sun_map.cpp), and the player's legs, feet and trunk are handed over
// as five capsules, out of which common_base.glsl (figureShade) works what he keeps
// of the sky's light - and his sun shadow too, when there is no sun map.
#include "app/app.hpp"

#include <algorithm>
#include <cstdlib>

namespace vf {
namespace app {

void App::placeFigureShade(VkCommandBuffer cmd, const vf::RaymarchPush& push)
{
    vf::voxel::LightUBO::Figure f;
    m_microSvoPass.beginFrame();
    const bool world = !m_studio.active && m_renderMode != RenderMode::Svo;
    if (world)
        m_microSvoPass.recordSunMap(cmd, push, uint32_t(m_frameIdx % kMaxFramesInFlight), f.sunMap);
    static const bool off = std::getenv("VF_NO_FIGURE_SHADE") != nullptr;
    size_t body = 0;
    while (body < m_microOccluders.size() &&
           m_microOccluders[body].layerFile != "../../assets/models/player_body.glb")
        ++body;
    if (!off && world && m_game.active && body < m_microBehaviours.size()) {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[body];
        const size_t bones = b.rig.bones.size();
        const auto at = [&](const char* name, bool end, glm::vec3& p) {
            for (size_t k = 0; k < bones; ++k)
                if (b.rig.bones[k].name == name) {
                    const vf::voxel::MicroBone& bone = b.rig.bones[k];
                    p = b.toWorld(b.boneRot[k] * (end ? bone.b : bone.a) + b.boneXform[k]);
                    return true;
                }
            return false;
        };
        glm::vec3 hip[2], ankle[2], toe[2], low, top;
        if (b.boneRot.size() == bones && b.boneXform.size() == bones &&
            at("thigh_l", false, hip[0]) && at("thigh_r", false, hip[1]) &&
            at("foot_l", false, ankle[0]) && at("foot_r", false, ankle[1]) &&
            at("foot_l", true, toe[0]) && at("foot_r", true, toe[1]) &&
            at("hips", false, low) && at("head", true, top)) {
            // radius for the sun, and the wider one that dims the sky's light:
            // that is what grounds the feet in the shade and indoors
            const auto shape = [&](int i, glm::vec3 a, glm::vec3 c, float sun, float sky) {
                f.a[i] = glm::vec4(a, sun);
                f.b[i] = glm::vec4(c, sky);
            };
            shape(0, low, top, 0.16f, 0.30f);
            for (int s = 0; s < 2; ++s) {
                shape(1 + s, hip[s], ankle[s], 0.075f, 0.11f);
                // the shoe, from the heel behind the ankle, flat on its sole
                glm::vec3 heel = ankle[s] - 0.35f * (toe[s] - ankle[s]);
                heel.y = toe[s].y;
                shape(3 + s, heel, toe[s], 0.055f, 0.13f);
            }
            const glm::vec3 mid = 0.5f * (top + 0.5f * (ankle[0] + ankle[1]));
            float r = 0.f;
            for (const glm::vec3& p : { top, toe[0], toe[1], hip[0], hip[1] })
                r = std::max(r, glm::length(p - mid));
            f.bound = glm::vec4(mid, r + 0.35f);
        }
    }
    if (world && m_game.active) {
        static_assert(vf::voxel::LightUBO::Figure::kRings == vf::game::WaterRings::kMost);
        f.ringBound = glm::vec4(m_game.rings.bound(), 0.f);
        std::copy(m_game.rings.ring.begin(), m_game.rings.ring.end(), f.ring);
    }
    // Written by the GPU, in this frame's own turn: the frames before it still
    // read the place of the map they drew.
    const auto barrier = [&](VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                             VkAccessFlags2 da) {
        VkMemoryBarrier2 mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr, ss, sa, ds, da };
        VkDependencyInfo di { VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        di.memoryBarrierCount = 1;
        di.pMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cmd, &di);
    };
    constexpr VkPipelineStageFlags2 readers =
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier(readers, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (VkBuffer lights : { m_splatPass.lightsBuffer(), m_microSvoPass.lightsBuffer(), m_furPass.lightsBuffer() })
        if (lights)
            vkCmdUpdateBuffer(cmd, lights, offsetof(vf::voxel::LightUBO, figure), sizeof(f), &f);
    barrier(VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, readers,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

} // namespace app
} // namespace vf
