#version 460
#extension GL_GOOGLE_include_directive : require
// A binary glTF model drawn as its mesh (src/voxel/glb_mesh.hpp). No voxels:
// the surface, its normals and its colours are the file's. The object uses a
// row of the micro world table only for where it stands and how its bones are
// posed, so the gait drives it like any other animal.

#define VF_MICRO_VERTEX 1
#include "micro_rig.glsl"
#include "micro_motion.glsl"
#include "mirror_cut.glsl"
#include "glb_lids.glsl"

// Per-world face animation (binding 15): [anim(jaw,yaw,pitch,lid), jaw
// anchor+radius, eyeL anchor+radius, eyeR anchor+radius] per world. Rest
// space centres from the model's own jaw/eye joints (zero radius = off).
layout(std430, set = 0, binding = 15) readonly buffer FaceTable { vec4 uFace[]; };
const int kFaceRows = 13; // MicroSvoPass::kFaceRows
// 1: this draw is the figure's own shadow (MicroSvoPass, m_glbShadowPipeline):
// only depth, seen along the sunlight in the tile row 9 names
// 2: every mesh's shadow on the world, in the picture pc.camPos names (micro_sun_map.cpp)
layout(constant_id = 0) const int kShadowPass = 0;

mat3 rotAxis(vec3 u, float a)
{
    const float c = cos(a), s = sin(a), ic = 1.0 - c;
    return mat3(c + u.x * u.x * ic, u.y * u.x * ic + u.z * s, u.z * u.x * ic - u.y * s,
                u.x * u.y * ic - u.z * s, c + u.y * u.y * ic, u.z * u.y * ic + u.x * s,
                u.x * u.z * ic + u.y * s, u.y * u.z * ic - u.x * s, c + u.z * u.z * ic);
}

vec3 faceEye(vec3 p, vec3 C, float R, mat3 Rg, float lid)
{
    const float wt = 1.0 - smoothstep(R * 0.35, R, length(p - C));
    if (wt <= 0.0)
        return p;
    vec3 q = C + Rg * (p - C);
    q.y = C.y + (q.y - C.y) * lid;
    return mix(p, q, wt);
}

// A blink where the eyeball is one of its own: the upper lid slides down to the lower
// one, over the whole width of the opening, and lies down on the ball as it goes (open it
// stands some 4 mm before it). The fold above it stays; what comes out from under it is
// painted by glb_mesh.frag. Lengths in mm of a head whose eyes are 67 mm apart; inward =
// towards the nose. `n`: the skin's normal, rounded as the lid lies on the ball.
vec3 blinkLid(vec3 p, vec3 C, vec3 inward, float mm, float lid, inout vec3 n)
{
    const vec3 d = (p - C) / mm;
    const float l = dot(d, inward);
    const vec2 edge = lidEdges(l);
    const float h = edge.x - edge.y;
    // (what lies behind the ball's surface closes the socket and stays there)
    if (h <= 0.0 || d.z < 0.0 || d.y > 15.0 || d.y < -14.0 || dot(d, d) < 12.4 * 12.4)
        return p;
    const float shut = lidShut(lid);
    const bool upper = d.y > edge.y + 0.5 * h;
    const float f = upper ? 1.0 - smoothstep(0.35, 1.05, (d.y - edge.x) / max(lidFold(l) - edge.x, 1.0))
                          : smoothstep(-7.0, 0.0, d.y - edge.y);
    const float dy = upper ? -lidDrop(h, shut) * f : shut * 0.03 * h * f;
    vec3 q = d + vec3(0.0, dy, 0.0);
    const float ball = 13.3;
    const float r2 = ball * ball - l * l - q.y * q.y;
    if (r2 > 0.0) {
        const float on = sqrt(r2);
        if (upper) {
            const float lies = min(shut, 1.0) * f * smoothstep(0.0, 2.5, h) * smoothstep(0.0, 25.0, r2);
            q.z = mix(q.z, on, lies);
            n = normalize(mix(n, normalize(q), lies));
        }
        q.z = mix(q.z, max(q.z, on), min(abs(dy), 1.0)); // over the ball, not through it
    }
    return C + q * mm;
}

// The hair of one who lies (rest frame of her head: C its joint, R its size): each lock
// hangs from where it leaves her head along `down`, and what is longer than the way to the
// ground (`floorAt` from C) lies spread out on it. What fell over her shoulders goes behind.
vec3 hairLies(vec3 p, vec3 C, float R, vec3 down, float floorAt)
{
    const float len = max(C.y - 0.2 * R - p.y, 0.0);
    vec3 q = p - C;
    q.y += len;
    const float below = smoothstep(0.0, R, len);
    q.z = mix(q.z, 0.4 * q.z - 0.55 * R, below);
    q.x *= 1.0 - 0.25 * below;
    // (the upper lock lies on the lower one)
    const float ground = floorAt - 0.02 - 0.12 * clamp(q.z + R, 0.0, 2.0 * R);
    q += down * len;
    const float over = max(dot(q, down) - ground, 0.0);
    if (over > 0.0 && len > 0.0) {
        vec3 way = vec3(q.x * 2.2 / R, 0.7, 0.0);
        way -= down * dot(way, down);
        q += normalize(way) * (0.75 * min(over, len)) - down * over;
    }
    return C + q;
}

// GlbGpuVertex
layout(location = 0) in vec3 aPos;    // rest, in the rig's frame (m)
layout(location = 1) in vec4 aNormal; // snorm; w = ambient occlusion
layout(location = 2) in vec4 aColor;  // sqrt(linear albedo), roughness
layout(location = 3) in uvec4 aBone;
layout(location = 4) in vec4 aWeight; // the file's own skinning weights
layout(location = 5) in vec2 aUV;     // TEXCOORD_0, into the material textures
layout(location = 6) in vec4 aTangent; // xyz tangent, w = handedness sign
layout(location = 7) in vec4 aFace;    // x = the file's jaw weight (_JAW)
layout(location = 8) in vec4 aSmile;   // xyz = the offset at a full smile / kSmileReach
const float kSmileReach = 0.016;       // m (voxel::kGlbSmileReach)
const float kPartReach = 0.007;        // m (voxel::kGlbPartReach)

layout(location = 0) out vec3 vWorld;
layout(location = 1) out vec3 vNormal;
layout(location = 2) out vec4 vColor;
layout(location = 3) out float vAo;
layout(location = 4) out vec2 vUV;
layout(location = 5) out vec4 vTangent;
layout(location = 6) out float vSkin;
// Homogeneous coordinates of the studio's reference picture, from the REST
// vertex (see the block at the top of main()).
layout(location = 7) out vec3 vRefH;
layout(location = 9) out float vFlameWide; // a flame's half width
layout(location = 10) out vec3 vHemi; // light from above, for one lying down: world up, its length the strength (0: none)
layout(location = 8) out float vFold; // how much darker (+: lighter) her smile's folds make the skin, as a log
// the figure's own shadow: xyz = the tile's centre (world), w = its half size;
// vShadowTile = the tile, -1 for none
layout(location = 11) flat out vec4 vShadow;
layout(location = 12) flat out float vShadowTile;
// 1: a hair shell (a part named for hair): glb_mesh.frag marks its pixels for
// hair_edge.comp, which frays its edge
layout(location = 13) out float vShell;
// her rest-pose place (m): the skin's close detail is fixed to her body, not to the world
layout(location = 14) out vec3 vRest;
layout(location = 15) out vec3 vBefore; // from here to where it was one frame ago (m)

// micro_mesh.vert's near clip distance: both write one depth attachment
const float kMeshNear = 0.02;

void main()
{
    const int w = int(pc.b.z + 0.5);
    vec3 restPos = aPos;
    // (with the smile itself: a light one rounds the cheeks too. The shade 1.5 times what a photo
    // has: the daylight and the film curve take that much of it again)
    vFold = aSmile.w * uFace[w * kFaceRows + 6].x * (aSmile.w < 0.0 ? 1.5 : 1.0);
    vFlameWide = 0.0;
    vHemi = uFace[w * kFaceRows + 7].yzw;
    vec3 restN = aNormal.xyz;
    mat3 eyeTurn = mat3(1.0);
    float hairShare = 0.0; // how far her hair goes with her head alone
    const int headBone = int(uFace[w * kFaceRows + 6].y);
    // Reference projection in REST space: the photographs are aligned with
    // the bind pose, so the picture's homogeneous coordinates come from aPos
    // (the untouched rest vertex) - pose, freeze and world placement do not
    // change where the picture lands on the surface.
    {
        const vec4 ap = vec4(aPos, 1.0);
        vRefH = vec3(dot(wt.uWorlds[w].refRow0, ap), dot(wt.uWorlds[w].refRow1, ap),
                     dot(wt.uWorlds[w].refRow2, ap));
    }
    // Face deformation in rest space: her file weights no verts to the jaw
    // or eye joints (every facial vert rides the head bone), so the jaw
    // hinge and eyeballs are posed here about their joint centres with
    // distance falloff, before skinning. Zero params = identity. Normals
    // are left unrotated (small angles; the shading difference is nil).
    // NOTE: the skinning branch below recomputes p from the rest position,
    // so the deformation must happen HERE, on the value fed to microRebone.
    {
        const vec4 f0 = uFace[w * kFaceRows + 0];
        const vec3 jawC = uFace[w * kFaceRows + 1].xyz;
        const float jawR = uFace[w * kFaceRows + 1].w;
        const vec3 eyeL = uFace[w * kFaceRows + 2].xyz;
        const float eyeLR = abs(uFace[w * kFaceRows + 2].w);
        const vec3 eyeR = uFace[w * kFaceRows + 3].xyz;
        const float eyeRR = abs(uFace[w * kFaceRows + 3].w);
        // A negative radius: eyeballs of their own behind cut lids. The ball
        // turns as a whole and the skin round it hardly follows the gaze.
        const bool balls = uFace[w * kFaceRows + 2].w < 0.0;
        const vec4 windV = uFace[w * kFaceRows + 4];
        const vec4 headV = uFace[w * kFaceRows + 5];
        const vec4 swingV = uFace[w * kFaceRows + 10]; // her hair's momentum
        // her smile, before the jaw opens. First the corners of her mouth, her cheeks and
        // the lower lids go up, her lips together; only a wide smile parts them.
        const float smile = uFace[w * kFaceRows + 6].x;
        if (smile > 1e-4) {
            restPos += aSmile.xyz * (kSmileReach * smile);
        }
        const float parted = smoothstep(0.42, 0.95, smile);
        if (parted > 0.0 && aFace.w > 0.002 && aFace.w < 0.2)
            restPos.y += (aFace.w * 255.0 - 25.0) / 24.0 * kPartReach * parted;
        const float jawOpen = f0.x + 0.078 * parted;
        if (eyeLR > 0.0 && eyeRR > 0.0) {
            const vec3 lat = normalize(eyeR - eyeL);
            // A negative radius: the file paints the lower jaw itself
            // (a cut mouth), else the falloff about the joint guesses it.
            if (jawR != 0.0 && abs(jawOpen) > 1e-4) {
                const float wt =
                    jawR < 0.0 ? aFace.x
                               : 1.0 - smoothstep(jawR * 0.35, jawR, length(restPos - jawC));
                if (wt > 0.0)
                    restPos = mix(restPos, jawC + rotAxis(lat, jawOpen) * (restPos - jawC), wt);
            }
            if (abs(f0.y) > 1e-4 || abs(f0.z) > 1e-4 || f0.w < 0.999) {
                const float follow = balls ? 0.15 : 1.0;
                const mat3 Rg = rotAxis(vec3(0.0, 1.0, 0.0), f0.y * follow) *
                                rotAxis(lat, -f0.z * follow);
                if (aFace.z < 0.75) {
                    restPos = faceEye(restPos, eyeL, eyeLR, Rg, balls ? 1.0 : f0.w);
                    restPos = faceEye(restPos, eyeR, eyeRR, Rg, balls ? 1.0 : f0.w);
                    if (balls && f0.w < 0.999) {
                        const float mm = distance(eyeL, eyeR) / 67.0;
                        restPos = blinkLid(restPos, eyeL, lat, mm, f0.w, restN);
                        restPos = blinkLid(restPos, eyeR, -lat, mm, f0.w, restN);
                    }
                } else {
                    const vec3 C = distance(aPos, eyeL) < distance(aPos, eyeR) ? eyeL : eyeR;
                    eyeTurn = rotAxis(vec3(0.0, 1.0, 0.0), f0.y) * rotAxis(lat, -f0.z);
                    restPos = C + eyeTurn * (aPos - C);
                    if (balls && f0.w < 0.999) { // the shade of the lid and its lashes on the ball
                        const vec3 e = (restPos - C) / (distance(eyeL, eyeR) / 67.0);
                        const float i = dot(e, C == eyeL ? lat : -lat);
                        const vec2 edge = lidEdges(i);
                        const float shut = lidShut(f0.w);
                        const float under = edge.x - lidDrop(max(edge.x - edge.y, 0.0), shut) - e.y;
                        // (and in both corners of the eye)
                        const float corner = max(smoothstep(6.0, 10.5, i), smoothstep(8.0, 12.0, -i));
                        vFold = -min(2.0 * shut, 1.0) * max(1.5 * exp(-max(under, 0.0) / 1.5), 1.1 * corner);
                    }
                }
            }
        }
        // CLOSED LIDS (_EYE 0.5, tools/sophia_face/ingame/lids.py): a smooth
        // patch before each eye. It waits behind the ball and comes forward as
        // the eyes close for good (a blink ends at 0.15 and does without). The
        // folded skin and the ball give way to it at once: moved gradually they
        // cut through each other.
        if (balls) {
            const float shut = f0.w < 0.125 ? smoothstep(0.14, 0.02, f0.w) : 0.0;
            const vec3 C = distance(aPos, eyeL) < distance(aPos, eyeR) ? eyeL : eyeR;
            const float mm = distance(eyeL, eyeR) / 67.0;
            if (aFace.z > 0.25 && aFace.z < 0.75) {
                restPos = shut > 0.0 ? aPos - vec3(0.0, 0.0, 4.0 * mm * (1.0 - shut))
                                     : C - vec3(0.0, 0.0, 8.0 * mm);
            } else if (aFace.z >= 0.75) { // the ball makes room for it (the lid is down already)
                restPos.z -= shut > 0.0 ? 5.0 * mm : 0.0;
            } else if (aFace.z < 0.25 && aFace.w < 0.5 && shut > 0.0) {
                const vec3 d = (restPos - C) / mm; // where the blink has put it
                const float r = length(vec2(dot(d, normalize(eyeR - eyeL)) / 23.0, (d.y - 1.0) / 13.5));
                if (d.z > 0.0 && r < 0.98)
                    restPos.z -= 7.0 * mm * (1.0 - smoothstep(0.82, 0.98, r));
            }
        }
        // Hair wind: verts in the head shell (below/behind the crown, face
        // front spared) ride gusts by their length below the crown.
        if (windV.w > 3.5) { // she lies: xyz = the way down in her head's frame
            if (aFace.w > 0.2) {
                hairShare = clamp(length(windV.xyz), 0.0, 1.0);
                restPos = mix(restPos, hairLies(restPos, headV.xyz, headV.w, windV.xyz / max(hairShare, 1e-4), windV.w - 4.0), hairShare);
            }
        } else if (windV.w > 2.5) { // her head lies aside: xyz = how the way down has turned in its frame
            if (aFace.w > 0.2) // (hair only: each lock turns about where it leaves her head)
                restPos += windV.xyz * max(headV.y - 0.2 * headV.w - restPos.y, 0.0);
        } else if (headV.w > 0.0 && windV.w > 0.0 && eyeLR > 0.0 && eyeRR > 0.0) {
            const vec3 headC = headV.xyz;
            const float headR = headV.w;
            const vec3 rel = restPos - headC;
            const float dist = length(rel);
            const vec3 fwd = normalize((eyeL + eyeR) * 0.5 - headC + vec3(1e-5));
            float wt = smoothstep(headR * 0.55, headR * 1.15, dist) *
                       (1.0 - smoothstep(headR * 1.7, headR * 2.4, dist));
            wt *= clamp(0.55 - dot(normalize(rel + vec3(1e-6)), fwd) * 0.75, 0.0, 1.0);
            const float len = clamp((headC.y + headR * 0.55 - restPos.y) /
                                        (headR * 2.2) + 0.25,
                                    0.0, 1.0);
            // w = 2: a steady pull (her hair falling as she lies), not a gust
            const float gust = windV.w > 1.5 ? 1.0
                               : 0.6 + 0.4 * sin(dot(restPos.xz, windV.xz) * 1.5 -
                                                 pc.misc.y * 2.4 + restPos.y * 6.0);
            restPos += windV.xyz * (gust * wt * len);
        }
        // Hair momentum: a CPU spring (App::sophiaFace) hands her head's
        // lag in her rest frame - swingV.xyz is a displacement per metre
        // below the crown - so the locks trail her walk, swing out on a
        // turn, and toward the ground whenever she is tipped. Only the
        // hair shell rides it (aFace.w is the packed hair marker); skin
        // and face ride the head as they always did.
        if (swingV.w > 0.0 && aFace.w > 0.2 && aFace.w < 0.7 && headV.w > 0.0) {
            const float depth = clamp(headV.y + 0.7 * headV.w - restPos.y, 0.0, 0.55);
            restPos += swingV.xyz * depth;
        }
    }
    vec3 p = restPos;
    vec3 n = eyeTurn * restN;
    const float sum = dot(aWeight, vec4(1.0));
    // bones.x is 0 until a pose moves one
    vec3 tan3 = aTangent.xyz;
    if (sum > 0.0 && int(wt.uWorlds[w].bones.x) > 0) {
        p = vec3(0.0);
        n = vec3(0.0);
        tan3 = vec3(0.0);
        for (int i = 0; i < 4; ++i) {
            if (aWeight[i] <= 0.0)
                continue;
            const float k = aWeight[i] / sum;
            p += microRebone(w, restPos, int(aBone[i])) * k;
            n += microDirRebone(w, eyeTurn * restN, int(aBone[i])) * k;
            tan3 += microDirRebone(w, aTangent.xyz, int(aBone[i])) * k;
        }
        if (hairShare > 0.0) {
            p = mix(p, microRebone(w, restPos, headBone), hairShare);
            n = mix(n, microDirRebone(w, aNormal.xyz, headBone), hairShare);
        }
        if (dot(tan3, tan3) < 1e-8)
            tan3 = aTangent.xyz;
    }
    vWorld = microShadeFromBaked(w, p);
    vBefore = vec3(0.0);
    if (kShadowPass == 0 && motionWanted()) {
        vec3 q = restPos;
        if (sum > 0.0 && int(uWorldsBefore[w].bones.x) > 0) {
            q = vec3(0.0);
            for (int i = 0; i < 4; ++i)
                if (aWeight[i] > 0.0)
                    q += reboneBefore(w, restPos, int(aBone[i])) * (aWeight[i] / sum);
            if (hairShare > 0.0)
                q = mix(q, reboneBefore(w, restPos, headBone), hairShare);
        }
        vBefore = shadeFromBakedBefore(w, q) - vWorld;
    }
    vNormal = microDirFromBaked(w, n);
    vColor = aColor;
    vAo = aNormal.w;
    vSkin = aFace.z > 0.75 ? -1.0 : aFace.w > 0.5 ? -2.0 : aFace.y; // -1: an eyeball, -2: hair
    vUV = aUV;
    vTangent = vec4(dot(tan3, tan3) > 1e-8 ? normalize(tan3) : tan3, aTangent.w);

    vShell = aFace.z < 0.5 && aFace.w > 0.2 && aFace.w < 0.7 ? 1.0 : 0.0; // (0.55: lit as hair too)
    vRest = restPos;
    const vec3 world = vWorld;
    // the tracer's own projection (micro_mesh.vert)
    const vec3 d = world - pc.camPos.xyz;
    const float zc = dot(d, pc.camFwd.xyz);
    const float xc = dot(d, pc.camRight.xyz);
    const float yc = dot(d, pc.camUp.xyz);
    gl_Position = vec4(xc / (pc.a.x * pc.a.y), -yc / pc.a.x, zc - kMeshNear, zc);
    if (mirrorView()) // cut at the glass instead (the depth still grows along every ray)
        gl_Position.z = 0.25 * beforeMirror(world);
    vShadow = uFace[w * kFaceRows + 8];
    vShadowTile = uFace[w * kFaceRows + 9].x - 1.0;
    if (kShadowPass == 2) {
        gl_Position = sunMapPlace(world);
        if (aFace.z > 0.75 && aFace.w > 0.5) // a flame's hull casts nothing
            gl_Position.z = 2.0;
        return;
    }
    if (kShadowPass == 1) {
        vec3 sr, su, sf;
        ownShadowFrame(pc.sunDir.xyz, sr, su, sf);
        const vec3 q = (world - vShadow.xyz) / max(vShadow.w, 1e-3);
        // a flame's hull casts nothing: outside the depth range, clipped
        const bool hull = aFace.z > 0.75 && aFace.w > 0.5;
        gl_Position = vec4(dot(q, sr), dot(q, su), hull ? 2.0 : 0.5 + 0.5 * dot(q, sf), 1.0);
        return;
    }
    // -3: the hull of a flame (both marks): the frag burns it, from the foot of
    // the flame (vRefH, world) and its height (vFold)
    if (aFace.z > 0.75 && aFace.w > 0.5) {
        vSkin = -3.0;
        vRefH = microShadeFromBaked(w, uFace[w * kFaceRows + 5].xyz);
        vFold = uFace[w * kFaceRows + 5].w;
        vFlameWide = uFace[w * kFaceRows + 7].x;
    }
    // -4: a mirror's glass; -5: one whose picture is this frame's
    if (gl_InstanceIndex > 0)
        vSkin = -3.0 - float(gl_InstanceIndex);
}
