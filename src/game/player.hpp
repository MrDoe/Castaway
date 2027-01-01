#pragma once
#include <string>
// The walking body of game mode: an upright box that falls, walks, climbs
// steps, jumps and swims against a point solidity predicate (the same oracle
// the fly camera uses, see voxel/collision.hpp). It knows nothing about the
// world's storage, so the unit tests pin it against analytic geometry.
//
// `pos` is the FEET centre. Collision samples the centre of every 0.1 m cell
// the box overlaps, which is exact for world voxels. Movement is cut into
// sub-steps of at most kSubStep so no frame hitch can tunnel through a floor
// one voxel thick.
#include "voxel/collision.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace vf::game {

// How far the soles go down from the feet of the collision onto the ground one sees: the mean of
// the heights known round him, without what lies a step lower beside a ledge. Where no ground is
// known (a height far below everything), nothing.
inline float soleDrop(float feet, std::span<const float> tops)
{
    float highest = -1e8f, sum = 0.f;
    for (const float top : tops)
        highest = std::max(highest, top);
    int n = 0;
    for (const float top : tops)
        if (top > -1e8f && top > highest - 0.25f)
            sum += top, ++n;
    return n ? std::clamp(feet - sum / float(n), 0.f, 0.25f) : 0.f;
}

struct PlayerParams {
    float height = 1.7f;
    float radius = 0.25f;     // half width of the body box
    float eye = 1.6f;         // eye height above the feet
    float walkSpeed = 3.0f;   // m/s
    float runSpeed = 5.5f;
    float jumpSpeed = 4.8f;
    float gravity = 14.0f;
    float stepHeight = 0.45f; // climbed without jumping
    float duckHeight = 1.0f;  // in dug ground he goes as low and as narrow as it takes, but not lower
    float duckRadius = 0.15f;
    float duckStep = 0.6f;    // ... and scrambles up its ledges
    float waterLevel = -0.9f;
    float diveSpeed = 2.0f;   // m/s down or up below the surface
    float maxDive = 0.f;      // how far under the surface the feet can go (m, 0 = no limit)
    float swimLimit = 0.f;    // a swimmer stays within this of x = 0 and z = 0 (m, 0 = no limit)
};

// A trunk the player can go up (a palm). `base` is its foot, `radius` its
// thickness.
struct Climbable {
    glm::vec3 base { 0.f };
    float height = 6.f;
    float radius = 0.2f;
};

struct PlayerInput {
    glm::vec2 move { 0.f }; // x = strafe right, y = forward; length <= 1
    bool run = false;
    bool jump = false;
    float yaw = 0.f;        // camera yaw (radians, 0 = +X)
    bool mayClimb = true;   // false when too weak
    bool dive = false;      // held: sink below the surface
    float pitch = 0.f;      // camera pitch (radians): below the surface forward swims where one looks
    bool panic = false;     // out of air: struck for the surface
    float kneel = 0.f;      // m his eyes go down to something low (an animal); the body stays as it is
    bool mayDuck = false;   // in a hole or a tunnel: he makes himself small where it is narrow
};

inline constexpr float kSubStep = 0.05f;

bool boxBlocked(const vf::voxel::SolidTest& solid, glm::vec3 feet, float radius,
                float height);

struct Player {
    glm::vec3 pos { 0.f };
    glm::vec3 vel { 0.f };
    bool onGround = false;
    bool inWater = false;
    bool landed = false;      // set for the one step() that touched down
    bool jumped = false;      // set for the one step() that left the ground
    bool climbing = false;    // working up the side of a deep pit
    bool onTrunk = false;     // holding on to a Climbable
    float walked = 0.f;       // horizontal metres on the ground (footsteps)
    // The view trails the body over steps: how far the eye is from its place
    // (metres, below it while climbing) and how fast that is changing. The body
    // moves a whole step at once; the eye glides after it.
    float lift = 0.f;
    float liftSpeed = 0.f;
    void settleView() { lift = liftSpeed = 0.f, stoop = low; } // after a teleport
    // In a low, narrow passage: how far his body is lowered (m), whether he goes sideways,
    // and how far his eyes have followed.
    float low = 0.f, stoop = 0.f;
    bool narrow = false;
    // `p` with the body as it is now.
    PlayerParams body(PlayerParams p) const
    {
        p.height -= low;
        if (narrow)
            p.radius = std::min(p.radius, p.duckRadius);
        return p;
    }
    // The collision stands on whole voxels, up to 15 cm above the ground one sees:
    // body and eyes both go down onto that ground (metres; < 0 not known yet).
    float sunk = -1.f;
    float down() const { return std::max(sunk, 0.f); }
    // `drop`: from the collision's feet to the ground drawn there. In the air he keeps
    // what he had; hanging on something or swimming there is no ground to stand on.
    void sink(float drop, float dt)
    {
        if (!onGround && !climbing && !onTrunk && !inWater)
            return;
        const float to = onGround ? drop : 0.f;
        sunk = sunk < 0.f ? to : sunk + (to - sunk) * std::min(1.f, dt * 10.f);
    }

    void step(const vf::voxel::SolidTest& solid, const PlayerInput& in,
              const PlayerParams& p, float dt);
    // Climbing a trunk: forward at it goes up, back comes down, jump lets go.
    // True while it holds the body; step() is then not to be called.
    bool stepClimb(const vf::voxel::SolidTest& solid, const std::vector<Climbable>& trunks,
                   const PlayerInput& in, const PlayerParams& p, float dt);
    bool duck(const vf::voxel::SolidTest& solid, int axis, float d, const PlayerParams& p, bool mayStep);
    void straighten(const vf::voxel::SolidTest& solid, const PlayerParams& p);
    glm::vec3 eyePos(const PlayerParams& p) const
    {
        return pos + glm::vec3(0.f, p.eye + lift - down() - stoop, 0.f);
    }
    // Lift a body that starts inside geometry straight up until it is free.
    // False when no free spot exists within `maxRise` metres. `mayDuck`: where he only
    // has to make himself small to be free, he does that and stays.
    bool unstick(const vf::voxel::SolidTest& solid, const PlayerParams& p,
                 float maxRise = 12.f, bool mayDuck = false);
};

// The first-person closeness - a kiss, a hug, an arm round her shoulders - as
// pure pose math (app/game/game_update.cpp owns the timer and measures her
// eyes every frame). `u` is the elapsed fraction of the whole shot: in to her
// with the hands going to her, held, and back to exactly the starting view.
// yaw/pitch follow core/camera's convention (forward = (cos p * cos y, sin p,
// cos p * sin y)); lengths are metres on a person of her size.
enum class StageKind { Kiss, Hug, Arm, Bed, Straddle };

inline StageKind stageKindOf(const std::string& name)
{
    return name == "hug" ? StageKind::Hug : name == "arm" ? StageKind::Arm
         : name == "bed" ? StageKind::Bed : name == "straddle" ? StageKind::Straddle
         : StageKind::Kiss;
}

struct KissShot {
    glm::vec3 pos { 0.f };
    float yaw = 0.f, pitch = 0.f, roll = 0.f;
    float close = 0.f; // 0 = the game's own lens, 1 = the close one (kKissTanHalf)
    float hands = 0.f; // how far his hands are with her
    float lids = 0.f;  // how far her eyes are closed
    float lean = 0.f;  // how far she leans her head to him (radians, + toward him)
    float smile = 0.f; // how much she smiles
    float back = 0.f;  // the hug: from cheek to cheek (0) to leaning back to see her (1)
    glm::vec3 standAt { 0.f }; // the bed: where his eyes are once he is up again beside it
};

// The close lens: tan of half its vertical angle. This near, the wide one of
// the game would swell her nose and shrink her ears.
inline constexpr float kKissTanHalf = 0.25f;

// His arm round her: how far her head goes over to him (radians, KissShot::lean).
inline constexpr float kArmLean = 0.24f;

// Seated, his eyes stand this far before his neck (m), whichever way he looks.
inline constexpr float kNeckToEyes = 0.20f;

// Where his eyes stand before his neck as he sits and looks along `yaw`.
// `toHer`: the way (flat, of length 1) to the one who sits close beside him, or zero.
inline glm::vec3 seatedEyes(float yaw, const glm::vec3& toHer)
{
    // (turned to her he leans back: before his neck his eyes were in her face)
    constexpr float kLeansBack = 0.10f;
    const glm::vec3 ahead(std::cos(yaw), 0.f, std::sin(yaw));
    return kNeckToEyes * ahead - (kNeckToEyes + kLeansBack) * std::max(0.f, glm::dot(ahead, toHer)) * toHer;
}

// Seated on the ground his shoulders are close under his eyes. Looking steeply
// down beside himself he leans his head out over them, or the view would stand
// in his shirt: how far out and up his eyes go (m), `side` being how far he has
// turned from where he sits and `pitch` how far he looks down (radians).
inline float leanOverShoulder(float side, float pitch)
{
    return 0.10f * glm::smoothstep(0.45f, 1.1f, std::abs(side)) * (1.f - glm::smoothstep(-0.95f, -0.4f, pitch));
}

// How long each lasts (s).
inline float stageSeconds(StageKind k)
{
    return k == StageKind::Kiss ? 6.5f : k == StageKind::Hug ? 6.0f
         : k == StageKind::Bed ? 15.f : k == StageKind::Straddle ? 14.f : 7.0f;
}

// `eyes` is the middle between her eyes, `facing` the way her face looks, `lap` how far
// she has lain down with her head on his lap.
inline KissShot kissShotPose(float u, const glm::vec3& fromPos, float fromYaw, float fromPitch,
                             const glm::vec3& eyes, const glm::vec3& facing = glm::vec3(0.f),
                             StageKind kind = StageKind::Kiss,
                             const glm::vec3& herUp = glm::vec3(0.f, 1.f, 0.f), bool seated = false,
                             bool hers = false, float lap = 0.f)
{
    u = std::clamp(u, 0.f, 1.f);
    const auto smoother = [](float x) {
        x = std::clamp(x, 0.f, 1.f);
        return x * x * x * (x * (x * 6.f - 15.f) + 10.f);
    };
    const auto during = [&](float in0, float in1, float out0, float out1) {
        return smoother((u - in0) / (in1 - in0)) * (1.f - smoother((u - out0) / (out1 - out0)));
    };
    KissShot s;
    // her face, flat: the way it looks and its left (the view's right, facing her)
    glm::vec3 ahead(facing.x, 0.f, facing.z);
    glm::vec3 toEnd = fromPos - eyes;
    toEnd.y = 0.f;
    toEnd = glm::length(toEnd) > 1e-4f ? glm::normalize(toEnd) : glm::vec3(0.f, 0.f, 1.f);
    ahead = glm::length(ahead) > 1e-4f ? glm::normalize(ahead) : toEnd;
    // in front of her face, though never round to the far side of her
    const float side = std::atan2(toEnd.x * ahead.z - toEnd.z * ahead.x,
                                  toEnd.x * ahead.x + toEnd.z * ahead.z);
    const float turn = std::clamp(side, -0.9f, 0.9f);
    toEnd = { toEnd.x * std::cos(turn) - toEnd.z * std::sin(turn), 0.f,
              toEnd.x * std::sin(turn) + toEnd.z * std::cos(turn) };
    if (kind == StageKind::Bed || seated)
        toEnd = ahead; // face to face, wherever he stood; or both looking the same way
    const glm::vec3 left = glm::normalize(glm::cross(glm::vec3(0.f, 1.f, 0.f), toEnd));
    glm::vec3 endPos, aim;
    float endRoll = 0.f;
    if (kind == StageKind::Straddle) {
        // He stays on his towel. She does the travelling: this shot only
        // keeps his eyes on her face while she climbs over him and leans down.
        s.close = during(0.20f, 0.42f, 0.80f, 0.92f);
        s.hands = during(0.10f, 0.30f, 0.84f, 0.96f);
        s.lids = during(0.50f, 0.57f, 0.80f, 0.87f);
        s.smile = 0.8f * during(0.12f, 0.24f, 0.90f, 1.f);
        // For this kind lean is her torso-fold share, not the arm-scene angle.
        s.lean = during(0.32f, 0.52f, 0.74f, 0.94f);
        endPos = fromPos;
        aim = eyes - glm::vec3(0.f, 0.015f, 0.f);
        endRoll = 0.06f;
    } else if (kind == StageKind::Kiss) {
        s.close = during(0.f, 0.24f, 0.80f, 1.f);
        s.hands = during(0.06f, 0.26f, 0.80f, 0.95f);
        s.lids = during(0.43f, 0.50f, 0.74f, 0.80f);
        const float near = during(0.26f, 0.46f, 0.76f, 0.90f); // from the look to the kiss
        // her whole face first, then brow to nose
        aim = eyes + glm::vec3(0.f, glm::mix(-0.004f, 0.018f, near), 0.f);
        endPos = aim + toEnd * glm::mix(0.42f, 0.31f, near);
        endRoll = glm::mix(0.12f, 0.27f, near); // the head leans to one side
        s.lean = 0.f;
    } else if (kind == StageKind::Hug) {
        // past her face to beside it, looking over her shoulder at her back
        s.close = 0.f;
        s.hands = during(0.12f, 0.34f, 0.80f, 0.95f);
        s.lids = during(0.30f, 0.40f, 0.80f, 0.88f);
        s.lean = 0.30f * during(0.22f, 0.40f, 0.78f, 0.92f);
        // (no smile: she is in despair when she lets him hold her)
        // then he leans back, his hands at her waist, and looks at her
        s.back = during(0.52f, 0.66f, 0.86f, 0.98f);
        s.lids *= 1.f - s.back;
        s.lean *= 1.f - s.back;
        s.close = 0.6f * s.back;
        endPos = glm::mix(eyes - left * 0.20f - toEnd * 0.13f + glm::vec3(0.f, 0.09f, 0.f),
                          eyes + toEnd * 0.40f + glm::vec3(0.f, 0.03f, 0.f), s.back);
        aim = glm::mix(eyes + left * 0.04f - toEnd * 0.62f - glm::vec3(0.f, 0.50f, 0.f),
                       eyes - glm::vec3(0.f, 0.10f, 0.f), s.back);
        endRoll = -0.10f * (1.f - s.back);
    } else if (kind == StageKind::Bed) {
        // Getting into bed as a person does: he steps to the bed's side, sits
        // on its edge with his back to her, lies back beside her and turns
        // his face to hers; at the end he sits up again and stands beside
        // the bed. She lies facing the room, so the edge is the way she looks
        // (`toEnd`), half a metre past where his head goes; he sits a metre
        // toward the foot (her up, lying, points to the headboard: beside a
        // bed's head there is mostly a night table) and stands up a step back
        // in the room, clear of where she gets out after him. Standing, his
        // eyes keep the height they had; sitting on the mattress, 0.45 m lower.
        s.close = 0.f;
        s.lids = 0.85f * during(0.55f, 0.68f, 0.90f, 0.97f);
        s.smile = 0.6f * during(0.30f, 0.42f, 0.86f, 0.95f);
        glm::vec3 head(herUp.x, 0.f, herUp.z);
        head = glm::length(head) > 1e-3f ? glm::normalize(head) : glm::vec3(0.f);
        const glm::vec3 lie = eyes + toEnd * 0.34f;
        const glm::vec3 sit = glm::vec3(lie.x, fromPos.y - 0.45f, lie.z) + toEnd * 0.55f - head * 1.0f;
        const glm::vec3 stand = glm::vec3(lie.x, fromPos.y, lie.z) + toEnd * 1.4f - head * 2.0f;
        s.standAt = stand;
        const float walk = smoother(u / 0.12f);
        const float down = smoother((u - 0.12f) / 0.08f) * (1.f - smoother((u - 0.92f) / 0.08f));
        const float lying = smoother((u - 0.20f) / 0.12f) * (1.f - smoother((u - 0.82f) / 0.10f));
        const glm::vec3 up0 = glm::mix(fromPos, stand, walk);
        s.pos = glm::mix(glm::mix(up0, sit, down), lie, lying);
        // a small dip of the head with each step on the way over
        s.pos.y -= 0.025f * std::abs(std::sin(u / 0.12f * 3.f * 3.14159265f)) * (u < 0.12f ? 1.f : 0.f);
        // where he looks: her, on the way to the bed; the room, sitting on its
        // edge (a little down, at his feet); her face again, lying
        const auto yawPitch = [](const glm::vec3& d) {
            return glm::vec2(std::atan2(d.z, d.x), std::atan2(d.y, std::hypot(d.x, d.z)));
        };
        const glm::vec2 atHer = yawPitch(eyes - s.pos);
        const glm::vec2 room = yawPitch(toEnd * 2.f - glm::vec3(0.f, 0.9f, 0.f));
        const glm::vec2 from(fromYaw, fromPitch);
        const auto turnTo = [](glm::vec2 a, glm::vec2 b, float t) {
            return glm::vec2(a.x + std::remainder(b.x - a.x, 6.28318531f) * t, glm::mix(a.y, b.y, t));
        };
        // (lying down he turns from the room back to her; getting up, the other way;
        // standing again he looks at her in the bed)
        const glm::vec2 v = turnTo(turnTo(from, atHer, smoother(u / 0.08f)), room, down * (1.f - lying));
        s.yaw = v.x;
        s.pitch = v.y;
        // his head on the pillow: up is toward the headboard, as hers
        const glm::vec3 f(std::cos(s.pitch) * std::cos(s.yaw), std::sin(s.pitch),
                          std::cos(s.pitch) * std::sin(s.yaw));
        const glm::vec3 r = glm::normalize(glm::cross(f, glm::vec3(0.f, 1.f, 0.f)));
        const glm::vec3 uu = glm::cross(r, f);
        // (not quite as far, or she seems to stand before him)
        s.roll = 0.72f * lying * std::atan2(-glm::dot(herUp, r), glm::dot(herUp, uu));
        return s;
    } else {
        // beside her, both looking the way she does, his right arm round her
        // shoulders; she in his view to the right
        // (`hers`: she leans over first, and then his arm goes round her)
        s.close = 0.f;
        s.hands = hers ? during(0.24f, 0.44f, 0.82f, 0.96f) : during(0.12f, 0.34f, 0.82f, 0.96f);
        s.lean = kArmLean * (hers ? during(0.03f, 0.24f, 0.80f, 0.94f) : during(0.25f, 0.42f, 0.80f, 0.94f));
        s.smile = 0.7f * during(0.10f, 0.30f, 0.86f, 1.f);
        if (seated) { // side by side: he stays where he sits, and sees her and the fire
            // (his head gives way to hers a little)
            const glm::vec3 off(fromPos.x - eyes.x, 0.f, fromPos.z - eyes.z);
            const glm::vec3 away = left * (glm::dot(off, left) > 0.f ? 1.f : -1.f);
            const glm::vec3 neck = fromPos - seatedEyes(fromYaw, -away);
            // down at her, and at their hands on his knee
            aim = glm::mix(eyes, neck + toEnd * 0.65f - glm::vec3(0.f, 0.62f, 0.f), 0.55f);
            // (`lap`: her head lies on his lap, and he looks down at her face)
            aim = glm::mix(aim, eyes, std::clamp(lap, 0.f, 1.f));
            const glm::vec3 to(aim.x - neck.x, 0.f, aim.z - neck.z);
            const glm::vec3 way = glm::normalize(to + 1e-4f * toEnd);
            endPos = neck + seatedEyes(std::atan2(way.z, way.x), -away) + away * 0.05f +
                     glm::vec3(0.f, 0.03f, 0.f) +
                     std::clamp(lap, 0.f, 1.f) * (0.26f * toEnd - glm::vec3(0.f, 0.05f, 0.f)); // (bent over her, past his own collar)
            // her eyes close as she lies there, and she smiles to herself
            s.lids = hers ? during(0.24f, 0.32f, 0.78f, 0.86f) : during(0.42f, 0.50f, 0.78f, 0.86f);
            s.smile *= 0.4f;
        } else {
            endPos = eyes + left * 0.33f - toEnd * 0.05f + glm::vec3(0.f, 0.08f, 0.f);
            aim = eyes + toEnd * 0.30f - left * 0.02f - glm::vec3(0.f, 0.14f, 0.f);
        }
    }
    const float travel = kind == StageKind::Straddle ? 0.f
                       : kind == StageKind::Kiss ? s.close : during(0.f, 0.26f, 0.80f, 1.f);
    s.pos = glm::mix(fromPos, endPos, travel);
    // the look finds her eyes early on the way in, and stays until he is off again
    const float look = during(0.f, 0.11f, 0.88f, 1.f);
    const glm::vec3 target = glm::mix(eyes, aim, kind == StageKind::Kiss ? 1.f : travel);
    const glm::vec3 d = target - s.pos;
    s.yaw = fromYaw + std::remainder(std::atan2(d.z, d.x) - fromYaw, 6.28318531f) * look;
    s.pitch = glm::mix(fromPitch, std::atan2(d.y, std::hypot(d.x, d.z)), look);
    s.roll = (kind == StageKind::Straddle ? look : travel) * endRoll;
    // A breath of sway while held close (never while travelling or lying on his towel).
    const float sway = kind == StageKind::Straddle ? 0.f : travel;
    s.pos.y += 0.0015f * std::sin(u * 25.f) * s.hands * sway;
    s.yaw += 0.003f * std::sin(u * 19.f + 1.3f) * s.hands * sway;
    return s;
}

// The kiss in the loft bed (K): asked for, it begins once he lies beside her,
// and the scene stands still until it is over.
inline constexpr float kBedKissSeconds = 5.f;
struct BedKiss {
    float t = -1.f;      // seconds since it began; below 0: none
    bool wanted = false; // asked for, and he is not lying yet
    void ask() { wanted = t < 0.f; }
    // `u`: how far the bed scene is (kissShotPose). Returns how much of `dt` the scene goes on.
    float step(float dt, float u)
    {
        if (wanted && u >= 0.33f && u <= 0.80f) {
            t = 0.f;
            wanted = false;
        }
        if (u > 0.80f) // he is getting up
            wanted = false;
        if (t < 0.f)
            return dt;
        t += dt;
        if (t >= kBedKissSeconds)
            t = -1.f;
        return 0.f;
    }
};

// His eyes go over to hers and back, `t` seconds into the kiss (on the shot as he lies).
inline void bedKissShot(KissShot& s, float t, const glm::vec3& eyes, const glm::vec3& herUp)
{
    const auto smoother = [](float x) {
        x = std::clamp(x, 0.f, 1.f);
        return x * x * x * (x * (x * 6.f - 15.f) + 10.f);
    };
    const float k = smoother(t / 1.6f) * (1.f - smoother((t - (kBedKissSeconds - 1.6f)) / 1.6f));
    const glm::vec3 off = s.pos - eyes;
    const float dist = glm::length(off);
    if (k <= 0.f || dist < 1e-4f)
        return;
    const glm::vec3 mouth = eyes - glm::normalize(herUp + glm::vec3(0.f, 1e-4f, 0.f)) * 0.04f;
    // (a little from above, over the pillow between them; nearer than this her
    // nose filled the close lens)
    const glm::vec3 from = glm::normalize(off / dist + glm::vec3(0.f, 0.3f, 0.f));
    s.pos = glm::mix(s.pos, mouth + from * 0.305f, k);
    const glm::vec3 look = glm::normalize(glm::mix(eyes, mouth, k) - s.pos);
    s.yaw += std::remainder(std::atan2(look.z, look.x) - s.yaw, 6.28318531f) * k;
    s.pitch = glm::mix(s.pitch, std::asin(std::clamp(look.y, -1.f, 1.f)), k);
    s.roll += 0.18f * k; // (the head leans to one side)
    s.close = std::max(s.close, k);
    s.smile = std::max(s.smile, 0.8f * k);
    s.lids = std::max(s.lids, smoother((t - 1.3f) / 0.4f) * (1.f - smoother((t - (kBedKissSeconds - 1.7f)) / 0.5f)));
}

} // namespace vf::game
