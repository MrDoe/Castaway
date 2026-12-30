#version 460
#extension GL_GOOGLE_include_directive : require
// Ground foliage cards, RASTER path (fragment stage).
//
// Samples the CC0 photo card from the shared atlas at the layer bound to the
// ground material (no material id is hardcoded here), depth-tests against the
// G-buffer like fur.frag, and adds the SAME alpha-weighted terms to the SAME
// five accumulation targets the fur composite folds into HDR. No new
// composite pass, no new binding except the card SSBO (31) in the vertex
// stage. A card behind the world or behind water is discarded.

layout(set = 0, binding = 14, rgba16f) uniform readonly highp image2D uOutGPos;
layout(set = 0, binding = 22) uniform sampler2DArray uTexAtlas;

layout(push_constant) uniform PC {
    vec4 camPos;
    vec4 camRight;
    vec4 camUp;
    vec4 camFwd;
    vec4 a;
    vec4 b;
    vec4 sunDir;
    vec4 misc;
} pc;

layout(location = 0) in vec3 vWorld;
layout(location = 1) in vec3 vN;
layout(location = 2) in vec2 vUV;
layout(location = 3) flat in vec4 vCard;  // layer, alpha, material id, tone
layout(location = 4) flat in float vEnergy;
layout(location = 5) flat in vec3 vTint;
layout(location = 6) in vec3 vMove;

// Specialisation constant: the depth PRE-pass of the same shader. The cards are accumulated
// (summed and averaged in the composite), which mixes every card in a pixel, so a daisy in
// front of a blade came out half blade and the shadow of a wall behind showed through the
// grass. The pre-pass writes the depth of the nearest SOLID card only; the colour pass then
// keeps just the fragments at or in front of it. Nearest wins, as it does for a plant.
// Where it wins it also EMPTIES the sums: a trunk behind had already been added there,
// and showed through the blades in front of it.
layout(constant_id = 0) const bool kDepthPass = false;

layout(location = 0) out vec4 oA;
layout(location = 1) out vec4 oB;
layout(location = 2) out vec4 oC;
layout(location = 3) out vec4 oD;
layout(location = 4) out vec4 oE;

const float kWaterLevel = -0.9;

void main()
{
    if ((int(pc.misc.x + 0.5) & 65536) != 0 && vWorld.y > kWaterLevel + 0.01)
        discard; // above the sea, seen from in it (splat.frag draws the surface)

    // Clamp UVs: the atlas sampler is REPEAT, so edge texels would wrap.
    vec2 uv = clamp(vUV, vec2(0.0), vec2(1.0));
    // A card on a plant sheet carries its cell in the fraction of the layer,
    // (cell + 1) / 8; the sheet holds a 2x2 grid of plants, foot at the
    // bottom of each cell, and the card's root edge is vUV.y = 0.
    const float layer = floor(vCard.x);
    const float cell = round(fract(vCard.x) * 8.0) - 1.0;
    if (vCard.w > 0.5)
        uv.x = 1.0 - uv.x; // half the cards are mirrored
    const bool stand = cell >= 4.0;
    if (stand) { // the three stands of grass blades side by side
        uv.y = 1.0 - uv.y;
        uv.x = (uv.x + cell - 4.0) / 3.0;
    } else if (cell >= 0.0) {
        uv.y = 1.0 - uv.y;
        uv = (uv + vec2(mod(cell, 2.0), floor(cell * 0.5))) * 0.5;
    }
    // Let the card's screen footprint choose the atlas mip. The photographed
    // blades are still sharpened slightly compared with the automatic LOD, but
    // not forced to level 0: a forced base mip is what turns distant grass
    // into per-frame sparkles that TAA then tries to average.
    const vec3 uvLayer = vec3(uv, layer);
    // Seen from above a card is squeezed along its blades, and the mip for that made one solid green slab
    // of them. The blades stand side by side: what counts is how fine the picture is across them.
    const float across = log2(max(length(vec2(dFdx(uv.x), dFdy(uv.x))) * float(textureSize(uTexAtlas, 0).x), 1e-4));
    const float widest = textureQueryLod(uTexAtlas, uv).x;
    const float lod = clamp(max(min(across, widest), widest - 2.5) - 0.25, 0.0, 6.0);
    vec4 tex = textureLod(uTexAtlas, uvLayer, lod);
    // From some way off the blades, a few texels wide, read as haze: widen them by
    // about a texel on each side. A transparent texel next to a blade takes the
    // blade's colour (its own is the background's). Close up they stay as thin as
    // they are drawn.
    const float far = smoothstep(0.3, 1.8, lod);
    if (far > 0.0) {
        const float texel = 1.0 / 512.0;
        const vec2 taps[4] = vec2[4](vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0));
        vec4 best = tex;
        for (int i = 0; i < 4; ++i) {
            const vec4 s = textureLod(uTexAtlas, vec3(clamp(uv + taps[i] * texel, vec2(0.0), vec2(1.0)), layer), lod);
            const float wider = s.a * (stand ? 0.55 : 0.9) * far;
            if (wider > best.a)
                best = vec4(s.rgb, wider);
        }
        tex = best;
    }
    // pc.misc.z is tonemapLook in the shared push, which neither grass stage
    // reads; FurPass re-pushes just the grass draw with the opacity slider
    // there. Scaling here (rather than in the composite) makes every
    // accumulation term — and so the final 1-exp(-sumA) coverage — fade
    // together, and keeps the sun-shadow tagging in oE.w consistent.
    const float opacity = clamp(pc.misc.z, 0.0f, 1.0f);
    // The composite turns the summed alpha into coverage = 1 - exp(-sum), so a
    // card of opacity o must add -ln(1 - o): then one card covers exactly o,
    // where the plain sum left a solid leaf at 60 % and the meadow see-through.
    // The photo's alpha is soft (resampled edges, half-covered interiors):
    // push it toward 0 or 1 so a blade is either there or not, and a card
    // reaches full strength. A blade widened to 1.5 px keeps most of its
    // strength (sqrt of the ink ratio), or distant grass fades to a haze.
    // The wild sheet's flowers and fine blades are mostly half-transparent texels (3 % of it is
    // opaque), so a threshold at 0.5 left daisies and clumps as ghosts that show through each
    // other: anything over about a quarter is a plant, and plant is solid.
    // (Close up, where every texel shows, that would add its soft rim to the blade.)
    // (The blades of a stand of grass are all over its card: there a quarter is the gap
    // between two, and as a plant it would make the card one solid strip.)
    const vec2 fromFar = stand ? vec2(0.24, 0.62) : vec2(0.04, 0.26);
    const float crisp = smoothstep(mix(0.22, fromFar.x, far), mix(0.55, fromFar.y, far), tex.a);
    const float solid = clamp(crisp * max(vCard.y, 0.97), 0.0, 0.995);
    // The root fades in over the first tenth of the card, so no blade shows
    // the card's straight lower edge: it sinks into the turf instead.
    const float rootFade = smoothstep(0.0, 0.14, vUV.y);
    const float alpha = -log(1.0 - solid * rootFade) * sqrt(vEnergy) * opacity;
    if (alpha < 0.01)
        discard;

    // Depth reference: the nearest opaque surface already in the G-buffer.
    const vec2 ndc = gl_FragCoord.xy / vec2(pc.a.z, pc.a.w) * 2.0 - 1.0;
    const vec3 rd = normalize(pc.camFwd.xyz + ndc.x * pc.a.x * pc.a.y * pc.camRight.xyz -
                              ndc.y * pc.a.x * pc.camUp.xyz);
    const vec4 gp = imageLoad(uOutGPos, ivec2(gl_FragCoord.xy));
    const bool hasScene = !(gp.xyz == vec3(0.0));
    const float sceneT = hasScene ? dot(gp.xyz - pc.camPos.xyz, rd) : 1e9;
    if (dot(vWorld - pc.camPos.xyz, rd) > sceneT + 0.02)
        discard;

    if (kDepthPass) {
        if (solid * rootFade < 0.6)
            discard; // an edge or a gap: leave it to the colour pass
        oA = oB = oC = oD = oE = vec4(0.0);
        return;
    }

    // The ground's normal, for every blade and from either side. Turned towards the
    // viewer (as a card's own face would be) it pointed down wherever one looked up at
    // a blade: no sun above eye level, a pale band across the meadow that read as
    // see-through grass.
    const vec3 n = normalize(vN);
    const float ndl = max(dot(n, normalize(pc.sunDir.xyz)), 0.0);
    // A grounded blade has a dark root and a lit tip: the composite's sky
    // term handles the rest. Bake a simple gradient into the AO term.
    const float ao = mix(0.55, 1.05, vUV.y);
    // The photo carries its own colour; a per-card tone keeps clumps from
    // looking like clones. Material id feeds the composite's palette lookup.
    vec3 alb = tex.rgb * (0.92 + 0.36 * vCard.w); // barn look-match 2026-12-04
    // The photos are vivid: a meadow in real light is greyer and yellower.
    const float luma = dot(alb, vec3(0.2126, 0.7152, 0.0722));
    // Measured against the target picture (2026-12-06): its meadow shows about 0.55 of
    // this brightness (the albedo is linear, so that is about 0.3 here), olive rather
    // than lime, while the sky, the sand and the walls stay as they are.
    alb = mix(vec3(luma), alb, 0.62) * vec3(0.27, 0.28, 0.38); // greyer, darker, olive
    // The original tuft is full of straw-coloured blades: in the noon sun the
    // meadow read as a hay field. Pull it towards green (layer 57 and the grasses drawn
    // like it, 71..73: grass_cards.hpp).
    if (layer == 57.0 || layer >= 71.0)
        alb *= vec3(0.80, 0.97, 0.72);
    alb *= vTint; // dry pasture, clover lawn or lush grass (grass_cards.cpp kBiomes)
    // Whatever the photo and the tint made of it: blades have two thirds as much red as green at the
    // least and are never emerald.
    alb = mix(vec3(dot(alb, vec3(0.2126, 0.7152, 0.0722))), alb, 0.80);
    alb.r = max(alb.r, 0.70 * alb.g);

    oA = vec4(alpha, alpha * ndl, alpha * ao, alpha * vCard.z);
    oB = vec4(alpha * vWorld, -alpha); // w below 0: a blade, and oE holds how it moves
    oC = vec4(alpha * n, 0.0);
    oD = vec4(alpha * alb, 0.0);
    // xyz is how it moved since the last frame, for the TAA (a card has no skeleton, so
    // the composite takes its position for the rest position). w carries THIS card's raw sun term
    // (alpha * ndl) so the composite can apply sun occlusion to grass cards
    // only: fur cards leave w = 0 and keep their CPU-baked sun shadow. That
    // is why the two card kinds can share one accumulator set and one
    // composite without the grass shadow double-darkening the fleece.
    oE = vec4(alpha * vMove, alpha * ndl);
}
