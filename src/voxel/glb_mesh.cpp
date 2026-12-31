// glb_mesh.cpp - see glb_mesh.hpp.
#include "voxel/swim_pose.hpp"
#include "voxel/glb_mesh.hpp"
#include "voxel/neck.hpp"
#include "voxel/parallel_for.hpp"
#include "voxel/worldfile.hpp"
#include <filesystem>

#define CGLTF_IMPLEMENTATION
#include <set>
#include <sstream>
#include <cgltf.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>

#include <stb_image.h>

namespace vf::voxel {

namespace {

glm::mat4 worldOf(const cgltf_node* node)
{
    float m[16];
    cgltf_node_transform_world(node, m);
    return glm::make_mat4(m);
}

const cgltf_accessor* attribute(const cgltf_primitive& p, cgltf_attribute_type type, int index = 0)
{
    for (cgltf_size i = 0; i < p.attributes_count; ++i)
        if (p.attributes[i].type == type && p.attributes[i].index == index)
            return p.attributes[i].data;
    return nullptr;
}

// Decode one glTF image (embedded bufferView, or an external URI resolved
// against the model file) to RGBA8.
bool decodeImage(const cgltf_image* image, const std::string& modelPath, GlbTexture& out)
{
    std::vector<uint8_t> fileBytes;
    const uint8_t* bytes = nullptr;
    size_t length = 0;
    if (image->buffer_view) {
        bytes = static_cast<const uint8_t*>(image->buffer_view->buffer->data) +
                image->buffer_view->offset;
        length = image->buffer_view->size;
    } else if (image->uri && image->uri[0]) {
        std::string uri = image->uri;
        if (uri.rfind("file://", 0) == 0)
            uri.erase(0, 7);
        std::string full = uri;
        if (uri[0] != '/') {
            const size_t slash = modelPath.find_last_of('/');
            full = slash == std::string::npos ? uri : modelPath.substr(0, slash + 1) + uri;
        }
        std::ifstream f(full, std::ios::binary | std::ios::ate);
        if (!f)
            return false;
        const size_t n = static_cast<size_t>(f.tellg());
        f.seekg(0);
        fileBytes.resize(n);
        if (n && !f.read(reinterpret_cast<char*>(fileBytes.data()), std::streamsize(n)))
            return false;
        bytes = fileBytes.data();
        length = n;
    } else {
        return false;
    }
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(bytes, int(length), &w, &h, &comp, 4);
    if (!px)
        return false;
    out.width = w;
    out.height = h;
    out.rgba.assign(px, px + size_t(w) * size_t(h) * 4);
    stbi_image_free(px);
    return true;
}

} // namespace

bool loadGlb(const std::string& path, GlbModel& out, std::string& err)
{
    out = GlbModel {};
    cgltf_options options {};
    cgltf_data* raw = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &raw) != cgltf_result_success) {
        err = "cannot read " + path + " as glTF";
        return false;
    }
    const std::unique_ptr<cgltf_data, void (*)(cgltf_data*)> data(raw, cgltf_free);
    if (cgltf_load_buffers(&options, raw, path.c_str()) != cgltf_result_success ||
        cgltf_validate(raw) != cgltf_result_success) {
        err = path + " is damaged or incomplete";
        return false;
    }

    // The joints of every skin, once each, in the order first met.
    std::map<const cgltf_node*, int> jointOf;
    for (cgltf_size s = 0; s < raw->skins_count; ++s)
        for (cgltf_size j = 0; j < raw->skins[s].joints_count; ++j) {
            const cgltf_node* n = raw->skins[s].joints[j];
            if (!jointOf.emplace(n, int(out.joints.size())).second)
                continue;
            GlbJoint joint;
            joint.name = n->name ? n->name : "";
            joint.pos = glm::vec3(worldOf(n)[3]);
            out.joints.push_back(joint);
        }
    for (const auto& [node, index] : jointOf)
        for (const cgltf_node* p = node->parent; p; p = p->parent)
            if (const auto it = jointOf.find(p); it != jointOf.end()) {
                out.joints[size_t(index)].parent = it->second;
                break;
            }

    std::map<const cgltf_material*, uint16_t> materialOf;
    std::map<const cgltf_image*, int> textureOf;
    auto textureIndex = [&](const cgltf_texture* texture) {
        const cgltf_image* image = texture ? texture->image : nullptr;
        if (!image)
            return -1;
        const auto [it, added] = textureOf.emplace(image, int(out.textures.size()));
        if (!added)
            return it->second;
        auto tex = std::make_shared<GlbTexture>();
        if (!decodeImage(image, path, *tex)) {
            out.warnings.push_back(std::string("texture '") +
                                   (image->name ? image->name : "?") + "' could not be read");
            textureOf[image] = -1;
            return -1;
        }
        textureOf[image] = int(out.textures.size());
        out.textures.push_back(std::move(tex));
        return textureOf[image];
    };
    auto materialIndex = [&](const cgltf_material* m) {
        const auto [it, added] = materialOf.emplace(m, uint16_t(out.materials.size()));
        if (added) {
            out.materials.push_back(m && m->name ? m->name : "");
            int albedo = -1, normal = -1, orm = -1;
            if (m && m->has_pbr_metallic_roughness &&
                m->pbr_metallic_roughness.base_color_texture.texture)
                albedo = textureIndex(m->pbr_metallic_roughness.base_color_texture.texture);
            if (m && m->normal_texture.texture)
                normal = textureIndex(m->normal_texture.texture);
            if (m && m->has_pbr_metallic_roughness &&
                m->pbr_metallic_roughness.metallic_roughness_texture.texture)
                orm = textureIndex(m->pbr_metallic_roughness.metallic_roughness_texture.texture);
            // a material with metal in it is a THING, not a person: its map
            // counts everywhere, which glb_mesh.frag reads off an alpha of 3/4
            if (orm >= 0 && m->pbr_metallic_roughness.metallic_factor > 0.f) {
                auto marked = std::make_shared<GlbTexture>(*out.textures[size_t(orm)]);
                for (size_t i = 3; i < marked->rgba.size(); i += 4)
                    marked->rgba[i] = 191;
                out.textures[size_t(orm)] = std::move(marked);
            }
            out.materialAlbedo.push_back(albedo);
            out.materialNormal.push_back(normal);
            out.materialOrm.push_back(orm);
        }
        return it->second;
    };

    for (cgltf_size v = 0; v < raw->variants_count; ++v) {
        std::string name = raw->variants[v].name ? raw->variants[v].name : "";
        name.resize(cgltf_decode_string(name.data())); // as typed: \" is a "
        out.variants.push_back({ std::move(name), -1 });
    }

    // VF_HAIR=0 leaves the grown hair strands out of the draw (the _HAIR
    // triangles and their double-sided backs): the dresser's A/B against the
    // hair-off render, a difference render for the hair coverage mask.
    const bool hideHair = [] {
        const char* e = std::getenv("VF_HAIR");
        return e != nullptr && std::atoi(e) == 0;
    }();

    for (cgltf_size ni = 0; ni < raw->nodes_count; ++ni) {
        const cgltf_node& node = raw->nodes[ni];
        if (!node.mesh)
            continue;
        const glm::mat4 placed = worldOf(&node);
        // a skinned mesh is placed by its joints alone (glTF 2.0, "Skins")
        std::vector<glm::mat4> skin;
        if (node.skin) {
            skin.resize(node.skin->joints_count, glm::mat4(1.f));
            for (cgltf_size j = 0; j < node.skin->joints_count; ++j) {
                float ibm[16];
                glm::mat4 inverseBind(1.f);
                if (node.skin->inverse_bind_matrices &&
                    cgltf_accessor_read_float(node.skin->inverse_bind_matrices, j, ibm, 16))
                    inverseBind = glm::make_mat4(ibm);
                skin[j] = worldOf(node.skin->joints[j]) * inverseBind;
            }
        }
        GlbModel::Part part;
        part.name = node.name ? node.name : "";
        // a part named for hair is a hair shell: the fringe pass frays its edge
        std::string lower = part.name;
        for (char& ch : lower)
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        const bool hairShell = lower.find("hair") != std::string::npos;
        part.firstVert = uint32_t(out.verts.size());
        for (cgltf_size pi = 0; pi < node.mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node.mesh->primitives[pi];
            const cgltf_accessor* pos = attribute(prim, cgltf_attribute_type_position);
            if (prim.type == cgltf_primitive_type_points && pos && part.name == "covered") {
                for (cgltf_size v = 0; v < pos->count; ++v) {
                    float p[3] = {};
                    cgltf_accessor_read_float(pos, v, p, 3);
                    out.covered.push_back(glm::vec3(placed * glm::vec4(p[0], p[1], p[2], 1.f)));
                }
                continue;
            }
            if (prim.type != cgltf_primitive_type_triangles || !pos) {
                out.warnings.push_back("a part that is not triangles was left out");
                continue;
            }
            const cgltf_accessor* nrm = attribute(prim, cgltf_attribute_type_normal);
            const cgltf_accessor* col = attribute(prim, cgltf_attribute_type_color);
            const cgltf_accessor* uvAcc = attribute(prim, cgltf_attribute_type_texcoord, 0);
            const cgltf_accessor* tan = attribute(prim, cgltf_attribute_type_tangent);
            const cgltf_accessor* jawAcc = nullptr;
            const cgltf_accessor* skinAcc = nullptr;
            const cgltf_accessor* eyeAcc = nullptr;
            const cgltf_accessor* hairAcc = nullptr;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a)
                if (prim.attributes[a].name && std::strcmp(prim.attributes[a].name, "_HAIR") == 0)
                    hairAcc = prim.attributes[a].data;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a)
                if (prim.attributes[a].name && std::strcmp(prim.attributes[a].name, "_JAW") == 0)
                    jawAcc = prim.attributes[a].data;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a)
                if (prim.attributes[a].name && std::strcmp(prim.attributes[a].name, "_SKIN") == 0)
                    skinAcc = prim.attributes[a].data;
            for (cgltf_size a = 0; a < prim.attributes_count; ++a)
                if (prim.attributes[a].name && std::strcmp(prim.attributes[a].name, "_EYE") == 0)
                    eyeAcc = prim.attributes[a].data;
            out.hasEyeballs = out.hasEyeballs || eyeAcc != nullptr;
            const cgltf_accessor* smileAcc[4] = { nullptr, nullptr, nullptr, nullptr };
            for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
                const char* name = prim.attributes[a].name;
                static const char* const smileNames[4] = { "_SMX", "_SMY", "_SMZ", "_SMW" };
                for (int k = 0; k < 4 && name; ++k)
                    if (std::strcmp(name, smileNames[k]) == 0)
                        smileAcc[k] = prim.attributes[a].data;
            }
            out.jawPainted = out.jawPainted || jawAcc != nullptr;
            const cgltf_accessor* joints = attribute(prim, cgltf_attribute_type_joints);
            const cgltf_accessor* weights = attribute(prim, cgltf_attribute_type_weights);
            glm::vec3 base(1.f);
            float rough = 1.f;
            if (prim.material && prim.material->has_pbr_metallic_roughness) {
                const auto& pbr = prim.material->pbr_metallic_roughness;
                base = glm::make_vec3(pbr.base_color_factor);
                rough = pbr.roughness_factor;
            }
            const uint16_t material = materialIndex(prim.material);
            // the other textures this surface can show (one per variant is drawn,
            // the first found, as with the standard one)
            for (cgltf_size k = 0; k < prim.mappings_count; ++k) {
                const cgltf_material_mapping& map = prim.mappings[k];
                if (map.variant < out.variants.size() && out.variants[map.variant].albedo < 0 &&
                    map.material && map.material->has_pbr_metallic_roughness)
                    out.variants[map.variant].albedo =
                        textureIndex(map.material->pbr_metallic_roughness.base_color_texture.texture);
            }
            const uint32_t first = uint32_t(out.verts.size());
            bool mirrored = false;
            for (cgltf_size v = 0; v < pos->count; ++v) {
                GlbModel::Vertex vert;
                float f[4] = { 0.f, 0.f, 0.f, 1.f };
                cgltf_accessor_read_float(pos, v, f, 3);
                const glm::vec3 p(f[0], f[1], f[2]);
                glm::mat4 m = placed;
                if (!skin.empty() && joints && weights) {
                    cgltf_uint j[4] = {};
                    float w[4] = {};
                    cgltf_accessor_read_uint(joints, v, j, 4);
                    cgltf_accessor_read_float(weights, v, w, 4);
                    const float sum = w[0] + w[1] + w[2] + w[3];
                    if (sum > 1e-6f) {
                        m = glm::mat4(0.f);
                        for (int k = 0; k < 4; ++k) {
                            if (w[k] <= 0.f || j[k] >= skin.size())
                                continue;
                            m += skin[j[k]] * (w[k] / sum);
                            vert.joint[size_t(k)] =
                                uint16_t(jointOf.at(node.skin->joints[j[k]]));
                            vert.weight[size_t(k)] = w[k] / sum;
                        }
                    }
                }
                vert.pos = glm::vec3(m * glm::vec4(p, 1.f));
                const glm::mat3 linear(m);
                const float det = glm::determinant(linear);
                mirrored = det < 0.f;
                if (nrm && std::abs(det) > 1e-12f) {
                    cgltf_accessor_read_float(nrm, v, f, 3);
                    const glm::vec3 n =
                        glm::transpose(glm::inverse(linear)) * glm::vec3(f[0], f[1], f[2]);
                    if (glm::dot(n, n) > 1e-12f)
                        vert.nrm = glm::normalize(n);
                }
                if (jawAcc) {
                    float jw = 0.f;
                    cgltf_accessor_read_float(jawAcc, v, &jw, 1);
                    vert.jaw = std::clamp(jw, 0.f, 1.f);
                }
                if (skinAcc) {
                    float sk = 0.f;
                    cgltf_accessor_read_float(skinAcc, v, &sk, 1);
                    vert.skin = std::clamp(sk, 0.f, 1.f);
                }
                if (eyeAcc) {
                    float e = 0.f;
                    cgltf_accessor_read_float(eyeAcc, v, &e, 1);
                    vert.eye = e > 0.75f ? 1.f : e > 0.25f ? 0.5f : 0.f; // 0.5: a closed lid
                }
                if (smileAcc[0] && smileAcc[1] && smileAcc[2]) {
                    // Blender's frame (z up) as the exporter turns positions,
                    // then the node's own transform
                    float sx = 0.f, sy = 0.f, sz = 0.f;
                    cgltf_accessor_read_float(smileAcc[0], v, &sx, 1);
                    cgltf_accessor_read_float(smileAcc[1], v, &sy, 1);
                    cgltf_accessor_read_float(smileAcc[2], v, &sz, 1);
                    vert.smile = linear * glm::vec3(sx, sz, -sy);
                }
                if (smileAcc[3]) {
                    float w = 0.f;
                    cgltf_accessor_read_float(smileAcc[3], v, &w, 1);
                    vert.lip = std::clamp(w, -1.f, 1.f);
                }
                vert.shell = hairShell;
                if (hairAcc) {
                    float h = 0.f;
                    cgltf_accessor_read_float(hairAcc, v, &h, 1);
                    vert.hair = std::clamp(h, 0.f, 1.f);
                    if (h < 0.f) // no hair: -1..0 is the way of the parting lips, from 6 mm down to 6 mm up
                        vert.part = glm::length(linear[1]) * 0.006f * (-2.f * std::max(h, -1.f) - 1.f);
                }
                if (tan && std::abs(det) > 1e-12f) {
                    float t4[4] = { 0.f, 0.f, 0.f, 1.f };
                    cgltf_accessor_read_float(tan, v, t4, cgltf_num_components(tan->type));
                    const glm::vec3 t = glm::transpose(glm::inverse(linear)) *
                                        glm::vec3(t4[0], t4[1], t4[2]);
                    if (glm::dot(t, t) > 1e-12f)
                        vert.tangent = glm::vec4(
                            glm::normalize(t),
                            (det < 0.f ? -1.f : 1.f) * (t4[3] < 0.f ? -1.f : 1.f));
                }
                vert.color = base;
                if (col) {
                    float c[4] = { 1.f, 1.f, 1.f, 1.f };
                    cgltf_accessor_read_float(col, v, c, cgltf_num_components(col->type));
                    vert.color *= glm::vec3(c[0], c[1], c[2]);
                }
                if (uvAcc) {
                    float t[2] = { 0.f, 0.f };
                    if (cgltf_accessor_read_float(uvAcc, v, t, 2))
                        vert.uv = glm::vec2(t[0], t[1]);
                }
                vert.rough = rough;
                vert.material = material;
                out.verts.push_back(vert);
            }
            const cgltf_size count = prim.indices ? prim.indices->count : pos->count;
            for (cgltf_size i = 0; i + 2 < count; i += 3) {
                uint32_t tri[3];
                for (int k = 0; k < 3; ++k)
                    tri[k] = first + uint32_t(prim.indices
                                                  ? cgltf_accessor_read_index(prim.indices, i + k)
                                                  : i + k);
                if (mirrored)
                    std::swap(tri[1], tri[2]);
                if (hideHair && out.verts[tri[0]].hair > 0.f && out.verts[tri[1]].hair > 0.f &&
                    out.verts[tri[2]].hair > 0.f)
                    continue;
                out.indices.insert(out.indices.end(), tri, tri + 3);
            }
            if (!nrm) {
                // no normals in the file: each corner takes its faces' mean
                std::vector<glm::vec3> sum(out.verts.size() - first, glm::vec3(0.f));
                for (size_t i = out.indices.size() - (count / 3) * 3; i < out.indices.size(); i += 3) {
                    const glm::vec3 a = out.verts[out.indices[i]].pos;
                    const glm::vec3 face = glm::cross(out.verts[out.indices[i + 1]].pos - a,
                                                      out.verts[out.indices[i + 2]].pos - a);
                    for (int k = 0; k < 3; ++k)
                        sum[out.indices[i + k] - first] += face;
                }
                for (size_t v = 0; v < sum.size(); ++v)
                    if (glm::dot(sum[v], sum[v]) > 1e-20f)
                        out.verts[first + v].nrm = glm::normalize(sum[v]);
            }
        }
        part.vertCount = uint32_t(out.verts.size()) - part.firstVert;
        out.parts.push_back(std::move(part));
    }
    if (!hideHair) // VF_HAIR=0: no hair triangles, so nothing to double
        for (size_t t = 0, n = out.indices.size(); t + 2 < n; t += 3) {
            const uint32_t a = out.indices[t], b = out.indices[t + 1], c = out.indices[t + 2];
            if (out.verts[a].hair > 0.f && out.verts[b].hair > 0.f && out.verts[c].hair > 0.f &&
                out.verts[a].eye < 1.f) // (both marks: the hull of a flame)
                out.indices.insert(out.indices.end(), { a, c, b });
        }
    if (out.indices.empty()) {
        err = path + " has no triangles";
        return false;
    }
    out.lo = glm::vec3(std::numeric_limits<float>::max());
    out.hi = -out.lo;
    for (const auto& v : out.verts) {
        out.lo = glm::min(out.lo, v.pos);
        out.hi = glm::max(out.hi, v.pos);
    }
    return true;
}

bool glbSize(const std::string& path, glm::vec3& size)
{
    cgltf_options options {};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success)
        return false;
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
    for (cgltf_size m = 0; m < data->meshes_count; ++m)
        for (cgltf_size p = 0; p < data->meshes[m].primitives_count; ++p) {
            const cgltf_accessor* pos =
                attribute(data->meshes[m].primitives[p], cgltf_attribute_type_position);
            if (pos && pos->has_min && pos->has_max) {
                lo = glm::min(lo, glm::make_vec3(pos->min));
                hi = glm::max(hi, glm::make_vec3(pos->max));
            }
        }
    cgltf_free(data);
    size = hi - lo;
    return hi.x >= lo.x;
}

bool glbWithoutPart(const GlbModel& model, const std::string& part, GlbModel& out)
{
    const auto gone = std::find_if(model.parts.begin(), model.parts.end(),
                                   [&](const GlbModel::Part& p) { return p.name == part; });
    if (part.empty() || gone == model.parts.end())
        return false;
    const uint32_t lo = gone->firstVert, n = gone->vertCount;
    GlbModel m = model;
    m.verts.erase(m.verts.begin() + lo, m.verts.begin() + lo + n);
    m.indices.clear();
    // (a triangle never joins two parts)
    for (size_t t = 0; t + 2 < model.indices.size(); t += 3) {
        const uint32_t* tri = &model.indices[t];
        if (tri[0] >= lo && tri[0] < lo + n)
            continue;
        for (int k = 0; k < 3; ++k)
            m.indices.push_back(tri[k] < lo ? tri[k] : tri[k] - n);
    }
    m.parts.erase(m.parts.begin() + (gone - model.parts.begin()));
    for (GlbModel::Part& p : m.parts)
        if (p.firstVert > lo)
            p.firstVert -= n;
    if (m.indices.empty())
        return false;
    m.lo = glm::vec3(std::numeric_limits<float>::max());
    m.hi = -m.lo;
    for (const auto& v : m.verts) {
        m.lo = glm::min(m.lo, v.pos);
        m.hi = glm::max(m.hi, v.pos);
    }
    out = std::move(m);
    return true;
}

size_t glbCover(GlbModel& model, const std::vector<glm::vec3>& points, int bit)
{
    constexpr float near = 5e-5f; // m: the rounding of a file's skin matrices
    std::vector<glm::vec3> sorted = points;
    const auto byX = [](const glm::vec3& a, const glm::vec3& b) { return a.x < b.x; };
    std::sort(sorted.begin(), sorted.end(), byX);
    size_t found = 0;
    for (GlbModel::Vertex& v : model.verts) {
        auto it = std::lower_bound(sorted.begin(), sorted.end(), v.pos - glm::vec3(near), byX);
        for (; it != sorted.end() && it->x <= v.pos.x + near; ++it)
            if (glm::length(*it - v.pos) <= near) {
                v.covered |= uint8_t(1u << bit);
                ++found;
                break;
            }
    }
    return found;
}

std::vector<uint32_t> glbUncovered(const GlbModel& model, const std::vector<uint32_t>& indices, int bit)
{
    std::vector<uint32_t> out;
    out.reserve(indices.size());
    const auto covered = [&](uint32_t i) { return (model.verts[i].covered >> bit & 1u) != 0; };
    for (size_t t = 0; t + 2 < indices.size(); t += 3)
        if (!covered(indices[t]) && !covered(indices[t + 1]) && !covered(indices[t + 2]))
            out.insert(out.end(), { indices[t], indices[t + 1], indices[t + 2] });
    return out;
}

bool glbLooks(const GlbModel& model, const std::vector<std::string>& looks,
              std::vector<GlbModel>& out, std::string& err)
{
    std::vector<std::set<std::string>> shown;
    std::set<std::string> named;
    for (const std::string& look : looks) {
        shown.emplace_back();
        std::stringstream parts(look);
        for (std::string part; std::getline(parts, part, '+');) {
            shown.back().insert(part);
            named.insert(part);
        }
    }
    out.clear();
    for (const std::set<std::string>& in : shown) {
        GlbModel m = model;
        for (const std::string& part : named) {
            GlbModel less;
            if (in.count(part))
                continue;
            if (!glbWithoutPart(m, part, less)) {
                err = "no part '" + part + "'";
                return false;
            }
            m = std::move(less);
        }
        out.push_back(std::move(m));
    }
    return true;
}

namespace {

// Which joint chain is which, found from the joints' places.
struct Chains {
    int root = -1;
    std::vector<std::vector<int>> legs; // hip first
    std::vector<int> front;             // neck links, the head last
    std::vector<std::vector<int>> arms; // bipeds only: shoulder first
    int tail = -1;
    glm::vec3 forward { 0.f, 0.f, 1.f };
};

Chains findChains(const GlbModel& m)
{
    Chains c;
    const size_t n = m.joints.size();
    std::vector<std::vector<int>> kids(n);
    for (size_t i = 0; i < n; ++i)
        if (m.joints[i].parent >= 0)
            kids[size_t(m.joints[i].parent)].push_back(int(i));

    // per joint: the lowest (and highest) point it carries, and its subtree size
    std::vector<float> lowest(n, std::numeric_limits<float>::max());
    std::vector<float> highest(n, -std::numeric_limits<float>::max());
    for (const auto& v : m.verts)
        for (int k = 0; k < 4; ++k)
            if (v.weight[size_t(k)] > 0.5f) {
                lowest[v.joint[size_t(k)]] = std::min(lowest[v.joint[size_t(k)]], v.pos.y);
                highest[v.joint[size_t(k)]] = std::max(highest[v.joint[size_t(k)]], v.pos.y);
            }
    std::function<int(int)> size = [&](int j) {
        int s = 1;
        for (int k : kids[size_t(j)])
            s += size(k);
        return s;
    };
    // The lowest point ANY joint of a subtree carries. A limb is a subtree
    // that reaches the ground, however the rig splits it: a human leg carries
    // a parallel twist bone beside the foot chain, so the old single-child
    // walk found four legs on two legs (and the flagrant case of the carla
    // rig: foot + twist on each side, hips in no leg at all).
    std::vector<float> subGround(n, std::numeric_limits<float>::max());
    std::vector<float> subTop(n, -std::numeric_limits<float>::max());
    std::function<std::pair<float, float>(int)> rangeOf = [&](int j) {
        float lo = lowest[size_t(j)], hi = highest[size_t(j)];
        for (int k : kids[size_t(j)]) {
            const auto [kLo, kHi] = rangeOf(k);
            lo = std::min(lo, kLo);
            hi = std::max(hi, kHi);
        }
        subGround[size_t(j)] = lo;
        subTop[size_t(j)] = hi;
        return std::pair<float, float> { lo, hi };
    };
    for (size_t i = 0; i < n; ++i)
        if (m.joints[i].parent < 0)
            rangeOf(int(i));
    int best = 0;
    for (size_t i = 0; i < n; ++i)
        if (m.joints[i].parent < 0 && size(int(i)) > best) {
            best = size(int(i));
            c.root = int(i);
        }
    if (c.root < 0 || subGround[size_t(c.root)] == std::numeric_limits<float>::max())
        return c;

    const float ground = m.lo.y + 0.12f * (m.hi.y - m.lo.y);
    const float height = m.hi.y - m.lo.y;

    // BODY PATH: from the root, repeatedly descend to the highest (among equals
    // the largest) child that carries the upper body (its verts reach into the
    // top quarter of the model) - the spine/neck line. A pelvis qualifies through the torso it
    // carries, though its subtree reaches the ground through the legs, where
    // a leg subtree tops out at the hip. Stops at a joint whose children are
    // all leaves: a sheep head ends in ears, a human head in a jaw chain,
    // and neither is part of the spine.
    const float shoulderLine = m.lo.y + 0.75f * height;
    std::vector<int> body { c.root };
    for (;;) {
        int next = -1, nextSize = 1; // a real link has a subtree of >= 2
        // the one that reaches highest goes on: an arm with all its fingers
        // has more joints than a neck and a head
        float top = shoulderLine;
        for (int k : kids[size_t(body.back())])
            if (size(k) > 1)
                top = std::max(top, subTop[size_t(k)]);
        for (int k : kids[size_t(body.back())]) {
            if (subTop[size_t(k)] <= shoulderLine || subTop[size_t(k)] < top - 0.05f * height)
                continue;
            const int s = size(k);
            if (s > nextSize) {
                next = k;
                nextSize = s;
            }
        }
        if (next < 0)
            break;
        body.push_back(next);
    }

    // LEGS: every ground-reaching child subtree hanging off the body path
    // (the next body joint itself excluded), descended by its
    // lowest-carrying child - the foot chain, not the twist bone that runs
    // beside it. Hip first, as before.
    std::vector<int> legRoots;
    for (size_t bi = 0; bi < body.size(); ++bi) {
        const int b = body[bi];
        const int nextBody = bi + 1 < body.size() ? body[bi + 1] : -1;
        for (int k : kids[size_t(b)]) {
            if (k == nextBody || subGround[size_t(k)] > ground)
                continue;
            legRoots.push_back(k);
            std::vector<int> chain { k };
            for (;;) {
                int next = -1, nextSize = -1;
                float nextGround = std::numeric_limits<float>::max();
                for (int ch : kids[size_t(chain.back())]) {
                    if (subGround[size_t(ch)] > ground)
                        continue;
                    if (subGround[size_t(ch)] < nextGround ||
                        (subGround[size_t(ch)] == nextGround && size(ch) > nextSize)) {
                        next = ch;
                        nextGround = subGround[size_t(ch)];
                        nextSize = size(ch);
                    }
                }
                if (next < 0)
                    break;
                chain.push_back(next);
            }
            c.legs.push_back(chain);
        }
    }

    // FRONT: the body path past the root (neck links, the head last).
    c.front.assign(body.begin() + 1, body.end());

    // ARMS (bipeds only): side subtrees hanging off the body path that reach
    // well below the shoulders but never to the ground (hands end around
    // mid-thigh). Without legs==2 this stays empty: a quadruped's front
    // limbs are legs and are already found above.
    if (c.legs.size() == 2) {
        // Measured from the hips too: the first-person body has head and neck
        // cut away, which shortens the model and would leave its hands "high".
        const float armReach = std::max(m.lo.y + 0.55f * height,
                                        m.joints[size_t(c.root)].pos.y + 0.06f * height);
        for (size_t bi = 0; bi < body.size(); ++bi) {
            const int b = body[bi];
            const int nextBody = bi + 1 < body.size() ? body[bi + 1] : -1;
            for (int k : kids[size_t(b)]) {
                if (k == nextBody || subGround[size_t(k)] > armReach || size(k) < 3)
                    continue;
                if (std::find(legRoots.begin(), legRoots.end(), k) != legRoots.end())
                    continue;
                std::vector<int> chain { k };
                for (;;) {
                    int next = -1, nextSize = -1;
                    for (int ch : kids[size_t(chain.back())]) {
                        const int s = size(ch);
                        if (s > nextSize) {
                            next = ch;
                            nextSize = s;
                        }
                    }
                    if (next < 0)
                        break;
                    chain.push_back(next);
                }
                if (chain.size() >= 3)
                    c.arms.push_back(chain);
            }
        }
        std::sort(c.arms.begin(), c.arms.end(),
                  [&](const std::vector<int>& a, const std::vector<int>& b) {
                      return m.joints[size_t(a[0])].pos.x < m.joints[size_t(b[0])].pos.x;
                  });
    }

    // FORWARD: the toes point the way the figure faces, in every rig - unlike
    // the head end of an upright spine, which sits nearly above the hips and
    // leaves the choice between +X and +Z to a centimetre of spinal curve.
    // The lowest band of verts (shoes, hooves) sits a foot's length ahead of
    // the leg's second link; the hips-to-head direction remains the fallback
    // for a rig whose feet carry no verts of their own.
    glm::vec3 middle = m.joints[size_t(c.root)].pos;
    if (!c.legs.empty()) {
        middle = glm::vec3(0.f);
        for (const auto& leg : c.legs)
            middle += m.joints[size_t(leg[0])].pos;
        middle /= float(c.legs.size());
    }
    if (!c.front.empty()) {
        glm::vec3 ankle(0.f);
        int ankles = 0;
        for (const auto& leg : c.legs) {
            const int j = leg[std::min<size_t>(1, leg.size() - 1)];
            ankle += m.joints[size_t(j)].pos;
            ++ankles;
        }
        glm::vec3 foot(0.f);
        int feet = 0;
        const float shoeTop = m.lo.y + 0.10f * height;
        for (const auto& v : m.verts)
            if (v.pos.y <= shoeTop) {
                foot += v.pos;
                ++feet;
            }
        glm::vec3 d(0.f);
        if (feet && ankles)
            d = foot / float(feet) - ankle / float(ankles);
        if (glm::length(glm::vec2(d.x, d.z)) < 0.02f)
            d = m.joints[size_t(c.front.back())].pos - middle;
        c.forward = std::abs(d.x) > std::abs(d.z)
                        ? glm::vec3(d.x < 0.f ? -1.f : 1.f, 0.f, 0.f)
                        : glm::vec3(0.f, 0.f, d.z < 0.f ? -1.f : 1.f);
    }
    // TAIL: the other chain off the root that reaches furthest back
    float back = 0.f;
    for (int k : kids[size_t(c.root)]) {
        if (std::find(legRoots.begin(), legRoots.end(), k) != legRoots.end())
            continue;
        if (body.size() > 1 && k == body[1])
            continue;
        const float behind = -glm::dot(m.joints[size_t(k)].pos - middle, c.forward);
        if (behind > back) {
            back = behind;
            c.tail = k;
        }
    }
    return c;
}

glm::mat3 turnMatrix(glm::vec3 forward)
{
    // the quarter turn about Y that takes `forward` to +Z, as a matrix
    auto apply = [&](glm::vec3 v) {
        if (forward.z < -0.5f)
            return glm::vec3(-v.x, v.y, -v.z);
        if (forward.x > 0.5f)
            return glm::vec3(-v.z, v.y, v.x);
        if (forward.x < -0.5f)
            return glm::vec3(v.z, v.y, -v.x);
        return v;
    };
    return glm::mat3(apply(glm::vec3(1.f, 0.f, 0.f)),
                     apply(glm::vec3(0.f, 1.f, 0.f)),
                     apply(glm::vec3(0.f, 0.f, 1.f)));
}

void turn(GlbModel& m, glm::vec3 forward)
{
    // the quarter turn about Y that takes `forward` to +Z
    auto apply = [&](glm::vec3 v) {
        if (forward.z < -0.5f)
            return glm::vec3(-v.x, v.y, -v.z);
        if (forward.x > 0.5f)
            return glm::vec3(-v.z, v.y, v.x);
        if (forward.x < -0.5f)
            return glm::vec3(v.z, v.y, -v.x);
        return v;
    };
    for (auto& v : m.verts) {
        v.pos = apply(v.pos);
        v.nrm = apply(v.nrm);
        v.tangent = glm::vec4(apply(glm::vec3(v.tangent)), v.tangent.w);
        v.smile = apply(v.smile);
    }
    for (auto& j : m.joints)
        j.pos = apply(j.pos);
}

} // namespace

namespace {

// Ambient occlusion per vertex from the model's own triangles: rays over the
// hemisphere, a hand's breadth long, with the triangles sorted into buckets.
struct BvhNode {
    glm::vec3 lo { 0.f }, hi { 0.f };
    int32_t left = -1, right = -1; // <0: leaf over order[start, start+count)
    int32_t start = 0, count = 0;
};
struct TriSoup {
    glm::vec3 a, e1, e2, c; // corner, edges, centroid
};
int32_t buildBvh(std::vector<BvhNode>& nodes, const std::vector<TriSoup>& soup,
                 std::vector<uint32_t>& order, uint32_t begin, uint32_t end)
{
    const int32_t self = int32_t(nodes.size());
    nodes.push_back(BvhNode());
    glm::vec3 lo(std::numeric_limits<float>::max()),
        hi(-std::numeric_limits<float>::max()), clo = lo, chi = hi;
    for (uint32_t i = begin; i < end; ++i) {
        const TriSoup& s = soup[order[i]];
        lo = glm::min(lo, glm::min(s.a, glm::min(s.a + s.e1, s.a + s.e2)));
        hi = glm::max(hi, glm::max(s.a, glm::max(s.a + s.e1, s.a + s.e2)));
        clo = glm::min(clo, s.c);
        chi = glm::max(chi, s.c);
    }
    nodes[size_t(self)].lo = lo;
    nodes[size_t(self)].hi = hi;
    const uint32_t count = end - begin;
    if (count <= 8) {
        nodes[size_t(self)].start = int32_t(begin);
        nodes[size_t(self)].count = int32_t(count);
        return self;
    }
    const glm::vec3 ext = chi - clo;
    const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
    const uint32_t mid = begin + count / 2;
    std::nth_element(order.begin() + begin, order.begin() + mid, order.begin() + end,
                     [&](uint32_t A, uint32_t B) { return soup[A].c[axis] < soup[B].c[axis]; });
    const int32_t L = buildBvh(nodes, soup, order, begin, mid);
    const int32_t R = buildBvh(nodes, soup, order, mid, end);
    nodes[size_t(self)].left = L;
    nodes[size_t(self)].right = R;
    return self;
}

void bakeOcclusion(GlbModel& m)
{
    // Grown hair neither shadows nor is measured: hundreds of thousands of
    // thin ribbons would take minutes, and they say how open they lie.
    std::vector<uint32_t> solid;
    solid.reserve(m.indices.size());
    for (size_t t = 0; t + 2 < m.indices.size(); t += 3)
        if (m.verts[m.indices[t]].hair <= 0.f)
            solid.insert(solid.end(), { m.indices[t], m.indices[t + 1], m.indices[t + 2] });
    constexpr float kReach = 0.12f, kBucket = 0.04f;
    constexpr int kRays = 24;
    const glm::ivec3 dim = glm::ivec3(glm::floor((m.hi - m.lo) / kBucket)) + 1;
    if (int64_t(dim.x) * dim.y * dim.z > 4'000'000)
        return; // a very large model keeps its surfaces open
    std::vector<std::vector<uint32_t>> bucket(size_t(dim.x) * dim.y * dim.z);
    auto cellOf = [&](glm::vec3 p) {
        return glm::clamp(glm::ivec3(glm::floor((p - m.lo) / kBucket)), glm::ivec3(0), dim - 1);
    };
    auto at = [&](glm::ivec3 c) { return size_t(c.x) + size_t(dim.x) * (c.y + size_t(dim.y) * c.z); };
    for (uint32_t t = 0; t + 2 < solid.size(); t += 3) {
        const glm::vec3 a = m.verts[solid[t]].pos, b = m.verts[solid[t + 1]].pos,
                        c = m.verts[solid[t + 2]].pos;
        const glm::ivec3 lo = cellOf(glm::min(a, glm::min(b, c))),
                         hi = cellOf(glm::max(a, glm::max(b, c)));
        for (int z = lo.z; z <= hi.z; ++z)
            for (int y = lo.y; y <= hi.y; ++y)
                for (int x = lo.x; x <= hi.x; ++x)
                    bucket[at({ x, y, z })].push_back(t);
    }
    // Bucket entries are offsets into the index array (step 3), so the
    // stamp array is sized by indices, not by triangles.
    const size_t triCount = solid.size();
    // BVH over the triangle soup for the AO rays: the bucket union near a
    // dense region (face, hands) holds thousands of triangles and every one
    // of 24 rays tested all of them (105k verts x 24 x ~10^3 tests = the
    // 27 s Sophia load). Traversal prunes by the running nearest hit, so
    // the minima - and therefore the AO bytes - are unchanged. The bucket
    // grid stays for the buried test's vertical column only.
    const size_t soupCount = solid.size() / 3;
    std::vector<TriSoup> soup(soupCount);
    std::vector<uint32_t> order(soupCount);
    for (size_t ti = 0; ti < soupCount; ++ti) {
        const uint32_t t = uint32_t(ti) * 3;
        TriSoup& s = soup[ti];
        const glm::vec3 b = m.verts[solid[t + 1]].pos,
                        c = m.verts[solid[t + 2]].pos;
        s.a = m.verts[solid[t]].pos;
        s.e1 = b - s.a;
        s.e2 = c - s.a;
        s.c = (s.a + b + c) * (1.f / 3.f);
        order[ti] = uint32_t(ti);
    }
    std::vector<BvhNode> nodes;
    if (soupCount)
        buildBvh(nodes, soup, order, 0, uint32_t(soupCount));
    auto slabHit = [](const glm::vec3& from, const glm::vec3& d, float maxT,
                      const glm::vec3& lo, const glm::vec3& hi) {
        float tmin = 0.f, tmax = maxT;
        for (int ax = 0; ax < 3; ++ax) {
            const float o = from[ax], dd = d[ax];
            if (std::abs(dd) < 1e-12f) {
                if (o < lo[ax] || o > hi[ax])
                    return false;
            } else {
                const float inv = 1.f / dd;
                float t1 = (lo[ax] - o) * inv, t2 = (hi[ax] - o) * inv;
                if (t1 > t2)
                    std::swap(t1, t2);
                tmin = std::max(tmin, t1);
                tmax = std::min(tmax, t2);
                if (tmin > tmax)
                    return false;
            }
        }
        return true;
    };
    parallelFor(m.verts.size(), [&](size_t vi) {
        // Per-thread scratch reused across vertices: the bucket unions below
        // dedupe by stamp instead of sort+unique (same triangle SETS - the
        // buried count and the ray minima are order-independent, so the AO
        // bytes are unchanged; the sort and per-vertex allocations were the
        // load tail on dense models: 30 s for the 105k-vert survivor).
        thread_local std::vector<uint32_t> seen;
        thread_local std::vector<uint32_t> above;
        thread_local uint32_t epoch = 0;
        if (seen.size() < triCount)
            seen.assign(triCount, 0u);
        if (epoch > std::numeric_limits<uint32_t>::max() - 4) {
            std::fill(seen.begin(), seen.end(), 0u);
            epoch = 0;
        }
        above.clear();
        GlbModel::Vertex& v = m.verts[vi];
        if (v.hair > 0.f) {
            v.ao = v.hair;
            return;
        }
        const glm::vec3 n = v.nrm;
        const glm::vec3 side = std::abs(n.y) < 0.99f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        const glm::vec3 t1 = glm::normalize(glm::cross(n, side)), t2 = glm::cross(n, t1);
        const glm::vec3 from = v.pos + n * 0.002f;
        // BURIED? Walking straight up from the point, every part it is inside
        // is left once more than it is entered. (The nudge keeps the ray off
        // shared edges.)
        // Not on a person: clothes, skin and hair are open sheets lying over
        // each other, and the count took whole patches that can be seen for
        // buried: black holes in the hair, hard dark patches on the shirt. The
        // rays below darken what really lies under something. (It was also the
        // slow part: a column through long hair holds thousands of triangles.)
        if (!m.jawPainted) {
            const glm::vec3 o = from + glm::vec3(1.1e-5f, 0.f, 0.7e-5f);
            const glm::ivec3 c = cellOf(o);
            ++epoch;
            for (int y = c.y; y < dim.y; ++y)
                for (uint32_t t : bucket[at({ c.x, y, c.z })]) {
                    if (seen[t] == epoch)
                        continue;
                    seen[t] = epoch;
                    above.push_back(t);
                }
            int inside = 0;
            for (uint32_t t : above) {
                const glm::vec3 a = m.verts[solid[t]].pos;
                const glm::vec3 e1 = m.verts[solid[t + 1]].pos - a,
                                e2 = m.verts[solid[t + 2]].pos - a;
                const float det = e1.z * e2.x - e1.x * e2.z; // also the face normal's y
                if (std::abs(det) < 1e-12f)
                    continue;
                const float px = o.x - a.x, pz = o.z - a.z;
                const float bu = (pz * e2.x - px * e2.z) / det;
                const float bv = (px * e1.z - pz * e1.x) / det;
                if (bu < 0.f || bv < 0.f || bu + bv > 1.f)
                    continue;
                if (a.y + bu * e1.y + bv * e2.y > o.y)
                    inside += det > 0.f ? 1 : -1;
            }
            if (inside > 0) {
                v.ao = 0.f;
                return;
            }
        }
        float closed = 0.f;
        for (int i = 0; i < kRays; ++i) {
            // cosine-weighted, evenly spread by the golden angle
            const float u = (float(i) + 0.5f) / float(kRays);
            const float r = std::sqrt(u), phi = float(i) * 2.39996323f;
            const glm::vec3 d = t1 * (r * std::cos(phi)) + t2 * (r * std::sin(phi)) +
                                n * std::sqrt(1.f - u);
            float nearest = kReach;
            int32_t stack[128];
            int sp = 0;
            if (!nodes.empty())
                stack[sp++] = 0;
            while (sp > 0) {
                const BvhNode& node = nodes[size_t(stack[--sp])];
                if (!slabHit(from, d, nearest, node.lo, node.hi))
                    continue;
                if (node.left < 0) {
                    for (int32_t ti = node.start; ti < node.start + node.count; ++ti) {
                        const TriSoup& s = soup[order[size_t(ti)]];
                        const glm::vec3& a = s.a;
                        const glm::vec3& e1 = s.e1;
                        const glm::vec3& e2 = s.e2;
                        const glm::vec3 p = glm::cross(d, e2);
                        const float det = glm::dot(e1, p);
                        if (std::abs(det) < 1e-10f)
                            continue;
                        const glm::vec3 sv = from - a;
                        const float bu = glm::dot(sv, p) / det;
                        if (bu < 0.f || bu > 1.f)
                            continue;
                        const glm::vec3 q = glm::cross(sv, e1);
                        const float bv = glm::dot(d, q) / det;
                        if (bv < 0.f || bu + bv > 1.f)
                            continue;
                        const float hit = glm::dot(e2, q) / det;
                        if (hit > 0.f && hit < nearest)
                            nearest = hit;
                    }
                } else {
                    stack[sp++] = node.right;
                    stack[sp++] = node.left;
                }
            }
            closed += 1.f - nearest / kReach; // a near surface closes more
        }
        v.ao = glm::clamp(1.f - closed / float(kRays), 0.f, 1.f);
    });
}

// Where baked shade is kept: VF_AO_CACHE (empty: nowhere), else the user's cache.
std::string occlusionCacheDir()
{
    if (const char* e = std::getenv("VF_AO_CACHE"))
        return e;
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
        return std::string(xdg) + "/voxelforge/ao";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::string(home) + "/.cache/voxelforge/ao";
    return {};
}

} // namespace

void bakeOcclusionCached(GlbModel& m, const std::string& dir)
{
    if (dir.empty()) {
        bakeOcclusion(m);
        return;
    }
    // FNV-1a over all the bake reads. Change bakeOcclusion: raise kBake.
    constexpr uint32_t kBake = 1;
    uint64_t key = 14695981039346656037ull;
    const auto mix = [&](const void* data, size_t bytes) {
        const auto* b = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i)
            key = (key ^ b[i]) * 1099511628211ull;
    };
    mix(&kBake, sizeof kBake);
    mix(&m.jawPainted, sizeof m.jawPainted);
    mix(&m.lo, sizeof m.lo);
    mix(&m.hi, sizeof m.hi);
    for (const GlbModel::Vertex& v : m.verts) {
        mix(&v.pos, sizeof v.pos);
        mix(&v.nrm, sizeof v.nrm);
        mix(&v.hair, sizeof v.hair);
    }
    mix(m.indices.data(), m.indices.size() * sizeof(uint32_t));
    const std::string file = dir + "/" + std::to_string(key) + ".ao";
    std::vector<float> ao(m.verts.size());
    const std::streamsize bytes = std::streamsize(ao.size() * sizeof(float));
    std::error_code ec;
    if (std::filesystem::file_size(file, ec) == uintmax_t(bytes) && !ec) {
        std::ifstream in(file, std::ios::binary);
        if (in.read(reinterpret_cast<char*>(ao.data()), bytes)) {
            for (size_t i = 0; i < ao.size(); ++i)
                m.verts[i].ao = ao[i];
            return;
        }
    }
    bakeOcclusion(m);
    for (size_t i = 0; i < ao.size(); ++i)
        ao[i] = m.verts[i].ao;
    std::filesystem::create_directories(dir, ec);
    const std::string tmp = worldfile::tempPathFor(file);
    bool written = false;
    {
        std::ofstream out(tmp, std::ios::binary);
        written = bool(out.write(reinterpret_cast<const char*>(ao.data()), bytes));
    }
    if (written)
        std::filesystem::rename(tmp, file, ec);
    if (!written || ec)
        std::filesystem::remove(tmp, ec);
}

bool makeGlbClothes(GlbModel model, float scale, const GlbActor& wearer, GlbActor& out)
{
    // Bone by bone, by name: she may have won some since the clothes were made
    // (the fingers of her right hand did), and those move nothing of them.
    const auto& hers = wearer.model.joints;
    if (hers.empty() || model.joints.empty())
        return false;
    std::vector<uint16_t> to;
    for (const GlbJoint& j : model.joints) {
        const auto at = std::find_if(hers.begin(), hers.end(), [&](const GlbJoint& h) { return h.name == j.name; });
        if (at == hers.end() || (at->parent < 0) != (j.parent < 0) ||
            (j.parent >= 0 && (size_t(j.parent) >= model.joints.size() ||
                               model.joints[size_t(j.parent)].name != hers[size_t(at->parent)].name)))
            return false;
        to.push_back(uint16_t(at - hers.begin()));
    }
    for (auto& v : model.verts)
        for (size_t k = 0; k < v.joint.size(); ++k) {
            if (v.joint[k] < to.size())
                v.joint[k] = to[v.joint[k]];
            else if (v.weight[k] > 0.f)
                return false;
            else
                v.joint[k] = 0;
        }
    out = GlbActor {};
    turn(model, glm::transpose(wearer.fileTurn) * glm::vec3(0.f, 0.f, 1.f));
    model.lo = glm::vec3(std::numeric_limits<float>::max());
    model.hi = -model.lo;
    for (auto& v : model.verts) {
        v.pos = (v.pos - wearer.origin) * scale;
        v.smile *= scale;
        model.lo = glm::min(model.lo, v.pos);
        model.hi = glm::max(model.hi, v.pos);
    }
    model.joints = hers; // (already put down and turned with her)
    if (wearer.rig.neck.ok)
        evenNeck(model); // (the straps lie on skin that it moved)
    bakeOcclusionCached(model, occlusionCacheDir());
    out.model = std::move(model);
    out.rig = wearer.rig;
    out.boneOfJoint = wearer.boneOfJoint;
    out.origin = wearer.origin;
    out.fileTurn = wearer.fileTurn;
    return true;
}

bool makeGlbActor(GlbModel model, float scale, GlbActor& out, std::string& err,
                  const glm::vec3* origin)
{
    out = GlbActor {};
    // Joints that all stand by themselves (a bag's strap, say) are no animal's:
    // no legs to look for, no front to turn it to.
    const bool loose = model.joints.size() > 1 &&
                       std::all_of(model.joints.begin(), model.joints.end(),
                                   [](const auto& j) { return j.parent < 0; });
    // A sea animal: no legs either, and it faces the way it was made (+z).
    const bool swims = std::any_of(model.joints.begin(), model.joints.end(), [](const auto& j) { return swimJoint(j.name); });
    const Chains chains = model.joints.empty() || loose || swims ? Chains {} : findChains(model);
    out.fileTurn = turnMatrix(chains.forward);
    turn(model, chains.forward);

    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
    for (const auto& v : model.verts) {
        lo = glm::min(lo, v.pos);
        hi = glm::max(hi, v.pos);
    }
    // the model's low corner goes to the origin - or the corner another look of
    // the same figure was put down by, so the two lie on each other
    const glm::vec3 corner = origin ? *origin : lo;
    out.origin = corner;
    for (auto& v : model.verts)
    {
        v.pos = (v.pos - corner) * scale;
        v.smile *= scale;
        v.part *= scale;
    }
    for (auto& j : model.joints)
        j.pos = (j.pos - corner) * scale;
    model.lo = (lo - corner) * scale;
    model.hi = (hi - corner) * scale;
    if (chains.legs.size() == 2)
        out.rig.neck = evenNeck(model);
    bakeOcclusionCached(model, occlusionCacheDir());
    out.model = std::move(model);
    const GlbModel& m = out.model;
    out.boneOfJoint.assign(m.joints.size(), 0);
    MicroRig& rig = out.rig;
    if (loose || swims) {
        rig.loose = loose;
        rig.swims = swims;
        rig.center = 0.5f * (m.lo + m.hi);
        for (size_t j = 0; j < m.joints.size(); ++j) {
            MicroBone bone;
            bone.id = uint32_t(j + 1);
            bone.name = m.joints[j].name;
            bone.a = m.joints[j].pos;
            bone.b = bone.a + glm::vec3(0.f, 0.02f, 0.f);
            bone.parent = m.joints[j].parent; // (-1 of a loose one)
            out.boneOfJoint[j] = int(j);
            rig.bones.push_back(bone);
        }
        return true;
    }
    if (chains.root < 0 || chains.legs.empty())
        return true; // nothing to walk with: it stands as modelled

    std::vector<int> mapped(m.joints.size(), -1);
    auto add = [&](int joint, BoneRole role, int parent, glm::vec3 tip) {
        MicroBone bone;
        bone.id = uint32_t(rig.bones.size() + 1);
        bone.name = m.joints[size_t(joint)].name;
        bone.a = m.joints[size_t(joint)].pos;
        bone.b = tip;
        if (glm::length(bone.b - bone.a) < 1e-3f)
            bone.b = bone.a + glm::vec3(0.f, 0.f, 0.02f);
        bone.radius = 0.05f * scale;
        bone.role = role;
        bone.parent = parent;
        mapped[size_t(joint)] = int(rig.bones.size());
        rig.bones.push_back(bone);
        return int(rig.bones.size()) - 1;
    };
    // the farthest point along `dir` among what a joint and its subtree carry
    auto reach = [&](int joint, glm::vec3 dir) {
        glm::vec3 tip = m.joints[size_t(joint)].pos;
        float far = 0.f;
        for (const auto& v : m.verts) {
            int j = v.weight[0] > 0.f ? int(v.joint[0]) : -1;
            while (j >= 0 && j != joint)
                j = m.joints[size_t(j)].parent;
            if (j < 0)
                continue;
            const float d = glm::dot(v.pos - m.joints[size_t(joint)].pos, dir);
            if (d > far) {
                far = d;
                tip = v.pos;
            }
        }
        return tip;
    };

    // The spine runs from the hind hips to the front hips, at the root's height.
    float back = std::numeric_limits<float>::max(), front = -back;
    glm::vec3 middle(0.f);
    for (const auto& leg : chains.legs) {
        const glm::vec3 hip = m.joints[size_t(leg[0])].pos;
        back = std::min(back, hip.z);
        front = std::max(front, hip.z);
        middle += hip / float(chains.legs.size());
    }
    const glm::vec3 rootPos = m.joints[size_t(chains.root)].pos;
    // A biped's root joint can sit at the ground (the rig's origin bone),
    // which would put the spine segment - the bank and bow pivot - at the
    // feet. The hips' height is the spine's height then.
    const float spineY = rootPos.y < m.lo.y + 0.25f * (m.hi.y - m.lo.y) ? middle.y : rootPos.y;
    {
        MicroBone spine;
        spine.id = 1;
        spine.name = m.joints[size_t(chains.root)].name;
        spine.a = glm::vec3(middle.x, spineY, back);
        spine.b = glm::vec3(middle.x, spineY, std::max(front, back + 0.05f));
        spine.radius = 0.15f * scale;
        spine.role = BoneRole::Spine;
        mapped[size_t(chains.root)] = 0;
        rig.bones.push_back(spine);
    }
    auto sole = [&](int joint, glm::vec3 hip) {
        const glm::vec3 low = reach(joint, glm::vec3(0.f, -1.f, 0.f));
        return glm::vec3(hip.x, low.y, hip.z);
    };
    std::vector<std::pair<int, int>> lowers; // (leg joint index, its upper bone)
    for (size_t l = 0; l < chains.legs.size(); ++l) {
        const auto& leg = chains.legs[l];
        const glm::vec3 tip = leg.size() > 1 ? m.joints[size_t(leg[1])].pos
                                             : sole(leg[0], m.joints[size_t(leg[0])].pos);
        const int bone = add(leg[0], BoneRole::Leg, 0, tip);
        rig.bones[size_t(bone)].legIndex = int(l);
        if (leg.size() > 1)
            lowers.push_back({ int(l), bone });
    }
    rig.legCount = int(chains.legs.size());
    int above = 0;
    for (size_t i = 0; i < chains.front.size(); ++i) {
        const int j = chains.front[i];
        const bool head = i + 1 == chains.front.size();
        const glm::vec3 tip = head ? reach(j, glm::vec3(0.f, 0.f, 1.f))
                                   : m.joints[size_t(chains.front[i + 1])].pos;
        above = add(j, head ? BoneRole::Head : BoneRole::Neck, above, tip);
    }
    if (chains.tail >= 0)
        add(chains.tail, BoneRole::Tail, 0, reach(chains.tail, glm::vec3(0.f, 0.f, -1.f)));
    // the lower legs come LAST, like a derived rig's (clip ids keep meaning)
    std::vector<int> shinBone(chains.legs.size(), -1);
    for (const auto& [l, upper] : lowers) {
        const auto& leg = chains.legs[size_t(l)];
        const int bone = add(leg[1], BoneRole::LowerLeg, upper,
                             sole(leg[1], m.joints[size_t(leg[1])].pos));
        rig.bones[size_t(bone)].legIndex = l;
        shinBone[l] = bone;
    }
    // ARMS last of all (bipeds): two links per arm hanging off the chest
    // bone, so clips can move hands independently of the torso. The
    // clavicle joint itself stays unmapped and folds to the chest by the
    // ancestor walk below.
    std::vector<std::pair<int, int>> wrists; // hand joint, its forearm bone
    for (const auto& arm : chains.arms) {
        if (arm.size() < 3)
            continue;
        const int parentJoint = m.joints[size_t(arm[0])].parent;
        const int parentBone = parentJoint >= 0 ? mapped[size_t(parentJoint)] : -1;
        if (parentBone < 0)
            continue;
        const int upper = add(arm[1], BoneRole::Arm, parentBone,
                              m.joints[size_t(arm[2])].pos);
        const int fore =
            add(arm[2], BoneRole::Arm, upper, reach(arm[2], glm::vec3(0.f, -1.f, 0.f)));
        if (arm.size() > 3)
            wrists.push_back({ arm[3], fore });
    }
    // FEET last (ankle compensation): the foot joint hangs off its shin, so
    // a clip can keep soles flat while the shin angle changes. Toe joints
    // fold to the foot by the ancestor walk below.
    for (size_t l = 0; l < chains.legs.size(); ++l) {
        const auto& leg = chains.legs[l];
        if (leg.size() < 3 || shinBone[l] < 0)
            continue;
        const glm::vec3 tip = leg.size() > 3
                                  ? m.joints[size_t(leg[3])].pos
                                  : reach(leg[2], glm::vec3(0.f, 0.f, 1.f));
        const int bone = add(leg[2], BoneRole::Foot, shinBone[l], tip);
        rig.bones[size_t(bone)].legIndex = int(l);
        rig.bones[size_t(bone)].radius = 0.06f * scale;
    }
    // KNEE helpers last: a short posterior segment at each knee, hanging off
    // the thigh. Clips rotate it by half the shin bend, so the skin about the
    // knee blends thigh -> helper -> shin instead of pinching between the
    // two capsules at deep flexion. The shin joint's own mapping is
    // restored below (add() overwrote it) so appearance lanes keep the shin.
    for (size_t l = 0; l < chains.legs.size(); ++l) {
        const auto& leg = chains.legs[l];
        if (leg.size() < 2 || shinBone[l] < 0)
            continue;
        int upper = -1;
        for (const auto& [ll, ub] : lowers)
            if (ll == int(l))
                upper = ub;
        if (upper < 0)
            continue;
        const glm::vec3 knee = m.joints[size_t(leg[1])].pos;
        const glm::vec3 tip = knee + glm::vec3(0.f, -0.55f, -0.85f) * (0.13f * scale);
        const int bone = add(leg[1], BoneRole::Knee, upper, tip);
        rig.bones[size_t(bone)].legIndex = int(l);
        rig.bones[size_t(bone)].radius = 0.05f * scale;
        mapped[size_t(leg[1])] = shinBone[l];
    }
    // HANDS very last, so every earlier bone keeps the id clips know it by
    // (and a clip that says nothing of them leaves them rigid with the arm).
    for (const auto& [hand, fore] : wrists) {
        const int bone = add(hand, BoneRole::Hand, fore,
                             reach(hand, glm::vec3(0.f, -1.f, 0.f)));
        rig.bones[size_t(bone)].radius = 0.04f * scale;
    }
    // FINGERS after the hands, where the file has joints for them: every joint
    // below a hand, each after the one it hangs from. All of a hand's or none,
    // as far as the table has room (a hand without them is one stiff piece).
    for (const auto& [hand, fore] : wrists) {
        std::vector<int> links { hand };
        for (size_t at = 0; at < links.size(); ++at)
            for (size_t i = 0; i < m.joints.size(); ++i)
                if (m.joints[i].parent == links[at])
                    links.push_back(int(i));
        if (rig.bones.size() + links.size() - 1 > size_t(kMicroMaxBones))
            continue;
        for (size_t at = 1; at < links.size(); ++at) {
            const int j = links[at];
            glm::vec3 tip = m.joints[size_t(j)].pos;
            for (size_t i = 0; i < m.joints.size(); ++i)
                if (m.joints[i].parent == j)
                    tip = m.joints[i].pos;
            if (tip == m.joints[size_t(j)].pos)
                tip = reach(j, tip - m.joints[size_t(m.joints[size_t(j)].parent)].pos);
            const int bone = add(j, BoneRole::Finger,
                                 mapped[size_t(m.joints[size_t(j)].parent)], tip);
            rig.bones[size_t(bone)].radius = 0.01f * scale;
        }
    }
    if (rig.bones.size() > size_t(kMicroMaxBones)) {
        // Degrade instead of dropping the whole model: bones are appended
        // spine-first and helpers last (arms/feet/knees), and every parent
        // precedes its children, so truncating the tail keeps every kept
        // bone's parent valid. Joints of dropped bones lose their mapping
        // and fold to the nearest kept ancestor in the walk below.
        for (int& mp : mapped)
            if (mp >= kMicroMaxBones)
                mp = -1;
        rig.bones.resize(size_t(kMicroMaxBones));
    }
    // every other joint moves with the nearest bone above it
    for (size_t i = 0; i < m.joints.size(); ++i) {
        int j = int(i);
        while (j >= 0 && mapped[size_t(j)] < 0)
            j = m.joints[size_t(j)].parent;
        out.boneOfJoint[i] = j >= 0 ? mapped[size_t(j)] : 0;
    }
    rig.center = glm::vec3(middle.x, spineY, middle.z);
    rig.length = rig.bones[0].b.z - rig.bones[0].a.z;
    return true;
}

std::vector<glm::ivec3> glbShell(const GlbModel& model, float cell)
{
    std::vector<glm::ivec3> out;
    if (!(cell > 0.f) || model.verts.empty())
        return out;
    const glm::ivec3 n = glm::max(glm::ivec3(1), glm::ivec3(glm::ceil(model.hi / cell)));
    std::vector<bool> seen(size_t(n.x) * size_t(n.y) * size_t(n.z), false);
    // the triangle's point nearest to p (Ericson, Real-Time Collision Detection 5.1.5)
    const auto nearest = [](glm::vec3 p, glm::vec3 a, glm::vec3 b, glm::vec3 c) {
        const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
        const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
        if (d1 <= 0.f && d2 <= 0.f)
            return a;
        const glm::vec3 bp = p - b;
        const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
        if (d3 >= 0.f && d4 <= d3)
            return b;
        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.f && d1 >= 0.f && d3 <= 0.f && d1 - d3 > 0.f)
            return a + ab * (d1 / (d1 - d3));
        const glm::vec3 cp = p - c;
        const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
        if (d6 >= 0.f && d5 <= d6)
            return c;
        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.f && d2 >= 0.f && d6 <= 0.f && d2 - d6 > 0.f)
            return a + ac * (d2 / (d2 - d6));
        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.f && d4 - d3 >= 0.f && d5 - d6 >= 0.f && (d4 - d3) + (d5 - d6) > 0.f)
            return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
        const float sum = va + vb + vc;
        return sum != 0.f ? a + ab * (vb / sum) + ac * (vc / sum) : a;
    };
    for (size_t t = 0; t + 2 < model.indices.size(); t += 3) {
        const glm::vec3 a = model.verts[model.indices[t]].pos, b = model.verts[model.indices[t + 1]].pos,
                        c = model.verts[model.indices[t + 2]].pos;
        const glm::ivec3 lo = glm::max(glm::ivec3(0), glm::ivec3(glm::floor(glm::min(a, glm::min(b, c)) / cell)) - 1);
        const glm::ivec3 hi = glm::min(n - 1, glm::ivec3(glm::floor(glm::max(a, glm::max(b, c)) / cell)) + 1);
        for (int z = lo.z; z <= hi.z; ++z)
            for (int y = lo.y; y <= hi.y; ++y)
                for (int x = lo.x; x <= hi.x; ++x) {
                    const size_t at = (size_t(z) * size_t(n.y) + size_t(y)) * size_t(n.x) + size_t(x);
                    if (seen[at])
                        continue;
                    const glm::vec3 p = (glm::vec3(x, y, z) + 0.5f) * cell;
                    const glm::vec3 d = p - nearest(p, a, b, c);
                    if (glm::dot(d, d) > cell * cell)
                        continue;
                    seen[at] = true;
                    out.emplace_back(x, y, z);
                }
    }
    return out;
}

void weatherGlbVertex(glm::vec3& colorFactor, float& rough, float y, glm::vec3 n,
                      float weathered)
{
    const float w = glm::clamp(weathered, 0.f, 1.f);
    if (w <= 0.f)
        return;
    // WET: seawater darkens everything and turns the surface specular. The
    // albedo texture carries the garment; this only scales the factor.
    colorFactor *= 1.f - 0.28f * w;
    rough = glm::mix(rough, 0.22f, 0.85f * w);
    // GRIME: sand contact low on the body, strongest on upward faces (dirt
    // settles) and fading by knee height. Matte again: dirt over sheen.
    const float band = glm::clamp((0.55f - y) / 0.55f, 0.f, 1.f);
    const float up = glm::clamp(n.y * 0.5f + 0.5f, 0.f, 1.f);
    const float g = band * (0.35f + 0.65f * up);
    colorFactor *= 1.f - 0.30f * w * g;
    rough = glm::mix(rough, 0.92f, w * g * 0.75f);
    colorFactor = glm::max(colorFactor, glm::vec3(0.f));
    rough = glm::clamp(rough, 0.f, 1.f);
}

std::vector<GlbGpuVertex> glbGpuVertices(const GlbActor& actor, glm::vec3 offset,
                                         float weathered)
{
    auto unorm = [](float f) { return uint32_t(std::lround(glm::clamp(f, 0.f, 1.f) * 255.f)); };
    auto snorm = [](float f) { return int8_t(std::lround(glm::clamp(f, -1.f, 1.f) * 127.f)); };
    std::vector<GlbGpuVertex> out;
    out.reserve(actor.model.verts.size());
    for (const auto& v : actor.model.verts) {
        GlbGpuVertex g;
        g.pos = v.pos + offset;
        glm::vec3 cf = v.color;
        float rf = v.rough;
        if (weathered > 0.f && v.hair <= 0.f)
            weatherGlbVertex(cf, rf, v.pos.y, v.nrm, weathered);
        // never fully closed: a seam between two parts must not turn black
        g.smile = { snorm(v.smile.x / kGlbSmileReach), snorm(v.smile.y / kGlbSmileReach),
                    snorm(v.smile.z / kGlbSmileReach), snorm(v.lip) };
        g.normal = { snorm(v.nrm.x), snorm(v.nrm.y), snorm(v.nrm.z),
                     snorm(glm::mix(0.55f, 1.f, v.ao)) };
        g.color = unorm(std::sqrt(std::max(cf.r, 0.f))) |
                  (unorm(std::sqrt(std::max(cf.g, 0.f))) << 8) |
                  (unorm(std::sqrt(std::max(cf.b, 0.f))) << 16) | (unorm(rf) << 24);
        g.uv = v.uv;
        g.face = { uint8_t(std::lround(v.jaw * 255.f)), uint8_t(std::lround(v.skin * 255.f)), uint8_t(std::lround(v.eye * 255.f)),
                   // 255: a grown strand only (fur_cards HAIR_STRAND), not the scalp layer;
                   // 77 (0.3): a hair shell (glb_mesh.vert's fringe); 140 (0.55): one whose
                   // picture runs along the hair (_SKIN 0), lit as hair
                   // 1..49: no hair, how her lips part in a smile (25: not at all)
                   uint8_t(v.hair > 0.10f    ? 255
                           : v.part != 0.f   ? 25 + std::lround(24.f * glm::clamp(v.part / kGlbPartReach, -1.f, 1.f))
                           : !v.shell        ? 0
                           : v.skin < 0.01f  ? 140
                                             : 77) };
        {
            const glm::vec3 t(v.tangent);
            const float tl = glm::length(t);
            if (tl > 1e-6f)
                g.tangent = { snorm(t.x / tl), snorm(t.y / tl), snorm(t.z / tl),
                              int8_t(v.tangent.w < 0.f ? -127 : 127) };
            else
                g.tangent = { 0, 0, 0, 127 };
        }
        if (!actor.rig.bones.empty()) {
            // two joints may fold into one bone: add them up
            float w[kMicroMaxBones] = {};
            for (int k = 0; k < 4; ++k)
                if (v.weight[size_t(k)] > 0.f)
                    w[actor.boneOfJoint[v.joint[size_t(k)]]] += v.weight[size_t(k)];
            // The hip of a person: below the joint the thigh takes over from the hips. The file leaves the hips a
            // quarter to a half of her as far as the middle of the thigh, which with 110 degrees at the hip (a
            // squat) stays behind and folds the thigh away to a thin sagging curve.
            const auto& bones = actor.rig.bones;
            if (std::any_of(bones.begin(), bones.end(), [](const MicroBone& b) { return b.role == BoneRole::Arm; }))
                for (size_t ti = 0; ti < bones.size(); ++ti) {
                    const MicroBone& thigh = bones[ti];
                    if (thigh.role != BoneRole::Leg || thigh.parent < 0 || w[ti] <= 0.f)
                        continue;
                    const glm::vec3 axis = thigh.b - thigh.a;
                    const float along = glm::dot(v.pos - thigh.a, axis) / glm::dot(axis, axis); // 0 hip, 1 knee
                    const glm::vec3 side = v.pos - thigh.a - axis * along;
                    const float off = glm::length(side);
                    // in front (+z) it takes over sooner: that is the top of the thigh in a squat, and behind
                    // it the crease of her hip; the seat at the back stretches over a long way
                    const float front = glm::smoothstep(-0.02f, 0.05f, side.z);
                    // (not what hangs beside the leg: her bag)
                    const float take = glm::smoothstep(glm::mix(0.05f, -0.08f, front), glm::mix(0.4f, 0.2f, front), along) *
                                       (1.f - glm::smoothstep(0.13f, 0.17f, off)) * w[size_t(thigh.parent)];
                    w[size_t(thigh.parent)] -= take;
                    w[ti] += take;
                }
            // The knee: the leg's own weight goes thigh -> helper -> shin in a short band about the joint,
            // by how far down the leg the vertex lies, so that each step turns by half the bend and the leg is
            // straight above and below. The file's thigh/shin split is not used there: it runs over 30 cm with
            // its middle below the knee, which bent her leg in one long curve like a hose.
            for (size_t hi = 0; hi < actor.rig.bones.size(); ++hi) {
                const MicroBone& hb = actor.rig.bones[hi];
                if (hb.role != BoneRole::Knee)
                    continue;
                const int thigh = hb.parent;
                int shin = -1;
                for (size_t bi = 0; bi < actor.rig.bones.size(); ++bi)
                    if (actor.rig.bones[bi].role == BoneRole::LowerLeg &&
                        actor.rig.bones[bi].parent == thigh)
                        shin = int(bi);
                if (thigh < 0 || shin < 0)
                    continue;
                const float leg = w[size_t(thigh)] + w[size_t(shin)];
                if (leg <= 0.f)
                    continue;
                // NOTE: actor.rig segments are in the model's own frame, so
                // this is measured against v.pos, not g.pos (+offset).
                const glm::vec3 above = hb.a - actor.rig.bones[size_t(thigh)].a;
                const glm::vec3 below = actor.rig.bones[size_t(shin)].b - hb.a;
                const glm::vec3 down = glm::normalize(glm::normalize(above) + glm::normalize(below));
                const float band = 0.22f * glm::length(above); // each way from the joint
                const float s = glm::smoothstep(-band, band, glm::dot(v.pos - hb.a, down));
                w[size_t(thigh)] = leg * std::max(1.f - 2.f * s, 0.f);
                w[size_t(shin)] = leg * std::max(2.f * s - 1.f, 0.f);
                w[hi] = leg - w[size_t(thigh)] - w[size_t(shin)];
            }
            // Top 4 BY WEIGHT (the shader renormalizes): picking by bone
            // index would drop the appended-last helpers (shin/knee) exactly
            // where a vertex touches the most bones.
            int order[kMicroMaxBones];
            int cnt = 0;
            for (int b = 0; b < kMicroMaxBones; ++b)
                if (w[b] > 1.f / 255.f)
                    order[cnt++] = b;
            std::sort(order, order + cnt,
                      [&](int a, int b) { return w[a] > w[b]; });
            int slot = 0;
            for (int k = 0; k < cnt && slot < 4; ++k) {
                const int b = order[k];
                g.bone[size_t(slot)] = uint8_t(b);
                g.weight[size_t(slot)] = uint8_t(unorm(w[b]));
                ++slot;
            }
        }
        out.push_back(g);
    }
    return out;
}

std::shared_ptr<const GlbTexture> glbAlbedoTexture(const GlbModel& model)
{
    for (int t : model.materialAlbedo)
        if (t >= 0 && size_t(t) < model.textures.size())
            return model.textures[size_t(t)];
    return nullptr;
}

int glbVariantIndex(const GlbModel& model, const std::string& name)
{
    for (size_t i = 0; i < model.variants.size(); ++i)
        if (model.variants[i].name == name)
            return int(i);
    return -1;
}

std::array<glm::vec4, 2> glbLidPicture(const GlbModel& model)
{
    const GlbJoint *left = nullptr, *right = nullptr;
    for (const GlbJoint& j : model.joints) {
        left = j.name == "eye_l" ? &j : left;
        right = j.name == "eye_r" ? &j : right;
    }
    std::array<glm::vec4, 2> out {};
    if (!left || !right || glm::distance(left->pos, right->pos) < 1e-4f)
        return out;
    const float mm = glm::distance(left->pos, right->pos) / 67.f;
    const glm::vec3 across = glm::normalize(right->pos - left->pos);
    // a straight line through (l, u) and one through (h, v)
    struct Line {
        double n = 0, x = 0, y = 0, xx = 0, xy = 0;
        void add(double a, double b) { n += 1, x += a, y += b, xx += a * a, xy += a * b; }
        glm::vec2 fit() const
        {
            const double d = n * xx - x * x;
            const double k = d > 1e-9 ? (n * xy - x * y) / d : 0.0;
            return n > 0 ? glm::vec2(float((y - k * x) / n), float(k)) : glm::vec2(0.f);
        }
    };
    std::array<Line, 2> u, v;
    for (const GlbModel::Vertex& p : model.verts) {
        if (p.eye < 0.25f || p.eye > 0.75f)
            continue;
        const size_t e = glm::distance(p.pos, left->pos) < glm::distance(p.pos, right->pos) ? 0 : 1;
        const glm::vec3 d = (p.pos - (e == 0 ? left : right)->pos) / mm;
        u[e].add(glm::dot(d, across), p.uv.x);
        v[e].add(d.y, p.uv.y);
    }
    for (size_t e = 0; e < 2; ++e)
        out[e] = glm::vec4(u[e].fit(), v[e].fit());
    return out;
}

std::shared_ptr<const GlbTexture> glbNormalTexture(const GlbModel& model)
{
    for (int t : model.materialNormal)
        if (t >= 0 && size_t(t) < model.textures.size())
            return model.textures[size_t(t)];
    return nullptr;
}
std::shared_ptr<const GlbTexture> glbOrmTexture(const GlbModel& model)
{
    for (int t : model.materialOrm)
        if (t >= 0 && size_t(t) < model.textures.size())
            return model.textures[size_t(t)];
    return nullptr;
}

} // namespace vf::voxel
