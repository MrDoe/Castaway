#include "game/felling.hpp"

#include "game/dig.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <set>

namespace vf::game {
namespace {

using voxel::GrassCard;

constexpr float kNotch = 0.13f;     // m up and down from the notch's middle (the roots end below it)
constexpr float kCutNotch = 0.08f;  // the same for a cut through the lying stem
constexpr float kLong = 1.08f;      // the tool draws a bark card's axis so much too long
constexpr float kCore = 0.62f;      // how thick the wood in the world is against the bark
constexpr float kClimb = 2.2f;      // m up the stem that he can still strike at
// what a bark card's last number says to the shader (leaf.frag)
constexpr int kFlatFar = 1, kFlatNear = 2, kHewn = 4; // (hewn, both ends are flat)
const glm::vec3 kUp(0.f, 1.f, 0.f);

bool isBark(const GrassCard& c) { return c.rootLayer.w > 999.f; }
bool isHewn(const GrassCard& c) { return isBark(c) && int(c.tintMat.w) & kHewn; }

// The upright stem, by the height over its foot.
struct StemCards {
    std::span<const GrassCard> cards;
    float foot;

    glm::vec3 end(size_t k) const { return glm::vec3(cards[k].rootLayer) + glm::vec3(cards[k].dirWidth) / kLong; }
    float low(size_t k) const { return cards[k].rootLayer.y - foot; }
    float high(size_t k) const { return end(k).y - foot; }
    size_t holding(float h) const
    {
        for (size_t k = 0; k + 1 < cards.size(); ++k)
            if (h < high(k))
                return k;
        return cards.size() - 1;
    }
    glm::vec3 at(float h) const
    {
        const size_t k = holding(h);
        const float s = (h - low(k)) / std::max(high(k) - low(k), 1e-4f);
        return glm::mix(glm::vec3(cards[k].rootLayer), end(k), s);
    }
    float radius(float h) const
    {
        const size_t k = holding(h);
        const float s = std::clamp((h - low(k)) / std::max(high(k) - low(k), 1e-4f), 0.f, 1.f);
        return 0.5f * glm::mix(cards[k].dirWidth.w, cards[k].normAlpha.x, s);
    }
    float top() const { return high(cards.size() - 1); }
};

// Where a part of the tree has got to: turned by R round `from`, which has gone to `to`.
struct Moved {
    glm::mat3 R { 1.f };
    glm::vec3 from { 0.f }, to { 0.f };
    glm::vec3 operator()(glm::vec3 p) const { return to + R * (p - from); }
};

GrassCard moved(GrassCard c, const Moved& m)
{
    c.rootLayer = glm::vec4(m(glm::vec3(c.rootLayer)), c.rootLayer.w);
    c.dirWidth = glm::vec4(m.R * glm::vec3(c.dirWidth), c.dirWidth.w);
    if (isHewn(c))
        c.tintMat = glm::vec4(m.R * glm::vec3(c.tintMat), c.tintMat.w);
    if (!isBark(c))
        c.normAlpha = glm::vec4(m.R * glm::vec3(c.normAlpha), c.normAlpha.w);
    return c;
}

GrassCard cone(const GrassCard& like, glm::vec3 a, glm::vec3 b, float ra, float rb, int flags)
{
    GrassCard c = like;
    if (flags & kHewn) // its cuts are square to the stem there
        c.tintMat = glm::vec4(glm::normalize(glm::vec3(like.dirWidth)), 0.f);
    c.rootLayer = glm::vec4(a, like.rootLayer.w);
    c.dirWidth = glm::vec4((b - a) * kLong, 2.f * ra);
    c.normAlpha.x = 2.f * rb;
    c.tintMat.w = float(flags);
    return c;
}

// The stem between two heights, with a flat face at either end where one is cut.
void piece(std::vector<GrassCard>& out, const StemCards& s, float h0, float h1, int flags, const Moved& m)
{
    const size_t begin = out.size();
    for (size_t k = 0; k < s.cards.size(); ++k) {
        const float lo = s.low(k), hi = s.high(k), a = std::max(lo, h0), b = std::min(hi, h1);
        if (b - a < 0.004f)
            continue;
        const float len = std::max(hi - lo, 1e-4f), u = (a - lo) / len, v = (b - lo) / len;
        GrassCard c = s.cards[k];
        const glm::vec3 from(c.rootLayer), to = s.end(k);
        const float wa = c.dirWidth.w, wb = c.normAlpha.x;
        c = cone(c, glm::mix(from, to, u), glm::mix(from, to, v), 0.5f * glm::mix(wa, wb, u), 0.5f * glm::mix(wa, wb, v), 0);
        c.normAlpha.y += u * c.normAlpha.z / kLong;
        c.normAlpha.z *= v - u;
        out.push_back(moved(c, m));
    }
    // The next cards' round ends must not stick out of a flat face: the piece that ends there is
    // longer than it is thick.
    const auto join = [&](size_t a) { // the card at a and the one after it are one
        GrassCard& c = out[a];
        const GrassCard& d = out[a + 1];
        c.dirWidth = glm::vec4(glm::vec3(d.rootLayer) + glm::vec3(d.dirWidth) / kLong - glm::vec3(c.rootLayer), 0.f) * kLong +
                     glm::vec4(0.f, 0.f, 0.f, c.dirWidth.w);
        c.normAlpha.x = d.normAlpha.x;
        c.normAlpha.z += d.normAlpha.z;
        out.erase(out.begin() + std::ptrdiff_t(a) + 1);
    };
    const auto stubby = [&](size_t a) { return glm::length(glm::vec3(out[a].dirWidth)) < 0.65f * out[a].dirWidth.w * kLong; };
    while (flags & kFlatNear && out.size() > begin + 1 && stubby(begin))
        join(begin);
    while (flags & kFlatFar && out.size() > begin + 1 && stubby(out.size() - 1))
        join(out.size() - 2);
    if (out.size() == begin)
        return;
    if (flags & kFlatNear)
        out[begin].tintMat.w = float(int(out[begin].tintMat.w) | kFlatNear);
    if (flags & kFlatFar)
        out.back().tintMat.w = float(int(out.back().tintMat.w) | kFlatFar);
}

// The notch: what still holds, thinner the deeper it is, off the middle towards `off`.
struct Waist {
    glm::vec3 at;
    float r;
};
Waist waist(const StemCards& s, float h, float depth, glm::vec3 off)
{
    const float r = s.radius(h), left = r * (1.f - 0.80f * std::clamp(depth, 0.f, 1.f));
    return { s.at(h) + off * (r - left), left };
}

float stemFrom(const FellingDef& def) { return def.height + kNotch; }
float stemTo(const WoodTree& t) { return t.fork.y - t.foot.y - 0.05f; }
float cutAt(const FellingDef& def, const WoodTree& t, int i) // the height of the cut before log i
{
    return glm::mix(stemFrom(def), stemTo(t), float(i) / float(std::max(1, def.logs)));
}

StemCards stemOf(const WoodTree& t, std::span<const GrassCard> base)
{
    return { base.first(size_t(t.trunk)), t.foot.y };
}

glm::vec3 lieAlong(const FelledTree& f)
{
    return awayOf(f.away) * std::cos(f.pitch) - kUp * std::sin(f.pitch);
}

// The whole of the fall in one turn. The stem leans a little as it stands.
Moved fallen(const FellingDef& def, const WoodTree& t, glm::vec3 low, const FelledTree& f, float fall)
{
    const glm::vec3 stands = glm::normalize(t.fork - low), lies = lieAlong(f);
    const float turn = std::acos(std::clamp(glm::dot(stands, lies), -1.f, 1.f));
    Moved m;
    m.R = glm::mat3_cast(glm::angleAxis(turn * fall, glm::normalize(glm::cross(stands, lies))));
    m.from = low;
    const glm::vec3 hinge = t.foot + kUp * def.height + awayOf(f.away) * t.radius; // it tips over its far edge
    m.to = glm::mix(hinge + m.R * (low - hinge), f.butt, fall * fall * fall);
    return m;
}

// The same from the numbers alone, without its cards: the stem runs straight to the fork.
glm::vec3 straightAt(const WoodTree& t, float h)
{
    return glm::mix(t.foot, t.fork, h / std::max(t.fork.y - t.foot.y, 0.1f));
}

float toSegment(glm::vec3 p, glm::vec3 a, glm::vec3 b)
{
    const glm::vec3 d = b - a;
    return glm::distance(p, a + d * std::clamp(glm::dot(p - a, d) / std::max(glm::dot(d, d), 1e-6f), 0.f, 1.f));
}

// Where a look passes a segment: how far off, how far along the look and along the segment.
struct Pass {
    float off, ahead, along;
};
Pass pass(glm::vec3 eye, glm::vec3 look, glm::vec3 a, glm::vec3 b)
{
    Pass best { 1e9f, 0.f, 0.f };
    for (int i = 0; i <= 32; ++i) {
        const float k = float(i) / 32.f;
        const glm::vec3 to = glm::mix(a, b, k) - eye;
        const float t = std::max(0.f, glm::dot(to, look));
        if (const float off = glm::length(to - look * t); off < best.off)
            best = { off, t, k };
    }
    return best;
}

} // namespace

bool loadWood(const std::string& path, std::vector<WoodTree>& out)
{
    out.clear();
    std::ifstream in(path, std::ios::binary);
    int32_t n = 0;
    if (!in.read(reinterpret_cast<char*>(&n), 4) || n < 0 || n > 4096)
        return false;
    std::vector<WoodTree> trees;
    std::vector<int32_t> cells;
    for (int i = 0; i < n; ++i) {
        int32_t id = 0, k[5] {};
        float v[8] {};
        in.read(reinterpret_cast<char*>(&id), 4);
        in.read(reinterpret_cast<char*>(v), sizeof v);
        if (!in.read(reinterpret_cast<char*>(k), sizeof k) || k[0] < 0 || k[1] < 0 || k[2] < 1 || k[3] < 0 ||
            k[2] + k[3] > k[1] || k[4] < 0 || k[4] > 1000000)
            return false;
        trees.push_back({ .id = id, .foot = { v[0], v[1], v[2] }, .height = v[3], .radius = v[4],
                          .fork = { v[5], v[6], v[7] }, .first = k[0], .cards = k[1], .trunk = k[2], .roots = k[3], .cells = {} });
        cells.push_back(k[4]);
    }
    for (size_t i = 0; i < trees.size(); ++i)
        for (int c = 0; c < cells[i]; ++c) {
            int16_t v[4] {};
            if (!in.read(reinterpret_cast<char*>(v), sizeof v))
                return false;
            trees[i].cells.push_back({ { v[0], v[1], v[2] }, v[3] });
        }
    out = std::move(trees);
    return true;
}

glm::vec3 awayOf(float yaw) { return { std::sin(yaw), 0.f, std::cos(yaw) }; }

bool limbed(const FellingDef& def, const FelledTree& f) { return f.down && f.cuts >= def.limbing; }

int cutsMade(const FellingDef& def, const FelledTree& f)
{
    return limbed(def, f) ? std::min(def.logs - 1, (f.cuts - def.limbing) / std::max(1, def.cut)) : 0;
}

bool logLoose(const FellingDef& def, const FelledTree& f, int i)
{
    if (!limbed(def, f) || i < 0 || i >= def.logs || (f.taken >> i) & 1)
        return false;
    const int made = cutsMade(def, f);
    return i < made || made == def.logs - 1;
}

int looseLogs(const FellingDef& def, const std::vector<FelledTree>& felled)
{
    int n = 0;
    for (const FelledTree& f : felled)
        for (int i = 0; i < def.logs; ++i)
            n += logLoose(def, f, i);
    return n;
}

std::string toolFor(const FellingDef& def, const FelledTree& f)
{
    if (!limbed(def, f))
        return def.ability;
    if (cutsMade(def, f) >= def.logs - 1)
        return {};
    return def.saw.empty() ? def.ability : def.saw;
}

bool allTaken(const FellingDef& def, const FelledTree& f) { return f.down && f.taken == (1 << def.logs) - 1; }

Blow strikeTree(const FellingDef& def, FelledTree& f)
{
    if (!f.down) {
        if (f.blows >= def.blows)
            return Blow::Falls;
        return ++f.blows >= def.blows ? Blow::Falls : Blow::Notched;
    }
    if (f.cuts >= def.limbing + (def.logs - 1) * def.cut)
        return Blow::None;
    const int before = cutsMade(def, f);
    if (++f.cuts <= def.limbing)
        return Blow::Limbed;
    return cutsMade(def, f) > before ? Blow::Parted : Blow::Cut;
}

float fallen(const FellingDef& def, float t)
{
    const float u = std::clamp(t / std::max(def.fallSeconds, 0.1f), 0.f, 1.f);
    return u * u * u;
}

float fallAway(const WoodTree& tree, float away, const std::vector<WoodTree>& standing,
               const std::function<float(float, float)>& ground, const std::function<bool(glm::vec3)>& blocked)
{
    constexpr float kTry = 0.261799f; // 15 degrees
    const float stem = tree.fork.y - tree.foot.y + 0.5f;
    float best = away, least = 1e30f;
    for (int k = 0; k <= 24; ++k) {
        const int step = (k + 1) / 2;
        const float yaw = away + kTry * float(k % 2 ? step : -step);
        const glm::vec3 way = awayOf(yaw);
        float cost = float(step);
        for (float d = 0.8f; d < 0.96f * tree.height; d += 0.4f) {
            const glm::vec3 p = tree.foot + way * d;
            const float g = ground(p.x, p.z);
            for (const float up : { 0.4f, 1.2f })
                if (blocked({ p.x, g + up, p.z })) {
                    cost += 1000.f;
                    break;
                }
        }
        for (const WoodTree& o : standing) {
            if (o.id == tree.id)
                continue;
            const glm::vec3 at(o.foot.x, tree.foot.y, o.foot.z);
            const float gap = toSegment(at, tree.foot, tree.foot + way * stem) - tree.radius - o.radius;
            if (gap < 0.32f) // he has to get at it, too
                cost += 60.f + 200.f * (0.32f - gap);
            else if (toSegment(at, tree.foot, tree.foot + way * tree.height) < 0.5f)
                cost += 3.f;
        }
        const glm::vec3 end = tree.foot + way * stem;
        cost += 40.f * std::max(0.f, std::abs(ground(end.x, end.z) - tree.foot.y) - 1.2f);
        if (cost < least)
            least = cost, best = yaw;
    }
    return std::remainder(best, 6.28318531f);
}

void layDown(const FellingDef& def, const WoodTree& tree, float away,
             const std::function<float(float, float)>& ground, FelledTree& f)
{
    const glm::vec3 way = awayOf(away);
    const float len = stemTo(tree) - stemFrom(def), r = tree.radius;
    glm::vec3 a = tree.foot + way * 0.45f, b = a + way * len;
    a.y = ground(a.x, a.z) + r;
    b.y = ground(b.x, b.z) + r + 0.1f; // the limbs hold the thin end up a little
    float lift = 0.f; // over what rises between them
    for (const float k : { 0.25f, 0.5f, 0.75f }) {
        const glm::vec3 p = glm::mix(a, b, k);
        lift = std::max(lift, ground(p.x, p.z) + r - p.y);
    }
    f.down = true;
    f.away = away;
    f.butt = a + kUp * lift;
    f.pitch = std::asin(std::clamp((a.y - b.y) / std::max(len, 0.1f), -0.6f, 0.6f));
}

Stem lyingStem(const FellingDef& def, const WoodTree& tree, const FelledTree& f)
{
    const float len = glm::distance(straightAt(tree, stemFrom(def)), straightAt(tree, stemTo(tree)));
    return { f.butt, f.butt + lieAlong(f) * len, tree.radius, 0.9f * tree.radius };
}

std::vector<GrassCard> dressTree(const FellingDef& def, const WoodTree& tree, std::span<const GrassCard> base,
                                 const FelledTree& f, float fall, float hours)
{
    if (f.blows <= 0 && !f.down)
        return { base.begin(), base.end() };
    std::vector<GrassCard> out;
    out.reserve(base.size() + 16);
    const StemCards stem = stemOf(tree, base);
    const Moved still;
    const size_t crown = size_t(tree.trunk + tree.roots);

    // what stays standing, up to the middle of the notch
    const float h = def.height;
    const Waist w = waist(stem, h, float(f.blows) / float(std::max(1, def.blows)), awayOf(f.away));
    piece(out, stem, -10.f, h - kNotch, kFlatFar, still);
    for (size_t k = size_t(tree.trunk); k < crown; ++k)
        out.push_back(base[k]);
    const GrassCard& like = base[stem.holding(h)];
    out.push_back(cone(like, stem.at(h - kNotch), w.at, stem.radius(h - kNotch), w.r, kHewn));

    // the shoots of the stump
    if (const float age = std::clamp((hours - f.at) / std::max(def.sproutHours, 1.f), 0.f, 1.f); f.down && age > 0.05f) {
        const int n = 8 + int(18.f * age);
        size_t from = base.size();
        for (int i = 0; i < n; ++i) {
            do {
                if (from <= crown)
                    break;
                --from;
            } while (isBark(base[from]));
            const float a = 2.39996f * float(i), up = 0.6f + 0.5f * float(i % 3);
            const glm::vec3 side(std::sin(a), 0.f, std::cos(a));
            const float size = glm::mix(0.08f, 0.40f, age) * (0.75f + 0.25f * float(i % 5) / 4.f);
            GrassCard c = base[from];
            c.rootLayer = glm::vec4(tree.foot + kUp * (h - kNotch - 0.05f * float(i % 4)) + side * (0.8f * tree.radius), c.rootLayer.w);
            c.dirWidth = glm::vec4(glm::normalize(side + kUp * up) * size, 0.95f * size);
            c.normAlpha = glm::vec4(glm::normalize(side + kUp), 0.9f);
            out.push_back(c);
        }
    }

    const Moved m = f.down ? fallen(def, tree, straightAt(tree, stemFrom(def)), f, fall) : still;
    const float top = f.down ? stemTo(tree) : stem.top();
    if (!limbed(def, f)) { // the stem is still whole, with its crown
        out.push_back(moved(cone(like, w.at, stem.at(h + kNotch), w.r, stem.radius(h + kNotch), kHewn), m));
        piece(out, stem, h + kNotch, stem.top(), kFlatNear, m);
        for (size_t k = crown; k < base.size(); ++k)
            if (!f.down || int(k % size_t(std::max(1, def.limbing))) >= f.cuts)
                out.push_back(moved(base[k], m));
    } else {
        const int made = cutsMade(def, f);
        const float part = float((f.cuts - def.limbing) % std::max(1, def.cut)) / float(std::max(1, def.cut));
        const glm::vec3 below = -(glm::transpose(m.R) * kUp); // he strikes it from above
        if (!(f.taken & 1))
            out.push_back(moved(cone(like, w.at, stem.at(h + kNotch), w.r, stem.radius(h + kNotch), kHewn), m));
        for (int i = 0; i < def.logs; ++i) {
            if ((f.taken >> i) & 1)
                continue;
            const bool last = i == def.logs - 1;
            const bool notchedHere = made < def.logs - 1 && part > 0.f;
            float lo = cutAt(def, tree, i), hi = last ? top : cutAt(def, tree, i + 1);
            int flags = last ? kFlatFar : 0;
            if (i == 0)
                flags |= kFlatNear;
            if (i > 0 && i <= made)
                lo += 0.02f, flags |= kFlatNear;
            if (!last && i < made)
                hi -= 0.02f, flags |= kFlatFar;
            if (notchedHere && i == made) { // the cut he is at, both sides of it
                const Waist cut = waist(stem, hi, part, below);
                out.push_back(moved(cone(like, stem.at(hi - kCutNotch), cut.at, stem.radius(hi - kCutNotch), cut.r, kHewn), m));
                out.push_back(moved(cone(like, cut.at, stem.at(hi + kCutNotch), cut.r, stem.radius(hi + kCutNotch), kHewn), m));
                hi -= kCutNotch;
                flags |= kFlatFar;
            }
            if (notchedHere && i == made + 1)
                lo += kCutNotch, flags |= kFlatNear;
            piece(out, stem, lo, hi, flags, m);
        }
    }
    GrassCard none {};
    none.rootLayer = glm::vec4(tree.foot - kUp * 5.f, like.rootLayer.w); // a card of no size, under the ground
    out.resize(base.size(), none);
    return out;
}

std::vector<WoodCell> cellsNow(const FellingDef& def, const WoodTree& tree, const FelledTree& f, bool inTheAir)
{
    if (f.blows <= 0 && !f.down)
        return tree.cells;
    std::vector<WoodCell> out;
    const float h = def.height;
    int wood = 0, lowest = 1 << 30;
    for (const WoodCell& c : tree.cells) {
        const float up = cellCentre(c.at).y - tree.foot.y;
        if (up < h - kNotch || (!f.down && up > h + kNotch))
            out.push_back(c);
        if (c.at.y < lowest)
            lowest = c.at.y, wood = c.mat;
    }
    if (!f.down || inTheAir)
        return out;
    std::set<std::array<int, 3>> filled;
    for (const WoodCell& c : out)
        filled.insert({ c.at.x, c.at.y, c.at.z });
    const auto put = [&](glm::ivec3 at, int mat) {
        if (filled.insert({ at.x, at.y, at.z }).second)
            out.push_back({ at, mat });
    };
    const Stem s = lyingStem(def, tree, f);
    for (int i = 0; i < def.logs; ++i) {
        if ((f.taken >> i) & 1)
            continue;
        const float k0 = float(i) / float(def.logs), k1 = float(i + 1) / float(def.logs);
        const float r = std::max(kCore * glm::mix(s.ra, s.rb, k0), 0.09f);
        const glm::vec3 in = glm::normalize(s.b - s.a) * r; // its round ends stay inside the flat ones
        const glm::vec3 a = glm::mix(s.a, s.b, k0) + in, b = glm::mix(s.a, s.b, k1) - in;
        const glm::ivec3 lo = cellOf(glm::min(a, b) - r), hi = cellOf(glm::max(a, b) + r);
        for (int x = lo.x; x <= hi.x; ++x)
            for (int y = lo.y; y <= hi.y; ++y)
                for (int z = lo.z; z <= hi.z; ++z)
                    if (toSegment(cellCentre({ x, y, z }), a, b) <= r)
                        put({ x, y, z }, wood);
    }
    if (!limbed(def, f)) { // the crown lies there too, and shades the ground
        const glm::vec3 low = straightAt(tree, stemFrom(def));
        const Moved m = fallen(def, tree, low, f, 1.f);
        for (const WoodCell& c : tree.cells) {
            const glm::vec3 p = cellCentre(c.at);
            if (p.y - tree.foot.y > h + kNotch && toSegment(p, low, tree.fork) > 1.2f * tree.radius)
                put(cellOf(m(p)), c.mat);
        }
    }
    return out;
}

TreeAim aimAtTree(const FellingDef& def, const std::vector<WoodTree>& wood, const std::vector<FelledTree>& felled,
                  glm::vec3 eye, glm::vec3 look, float reach)
{
    TreeAim best;
    best.dist = reach;
    const auto offer = [&](int tree, int log, const Pass& p, float r) {
        const float dist = std::max(0.f, p.ahead - r);
        if (p.off <= r && p.ahead > 0.f && dist < best.dist)
            best = { tree, log, dist };
    };
    for (size_t i = 0; i < wood.size(); ++i) {
        const WoodTree& t = wood[i];
        if (glm::distance(glm::vec2(t.foot.x, t.foot.z), glm::vec2(eye.x, eye.z)) > t.height + reach)
            continue;
        const auto f = std::find_if(felled.begin(), felled.end(), [&](const FelledTree& k) { return k.tree == t.id; });
        if (f == felled.end() || !f->down) {
            offer(int(i), -1, pass(eye, look, t.foot, straightAt(t, std::min(kClimb, stemTo(t)))), 1.1f * t.radius + 0.04f);
            continue;
        }
        const Stem s = lyingStem(def, t, *f);
        for (int k = 0; k < def.logs; ++k)
            if (!((f->taken >> k) & 1))
                offer(int(i), logLoose(def, *f, k) ? k : -1,
                      pass(eye, look, glm::mix(s.a, s.b, float(k) / float(def.logs)), glm::mix(s.a, s.b, float(k + 1) / float(def.logs))),
                      s.ra + 0.1f);
    }
    return best;
}

} // namespace vf::game
