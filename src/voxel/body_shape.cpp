#include "voxel/body_shape.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/quaternion.hpp>

namespace vf::voxel {

namespace {

// m, how thick an arm is, less what gives way where it lies against a body
constexpr float kUpperArm = 0.022f, kForearm = 0.026f, kWrist = 0.02f, kHand = 0.012f;
constexpr float kPi = 3.14159265f;
constexpr float kElbowRoom = 1.4f;    // rad, how far an elbow turns from where it points by itself
constexpr float kTouch = 0.006f;      // m, this deep is only touching
constexpr float kSoon = 0.022f;       // m, this deep for a moment, while the arm eases out, nobody sees
constexpr float kFreeUpper = 0.45f; // this share of the upper arm belongs to the shoulder

glm::mat3 turnOnto(const glm::vec3& from, const glm::vec3& to)
{
    if (glm::length(from) < 1e-6f || glm::length(to) < 1e-6f)
        return glm::mat3(1.f);
    const glm::vec3 a = glm::normalize(from), b = glm::normalize(to), axis = glm::cross(a, b);
    const float s = glm::length(axis), c = glm::dot(a, b);
    return s < 1e-6f ? glm::mat3(1.f) : glm::mat3_cast(glm::angleAxis(std::atan2(s, c), axis / s));
}

struct Joints {
    glm::vec3 shoulder, elbow, wrist, palm; // palm: from the wrist to the middle of the hand
};

// The deepest place of the arm.
float armDepth(const std::vector<BodyNow>& bodies, const Joints& j, glm::vec3* out, int* where = nullptr)
{
    float worst = 0.f;
    const auto test = [&](const glm::vec3& p, float radius) {
        glm::vec3 way(0.f);
        int bone = -1;
        const float d = depthInBodies(bodies, p, radius, &way, &bone);
        if (d > worst) {
            worst = d;
            if (where)
                *where = bone;
            if (out)
                *out = way;
        }
    };
    for (int k = 0; k <= 4; ++k)
        test(glm::mix(j.shoulder, j.elbow, kFreeUpper + (1.f - kFreeUpper) * float(k) / 4.f), kUpperArm);
    for (int k = 1; k <= 7; ++k)
        test(glm::mix(j.elbow, j.wrist, float(k) / 7.f), glm::mix(kForearm, kWrist, float(k) / 7.f));
    test(j.wrist + j.palm, kHand);
    return worst;
}

// The elbow with the wrist at `wrist`, bent towards `side` and swung by `angle`.
glm::vec3 elbowAt(const glm::vec3& shoulder, const glm::vec3& wrist, const glm::vec3& side, float upper, float fore,
                  float angle)
{
    const glm::vec3 to = wrist - shoulder;
    const float len = std::max(glm::length(to), 1e-4f);
    const glm::vec3 dir = to / len;
    const float cosA = std::clamp((upper * upper + len * len - fore * fore) / (2.f * upper * len), -1.f, 1.f);
    glm::vec3 s = side - dir * glm::dot(side, dir);
    s = glm::length(s) > 1e-5f ? glm::normalize(s) : glm::normalize(glm::cross(dir, glm::vec3(0.31f, 0.2f, 0.93f)));
    s = s * std::cos(angle) + glm::cross(dir, s) * std::sin(angle);
    return shoulder + dir * (upper * cosA) + s * (upper * std::sqrt(std::max(0.f, 1.f - cosA * cosA)));
}

} // namespace

BodyShape bodyShapeOf(const GlbActor& actor, const glm::vec3& offset)
{
    BodyShape shape;
    const std::vector<MicroBone>& bones = actor.rig.bones; // (not yet placed)
    if (!armBonesOf(actor.rig, false).ok() || !armBonesOf(actor.rig, true).ok())
        return shape;
    std::vector<std::vector<glm::vec3>> of(bones.size());
    for (const GlbModel::Vertex& v : actor.model.verts) {
        if (v.hair > 0.f || v.shell || v.eye > 0.5f)
            continue;
        // the bone it follows most (several joints may hang on one)
        int most = -1;
        float weight = 0.f;
        for (size_t k = 0; k < 4; ++k) {
            const int bone = size_t(v.joint[k]) < actor.boneOfJoint.size() ? actor.boneOfJoint[size_t(v.joint[k])] : -1;
            float sum = 0.f;
            for (size_t q = 0; q < 4; ++q)
                if (size_t(v.joint[q]) < actor.boneOfJoint.size() && actor.boneOfJoint[size_t(v.joint[q])] == bone)
                    sum += v.weight[q];
            if (bone >= 0 && sum > weight)
                most = bone, weight = sum;
        }
        if (most >= 0 && size_t(most) < of.size())
            of[size_t(most)].push_back(v.pos);
    }
    for (size_t k = 0; k < bones.size(); ++k) {
        const BoneRole role = bones[k].role;
        // (Neck: every link of the back above the hips)
        if ((role != BoneRole::Spine && role != BoneRole::Neck && role != BoneRole::Head && role != BoneRole::Leg) ||
            of[k].size() < 40)
            continue;
        std::vector<glm::vec3>& at = of[k];
        float low = 1e9f, high = -1e9f;
        for (const glm::vec3& p : at)
            low = std::min(low, p.y), high = std::max(high, p.y);
        BodyPart part;
        part.bone = int(k);
        part.role = role;
        part.low = low + offset.y;
        const int n = std::max(1, int(std::ceil((high - low) / part.step)));
        std::vector<std::vector<float>> xs(size_t(n) + 1), zs(size_t(n) + 1);
        for (const glm::vec3& p : at) { // (each counts for the slices above and below it)
            const float s = (p.y - low) / part.step;
            for (const int i : { int(std::floor(s)), int(std::floor(s)) + 1 })
                if (i >= 0 && i <= n) {
                    xs[size_t(i)].push_back(p.x);
                    zs[size_t(i)].push_back(p.z);
                }
        }
        part.slices.resize(size_t(n) + 1);
        const auto span = [](std::vector<float>& v) { // without the few that stick out: a buckle, a pouch
            std::sort(v.begin(), v.end());
            const size_t cut = v.size() / 33;
            return glm::vec2(v[cut], v[v.size() - 1 - cut]);
        };
        std::vector<bool> known(size_t(n) + 1, false);
        for (size_t i = 0; i <= size_t(n); ++i) {
            if (xs[i].size() < 8)
                continue;
            const glm::vec2 x = span(xs[i]), z = span(zs[i]);
            part.slices[i] = { { 0.5f * (x.x + x.y) + offset.x, 0.5f * (z.x + z.y) + offset.z },
                               { 0.5f * (x.y - x.x), 0.5f * (z.y - z.x) } };
            known[i] = true;
        }
        // where the mesh has no points, as thick as the nearest slice that has
        for (size_t i = 0; i <= size_t(n); ++i)
            for (size_t d = 1; !known[i] && d <= size_t(n); ++d) {
                const size_t j = i >= d && known[i - d] ? i - d : i + d <= size_t(n) && known[i + d] ? i + d : i;
                if (j != i) {
                    part.slices[i] = part.slices[j];
                    break;
                }
            }
        shape.push_back(std::move(part));
    }
    return shape;
}

float depthInBodies(const std::vector<BodyNow>& bodies, const glm::vec3& point, float radius, glm::vec3* out, int* where)
{
    float worst = 0.f;
    for (const BodyNow& body : bodies) {
        const glm::vec3 there = body.turn * point + body.shift;
        for (const BodyPart& part : *body.shape) {
            const size_t k = size_t(part.bone);
            if (k >= body.rot->size() || k >= body.xform->size())
                continue;
            const glm::mat3& R = (*body.rot)[k];
            const glm::vec3 p = glm::transpose(R) * (there - (*body.xform)[k]); // at rest
            const float s = (p.y - part.low) / part.step;
            if (s < 0.f || s > float(part.slices.size() - 1))
                continue;
            const size_t i = std::min(size_t(s), part.slices.size() - 1), j = std::min(i + 1, part.slices.size() - 1);
            const float f = s - float(i);
            const glm::vec2 mid = glm::mix(part.slices[i].mid, part.slices[j].mid, f);
            const glm::vec2 half = glm::mix(part.slices[i].half, part.slices[j].half, f) + radius;
            const glm::vec2 q = glm::vec2(p.x, p.z) - mid;
            const float share = glm::length(q / half);
            if (share >= 1.f)
                continue;
            const float depth = share > 1e-3f ? glm::length(q) * (1.f / share - 1.f) : std::min(half.x, half.y);
            if (depth <= worst)
                continue;
            worst = depth;
            if (where)
                *where = part.bone + (&body == bodies.data() ? 0 : 1000);
            if (out) {
                const glm::vec2 way = share > 1e-3f ? glm::normalize(q / (half * half)) : glm::vec2(0.f, 1.f);
                *out = glm::transpose(body.turn) * (R * glm::vec3(way.x, 0.f, way.y));
            }
        }
    }
    return worst;
}

ArmBones armBonesOf(const MicroRig& rig, bool left)
{
    ArmBones arm;
    const std::vector<MicroBone>& bones = rig.bones;
    for (size_t k = 0; k < bones.size(); ++k) {
        const int fore = bones[k].parent;
        if (bones[k].role != BoneRole::Hand || fore < 0 || bones[size_t(fore)].role != BoneRole::Arm)
            continue;
        const int upper = bones[size_t(fore)].parent;
        if (upper < 0 || bones[size_t(upper)].role != BoneRole::Arm)
            continue;
        // (by where it is: the names of some rigs have the sides the other way round)
        if ((bones[size_t(upper)].a.x > bones[0].a.x) == left)
            arm = { upper, fore, int(k) };
    }
    return arm;
}

bool clearArm(const MicroRig& rig, std::vector<glm::mat3>& rot, std::vector<glm::vec3>& xform, const ArmBones& arm,
              const std::vector<BodyNow>& bodies, ArmClear& state, float dt)
{
    const std::vector<MicroBone>& bones = rig.bones;
    const size_t n = bones.size();
    if (!arm.ok() || rot.size() != n || xform.size() != n)
        return false;
    const size_t u = size_t(arm.upper), f = size_t(arm.fore), h = size_t(arm.hand);
    const auto joint = [&](size_t k) { return rot[k] * bones[k].a + xform[k]; };
    Joints now { joint(u), joint(f), joint(h), glm::vec3(0.f) };
    const glm::vec3 along = bones[h].a - bones[f].a;
    now.palm = 0.075f * glm::normalize(rot[h] * along);
    const float upper = glm::distance(now.shoulder, now.elbow), fore = glm::distance(now.elbow, now.wrist);
    if (upper < 1e-4f || fore < 1e-4f)
        return false;

    state.before = state.after = armDepth(bodies, now, nullptr, &state.where);
    float swingTo = 0.f;
    glm::vec3 pushTo(0.f);
    const glm::vec3 line = now.wrist - now.shoulder;
    // (one that hangs straighter than that stays so: shortened, it bent all at once)
    const float reach = std::max(0.985f * (upper + fore), glm::length(line));
    glm::vec3 side = now.elbow - now.shoulder;
    side -= line * (glm::dot(side, line) / std::max(glm::dot(line, line), 1e-6f));
    if (state.before > 0.f) {
        // where this elbow points by itself: out and down, and to the front with the hand across the body
        const glm::mat3& trunk = rot[size_t(std::max(bones[u].parent, 0))];
        const float outward = bones[u].a.x > bones[0].a.x ? 1.f : -1.f;
        const float across = glm::clamp(-outward * (glm::transpose(trunk) * line).x / 0.15f, 0.f, 1.f);
        const glm::vec3 own = trunk * glm::vec3(0.5f * outward, -0.8f, glm::mix(-0.3f, 0.5f, across));
        for (int round = 0; round < 12; ++round) {
            Joints to = now;
            to.wrist = now.wrist + pushTo;
            if (const float far = glm::distance(to.shoulder, to.wrist); far > reach)
                to.wrist = to.shoulder + (to.wrist - to.shoulder) * (reach / far);
            // the least swing that clears it, near the one it has
            float best = 1e9f, least = 1e9f;
            glm::vec3 way(0.f);
            for (int k = -17; k <= 18; ++k) {
                const float a = float(k) * kPi / 18.f;
                to.elbow = elbowAt(to.shoulder, to.wrist, side, upper, fore, a);
                if (k != 0) { // (never twisted behind the back)
                    const glm::vec3 dir = glm::normalize(to.wrist - to.shoulder);
                    const glm::vec3 bent = to.elbow - to.shoulder - dir * glm::dot(to.elbow - to.shoulder, dir),
                                    free = own - dir * glm::dot(own, dir);
                    if (glm::dot(bent, free) < std::cos(kElbowRoom) * glm::length(bent) * glm::length(free))
                        continue;
                }
                glm::vec3 out(0.f);
                const float depth = armDepth(bodies, to, &out);
                const float cost = 1000.f * std::max(0.f, depth - 0.002f) + std::abs(a) +
                                   0.6f * std::abs(std::remainder(a - state.swingTo, 2.f * kPi));
                if (cost < best) {
                    best = cost;
                    least = depth;
                    way = out;
                    swingTo = a;
                }
            }
            if (least <= 0.002f) {
                // no further than it takes: in whole steps of the search an arm that only breathing
                // brings to the body swung out and back a step at a time, a twitch at rest
                const auto clears = [&](float a) {
                    to.elbow = elbowAt(to.shoulder, to.wrist, side, upper, fore, a);
                    return armDepth(bodies, to, nullptr) <= 0.002f;
                };
                float in = 0.f;
                for (float a = swingTo; std::abs(a) > 1e-3f;) {
                    a = std::abs(a) < kPi / 17.f ? 0.f : a - std::copysign(kPi / 18.f, a);
                    if (!clears(a)) {
                        in = a;
                        for (int half = 0; half < 7; ++half) {
                            const float mid = 0.5f * (in + swingTo);
                            (clears(mid) ? swingTo : in) = mid;
                        }
                        break;
                    }
                    swingTo = a;
                }
                break;
            }
            pushTo += way * (least - 0.0015f); // (as little as it takes: it grows from nothing)
        }
    }
    state.swingTo = swingTo;
    // like a damped spring it starts and ends softly, out sooner than back: a pose that
    // comes and goes keeps it out
    const float turn = std::remainder(swingTo - state.swing, 2.f * kPi);
    if (dt > 0.f) {
        const float h = std::min(dt, 1.f / 30.f);
        const auto pull = [](bool back) { return back ? 6.f : 16.f; };
        const float ws = pull(std::abs(swingTo) < std::abs(state.swing)),
                    wp = pull(glm::length(pushTo) < glm::length(state.push));
        state.swingRate = (state.swingRate + h * ws * ws * turn) / ((1.f + h * ws) * (1.f + h * ws));
        state.pushRate = (state.pushRate + h * wp * wp * (pushTo - state.push)) / ((1.f + h * wp) * (1.f + h * wp));
        state.swing += h * state.swingRate;
        state.push += h * state.pushRate;
    } else {
        state.swing += turn;
        state.push = pushTo;
        state.swingRate = 0.f;
        state.pushRate = glm::vec3(0.f);
    }
    if (std::abs(state.swing) < 1e-4f && glm::length(state.push) < 1e-4f && std::abs(state.swingRate) < 1e-3f)
        return false;

    // it moves over softly, but not through the body: then as far at once as it takes
    Joints to = now;
    for (int hurry = 0;; ++hurry) {
        to.wrist = now.wrist + state.push;
        if (const float far = glm::distance(to.shoulder, to.wrist); far > reach)
            to.wrist = to.shoulder + (to.wrist - to.shoulder) * (reach / far);
        to.elbow = elbowAt(to.shoulder, to.wrist, side, upper, fore, state.swing);
        state.after = armDepth(bodies, to, nullptr);
        if (state.after <= (dt > 0.f ? kSoon : kTouch) || hurry == 5)
            break;
        const float part = hurry == 4 ? 1.f : 0.4f;
        state.swing += std::remainder(swingTo - state.swing, 2.f * kPi) * part;
        state.push += (pushTo - state.push) * part;
    }

    // the bones go there: swung with the elbow, then the rest of the way; the hand keeps its turn
    const glm::mat3 swung = glm::length(line) > 1e-4f
                                ? glm::mat3_cast(glm::angleAxis(state.swing, glm::normalize(line)))
                                : glm::mat3(1.f);
    const glm::mat3 byUpper = turnOnto(swung * (now.elbow - now.shoulder), to.elbow - to.shoulder) * swung;
    const glm::mat3 byFore = turnOnto(swung * (now.wrist - now.elbow), to.wrist - to.elbow) * swung;
    for (size_t k = 0; k < n; ++k) {
        size_t at = k; // which of the three it hangs from
        while (at != u && at != f && at != h && bones[at].parent >= 0)
            at = size_t(bones[at].parent);
        if (at != u && at != f && at != h)
            continue;
        const glm::mat3 D = at == u ? byUpper : at == f ? byFore : glm::mat3(1.f);
        const glm::vec3 from = at == u ? now.shoulder : at == f ? now.elbow : now.wrist;
        const glm::vec3 there = at == u ? to.shoulder : at == f ? to.elbow : to.wrist;
        rot[k] = D * rot[k];
        xform[k] = there + D * (xform[k] - from);
    }
    return true;
}

} // namespace vf::voxel
