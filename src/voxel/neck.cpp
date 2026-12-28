#include "voxel/neck.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace vf::voxel {

namespace {
// Heights and widths in lengths of the way from the chest's joint to the neck's.
constexpr float kLow = 0.20f, kHigh = 0.81f;  // the neck begins and ends so far above the chest's joint
constexpr float kBack = 0.05f;                // its middle, before the neck's joint
constexpr float kThick = 0.30f;               // beyond this from its middle the shoulders begin,
constexpr float kShoulder = 0.90f;            // up to this height
constexpr float kThroat = 0.53f;              // the throat's front: before it hangs the chin
constexpr float kReach = 1.08f;               // no skin farther out is touched
constexpr float kLowPivot = -0.05f, kHighPivot = 0.12f; // the neck leans forward from its foot to the skull

float smooth(float t) { return t * t * (3.f - 2.f * t); }
} // namespace

NeckPivots evenNeck(GlbModel& model)
{
    const auto named = [&](const char* name) {
        for (size_t j = 0; j < model.joints.size(); ++j)
            if (model.joints[j].name == name)
                return int(j);
        return -1;
    };
    const int chest = named("chest"), neck = named("neck"), head = named("head");
    if (chest < 0 || neck < 0 || head < 0 || model.joints[size_t(neck)].parent != chest ||
        model.joints[size_t(head)].parent != neck)
        return {};
    const glm::vec3 from = model.joints[size_t(chest)].pos, at = model.joints[size_t(neck)].pos;
    const float unit = at.y - from.y;
    if (unit < 1e-3f)
        return {};
    std::vector<bool> ofHead(model.joints.size(), false);
    for (size_t j = 0; j < model.joints.size(); ++j)
        for (int up = int(j); up >= 0 && !ofHead[j]; up = model.joints[size_t(up)].parent)
            ofHead[j] = up == head;

    for (GlbModel::Vertex& v : model.verts) {
        if (v.shell)
            continue; // (hair hangs as it was combed)
        const glm::vec3 p = (v.pos - glm::vec3(at.x, from.y, at.z)) / unit;
        if (p.y < -0.28f || p.y > 1.13f || std::hypot(p.x, p.z - kBack) > kReach)
            continue;
        // how far up the neck this skin is: 0 chest .. 1 head
        const float out = std::hypot(p.x, std::min(0.f, p.z - kBack));
        const float height = p.y - std::max(0.f, out - kThick) * std::clamp((kShoulder - p.y) / 0.34f, 0.f, 1.f) +
                             0.9f * std::max(0.f, p.z - kThroat);
        const float t = std::clamp((height - kLow) / (kHigh - kLow), 0.f, 1.f);
        const float up = glm::mix(t, smooth(t), 0.65f);
        const float share[3] = { std::max(0.f, 1.f - 2.f * up), up < 0.5f ? 2.f * up : 2.f - 2.f * up,
                                 std::max(0.f, 2.f * up - 1.f) };
        // chest and head share theirs with the joints that held this skin beside them
        std::array<std::pair<float, int>, 12> held {};
        size_t n = 0;
        const auto part = [&](bool wanted, int otherwise, float amount) {
            float sum = 0.f;
            for (size_t k = 0; k < 4; ++k)
                if (v.weight[k] > 0.f && int(v.joint[k]) != neck && ofHead[v.joint[k]] == wanted)
                    sum += v.weight[k];
            if (amount <= 0.f)
                return;
            if (sum < 1e-3f) {
                held[n++] = { amount, otherwise };
                return;
            }
            for (size_t k = 0; k < 4; ++k)
                if (v.weight[k] > 0.f && int(v.joint[k]) != neck && ofHead[v.joint[k]] == wanted)
                    held[n++] = { amount * v.weight[k] / sum, int(v.joint[k]) };
        };
        part(false, chest, share[0]);
        part(true, head, share[2]);
        if (share[1] > 0.f)
            held[n++] = { share[1], neck };
        std::sort(held.begin(), held.begin() + long(n), [](const auto& a, const auto& b) { return a.first > b.first; });
        n = std::min<size_t>(n, 4);
        float sum = 0.f;
        for (size_t k = 0; k < n; ++k)
            sum += held[k].first;
        for (size_t k = 0; k < 4; ++k) {
            v.weight[k] = k < n ? held[k].first / sum : 0.f;
            v.joint[k] = k < n ? uint16_t(held[k].second) : uint16_t(0);
        }
    }
    NeckPivots turns;
    turns.ok = true;
    turns.neck = glm::vec3(at.x, from.y + kLow * unit, at.z + kLowPivot * unit);
    turns.head = glm::vec3(at.x, from.y + kHigh * unit, at.z + kHighPivot * unit);
    return turns;
}

} // namespace vf::voxel
