#include "voxel/grass_cards.hpp"
#include "voxel/common.hpp"
#include "voxel/heightmap.hpp"

#include <cmath>
#include <iterator>
#include <algorithm>
#include <cstdint>
#include <random>

namespace vf::voxel {
namespace {

// The meadow is not one meadow. Over tens of metres the isle changes from a dry
// pasture to a flower meadow, a clover lawn and a stand of tall lush grass; each
// has its own mix of the plants on the sheets and of the original grass, its own
// heights and its own colour.
struct Biome {
    float sheetDensity;   // how many of the sheets' clumps stand here
    float oldShare;       // how much of the ground between them the original grass fills
    float oldLen;         // the original grass's height, against its usual
    float plant[8];       // the weights of kPlants (grass tuft, clover, weed, fern, tall fine grass,
                          // short fine grass, daisies, purple clover and pink spikes)
    float tint[3];        // the colour of the blades
};
constexpr Biome kBiomes[4] = {
    // dry pasture: straw, few flowers
    { 0.40f, 1.00f, 0.85f, { 0.3f, 0.2f, 0.3f, 0.1f, 0.6f, 0.9f, 0.5f, 0.4f }, { 1.15f, 1.00f, 0.80f } },
    // flower meadow: what the meadow sheets were made for
    { 1.00f, 0.75f, 1.00f, { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }, { 1.00f, 1.00f, 1.00f } },
    // clover lawn: short, weeds and clover, little else
    { 1.00f, 0.30f, 0.55f, { 0.4f, 3.0f, 2.0f, 0.3f, 0.2f, 2.2f, 1.0f, 1.0f }, { 0.88f, 1.08f, 0.80f } },
    // tall lush grass and ferns, the dark green of the wetter ground
    { 0.80f, 0.95f, 1.15f, { 1.0f, 0.3f, 0.6f, 3.0f, 1.8f, 0.4f, 0.3f, 0.4f }, { 0.68f, 0.92f, 0.70f } },
};

// Per-candidate randomness. The old code drew one sequential mt19937 stream,
// which made a card's position depend on every candidate before it — so a
// partial rebuild could not reproduce the same cards without walking (and
// shading) the whole world. A hash keyed by the candidate index makes each
// card independent of its neighbours: a brush-sized region can be regenerated
// exactly, with the same positions the full bake produced.
float hash01(uint32_t i, uint32_t salt)
{
    uint32_t h = i * 747796405u + salt * 2891336453u + 7331u;
    h = (h ^ (h >> 16)) * 2246822519u;
    h = (h ^ (h >> 13)) * 3266489917u;
    h ^= h >> 16;
    return float(h & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

// Smooth value noise in 0..1 over the ground plane; `scale` is the feature
// size in metres. A pure function of position, so a region rebuild matches.
float vnoise(float x, float z, float scale, uint32_t salt)
{
    const float fx = x / scale, fz = z / scale;
    const float ix = std::floor(fx), iz = std::floor(fz);
    float tx = fx - ix, tz = fz - iz;
    tx = tx * tx * (3.0f - 2.0f * tx);
    tz = tz * tz * (3.0f - 2.0f * tz);
    const auto at = [&](float dx, float dz) {
        return hash01(uint32_t(int32_t(ix + dx) * 73856093) ^ uint32_t(int32_t(iz + dz) * 19349663), salt);
    };
    return (at(0, 0) * (1 - tx) + at(1, 0) * tx) * (1 - tz) +
           (at(0, 1) * (1 - tx) + at(1, 1) * tx) * tz;
}

// One table for both sheets: plant, weight, height range (m). Cells
// are square, so a card is as wide as it is tall. The plants grow in patches of
// their own (size in m; 0 = even), so the meadow changes from place to place: a
// clover lawn here, a drift of dandelions beyond. `bunch`: a bunch of grass.
struct Plant { int layerA, layerB, cell; float weight, lo, hi, patch; bool bunch = false; };
constexpr Plant kPlants[] = {
    { kMeadowSheetLayer, kMeadowSheetLayerB, 0, 0.18f, 0.30f, 0.55f, 15.0f, true }, // grass tuft
    { kMeadowSheetLayer, kMeadowSheetLayerB, 1, 0.015f, 0.30f, 0.44f, 5.0f },  // clover
    { kMeadowSheetLayer, kMeadowSheetLayerB, 2, 0.01f, 0.30f, 0.52f, 7.0f },  // broad-leaf weed
    { kMeadowSheetLayer, kMeadowSheetLayerB, 3, 0.01f, 0.30f, 0.52f, 8.0f },  // fern
    { kWildSheetLayer, kWildSheetLayerB, 0, 0.08f, 0.50f, 0.85f, 11.0f, true }, // tall fine grass
    { kWildSheetLayer, kWildSheetLayerB, 1, 0.50f, 0.20f, 0.36f, 10.0f, true }, // short fine grass
    { kWildSheetLayer, kWildSheetLayerB, 2, 0.10f, 0.30f, 0.50f, 4.0f },      // daisies and small yellow
    { kWildSheetLayer, kWildSheetLayerB, 3, 0.08f, 0.30f, 0.50f, 4.5f },      // purple clover and pink spikes
};

size_t plantAt(float x, float z, const Biome& bio, float pick)
{
    constexpr size_t kN = std::size(kPlants);
    float w[kN], total = 0.0f;
    for (size_t i = 0; i < kN; ++i) {
        const float n = vnoise(x, z, kPlants[i].patch, 100u + uint32_t(i));
        const float m = (n - 0.3f) / 0.45f;               // 0 off the patch, 1 in it
        const float patchy = 0.08f + 2.4f * std::clamp(m, 0.0f, 1.0f);
        w[i] = kPlants[i].weight * bio.plant[i] * (i == 0 ? 0.6f + 0.8f * n : patchy);
        total += w[i];
    }
    pick *= total;
    size_t k = 0;
    for (float acc = w[0]; k + 1 < kN && pick >= acc; acc += w[++k]) {}
    return k;
}

} // namespace

int grassBiomeAt(float x, float z, int mat, float blur)
{
    const float bn = vnoise(x, z, 60.0f, 300u) + blur * 0.10f - (mat == 1 ? 0.10f : 0.0f);
    return bn < 0.54f ? 0 : bn < 0.62f ? 1 : bn < 0.70f ? 2 : 3;
}

bool grassFreshAt(float x, float z, float blur)
{
    return vnoise(x, z, 24.0f, 812u) + blur * 0.12f > 0.69f;
}

bool grassStalksAt(float x, float z)
{
    return vnoise(x, z, 38.0f, 555u) > 0.73f;
}

int grassKindAt(float x, float z, float blur)
{
    const float n = vnoise(x, z, 21.0f, 941u) + blur * 0.10f;
    const float m = vnoise(x, z, 27.0f, 977u) + blur * 0.10f;
    return n > 0.62f ? kSoftGrassLayer : n < 0.34f ? kBroadGrassLayer : m > 0.63f ? kEarsGrassLayer : kOldGrassLayer;
}

float grassHeightAt(float x, float z)
{
    // broad patches with a fairly quick change between them, and a little unrest in each
    const float n = vnoise(x, z, 15.0f, 601u);
    const float step = std::clamp((n - 0.30f) / 0.40f, 0.0f, 1.0f);
    const float patch = step * step * (3.0f - 2.0f * step);
    return 0.60f + 0.78f * patch + 0.24f * (vnoise(x, z, 3.5f, 602u) - 0.5f);
}

float grazedAt(const GrassPasture& pasture, float x, float z)
{
    float most = 0.0f;
    const float ragged = 0.30f * (vnoise(x, z, 2.6f, 603u) - 0.5f);
    for (const glm::vec4& g : pasture.grounds) {
        const float d = std::hypot(x - g.x, z - g.y) / std::max(g.z, 0.1f) + ragged;
        const float k = std::clamp((1.0f - d) / 0.35f, 0.0f, 1.0f);
        most = std::max(most, g.w * k * k * (3.0f - 2.0f * k));
    }
    return most;
}

std::vector<GrassCard> buildGrassCards(const GrassCardLayerFn& layerForCard,
                                       float spacing, int perCell, const glm::vec4* region,
                                       const GrassPasture& pasture)
{
    std::vector<GrassCard> out;
    const HeightMap& hm = sharedHeightmap();
    if (!hm.loaded() || perCell <= 0)
        return out;

    const float half = WORLD * 0.5f;
    // UNGRIDDED placement. A regular cell grid - even with jitter - leaves a
    // visible lattice at close range (the reference has no such pattern), and
    // plain random positions leave bunches and gaps. The points of a sequence that
    // fills the square evenly at every density (Roberts' R2), each moved a little by
    // chance; what grows there goes by the golden ratio, which leaves every kind even in
    // itself too (measured: other numbers, his R3 among them, do not). Those whose ground material has no binding cost one height lookup.
    const int attempts = std::max(1, int(WORLD * WORLD / (spacing * spacing)) * perCell);
    const float apart = 1.3f * WORLD / std::sqrt(float(attempts)); // m between two of them, and a little
    for (int i = 0; i < attempts; ++i) {
        const uint32_t id = uint32_t(i);
        const auto even = [&](double step) { return float(std::fmod(0.5 + step * double(i), 1.0)); };
        const float x = even(0.7548776662466927) * WORLD - half + apart * (hash01(id, 0u) - 0.5f);
        const float z = even(0.5698402909980532) * WORLD - half + apart * (hash01(id, 1u) - 0.5f);
        const float kind = even(0.6180339887498949);
        // Region-only rebuild: skip the expensive height/material/field
        // lookups for every candidate outside the painted rectangle. The
        // hash keys are index-based, so the kept cards are bit-identical to
        // the ones a full rebuild would emit at these very positions.
        if (region && (x < region->x || x > region->z ||
                       z < region->y || z > region->w))
            continue;
        // The live texture/store decides both the layer and the root height.
        // Nothing here is baked into the scene: change the texture binding or
        // paint the ground and the next rebuild moves the grass with it.
        float H = 0.0f;
        int mat = 0;
        const int layer = layerForCard(x, z, 0, H, mat);
        if (layer < 0 || H < WATER_LEVEL + 0.02f)
            continue;

        bool sheet = layer == kMeadowSheetLayer;
        int cardLayer = layer;
        // Which meadow this is. The coastal grass (a sandy ground) leans dry; the
        // card's own hash blurs the borders.
        const Biome& bio = kBiomes[grassBiomeAt(x, z, mat, hash01(id, 16u) - 0.5f)];
        // The sheet's plants are whole clumps, not single blades: far fewer
        // of them, each large enough to show its photographed detail.
        // Density drifts over tens of metres: thick stands, thin spots. Where
        // no clump stands, the original grass cards fill the ground, more of
        // them in some places than in others, so the meadow is the one we had
        // with the flowers and weeds of the sheets in it.
        // In some stretches (about a third of the isle) the old ground cover grows in
        // place of most of it: the nandina stalks, dense, with only a few flowers.
        const bool stalks = grassStalksAt(x, z);
        const bool fresh = grassFreshAt(x, z, hash01(id, 18u) - 0.5f);
        // Where the sheep are, the meadow is bitten down, and most of its flowers with it.
        const float grazed = grazedAt(pasture, x, z);
        if (grazed > 0.9f)
            continue; // trodden or burnt bare
        const float tall = grassHeightAt(x, z) * (1.0f - grazed);
        bool turf = false;
        const float flowers = (stalks ? 0.4f : 1.0f) * bio.sheetDensity * (fresh ? 0.14f : 0.22f) *
                              (0.35f + 1.1f * vnoise(x, z, 9.0f, 90u)) * (1.0f - 1.4f * grazed);
        const auto oldGrass = [&](float at) { // `at`: 0..1, which of it
            const bool leafy = stalks && grazed < 0.1f; // (sheep leave no thicket)
            const float share = leafy ? 0.6f : std::max(bio.oldShare * 0.95f * (0.65f + 0.8f * vnoise(x, z, 14.0f, 77u)), 1.5f * grazed);
            sheet = false;
            // between the tufts no bare ground: a low, dense turf
            turf = at >= share;
            cardLayer = turf ? kSoftGrassLayer
                        : leafy ? kNandinaLayer : grassKindAt(x, z, hash01(id, 21u) - 0.5f);
        };
        if (sheet && kind > flowers)
            oldGrass((kind - flowers) / (1.0f - flowers));
        size_t plant = 0;
        if (sheet) { // which of the sheets' plants; its bunches of grass are left out for the even stand of the rest
            plant = plantAt(x, z, bio, hash01(id, 12u));
            if (kPlants[plant].bunch)
                oldGrass(0.0f);
        }

        const glm::vec2 g = hm.gradient(x, z);
        const glm::vec3 nrm = glm::normalize(glm::vec3(-g.x, 1.0f, -g.y));
        const float ang = hash01(id, 2u) * 6.2831853f;
        // The long and the short blades stand side by side on every card (tools/
        // draw_grass_tufts.py), so the cards themselves differ little: none sticks out.
        float len = ((fresh ? 0.40f : 0.32f) + (fresh ? 0.20f : 0.17f) * hash01(id, 3u)) *
                    (sheet ? 1.0f : bio.oldLen * tall);
        float wid = 0.018f + 0.050f * hash01(id, 4u);
        float lean = 0.05f + 0.28f * hash01(id, 5u);
        float layerCode = float(cardLayer);
        if (cardLayer == kOldGrassLayer) {
            // one of its three stands of fine blades (tools/draw_grass_tufts.py), a
            // third as wide as tall like the picture's, some slimmer, some fuller
            wid = len * (0.24f + 0.18f * hash01(id, 4u));
            layerCode += float(5 + int(2.999f * hash01(id, 19u))) * 0.125f;
        } else if (cardLayer >= kSoftGrassLayer && cardLayer <= kBroadGrassLayer) {
            if (turf)
                len = (0.12f + 0.10f * hash01(id, 3u)) * (0.75f + 0.25f * tall);
            else if (cardLayer == kEarsGrassLayer)
                len = std::max(len * 1.10f, 0.30f * tall);
            wid = turf ? len * (0.90f + 0.50f * hash01(id, 4u)) : len * (0.34f + 0.20f * hash01(id, 4u));
            layerCode += float(5 + int(2.999f * hash01(id, 19u))) * 0.125f;
        }
        if (sheet) {
            const Plant& pl = kPlants[plant];
            len = (pl.lo + (pl.hi - pl.lo) * hash01(id, 3u)) * (0.35f + 0.65f * tall);
            wid = len * (0.75f + 0.5f * hash01(id, 13u));
            lean = (pl.lo > 0.5f ? 0.22f : 0.10f) * hash01(id, 5u);
            const int variant = hash01(id, 14u) < 0.5f ? pl.layerA : pl.layerB;
            layerCode = float(variant) + float(pl.cell + 1) * 0.125f;
        }
        const glm::vec3 dir = glm::vec3(std::cos(ang) * lean, 1.0f,
                                        std::sin(ang) * lean) * len;
        // sunk a little: the foot of the plant is hidden in the turf
        const glm::vec3 root { x, H - 0.02f - 0.05f * len, z };
        // Per-channel tone: a clump is not a clone. Red drifts toward dry
        // straw, blue stays low for green foliage, and all three vary
        // independently so the meadow keeps its colour spread.
        GrassCard c;
        c.rootLayer = glm::vec4(root, layerCode);
        c.dirWidth = glm::vec4(dir, wid);
        c.normAlpha = glm::vec4(nrm, (sheet ? 0.95f : 0.78f) + 0.04f * hash01(id, 6u));
        // The target picture's meadow is olive with a good share of dry brown blades and
        // some dark ones. They are mixed on every card; from card to card the colour only
        // drifts, or each would stand out as a bunch of its own.
        glm::vec3 tone(0.89f, 0.94f, 0.73f); // the green of the living blades
        const float dry = hash01(id, 17u);
        if (turf)
            tone = glm::vec3(0.78f, 0.86f, 0.62f); // in the others' shade
        else if (dry < 0.32f)
            tone = glm::vec3(1.09f, 1.07f, 0.85f); // some straw among them
        else if (dry > 0.84f)
            tone = glm::vec3(0.79f, 0.88f, 0.68f); // darker
        // the fresh stretches: no straw, and bright enough to undo grass.frag's olive
        // (its multiplier is 0.27 0.28 0.38 where it was 0.84 0.92 0.76)
        if (fresh && !turf)
            tone = glm::vec3(3.11f, 3.29f, 2.00f);
        c.tintMat = glm::vec4(bio.tint[0] * tone.x * (0.90f + 0.20f * hash01(id, 7u)),
                              bio.tint[1] * tone.y * (0.94f + 0.12f * hash01(id, 8u)),
                              bio.tint[2] * tone.z * (0.88f + 0.24f * hash01(id, 9u)), float(mat));
        out.push_back(c);
    }
    return out;
}

} // namespace vf::voxel
