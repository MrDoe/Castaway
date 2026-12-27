#pragma once
// Ground foliage cards: thin vertical photographic blades standing on the
// terrain, rendered by the FurPass's raster pipeline (one instanced quad per
// card) and composited through the same accumulation targets as fur.
//
// This is the SAME primitive the micro objects use for fur: a real raster card
// with per-fragment alpha and a G-buffer depth test, not a surfel shading
// trick. The card's atlas layer is the one bound to the ground material in the
// scenery's "foliageCards" table, so no material or card is hardcoded here.
#include <functional>
#include <vector>
#include <cstdint>

#include <glm/glm.hpp>

namespace vf::voxel {

// The atlas layer of the "meadow" plant sheet (assets/textures/cards/cards.json,
// tools/pack_plant_sheet.py): four plants in a 2x2 grid. A card standing on it
// picks one plant and is sized for it; the choice rides in the fractional part
// of GrassCard::rootLayer.w, (cell + 1) / 8, which grass.frag unpacks.
// The grass tufts ("grass" in cards.json, tools/draw_grass_tufts.py), which the
// meadow sheets are mixed with: they fill the ground between the sheets' clumps.
// Three of them side by side, cells 4..6 of the layer code.
constexpr int kOldGrassLayer = 57;
// The nandina card, the ground cover the isle wore for a long time: long thin stalks of
// golden and green leaflets. It grows in stretches of its own ("old grass" regions).
constexpr int kNandinaLayer = 61;
constexpr int kMeadowSheetLayer = 67;
// Its companion, tools/pack_wild_sheet.py: tall grass, short grass, dandelions
// and wildflowers. Cards on the meadow sheet's binding draw from both sheets;
// the sheet is the integer part of rootLayer.w, so the shader needs no list.
constexpr int kWildSheetLayer = 68;
// Second arrangements of the same plants (the tools' --seed), so one plant is
// not one picture; the renderer mirrors cards on top of that.
constexpr int kMeadowSheetLayerB = 69;
constexpr int kWildSheetLayerB = 70;
// More grasses drawn like the first (tools/draw_grass_tufts.py --kind), three tufts each:
// a dense hair-fine one, one with ripe ears, one with broad leaves. Each fills stretches of its own.
constexpr int kSoftGrassLayer = 71;
constexpr int kEarsGrassLayer = 72;
constexpr int kBroadGrassLayer = 73;
// the layers that ride along with the meadow sheet: the other sheets and the grasses between them
inline bool isPlantSheetCompanion(int layer)
{
    return (layer >= 68 && layer <= kBroadGrassLayer) || layer == kOldGrassLayer || layer == kNandinaLayer;
}

// 64 B, four vec4s, matching the shader's gCards[] layout.
struct alignas(16) GrassCard {
    // xyz = world-space root, w = shared atlas layer for the photo card
    glm::vec4 rootLayer;
    // xyz = strand direction * length (metres), w = card width (metres)
    glm::vec4 dirWidth;
    // xyz = surface normal, w = peak alpha
    glm::vec4 normAlpha;
    // rgb = per-card tone, w = ground material id
    glm::vec4 tintMat;
};

// Build crossed cards over every terrain cell whose ground material has a
// foliage-card binding. `layerForCard(x, z, mat)` returns the atlas layer or
// -1, resolving the material + per-cell texture override against the atlas.
// Returns an empty vector when no material is bound (the pass stays inert).
// `region` (xlo, zlo, xhi, zhi in world metres) restricts generation to the
// painted rectangle for an incremental rebuild. Placement is a hash of the
// candidate index, so a region's cards are bit-identical to the full bake's.
// The callback is the ONLY source of the answer "does grass grow here": it
// returns the atlas layer (-1 = no) and writes the WORLD Y of the live top
// surface into outHeight. Nothing about placement comes from the baked
// heightmap — grass is a runtime property of the bound texture, like glow.
using GrassCardLayerFn = std::function<int(float x, float z, int mat,
                                           float& outHeight, int& outMaterial)>;
// Which kind of meadow grows at a place: 0 dry pasture, 1 flower meadow, 2 clover
// lawn, 3 tall lush grass. `blur` (-0.05..0.05) roughens the borders.
int grassBiomeAt(float x, float z, int mat, float blur);
// Whether the meadow here wears the earlier fresh green (bright, a little taller, no
// straw) instead of the olive one. `blur` as for grassBiomeAt.
bool grassFreshAt(float x, float z, float blur);
// Whether the old nandina stalks take the place of most of the meadow here.
bool grassStalksAt(float x, float z);
// The atlas layer of the grass that fills this stretch, and how tall the meadow
// stands here against its usual (0.55 low .. 1.5 high): both in broad patches.
int grassKindAt(float x, float z, float blur);
float grassHeightAt(float x, float z);
// Where the grass is kept low, by animals that graze or by feet: x, z, the radius (m)
// and what share of the height is gone in the middle.
struct GrassPasture {
    std::vector<glm::vec4> grounds;
};
// The share of the height that is gone here; the edge of a ground is uneven.
float grazedAt(const GrassPasture& pasture, float x, float z);
std::vector<GrassCard> buildGrassCards(const GrassCardLayerFn& layerForCard,
                                       float spacing = 0.15f, int perCell = 3,
                                       const glm::vec4* region = nullptr,
                                       const GrassPasture& pasture = {});

} // namespace vf::voxel
