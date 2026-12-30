// The rings and the froth on the water round whoever moves in it (game/water_rings.hpp):
// Sophia and the player, swimming or wading.
#include "app/app.hpp"

namespace vf {
namespace app {

void App::gameWaterRings(float dt)
{
    GameRuntime& g = m_game;
    g.rings.tick(dt);
    const float level = g.data.player.waterLevel;
    // Someone's rings: from the chest as it parts the water, stronger and with froth from the feet.
    const auto leaves = [&](float& in, const glm::vec3& chest, const glm::vec3& feet, float speed) {
        in -= dt;
        if (in > 0.f || speed < 0.15f || feet.y > level - 0.05f || chest.y < level - 0.6f)
            return;
        const bool swims = chest.y < level + 0.15f;
        in = swims ? 0.34f : 0.42f;
        if (swims) {
            g.rings.add({ chest.x, chest.z }, 0.5f);
            g.rings.add({ feet.x, feet.z }, std::min(1.f, 0.6f + 0.4f * speed));
        } else { // wading: round the legs
            g.rings.add({ feet.x, feet.z }, std::min(0.75f, 0.4f + 0.3f * speed));
        }
    };
    if (m_sophiaMicro >= 0 && size_t(m_sophiaMicro) < m_microBehaviours.size()) {
        const vf::voxel::MicroBehaviour& b = m_microBehaviours[size_t(m_sophiaMicro)];
        const glm::vec3 chest = sophiaBoneWorld(b, "chest");
        const glm::vec3 feet = 0.5f * (sophiaBoneWorld(b, "foot_l") + sophiaBoneWorld(b, "foot_r"));
        if (g.ringAt != glm::vec3(0.f) && dt > 1e-4f)
            leaves(g.ringIn[0], chest, feet, glm::distance(glm::vec2(chest.x, chest.z), glm::vec2(g.ringAt.x, g.ringAt.z)) / dt);
        g.ringAt = chest;
    }
    if (g.player.inWater) {
        const glm::vec3 eyes = g.player.pos + glm::vec3(0.f, g.data.player.eye, 0.f);
        const glm::vec2 v(g.player.vel.x, g.player.vel.z);
        const float speed = glm::length(v);
        const glm::vec3 way = speed > 0.1f ? glm::vec3(v.x, 0.f, v.y) / speed : glm::vec3(0.f);
        const bool swims = g.player.pos.y < level - 1.f; // (stretched out behind his head, not standing)
        leaves(g.ringIn[1], eyes - glm::vec3(0.f, 0.35f, 0.f) + way * 0.3f, swims ? glm::vec3(eyes.x, level - 0.3f, eyes.z) - way * 1.1f : g.player.pos, speed);
    }
}

} // namespace app
} // namespace vf
