// sea.cpp - the sea round the voxel square: loading, following the swimmer, drawing.
// The data is voxel/sea_world.hpp, the drawing render/sea_pass.hpp; a scenery without a
// `sea` folder has none and ends at the edge of its voxels, as before.
#include "app/app.hpp"

#include <spdlog/spdlog.h>

namespace vf {
namespace app {

void App::loadSea(const std::string& sceneryDir)
{
    const std::string dir = sceneryDir + "/sea";
    if (dir == m_seaDir)
        return; // (a layer was changed, not the scenery)
    m_seaDir = dir;
    m_seaAt = glm::vec3(1e9f);
    vkDeviceWaitIdle(m_ctx.device());
    if (!m_sea.open(dir) || m_seaPass.setWorld(m_sea, dir))
        return;
    spdlog::error("sea: not shown - the world ends at its edge");
    m_sea.close();
}

void App::followSea(const glm::vec3& at)
{
    if (!m_sea.loaded())
        return;
    // after a leap the floor has to be there before the first step on it
    const bool leap = glm::distance(at, m_seaAt) > 12.f;
    m_seaAt = at;
    m_sea.update(at, leap);
}

void App::recordSea(VkCommandBuffer cmd, const vf::RaymarchPush& push)
{
    const float step = std::clamp(push.misc.y - m_seaTime, 0.f, 0.1f);
    m_seaTime = push.misc.y;
    if (!m_sea.loaded() || m_studio.active)
        return;
    followSea(glm::vec3(push.camPos));
    m_seaPass.record(cmd, push, uint32_t(m_frameIdx % kMaxFramesInFlight), m_microSvoPass.descriptorSet(), m_sea, step);
}

} // namespace app
} // namespace vf
