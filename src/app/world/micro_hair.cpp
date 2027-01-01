// Her dry hair moved by simulated guide strands (voxel/hair_sim.hpp). On unless
// the player switches "Moving hair" off (VF_HAIR_SIM=0/1 overrides); off, the
// hair is moved by the shader's own rules (micro_behaviours.cpp, glb_mesh.vert).
// The guides' groomed places ride her pose; the card is given only how far the
// simulation has left them, so standing still she looks as she was made.
#include "app/app.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>

namespace vf {
namespace app {

namespace {

constexpr int kGuides = 96;

bool wanted(bool setting)
{
    static const char* const e = std::getenv("VF_HAIR_SIM");
    return e && *e ? *e != '0' : setting;
}

} // namespace

bool App::hairStrandsBind(size_t world, int look, const std::vector<vf::voxel::GlbGpuVertex>& verts,
                          const std::vector<uint32_t>& indices)
{
    const auto start = std::chrono::steady_clock::now();
    vf::voxel::HairBinding bind = vf::voxel::bindHair(verts, indices, kGuides);
    if (!bind.guides())
        return false;
    m_strands = {};
    m_strands.world = int(world);
    m_strands.look = look;
    for (uint32_t v : bind.source) {
        m_strands.bone.push_back(verts[v].bone);
        m_strands.weight.push_back(verts[v].weight);
    }
    m_strands.bind = std::move(bind);
    m_microSvoPass.setHairLinks(world, look, m_strands.bind.links, m_strands.bind.guides());
    spdlog::info("hair: {} guides for {} vertices, bound in {:.0f} ms", m_strands.bind.guides(), verts.size(),
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    return true;
}

void App::hairStrandsStep(vf::voxel::MicroBehaviour& b, float dt)
{
    HairStrands& h = m_strands;
    const size_t world = size_t(h.world);
    // (only the dried look has strips; under water she is wet, and floats by
    // the shader's own rule)
    const bool on = wanted(m_game.settings.hairSim) && m_microSvoPass.glbLook(world) == h.look;
    m_microSvoPass.setHairFollowing(on);
    if (!on) {
        h.running = false;
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    auto bone = [&](const char* name) {
        for (size_t k = 0; k < b.rig.bones.size() && k < b.boneRot.size() && k < b.boneXform.size(); ++k)
            if (b.rig.bones[k].name == name)
                return int(k);
        return -1;
    };
    auto posed = [&](int k, const glm::vec3& rest) { // in the world, as bone k holds it
        return b.toWorld(b.boneRot[size_t(k)] * rest + b.boneXform[size_t(k)]);
    };

    h.target.resize(h.bind.rest.size());
    for (size_t i = 0; i < h.bind.rest.size(); ++i) { // (as glb_mesh.vert skins them)
        const glm::vec3& rest = h.bind.rest[i];
        glm::vec3 p(0.f);
        float sum = 0.f;
        for (int k = 0; k < 4; ++k) {
            const float w = float(h.weight[i][size_t(k)]);
            const size_t j = h.bone[i][size_t(k)];
            if (w <= 0.f || j >= b.boneRot.size() || j >= b.boneXform.size())
                continue;
            p += w * (b.boneRot[j] * rest + b.boneXform[j]);
            sum += w;
        }
        h.target[i] = b.toWorld(sum > 0.f ? p / sum : rest);
    }

    vf::voxel::HairForces forces;
    const int head = bone("head");
    const glm::vec3 down(0.f, -1.f, 0.f);
    // the groom hangs under gravity as her head stood when it was made
    const glm::vec3 groomed = head >= 0 ? b.toWorld(b.boneRot[size_t(head)] * down) - b.toWorld(glm::vec3(0.f)) : down;
    forces.gravityChange = vf::voxel::hairPush(glm::normalize(groomed));
    forces.hold = vf::voxel::hairHold(glm::normalize(groomed));
    forces.friction = vf::voxel::hairFriction();
    h.seconds += std::min(dt, 0.1f);
    forces.time = h.seconds;
    if (m_windStrength > 0.f)
        forces.wind = vf::voxel::hairWind(m_windHeadingDeg, m_windStrength, h.seconds);

    // what the hair may not go into: rough capsules on her own bones (the
    // groom itself stays allowed wherever it already lies, hair_sim.cpp)
    vf::voxel::HairBody body;
    auto capsule = [&](const char* from, const char* to, float r) {
        const int a = bone(from), c = bone(to);
        if (a >= 0 && c >= 0)
            body.capsules.push_back({ posed(a, b.rig.bones[size_t(a)].a), posed(c, b.rig.bones[size_t(c)].a), r });
    };
    if (head >= 0) {
        const vf::voxel::MicroBone& q = b.rig.bones[size_t(head)];
        const glm::vec3 middle = posed(head, glm::mix(q.a, q.b, 0.5f));
        body.capsules.push_back({ middle, middle, 0.095f });
        if (sophiaLying())
            body.floor = middle.y - 0.03f; // the pillow, as in micro_behaviours.cpp
    }
    if (sophiaSunning() && m_game.mind.sunAt > 2.f)
        body.floor = m_game.mind.sunFloor;
    capsule("neck", "head", 0.052f);
    capsule("chest", "neck", 0.11f);
    capsule("spine", "chest", 0.12f);
    capsule("upperarm_l", "upperarm_r", 0.065f);
    capsule("upperarm_l", "forearm_l", 0.05f);
    capsule("upperarm_r", "forearm_r", 0.05f);

    if (!h.running)
        h.sim.reset(h.target);
    h.sim.step(h.target, forces, body, dt);

    const size_t n = h.target.size();
    h.before = h.now;
    h.now.resize(n);
    for (size_t i = 0; i < n; ++i)
        h.now[i] = glm::vec4(b.dirToLocal(h.sim.offset(int(i / vf::voxel::kHairPoints), int(i % vf::voxel::kHairPoints))), 0.f);
    if (!h.running || h.before.size() != n)
        h.before = h.now;
    h.running = true;
    m_microSvoPass.setHairOffsets(h.now, h.before);
    // the shader's own rules for her hair give way to the simulation
    m_microSvoPass.setFaceWind(world, glm::vec4(0.f));
    m_microSvoPass.setHairSwing(world, glm::vec4(0.f));

    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    h.ms += ms;
    h.worstMs = std::max(h.worstMs, ms);
    if (++h.steps % 240 == 0) {
        float far = 0.f;
        for (const glm::vec4& o : h.now)
            far = std::max(far, glm::length(glm::vec3(o)));
        spdlog::info("hair: sim {:.3f} ms a frame (worst {:.3f}), farthest point {:.1f} cm off the groom", h.ms / 240.0,
                     h.worstMs, far * 100.f);
        h.ms = h.worstMs = 0.0;
    }
}

} // namespace app
} // namespace vf
