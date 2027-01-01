#pragma once
// Guide strands of her hair. A few locks are simulated and her drawn hair
// follows how far they have moved from where the groom (the file's hairstyle)
// puts them; standing still that is nowhere, so she looks as she was made.
//
// The equation of hair (a strand as a port-Hamiltonian system),
//     change of state = (J - R) grad H + U,   H = motion + bending + gravity
// J: momentum and the spring back to the groomed shape trade energy,
// R: friction takes it, U: wind. Gravity enters only as its CHANGE in her
// head's frame: the groom already shows hair hanging under it. The equation
// says nothing about length or about her body; both are constraints here.
#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace vf::voxel {

struct GlbGpuVertex;

constexpr int kHairPoints = 16; // of one guide, root to tip

// What the hair may not go into. A groomed point that is already inside a
// rough capsule stays allowed that far in: at rest nothing moves.
struct HairBody {
    struct Capsule {
        glm::vec3 a, b;
        float r = 0.f;
    };
    std::vector<Capsule> capsules;
    float floor = -1e9f; // what she lies on (pillow, towel)
};

struct HairForces {
    glm::vec3 gravityChange { 0.f }; // m/s^2: gravity now less gravity as groomed (world)
    glm::vec3 wind { 0.f };          // m/s^2
    float friction = 5.f;            // 1/s, the equation's R
    float hold = 0.f; // 1/s^2: pull back to the styled place (hairHold)
    float time = 0.f;    // s, for the wind's flutter from lock to lock
};

// HairForces::gravityChange for hair whose groom was styled hanging along
// `groomDown` (a unit vector in the world: her head's own down).
glm::vec3 hairPush(const glm::vec3& groomDown);

// HairForces::hold for the same: how strongly the style keeps its place.
float hairHold(const glm::vec3& groomDown);

// HairForces::friction in air.
float hairFriction();

class HairSim {
public:
    // target: the groomed guides as her pose carries them, kHairPoints each
    void reset(const std::vector<glm::vec3>& target);
    void step(const std::vector<glm::vec3>& target, const HairForces& forces, const HairBody& body, float dt);
    // how far this point of that guide is from its groomed place (world)
    glm::vec3 offset(int guide, int point) const;
    // motion and bending energy of all guides, per unit mass (J/kg)
    float energy() const;
    int guides() const { return int(m_x.size()) / kHairPoints; }

private:
    void substep(const std::vector<glm::vec3>& target, const HairForces& forces, const HairBody& body, float h);
    std::vector<glm::vec3> m_x, m_v, m_target;
    float m_bend = 0.f, m_owed = 0.f;
};

// Which guides each vertex of a figure follows. Her dry hair is thin strips
// (glb_mesh.hpp: hair, tangent.w below 0, uv.y 0.85 + 0.05 (row + 0.95 along))
// over a closed layer of hair; the guides are the middles of some of the strips.
struct HairBinding {
    std::vector<glm::vec3> rest;   // guides * kHairPoints, as groomed
    std::vector<uint32_t> source;  // per guide point: the vertex whose bones carry it
    // per vertex: x = three guides (8 bits each) and how far along (8 bits),
    // y = their weights (sum 255; 0: the vertex follows nothing)
    std::vector<glm::uvec2> links;
    int guides() const { return int(rest.size()) / kHairPoints; }
};
HairBinding bindHair(const std::vector<GlbGpuVertex>& verts, const std::vector<uint32_t>& indices, int maxGuides);

// A gusting wind's push on the hair (a scenery's heading and strength).
glm::vec3 hairWind(float headingDeg, float strength, float seconds);
} // namespace vf::voxel
