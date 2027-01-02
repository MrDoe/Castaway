// Coming to him of her own accord, her arms go round him: behind his neck as
// they kiss, round his back as they hug. (His own arms: player_work.cpp.)
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"

#include <algorithm>
#include <glm/glm.hpp>

namespace vf {
namespace app {

void App::sophiaEmbrace(vf::voxel::MicroBehaviour& b)
{
    const GameRuntime& g = m_game;
    const bool kiss = g.stagingKind == vf::game::StageKind::Kiss;
    const float much = std::clamp(1.3f * g.shot.hands, 0.f, 1.f);
    glm::vec3 toHer = g.kissEyes - g.shot.pos; // (his eyes: the shot's camera)
    toHer.y = 0.f;
    if (much <= 0.f || glm::dot(toHer, toHer) < 1e-6f)
        return;
    toHer = glm::normalize(toHer);
    const glm::vec3 up(0.f, 1.f, 0.f), herLeft = glm::normalize(glm::cross(up, -toHer));
    // behind his neck, or behind his shoulder blades
    const glm::vec3 round = g.shot.pos - (kiss ? 0.09f : 0.20f) * toHer - (kiss ? 0.12f : 0.34f) * up;
    for (const bool left : { false, true }) {
        const float side = left ? 1.f : -1.f;
        sophiaHandTo(b, left, round + side * (kiss ? 0.035f : 0.08f) * herLeft,
                     glm::normalize(-side * herLeft - 0.2f * up), toHer, much, { 0.9f, -0.45f, -0.1f });
    }
}

// He reaches for her before she is ready: both hands to his chest, and away.
void App::sophiaPush(vf::voxel::MicroBehaviour& b)
{
    const GameRuntime& g = m_game;
    const vf::voxel::MicroOccluder& o = m_microOccluders[size_t(m_sophiaMicro)];
    const glm::vec3 her = 0.5f * (o.aabbMin + o.aabbMax) + b.renderOffset();
    const glm::vec3 eyes = g.player.eyePos(g.data.player);
    glm::vec3 toHer = her - eyes;
    toHer.y = 0.f;
    const float much = std::clamp(std::sin(3.14159f * (1.f - g.pushT / kPushSeconds)) * 1.5f, 0.f, 1.f);
    if (much <= 0.f || glm::dot(toHer, toHer) < 1e-6f)
        return;
    toHer = glm::normalize(toHer);
    const glm::vec3 up(0.f, 1.f, 0.f), herLeft = glm::normalize(glm::cross(up, -toHer));
    const glm::vec3 chest = eyes + 0.16f * toHer - 0.38f * up;
    for (const bool left : { false, true }) {
        const float side = left ? 1.f : -1.f;
        sophiaHandTo(b, left, chest + side * 0.11f * herLeft, up, -toHer, much, { 0.5f, -0.8f, 0.3f });
    }
}

} // namespace app
} // namespace vf
