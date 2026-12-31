#pragma once
// glb_mesh.hpp - a binary glTF model drawn AS ITS MESH: no voxels.
//
// A micro layer whose `file` ends in ".glb" is such an object. The file brings
// its own surface (positions, normals, material colours), its own skinning
// weights and its own joints; the game's gait poses those joints.
//
// Read: triangles, NORMAL, TEXCOORD_0, COLOR_0, the material's base colour
// and roughness factors, its base-colour and normal textures (decoded to
// RGBA8), the skin. NOT read: morph targets, metallic-roughness maps, and
// the file's animations (the gait walks the skeleton instead).
#ifndef VOXELFORGE_GLB_MESH_HPP
#define VOXELFORGE_GLB_MESH_HPP

#include "voxel/micro_rig.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vf::voxel {

struct GlbJoint {
    std::string name;
    int parent = -1;     // index into GlbModel::joints
    glm::vec3 pos { 0.f }; // where it sits in the rest pose
};

// One decoded texture image (RGBA8, rows top-first as stb returns them).
// Albedo textures hold sRGB bytes; normal textures hold linear tangent-space
// values. Shared between the model and the pass upload, so a reload does not
// copy 16 MB.
struct GlbTexture {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

struct GlbModel {
    struct Vertex {
        glm::vec3 pos { 0.f };
        glm::vec3 nrm { 0.f, 1.f, 0.f };
        glm::vec3 color { 1.f }; // LINEAR albedo (material factor x COLOR_0)
        float rough = 1.f;
        uint16_t material = 0;   // into `materials`
        std::array<uint16_t, 4> joint {};
        std::array<float, 4> weight {}; // all zero = not skinned
        float ao = 1.f; // how open the surface is here (makeGlbActor)
        glm::vec2 uv { 0.f }; // TEXCOORD_0, for the material textures
        glm::vec4 tangent { 0.f, 0.f, 0.f, 1.f }; // xyz + handedness sign (0 length = none)
        float jaw = 0.f; // the file's _JAW attribute: share of the jaw swing
        float skin = 0.f; // _SKIN: how much of the vertex is skin (shaded as skin)
        float eye = 0.f;  // _EYE: 1 on an eyeball, which turns as a whole
        float hair = 0.f; // _HAIR: above 0 on a grown strand (a flat ribbon), how open it lies
        bool shell = false; // a hair shell (its part's name has "hair"): its edge frays (fringe pass)
        glm::vec3 smile { 0.f }; // _SMX/_SMY/_SMZ: where it moves at a full smile, her lips together (m)
        float part = 0.f;        // _HAIR below 0: how far up (+) or down (-) it goes as they part (m)
        uint8_t covered = 0;     // bit k: the k-th outfit lies in its place (glbCover)
        float lip = 0.f;         // _SMW: shade of the skin at a full smile (folds - / cheeks +), a log
    };
    std::vector<Vertex> verts;
    std::vector<uint32_t> indices; // triangles, counter-clockwise from outside
    std::vector<GlbJoint> joints;
    std::vector<std::string> materials;
    bool jawPainted = false; // some primitive carries _JAW (a cut, openable mouth)
    bool hasEyeballs = false; // some primitive carries _EYE (lids cut, eyes of their own)
    // Decoded textures, deduplicated by source image; materialAlbedo[i] /
    // materialNormal[i] / materialOrm[i] index them (or -1). Parallel to
    // `materials`. ORM is the standard glTF metallic-roughness texture: its G
    // channel carries roughness (the mesh shader reads it for skin).
    std::vector<std::shared_ptr<const GlbTexture>> textures;
    std::vector<int> materialAlbedo;
    std::vector<int> materialNormal;
    std::vector<int> materialOrm;
    // Further colour textures of the same surface (KHR_materials_variants), for
    // other clothes or another condition: name and index into `textures`, -1
    // when the file brings none for it. Empty = the model has one texture.
    struct Variant {
        std::string name;
        int albedo = -1;
    };
    std::vector<Variant> variants;
    // The file's mesh nodes by name, each with its own run of `verts`.
    struct Part {
        std::string name;
        uint32_t firstVert = 0, vertCount = 0;
    };
    std::vector<Part> parts;
    // An OUTFIT's file: the points (a mesh of single points in a node named
    // "covered") of the figure it is worn by whose surface it takes the place of.
    std::vector<glm::vec3> covered;
    std::vector<std::string> warnings;
    glm::vec3 lo { 0.f }, hi { 0.f };
};

bool loadGlb(const std::string& path, GlbModel& out, std::string& err);

// The size of a file's box from its header alone (its nodes unmoved): quick.
bool glbSize(const std::string& path, glm::vec3& size);

// The model without one of its parts; joints and (shared) textures stay. False
// when it has no such part, or nothing would be left.
bool glbWithoutPart(const GlbModel& model, const std::string& part, GlbModel& out);

// One model per look ("partA+partB": the parts that show in it): the file's
// model without the parts named by the other looks only.
bool glbLooks(const GlbModel& model, const std::vector<std::string>& looks,
              std::vector<GlbModel>& out, std::string& err);

// Marks the vertices of `model` that lie on `points` (both as their files have
// them) as covered by outfit `bit` (0..7); how many there are.
size_t glbCover(GlbModel& model, const std::vector<glm::vec3>& points, int bit);

// The model's triangles without those that touch a vertex outfit `bit` covers.
std::vector<uint32_t> glbUncovered(const GlbModel& model, const std::vector<uint32_t>& indices, int bit);

// The cells of a lattice (its corner at the model's origin) whose middle lies within a
// cell of one of the model's triangles: what stops a body in a model one can get into.
std::vector<glm::ivec3> glbShell(const GlbModel& model, float cell);

// A vertex this closed in is inside another part of the model.
constexpr float kGlbBuriedAo = 0.12f;

// The vertex as the mesh pass reads it (40 B).
struct GlbGpuVertex {
    glm::vec3 pos;                 // rest, world placement (the rig's frame)
    std::array<int8_t, 4> normal {};  // snorm; w = ambient occlusion
    uint32_t color = 0;            // rgb = sqrt(linear albedo), a = roughness
    std::array<uint8_t, 4> bone {};   // rig bones
    std::array<uint8_t, 4> weight {}; // unorm; all zero = rigid
    glm::vec2 uv {};               // TEXCOORD_0, into the material textures
    std::array<int8_t, 4> tangent {}; // snorm xyz + handedness sign in w (zero = none)
    std::array<uint8_t, 4> face {};   // x = jaw weight (_JAW), y = skin (_SKIN), z = eyeball (_EYE), w = hair, or below 50 the parting lips
    std::array<int8_t, 4> smile {};   // the offset at a full smile, snorm * kGlbSmileReach
};
static_assert(sizeof(GlbGpuVertex) == 48);
constexpr float kGlbSmileReach = 0.016f; // m; glb_mesh.vert's kSmileReach
constexpr float kGlbPartReach = 0.007f;  // m; glb_mesh.vert's kPartReach

// The first material texture of the model (one texture pair per drawn world
// is all the GLB pass binds; a model with several textured materials draws
// its first); nullptr when the model carries none.
std::shared_ptr<const GlbTexture> glbAlbedoTexture(const GlbModel& model);
std::shared_ptr<const GlbTexture> glbNormalTexture(const GlbModel& model);
std::shared_ptr<const GlbTexture> glbOrmTexture(const GlbModel& model);

// The model's variant of that name, or -1.
int glbVariantIndex(const GlbModel& model, const std::string& name);

// Where the picture of a figure's closed eyes lies in its texture (_EYE 0.5), left and right
// eye: u = x + y * l, v = z + w * h, with l (towards the right eye) and h (up) from the eye's
// joint in mm of a head whose eyes are 67 mm apart. Zero without one.
std::array<glm::vec4, 2> glbLidPicture(const GlbModel& model);

// A model ready to stand in the world.
struct GlbActor {
    // Turned to face +Z, scaled, its min corner at the origin.
    GlbModel model;
    MicroRig rig;                 // empty for a model without joints
    std::vector<int> boneOfJoint; // per model joint, the rig bone it moves with
    glm::vec3 origin { 0.f };     // the file's point that became the origin
    // The quarter turn that took the raw file coordinates to the turned frame
    // (file -> turned, before the origin shift and the scale). With `origin`
    // and the load scale it inverts the load transform, so a reference
    // projection authored in the file's own frame (fit.json) can be evaluated
    // on the REST vertices (studio_reference.cpp).
    glm::mat3 fileTurn { 1.f };
};

// Ambient occlusion per vertex (Vertex::ao) from the model's own triangles. It
// takes seconds for a dense model and never changes with the same one: kept in
// `dir` and read from there the next time. Empty `dir`: baked every time.
void bakeOcclusionCached(GlbModel& m, const std::string& dir);

// Read the joints as an animal's skeleton BY WHERE THEY ARE, not by what they
// are called: chains that reach the ground are legs, the longest other chain
// off the root is neck and head (and says which way is forward), the one
// behind is the tail. Joints beyond that move with the bone they hang off.
// `origin`: put down by this point of the file instead of its own min corner
// (a second look of the same figure, which must lie on the first).
bool makeGlbActor(GlbModel model, float scale, GlbActor& out, std::string& err,
                  const glm::vec3* origin = nullptr);

// Clothes on `wearer` (made at the same `scale`): put down and turned as that
// figure is and moved by ITS bones, which cannot be read off a file without her
// head and hands. Joints are matched by name; she may have more. False when the
// file has one that she has not, or one that hangs elsewhere.
bool makeGlbClothes(GlbModel model, float scale, const GlbActor& wearer, GlbActor& out);

// The actor's vertices at `offset` (the layer's min corner in the world).
// `weathered` (0..1, default 0 = byte-identical to the unweathered call)
// applies the shipwreck treatment per vertex (see weatherGlbVertex): wet
// darkening + gloss everywhere, a matte dirt band low on upward faces.
std::vector<GlbGpuVertex> glbGpuVertices(const GlbActor& actor, glm::vec3 offset,
                                         float weathered = 0.f);
// One vertex's share of the weathering: wet factor/roughness plus the
// ground-graded grime, from the model-frame height (min corner = 0) and the
// rest normal. Pure (no I/O), so the unit test pins the curve directly.
void weatherGlbVertex(glm::vec3& colorFactor, float& rough, float y, glm::vec3 n,
                      float weathered);

} // namespace vf::voxel

#endif
