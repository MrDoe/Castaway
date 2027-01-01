#pragma once
// GPU overlay for SEPARATE micro-voxel SVO worlds (micro_svo_pass.hpp).
//
// Mirrors SvoPass, but the data it uploads is a set of INDEPENDENT fine-lattice
// SVO worlds (micro_svo.hpp) rather than the main world. Its buffers, its
// descriptor set and its pipeline are all private: nothing here is shared with
// SvoPass, so a micro object can never be mistaken for world geometry, and the
// 0.1 m world's render path is not touched at all.
//
// Its output is not a new target. The pass reads the main backend's own G-buffer
// (hdr / gpos / gnorm) and overwrites a pixel only where a micro surface is
// nearer than what the main backend already resolved there. That makes the
// world/micro boundary fall out of a distance comparison instead of a depth
// attachment, and it is why no edit to the splat or water pass is needed.
#include "voxel/lamp_shadow.hpp"
#include <cstddef>
#include <cstring>
#include <array>
#include "rhi/context.hpp"
#include "rhi/resources.hpp"
#include "render/svo_pass.hpp" // RaymarchPush (same camera push layout)
#include "voxel/micro_svo.hpp"
#include "voxel/glb_mesh.hpp"
#include "voxel/mesh_lod.hpp"
#include "voxel/worldfile.hpp"
#include <cstdint>
#include <vector>

namespace vf {

class MicroSvoPass {
public:
    bool init(const Context& ctx);
    void destroy();

    // Set 0 (lights, pictures of the frame) for a pass that draws beside this one (sea_pass.cpp).
    VkDescriptorSetLayout setLayout() const { return m_setLayout; }
    VkDescriptorSet descriptorSet() const { return m_set; }
    // A colour or data picture with its smaller copies. Blocking.
    static bool uploadTexture(const Context& ctx, const voxel::GlbTexture& tex, bool srgb, Image3D& out);

    // Upload the micro worlds. Worlds are CONCATENATED into the pass's own
    // buffers and described by a per-world table (voxel size, gridN, chunkM and
    // the base of each world's grid/chunkInfo slice). Each world's chunk bases
    // are rebased onto the concatenated arrays here, so the shader indexes them
    // with one flat offset and never needs a second indirection.
    // Blocking (immediate submits), like SvoPass::setWorld.
    bool setMicroWorlds(const std::vector<voxel::MicroWorld>& worlds);

    // Set the LIVE PREVIEW offset of one micro world (a staged Move delta).
    // The field stays where it was baked; the shader offsets the RENDERED
    // position, so a drag is instant and costs no re-bake. `active` clears it.
    void setWorldPreview(size_t worldIndex, glm::vec3 offset, bool active);

    // Set the LIVE PREVIEW rotation of one micro world (a staged trackball
    // rotation about `pivot`). Same contract as the Move offset: the field
    // and the material lookup stay in the baked frame, and the RENDERED
    // position is rotated out of it, so a drag costs no re-bake. A micro
    // object has no world owner id, so the splat pass's rotate preview cannot
    // show it - this is its only live rotation.
    void setWorldRotation(size_t worldIndex, glm::mat3 R, glm::vec3 pivot,
                          bool active);

    // A lamp without power: nothing on this micro world glows.
    void setWorldDark(size_t worldIndex, bool dark);

    // Set the AUTONOMOUS BEHAVIOUR's transform of one micro world: an
    // offset and a rotation about a pivot. Same contract as the Move offset
    // and the Rotate preview - the field stays in the baked frame and the
    // transform is applied when it is sampled, so a walk costs no re-bake.
    // `active` clears it (the object is static again). `light` says how it is
    // lit: 0 = marched per pixel, 1 = from what was baked per vertex (doors),
    // 2 = baked and indoors (the barn's room furniture).
    void setWorldAnimation(size_t worldIndex, glm::vec3 offset, glm::mat3 R,
                           glm::vec3 pivot, bool active, float light = 0.0f);

    // This world waits somewhere until it is needed (a tool nobody holds): where nothing has
    // moved it, it is not drawn. Forgotten with the worlds (setMicroWorlds).
    void setWorldWaits(size_t worldIndex);

    // Rewrite the SKELETON's bone rotations of one micro world. The gait
    // drives them every frame; the segments and the joints stay as they were
    // uploaded.
    void setBoneRotations(size_t worldIndex, const std::vector<glm::mat3>& rot,
                          const std::vector<glm::vec3>& xform);
    // Re-upload a world's bone SEGMENTS and radii. The comment above says the
    // segments "stay as they were uploaded" - true of the gait, but the
    // studio EDITS them (a bone's length and influence radius), and the
    // shader's weight kernel reads both from here. Without this an edit moved
    // the drawn skeleton and the CPU rig while the body kept the old capsule.
    void setBoneSegments(size_t worldIndex, const std::vector<glm::vec3>& a,
                         const std::vector<glm::vec3>& b,
                         const std::vector<float>& radius);

    // Upload the MESH of one micro world: its REST-pose vertices in the
    // object's ANCHORED frame (metres, with the layer's world offset already
    // applied) and the owning bone index + 1 in w (0 = unskinned). One record
    // per triangle corner, 16 B each.
    //
    // Setting a mesh makes its world RASTER-OWNED: the compute tracer stops
    // drawing its rest pose and a raster pass draws the posed mesh instead,
    // with the field demoted to the shading source (material, texture,
    // normal, AO, occlusion). That is what removes the traced path's whole
    // failure class - a hole, a cut or a ghost can only come from geometry the
    // field invented, and here the geometry is the mesh.
    //
    // Call AFTER setMicroWorlds, which resets every world's flags.
    // All meshes at once, as (world index, corners): the shared buffer is built and
    // uploaded one time, not once per mesh.
    void setMeshes(const std::vector<std::pair<size_t, std::vector<glm::vec4>>>& meshes);
    // The studio's reference projection for one world (studio_reference.cpp):
    // three rows of the map from the REST vertex position (aPos) to homogeneous
    // picture pixel coordinates, plus info = (mix, rest-world camera xyz). A
    // mix of 0 disables the projection (the mesh shader leaves the albedo).
    void setReferenceProjection(size_t worldIndex, const glm::vec4 rows[3],
                                const glm::vec4& info);
    // The studio's reference picture, sampled by the mesh projection (set 2).
    // VK_NULL_HANDLE = the 1x1 black dummy.
    void setReferenceTexture(VkImageView view);
    // All mesh corners in one buffer, for the relight pass; the count of
    // uploads tells it when they were rewritten.
    VkBuffer meshVertexBuffer() const { return m_meshVertsBuf.buf; }
    uint32_t meshVertexCount() const { return uint32_t(m_meshVertsBuf.bytes / sizeof(glm::vec4)); }
    uint64_t meshGeneration() const { return m_meshGeneration; }
    // The glTF meshes (voxel/glb_mesh.hpp): worlds made `meshOnly`, drawn with
    // their own vertex buffers in the mesh pass. All at once, at load.
    struct GlbUpload {
        size_t world = 0;
        std::vector<voxel::GlbGpuVertex> verts;
        std::vector<uint32_t> indices;
        // The model's material textures (decoded already; null = untextured,
        // the pass binds its white / flat-normal dummy instead).
        std::shared_ptr<const voxel::GlbTexture> albedo;
        std::shared_ptr<const voxel::GlbTexture> normal;
        std::shared_ptr<const voxel::GlbTexture> orm; // G = roughness, A > 0.5 = present
        // Face deformation anchors in the verts' rest frame (centre + patch
        // radius in w; zero when the model has no such named joint).
        glm::vec4 faceJaw { 0.f }, faceEyeL { 0.f }, faceEyeR { 0.f }, faceHead { 0.f };
        // Where the picture of her closed lids lies in the texture (voxel::glbLidPicture).
        std::array<glm::vec4, 2> faceLids {};
        // Further looks of the same figure (same bones, same textures), drawn
        // instead while setGlbLook says so; the one above is look 0.
        struct Look {
            std::vector<voxel::GlbGpuVertex> verts;
            std::vector<uint32_t> indices;
            uint32_t unseenIndices = 0; // at their end, as below
        };
        // Clothes with a shape of their own, worn while one of the variants in
        // `shows` does, each with its colour texture: their mesh and textures (same
        // bones), and for each look (0 = the figure's own run) the triangles of the
        // figure that are left beside them.
        struct Outfit {
            std::vector<std::pair<int, std::shared_ptr<const voxel::GlbTexture>>> shows;
            std::vector<voxel::GlbGpuVertex> verts;
            std::vector<uint32_t> indices;
            std::shared_ptr<const voxel::GlbTexture> normal, orm;
            std::vector<std::vector<uint32_t>> left;
        };
        std::vector<Outfit> outfits;
        std::vector<Look> looks;
        // Further colour textures of the same surface (GlbModel::variants), and
        // which is drawn to begin with; -1 = `albedo`. A null one is `albedo` too.
        std::vector<std::shared_ptr<const voxel::GlbTexture>> variants;
        int variant = -1;
        // How many of `indices`, at their end, are the hull of a flame: drawn
        // after every solid mesh, over what stands behind it.
        uint32_t flameIndices = 0;
        float flameWide = 0.f; // its half width at the foot
        // Behind those, last of all: what only mirrors show (parts named
        // "unseen_...": the head of the body seen from its own eyes) and a
        // mirror's glass (parts named "mirror_...", one flat piece).
        uint32_t unseenIndices = 0, mirrorIndices = 0;
    };
    // A mirror's glass, in the world: its middle, the way it faces, the points
    // of its rim. MicroSvoPass::mirrors() lists those of the meshes set last.
    struct Mirror {
        glm::vec3 centre { 0.f }, normal { 0.f, 0.f, 1.f };
        std::vector<glm::vec3> rim;
    };
    const std::vector<Mirror>& mirrors() const { return m_mirrors; }
    // Each frame, before any record(): the mirror (index into mirrors()) whose
    // picture is drawn this frame, or -1, and the eye of the main view.
    void setMirrorFrame(int mirror, glm::vec3 eye)
    {
        m_mirrorNow = mirror;
        m_mirrorEye = eye;
        m_ownShadowDrawn = false;
    }
    // The mirror's view is done: the hdr picture's `area` becomes what its glass shows.
    void takeMirrorPicture(VkCommandBuffer cmd, VkRect2D area);
    // The part of the picture record() may draw in; an empty one is all of it.
    void setWindow(VkRect2D window) { m_window = window; }
    void setGlbLook(size_t world, int look);
    // Draw the model with the texture of that variant; -1 = its standard one.
    void setGlbVariant(size_t world, int variant);
    void setGlbMeshes(const std::vector<GlbUpload>& meshes);
    // Vertices `from` up to `to` of a model that is already there, as they are in `verts` now.
    void patchGlbVertices(size_t world, const std::vector<voxel::GlbGpuVertex>& verts, uint32_t from, uint32_t to);
    // Per-frame face params for one GLB world: (jaw angle, gaze yaw, gaze
    // pitch, lid). Consumed by glb_mesh.vert's rest-space deformation.
    void setFaceAnim(size_t world, glm::vec4 anim);
    // How far she smiles (0..1): blends the model's _SMX/_SMY/_SMZ offsets in; and how
    // unhappy she looks (0..1, glb_mesh.vert sorrowFace).
    void setFaceMood(size_t world, float smile, float sorrow);
    // vec4 rows per world in the face table (glb_mesh.vert)
    // (row 8: the own-shadow tile's centre and half size; row 9.x: its tile + 1, 0 = none)
    static constexpr int kFaceRows = 16;
    // Per-frame hair wind for one GLB world: (rest-space displacement
    // vector at strength 1, gate) - consumed by glb_mesh.vert.
    // light from above for one lying down (0: none), in face row 7.y
    void setFaceHemi(size_t world, glm::vec3 hemi);
    void setFaceWind(size_t world, glm::vec4 wind);
    // Lying: her hair hangs from her head (bone `head`) along `down` (its rest frame; the length is
    // how far it does, 0..1), down to the ground `floorAt` m from the head's joint.
    void setFaceHair(size_t world, int head, glm::vec3 down, float floorAt);
    // Bent over: her hair falls from her head (bone `head`) along `down` (its rest frame), 0..1 of the way.
    void setFaceHairHanging(size_t world, int head, glm::vec3 down, float share);
    // Under water: it floats towards `up` (its rest frame), 0..1 of the way.
    void setFaceHairAfloat(size_t world, int head, glm::vec3 up, float share);
    // row 10: her hair's momentum - xyz = tip lag in her rest frame scaled
    // per metre below the crown, w > 0 while active (glb_mesh.vert)
    void setHairSwing(size_t world, glm::vec4 swing);
    // Simulated hair (voxel/hair_sim.hpp): what each vertex of one look of one
    // figure follows (once), and how far the guides have moved from the groom,
    // now and a frame ago, in her model's frame (guides * kHairPoints each).
    void setHairLinks(size_t world, int look, const std::vector<glm::uvec2>& links, int guides);
    void setHairOffsets(const std::vector<glm::vec4>& now, const std::vector<glm::vec4>& before);
    void setHairFollowing(bool on); // off while she shows another look
    int glbLook(size_t world) const;
    static constexpr int kHairGuides = 128; // the most there are room for
    // False when the driver refused the mesh pipelines: every world then stays
    // on the traced field.
    bool meshAvailable() const
    {
        return m_meshPipeline != VK_NULL_HANDLE && m_meshDepthPipeline != VK_NULL_HANDLE;
    }

    bool empty() const { return m_worldCount == 0; }
    size_t worldCount() const { return m_worldCount; }
    size_t gpuBytes() const;

    // Shared-model resources. The textures are the SAME views the other passes
    // already hold, but this pass owns its own descriptors, so binding them
    // here cannot disturb the splat/SVO sets.
    void updateDescriptors(const Image3D& hdrImage, const Image3D& gposImage,
                           const Image3D& gnormImage);
    // The temporal anti-aliasing asks where the meshes were one frame ago
    // (render flag bit 15 has them write it, taa_resolve.comp reads it).
    void setMotionEnabled(bool on, const Image3D& hdr, const Image3D& gpos, const Image3D& gnorm);
    void clearMotion(VkCommandBuffer cmd);
    VkImageView motionView() const { return m_motion.view; }
    void setHeightmapView(VkImageView view) { m_heightView = view; }
    void setObjVolumeView(VkImageView view) { m_objVolView = view; }
    void setTexAtlas(VkImageView view, VkSampler sampler, VkBuffer tableUbo);
    void setIrrVolView(VkImageView view);
    void setLights(const vf::voxel::LightUBO& lights);
    // Once a frame, before anything else of it is recorded.
    void beginFrame() { m_rolled = m_tableFresh = false; }
    // THE SUN MAP (micro_sun_map.cpp): the meshes seen along the sunlight, for
    // the shadows they cast. `maps` gets the centre and half width of its two
    // pictures, or zeros when none was drawn. Before the world is drawn.
    static constexpr uint32_t kSunMaps = 2;
    bool recordSunMap(VkCommandBuffer cmd, const RaymarchPush& push, uint32_t frameSlot,
                      glm::vec4 maps[kSunMaps]);
    VkDescriptorImageInfo sunMapInfo() const
    {
        return { m_sunMapSampler, m_sunMap.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
    }
    // Its copy of the lights (LightUBO): the frame writes its `figure` part anew.
    VkBuffer lightsBuffer() const { return m_lightsBuf.buf; }

    // Record the overlay dispatch. Must run AFTER the main backend has written
    // its G-buffer for this frame: gpos is the depth reference the pass reads.
    // A no-op when no micro world is loaded, so the cost with the feature off is
    // a single branch.
    //
    // `frameSlot` is the frame loop's own in-flight slot (m_frameIdx %
    // kMaxFramesInFlight). The pass takes its per-frame resources — the mesh
    // depth attachment — from that slot, because the slot is the unit the
    // frame loop's fence proves complete, so nothing the pass destroys at the
    // start of a frame can still be read by a frame in flight. Callers pass
    // their real slot; the default keeps a caller that has no slots (or no mesh
    // world) correct rather than silently sharing one.
    void record(VkCommandBuffer cmd, const RaymarchPush& push, uint32_t frameSlot = 0);
    // What the fur, grass and leaves would cover, for what record() drew: smoke, then her
    // hair's edge blurred across and loose strands beside it (hair_edge.comp). Called after
    // those cards and before post; a no-op when record() drew neither.
    void recordOverCards(VkCommandBuffer cmd, const RaymarchPush& push);

private:
    struct Ssbo {
        VkBuffer buf = VK_NULL_HANDLE;
        VmaAllocation alloc = VK_NULL_HANDLE;
        size_t bytes = 0;
    };
    bool uploadSsbo(Ssbo& s, const void* data, size_t bytes,
                    VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    void destroySsbo(Ssbo& s);
    bool uploadGlbTexture(const voxel::GlbTexture& tex, bool srgb, Image3D& out);
    VkDescriptorSet makeGlbTexSet(VkImageView albedo, VkImageView normal, VkImageView orm);
    VkDescriptorSet glbDummyTexSet();
    void writeGlbRefSet();
    void clearGlbTextures();
    void bindMicroBuffers();
    bool ensureMeshDepth(uint32_t slot, uint32_t w, uint32_t h);
    bool ensureMeshScene(uint32_t w, uint32_t h);
    void ensureMotion(uint32_t w, uint32_t h);

    const Context* m_ctx = nullptr;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_pool = VK_NULL_HANDLE;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    // The raster path's pipeline: same layout, same set, depth-only.
    VkPipeline m_meshPipeline = VK_NULL_HANDLE;
    // The raster path's DEPTH PREPASS: the vertex stage alone, so it writes
    // depth and can not write a G-buffer texel. `m_meshPipeline` then tests
    // EQUAL against it, which is what leaves exactly one surviving writer per
    // pixel (see the comment at its creation).
    VkPipeline m_meshDepthPipeline = VK_NULL_HANDLE;

    // The micro worlds' own pools. These are NOT the world's SVO buffers.
    Ssbo m_grid, m_childBase, m_payload, m_handles, m_bricks, m_chunkInfo;
    // The DENSE signed-distance fields, one byte per cell, all worlds
    // concatenated. Separate from the bricks because the field has to be
    // CONTINUOUS across brick boundaries (see MicroWorld::field).
    Ssbo m_field;
    // The RASTER MESH worlds' vertices and indices, all objects concatenated.
    // A vertex is vec4(rest.xyz, packed word), welded; every level of detail of
    // a world indexes the same slice, which the draw addresses with
    // vertexOffset, so one buffer pair and one pipeline serve every object.
    Ssbo m_meshVertsBuf, m_meshIndexBuf;
    VkPipeline m_glbPipeline = VK_NULL_HANDLE;
    VkPipeline m_glbDepthPipeline = VK_NULL_HANDLE;
    VkPipeline m_glbFlamePipeline = VK_NULL_HANDLE;
    // dry hair's ribbons: their depth, only where a strand runs, and their picture (both sides)
    VkPipeline m_glbHairPipeline = VK_NULL_HANDLE, m_glbHairShadedPipeline = VK_NULL_HANDLE;
    static constexpr uint32_t kHairCards = 8; // the instance number they are drawn with (hair_strands.glsl)
    // A posed figure's own sun shadow (her hair on her face, her head on her
    // chest): the nearest figures drawn depth-only along the sunlight, one tile
    // each, side by side in m_ownShadow (set 2, binding 1 of the shaded pass).
    static constexpr uint32_t kOwnShadowTile = 2048;  // micro_rig.glsl kOwnShadowTile
    static constexpr uint32_t kOwnShadowTiles = 2;
    VkPipeline m_glbShadowPipeline = VK_NULL_HANDLE;
#ifdef VF_MOBILE
    static constexpr uint32_t kSunMapSize = 1024;
#else
    static constexpr uint32_t kSunMapSize = 2048;
#endif
    static constexpr float kSunMapHalf[kSunMaps] = { 7.f, 30.f }; // m
    static constexpr float kSunMapDepth = 48.f;                   // m, sun_map.glsl kSunMapDepth
    VkPipeline m_glbSunPipeline = VK_NULL_HANDLE, m_meshSunPipeline = VK_NULL_HANDLE;
    VkSampler m_sunMapSampler = VK_NULL_HANDLE;
    Image3D m_sunMap {};
    bool createSunMap(const VkGraphicsPipelineCreateInfo& likeOwnShadow, VkShaderModule glbVert,
                      VkShaderModule meshVert, const VkPipelineVertexInputStateCreateInfo& noInput);
    bool createSunMapImage();
    void destroySunMap();
    // The hair's frayed edge: a pass over the picture after the meshes, which
    // finds where a hair shell's pixels end and draws strands beside the edge
    // (hair_edge.comp; glb_mesh.frag marks a hair shell's pixels alpha 2).
    VkPipeline m_hairEdgePipeline = VK_NULL_HANDLE;
    bool m_hairEdgeDue = false;   // record() drew a hair shell this frame
    int m_hairEdgeWorld = -1;     // the shell among them whose wearer lies (-1: none)
    int m_hairEdgeRect[4] {};     // the meshes' rectangle, for what is drawn over them
    int m_hairRect[4] {};         // ... of it, round the figures with a hair shell only
    static constexpr uint32_t kHairTiles = 1u << 18; // hair_edge.comp's: which blocks hold hair
    Ssbo m_hairTiles;
    Image3D m_ownShadow {};
    Ssbo m_glbVertsBuf, m_glbIndexBuf;
    struct GlbWorld {
        uint32_t world, vertexBase, indexBase, indexCount;
        uint32_t flameCount = 0; // of the indices right after those
        bool smoke = false;      // ... and they are a plume of smoke
        uint32_t unseenCount = 0, mirrorCount = 0; // after the flame's, in this order
        int mirror = -1; // its place in m_mirrors
        bool hasShell = false;   // it has a hair shell: hair_edge.comp frays its edge
        bool unseenShell = false; // ... among what only mirrors show
        uint32_t shellFirst = 0, shellCount = 0; // the shell's part of m_glbIndexBuf (of the run lookOf gives)
        VkDescriptorSet texSet = VK_NULL_HANDLE; // set 1: the textures it is drawn with
        VkDescriptorSet standardSet = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> variantSets; // by variant
        struct Run {
            uint32_t vertexBase = 0, indexBase = 0, indexCount = 0, unseenCount = 0;
            uint32_t shellFirst = 0, shellCount = 0;
        };
        std::vector<Run> looks; // looks 1.. ; look 0 is the run above
        int look = 0;
        int variant = -1;         // the one it shows
        std::vector<int> wornWith; // clothes: drawn with these variants only
        struct Dressed {
            std::vector<int> variants;
            std::vector<Run> runs; // by look: the figure without what they cover
        };
        std::vector<Dressed> dressed;
        bool worn() const { return wornWith.empty() || std::find(wornWith.begin(), wornWith.end(), variant) != wornWith.end(); }
    };
    std::vector<GlbWorld> m_glbWorlds;
    void recordSmoke(VkCommandBuffer cmd, const RaymarchPush& push);
    void recordHairEdge(VkCommandBuffer cmd, const RaymarchPush& push);
    // A flame's or smoke's hull over the picture, tested against the meshes' depth
    void drawFlame(VkCommandBuffer cmd, const RaymarchPush& push, const GlbWorld& fire);
    std::vector<GlbWorld> m_smokeDue; // record() met them this frame
    VkImageView m_smokeDepth = VK_NULL_HANDLE; // the depth of record()'s meshes
    static GlbWorld lookOf(GlbWorld g); // the run of the look it wears
    // Set 1 of the shaded GLB pipeline: the per-world material textures.
    // The depth prepass keeps the plain set-0 layout (it has no fragment
    // stage and reads no texture), so only the shaded pipeline binds these.
    VkDescriptorSetLayout m_glbTexLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_glbLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_glbTexPool = VK_NULL_HANDLE;
    VkSampler m_glbSampler = VK_NULL_HANDLE;
    Image3D m_glbDummyAlbedo {}, m_glbDummyNormal {}, m_glbDummyOrm {};
    VkDescriptorSet m_glbDummySet = VK_NULL_HANDLE;
    // Set 2 of the shaded GLB pipeline: the studio's reference picture for
    // the reference projection (studio_reference.cpp), one global set (the
    // studio compares one picture at a time). Empty until the studio loads one.
    VkDescriptorSetLayout m_glbRefLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_glbRefPool = VK_NULL_HANDLE;
    VkDescriptorSet m_glbRefSet = VK_NULL_HANDLE;
    Image3D m_glbRefDummy {};
    VkImageView m_glbRefView = VK_NULL_HANDLE;
    struct GlbTexRes {
        Image3D albedo, normal, orm; // owned images; a null img means the dummy view
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    std::vector<GlbTexRes> m_glbTexRes;
    uint64_t m_meshGeneration = 0;
    struct MeshWorld {
        voxel::MeshLods lods; // empty for a traced world
        uint32_t vertexBase = 0, indexBase = 0;
    };
    std::vector<MeshWorld> m_meshWorlds;
    // Screen-space error a coarser level may have, in rendered pixels; 0 keeps
    // full detail. Phones only by default: desktop output stays exactly as is.
    float m_lodPixels = 0.0f;
    size_t m_meshWorldCount = 0;
    // Per-frame-slot depth attachment (D32, linear), kMeshSlots of them. It
    // exists only so a mesh occludes itself and the other mesh objects; the
    // world/micro boundary stays the distance comparison against gpos the
    // traced path already makes, and the main backend's depth is never touched.
    //
    // WHY SLOTS AND NOT ONE IMAGE — and what it is NOT.
    //
    // What it IS: hygiene with a latent defect behind it. Every frame CLEARS
    // this attachment, and a clear is destructive, so with one image frame
    // N+1's clear is unordered against frame N's depth tests: the in-flight
    // fence only proves the submission THREE frames back complete, and a
    // barrier cannot reach across submissions. Indexing the attachment by the
    // slot the fence DOES prove complete removes the defect by construction,
    // which is why it is here.
    //
    // What it is NOT: the fix for the mesh flicker. Measured 2026-11-12, the
    // duplicate-pose pair still differed by 4,843 px after this change, and
    // 4,518 px with `VF_TEST_SERIAL_SUBMIT=1` draining the queue after every
    // submit — so no cross-frame overlap was involved at all. The flicker was
    // LATE FRAGMENT TESTS: this pass writes the G-buffer with `imageStore`
    // side effects, so the driver cannot run the depth test before the
    // fragment shader, both walls of the (culling-off, closed) mesh execute,
    // both store, and the losing store is never un-done — so the surviving
    // pixel was whichever fragment happened to store last. `VF_MESH=0` on the
    // same camera and pose reads 0 px, which is the proof the raster pass owns
    // it. See .opencode/wiki/concepts/render-nondeterminism.md.
    static constexpr int kMeshSlots = 3; // == kMaxFramesInFlight (app/app.hpp)
    Image3D m_meshDepth[kMeshSlots] {};
    VkExtent2D m_meshDepthExtent[kMeshSlots] { {}, {}, {} };
    // A SNAPSHOT of gpos taken once per frame BEFORE the mesh draw. The mesh
    // fragment needs the world surface's distance as its depth reference, but
    // it also WRITES gpos: reading the image it writes is a read/write hazard
    // inside one raster pass, so a fragment could see a sibling's own position.
    // dot(gp - ro, rd) then differs from that sibling's t by up to a pixel
    // footprint - larger than the half-voxel the boundary test tolerates - so
    // the verdict (world pixel vs coat) depended on draw completion order and
    // flipped from run to run (measured: ~4 k pixels between two runs of the
    // same pinned pose, 96 % on the object's outline). Reading a snapshot
    // taken before the pass turns that into a plain read.
    Image3D m_meshScene {};
    // What the mirror in view shows (set 2, binding 2 of the shaded glTF pass),
    // as large as the picture; made when the first mirror is loaded.
    Image3D m_mirrorPicture {};
    std::vector<Mirror> m_mirrors;
    int m_mirrorNow = -1;
    bool m_ownShadowDrawn = false; // by the mirror's view: the same for the frame itself
    glm::vec3 m_mirrorEye { 0.f };
    VkRect2D m_window {}; // setWindow
    bool ensureMirrorPicture();
    VkExtent2D m_meshSceneExtent { 0, 0 };
    // The live gpos image (set by updateDescriptors): the snapshot's copy
    // source. The view is not enough - vkCmdCopyImage needs the image.
    VkImage m_gposImage = VK_NULL_HANDLE;
    VkImage m_hdrImage = VK_NULL_HANDLE; // the picture (hair_edge.comp copies it)
    // A table the setters rewrite every frame while earlier frames are still
    // being drawn. They write it in `mapped` (plain memory); record() hands the
    // finished table to the GPU as part of its own frame. (Written straight into
    // the memory the GPU reads, a frame could catch it half done: a thing the
    // game places itself, as Sophia's bag, is first put back to its parking
    // place and then to where it belongs, and was gone for that frame.)
    struct FrameTable {
        Buffer gpu {};
        Buffer stage[kMeshSlots] {};
        std::vector<glm::vec4> rows;
        void* mapped = nullptr;
        bool create(const Context& ctx, VkDeviceSize size);
        void destroy(const Context& ctx);
        // outside a render pass; `slot`: the frame's own, proved idle by its fence;
        // `before`: gets what the table held until now
        void upload(const Context& ctx, VkCommandBuffer cmd, uint32_t slot, VkBuffer before = VK_NULL_HANDLE);
    };
    // Per-world rows (std140), the world count behind them.
    FrameTable m_worldTable;
    // the table as it stood one frame ago (binding 16) and what the meshes make
    // of it: from each pixel to where its surface was then (binding 42)
    Buffer m_worldsBefore {};
    bool m_rolled = false;     // done for this frame
    bool m_tableFresh = false; // this frame's world table is with the GPU
    void uploadWorldTable(VkCommandBuffer cmd, uint32_t slot);
    Image3D m_motion {};
    bool m_motionOn = false;
    // Per-world face animation (binding 15): [anim, jaw, eyeL, eyeR] vec4s.
    FrameTable m_faceTable;
    // bindings 17 and 18: the hair's links, and uvec4(first vertex, count, guides,
    // 0) + the guides' offsets (now, then a frame ago)
    Ssbo m_hairLinks;
    FrameTable m_hairTable;
    glm::uvec4 m_hairHead { 0u };
    void writeHairLinks();
    size_t m_worldCount = 0;
    std::vector<uint8_t> m_waits; // setWorldWaits: 1 = waits when unmoved, 2 = is waiting now
    bool waiting(size_t i) const { return i < m_waits.size() && m_waits[i] == 2; } // (not drawn at all)

    VkImageView m_heightView = VK_NULL_HANDLE;
    VkImageView m_objVolView = VK_NULL_HANDLE;
    VkImageView m_irrView = VK_NULL_HANDLE;
    VkSampler m_irrSampler = VK_NULL_HANDLE;
    Buffer m_lightsBuf {};
    std::array<uint32_t, vf::voxel::kShadowLampSlots> m_shadowSeen {}; // maps in it
    VkDescriptorSet m_lightsBoundSet = VK_NULL_HANDLE; // set binding 25 was written to
};

} // namespace vf