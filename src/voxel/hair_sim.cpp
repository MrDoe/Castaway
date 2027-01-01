#include "voxel/hair_sim.hpp"

#include "voxel/glb_mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>

namespace vf::voxel {

namespace {

constexpr float kStep = 1.f / 360.f; // s: small steps, one sweep each
constexpr float kGravity = 9.81f;
// B per unit mass (1/s^2): over the skull the hair holds its place, below it
// is limp against gravity and keeps only its waves
constexpr float kStiffRoot = 2e6f, kStiffTip = 2e4f;
constexpr float kCut = 0.25f; // m in one call: a cut, not a movement

// out of a capsule, no further than the groom itself keeps from its middle
void keepOut(glm::vec3& p, const glm::vec3& groomed, const HairBody::Capsule& c)
{
    const glm::vec3 axis = c.b - c.a;
    const float len2 = glm::dot(axis, axis);
    auto nearest = [&](const glm::vec3& q) {
        return c.a + axis * (len2 > 0.f ? std::clamp(glm::dot(q - c.a, axis) / len2, 0.f, 1.f) : 0.f);
    };
    const glm::vec3 from = p - nearest(p);
    const float d = glm::length(from);
    const float allowed = std::min(c.r, glm::distance(groomed, nearest(groomed)));
    if (d < allowed && d > 1e-6f)
        p += from * ((allowed - d) / d);
}

} // namespace

void HairSim::reset(const std::vector<glm::vec3>& target)
{
    m_x = m_target = target;
    m_v.assign(target.size(), glm::vec3(0.f));
    m_bend = m_owed = 0.f;
}

void HairSim::step(const std::vector<glm::vec3>& target, const HairForces& forces, const HairBody& body, float dt)
{
    if (target.size() != m_target.size()) {
        reset(target);
        return;
    }
    for (size_t k = 0; k < target.size(); k += kHairPoints)
        if (glm::distance(target[k], m_target[k]) > kCut) {
            reset(target);
            return;
        }
    // fixed steps, the roots moving evenly through them; the whole of a slow frame (else her head
    // outruns the hair), up to the 0.1 s the game itself counts for one
    m_owed = std::min(m_owed + dt, 0.1f);
    const int steps = int(m_owed / kStep + 0.5f);
    const std::vector<glm::vec3> from = m_target;
    std::vector<glm::vec3> at(target.size());
    for (int s = 1; s <= steps; ++s) {
        for (size_t i = 0; i < target.size(); ++i)
            at[i] = glm::mix(from[i], target[i], float(s) / float(steps));
        substep(at, forces, body, kStep);
        m_target = at;
    }
    m_owed -= float(steps) * kStep;
}

void HairSim::substep(const std::vector<glm::vec3>& target, const HairForces& forces, const HairBody& body, float h)
{
    const float kept = std::exp(-forces.friction * h);
    m_bend = 0.f;
    for (size_t k = 0; k + kHairPoints <= m_x.size(); k += kHairPoints) {
        glm::vec3* x = m_x.data() + k;
        glm::vec3* v = m_v.data() + k;
        const glm::vec3* t = target.data() + k;
        glm::vec3 p[kHairPoints];
        p[0] = t[0]; // the root rides her head
        const glm::vec3 carried = (t[0] - x[0]) / h; // her head's own speed: the air drag is felt against it
        // (the wind takes one lock a little before and more than the next)
        const float flutter = 1.f + 0.5f * std::sin(5.3f * forces.time + 1.7f * float(k / kHairPoints));
        const glm::vec3 push = forces.gravityChange + forces.wind * flutter;
        for (int i = 1; i < kHairPoints; ++i) {
            const glm::vec3 astray = t[i] - x[i]; // from where it was styled
            m_bend += 0.5f * forces.hold * glm::dot(astray, astray);
            v[i] = carried + (v[i] - carried + (push + astray * forces.hold) * h) * kept;
            p[i] = x[i] + v[i] * h;
        }
        // one sweep root to tip
        for (int i = 0; i < kHairPoints - 1; ++i) {
            // B (u - u0): the lock's curvature at point i against the groom's.
            // At the root the missing point above is the groom's, so the hair
            // leaves the skin the way it grows
            const glm::vec3 prevGroom = i > 0 ? t[i - 1] : 2.f * t[0] - t[1];
            const glm::vec3 prev = i > 0 ? p[i - 1] : prevGroom;
            const glm::vec3 u = prev - 2.f * p[i] + p[i + 1];
            const glm::vec3 u0 = prevGroom - 2.f * t[i] + t[i + 1];
            const glm::vec3 bent = u - u0;
            const float along = float(i) / float(kHairPoints - 1);
            const float B = glm::mix(kStiffRoot, kStiffTip, glm::smoothstep(0.05f, 0.3f, along));
            m_bend += 0.5f * B * glm::dot(bent, bent);
            const float wPrev = i > 1 ? 1.f : 0.f, wHere = i > 0 ? 1.f : 0.f; // the root is held
            const glm::vec3 push_ = bent / (wPrev + 4.f * wHere + 1.f + 1.f / (B * h * h));
            if (i > 1)
                p[i - 1] -= wPrev * push_;
            if (i > 0)
                p[i] += 2.f * wHere * push_;
            p[i + 1] -= push_;
        }
        for (int i = 1; i < kHairPoints; ++i) { // its length, shared by both ends of a piece
            const glm::vec3 along = p[i] - p[i - 1];
            const float d = glm::length(along), len = glm::distance(t[i], t[i - 1]);
            if (d > 1e-6f) {
                const glm::vec3 stretch = along * ((d - len) / d);
                p[i] -= stretch * (i > 1 ? 0.5f : 1.f);
                if (i > 1)
                    p[i - 1] += stretch * 0.5f;
            }
            for (const HairBody::Capsule& c : body.capsules)
                keepOut(p[i], t[i], c);
            p[i].y = std::max(p[i].y, std::min(body.floor, t[i].y));
        }
        x[0] = p[0];
        v[0] = glm::vec3(0.f);
        for (int i = 1; i < kHairPoints; ++i)
            v[i] = (p[i] - x[i]) / h;
        // what the sweep left of stretch is taken out of the places, not the speeds
        for (int i = 1; i < kHairPoints; ++i) {
            const glm::vec3 along = p[i] - x[i - 1];
            const float d = glm::length(along), len = glm::distance(t[i], t[i - 1]);
            x[i] = d > 1e-6f ? x[i - 1] + along * (len / d) : x[i - 1];
        }
    }
}

glm::vec3 HairSim::offset(int guide, int point) const
{
    const size_t i = size_t(guide) * kHairPoints + size_t(point);
    return i < m_x.size() ? m_x[i] - m_target[i] : glm::vec3(0.f);
}

float HairSim::energy() const
{
    float e = m_bend;
    for (const glm::vec3& v : m_v)
        e += 0.5f * glm::dot(v, v);
    return e;
}

glm::vec3 hairPush(const glm::vec3& groomDown)
{
    // Upright, the push cancels the gravity she was styled under, so the groom
    // stays as made. That must fade as her head tips: cancelling a gravity that
    // now points elsewhere would pull the hair towards the top of her head.
    const glm::vec3 down(0.f, -1.f, 0.f);
    const float held = std::max(0.f, glm::dot(groomDown, down));
    return kGravity * (down - groomDown * (held * held * held * held));
}

float hairFriction() { return 16.f; } // well damped: more looks like low gravity

float hairHold(const glm::vec3& groomDown)
{
    const float held = std::max(0.f, glm::dot(groomDown, glm::vec3(0.f, -1.f, 0.f)));
    return glm::mix(20.f, 350.f, held * held * held * held);
}

namespace {

bool isHair(const GlbGpuVertex& v) { return v.face[3] == 77 || v.face[3] == 140; }
bool isStrip(const GlbGpuVertex& v) { return isHair(v) && v.tangent[3] < 0 && v.uv.y >= 0.85f - 1e-4f; }

float stripAlong(const GlbGpuVertex& v)
{
    const float rows = (v.uv.y - 0.85f) / 0.05f;
    return std::clamp((rows - std::floor(rows + 1e-4f)) / 0.95f, 0.f, 1.f);
}

// the weights of the three nearest of some (distance squared, guide), and the link
glm::uvec2 linked(std::vector<std::pair<float, int>>& near, float along)
{
    const size_t n = std::min<size_t>(3, near.size());
    std::partial_sort(near.begin(), near.begin() + std::ptrdiff_t(n), near.end());
    float w[3] {}, sum = 0.f;
    for (size_t k = 0; k < n; ++k) {
        const float d2 = near[k].first + 1e-5f;
        sum += w[k] = 1.f / (d2 * d2);
    }
    uint32_t guides = 0, weights = 0, left = 255;
    for (size_t k = n; k-- > 0;) {
        const uint32_t q = k == 0 ? left : uint32_t(std::lround(255.f * w[k] / sum));
        left -= std::min(left, q);
        weights |= q << (8 * k);
        guides |= uint32_t(near[k].second) << (8 * k);
    }
    return { guides | (uint32_t(std::lround(std::clamp(along, 0.f, 1.f) * 255.f)) << 24), weights };
}

} // namespace

static std::vector<glm::uvec2> linkHair(const HairBinding& bind, const std::vector<GlbGpuVertex>& verts)
{
    std::vector<glm::uvec2> links(verts.size(), glm::uvec2(0));
    std::vector<std::pair<float, int>> near;
    for (size_t i = 0; i < verts.size(); ++i) { // the nearest points of the nearest guides
        if (!isHair(verts[i]))
            continue;
        near.clear();
        float best = 1e30f, along = 0.f;
        for (int g = 0; g < bind.guides(); ++g) {
            float mine = 1e30f;
            int at = 0;
            for (int p = 0; p < kHairPoints; ++p) {
                const glm::vec3 x = verts[i].pos - bind.rest[size_t(g * kHairPoints + p)];
                const float d = glm::dot(x, x);
                if (d < mine)
                    mine = d, at = p;
            }
            near.emplace_back(mine, g);
            if (mine < best)
                best = mine, along = float(at) / float(kHairPoints - 1);
        }
        if (!near.empty())
            links[i] = linked(near, along);
    }
    return links;
}

HairBinding bindHair(const std::vector<GlbGpuVertex>& verts, const std::vector<uint32_t>& indices, int maxGuides)
{
    HairBinding out;
    out.links.assign(verts.size(), glm::uvec2(0));
    // the strips: vertices joined by triangles
    std::vector<uint32_t> root(verts.size());
    std::iota(root.begin(), root.end(), 0u);
    auto find = [&](uint32_t i) {
        while (root[i] != i)
            i = root[i] = root[root[i]];
        return i;
    };
    for (size_t t = 0; t + 2 < indices.size(); t += 3)
        if (isStrip(verts[indices[t]]) && isStrip(verts[indices[t + 1]]) && isStrip(verts[indices[t + 2]]))
            for (int k = 1; k < 3; ++k)
                root[find(indices[t + size_t(k)])] = find(indices[t]);
    std::map<uint32_t, std::vector<uint32_t>> strips;
    for (uint32_t i = 0; i < verts.size(); ++i)
        if (isStrip(verts[i]))
            strips[find(i)].push_back(i);

    // each strip's middle line at the guides' points
    struct Strip {
        const std::vector<uint32_t>* verts;
        std::array<glm::vec3, kHairPoints> line;
    };
    std::vector<Strip> lines;
    for (auto& [first, members] : strips) {
        std::map<int, std::pair<glm::vec3, int>> rows; // by thousandths along
        for (uint32_t i : members) {
            auto& r = rows[int(std::lround(stripAlong(verts[i]) * 1000.f))];
            r.first += verts[i].pos;
            ++r.second;
        }
        if (rows.size() < 2)
            continue;
        Strip st { &members, {} };
        for (int p = 0; p < kHairPoints; ++p) {
            const float at = 1000.f * float(p) / float(kHairPoints - 1);
            auto hi = rows.lower_bound(int(std::lround(at)));
            if (hi == rows.end())
                --hi;
            auto lo = hi == rows.begin() ? hi : std::prev(hi);
            const glm::vec3 a = lo->second.first / float(lo->second.second), b = hi->second.first / float(hi->second.second);
            const float f = hi->first > lo->first ? std::clamp((at - float(lo->first)) / float(hi->first - lo->first), 0.f, 1.f) : 0.f;
            st.line[size_t(p)] = glm::mix(a, b, f);
        }
        lines.push_back(st);
    }
    if (lines.empty() || maxGuides < 1)
        return out;

    // the guides: strips as unlike each other as can be (farthest point first)
    auto apart = [](const Strip& a, const Strip& b) {
        float d = 0.f;
        for (int p : { 0, kHairPoints / 2, kHairPoints - 1 }) {
            const glm::vec3 x = a.line[size_t(p)] - b.line[size_t(p)];
            d += glm::dot(x, x) / 3.f;
        }
        return d;
    };
    const int count = std::min({ maxGuides, 255, int(lines.size()) });
    std::vector<size_t> chosen { 0 };
    std::vector<float> nearest(lines.size(), 1e30f);
    while (int(chosen.size()) < count) {
        size_t far = 0;
        for (size_t i = 0; i < lines.size(); ++i) {
            nearest[i] = std::min(nearest[i], apart(lines[i], lines[chosen.back()]));
            if (nearest[i] > nearest[far])
                far = i;
        }
        chosen.push_back(far);
    }
    for (size_t g : chosen)
        for (int p = 0; p < kHairPoints; ++p) {
            const glm::vec3 at = lines[g].line[size_t(p)];
            uint32_t best = (*lines[g].verts)[0];
            for (uint32_t i : *lines[g].verts)
                if (glm::distance(verts[i].pos, at) < glm::distance(verts[best].pos, at))
                    best = i;
            out.rest.push_back(at);
            out.source.push_back(best);
        }

    std::vector<std::pair<float, int>> near;
    for (const Strip& st : lines) { // a strip moves as one lock
        near.clear();
        for (size_t g = 0; g < chosen.size(); ++g)
            near.emplace_back(apart(st, lines[chosen[g]]), int(g));
        const glm::uvec2 link = linked(near, 0.f);
        for (uint32_t i : *st.verts)
            out.links[i] = { link.x | (uint32_t(std::lround(stripAlong(verts[i]) * 255.f)) << 24), link.y };
    }
    const std::vector<glm::uvec2> under = linkHair(out, verts); // the layer under them
    for (size_t i = 0; i < verts.size(); ++i)
        if (!isStrip(verts[i]))
            out.links[i] = under[i];
    return out;
}

glm::vec3 hairWind(float headingDeg, float strength, float seconds)
{
    const float a = glm::radians(headingDeg);
    const float gust = 0.9f + 0.4f * std::sin(0.9f * seconds) + 0.3f * std::sin(2.7f * seconds + 1.f);
    return glm::vec3(std::cos(a), 0.f, std::sin(a)) * (6.f * strength * gust);
}

} // namespace vf::voxel
