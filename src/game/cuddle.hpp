#pragma once
// She and he on their towels, and in love: after a while she moves over to him,
// lies on her side with her head on his shoulder and her arm across his chest, and
// now and then she props herself up and kisses him. When, and how far along.
#include <algorithm>
#include <cmath>

namespace vf::game {

struct Cuddle {
    float near = 0.f;  // 0 on her own towel .. 1 at his side
    float lain = 0.f;  // s they have both lain
    float held = 0.f;  // s she has been at his side
    float next = 0.f;  // s until she kisses him
    float kiss = -1.f; // s since this kiss began (< 0: none)
    int kisses = 0;

    static constexpr float kWaits = 7.f;                              // s before she comes over
    static constexpr float kOver = 3.4f, kBack = 2.6f;                // s the way takes, and back
    static constexpr float kFirst = 14.f, kEvery = 75.f;              // s until the first kiss, between two
    static constexpr float kRises = 1.7f, kKisses = 3.2f, kSinks = 1.6f; // s: up to him, held, back down

    bool kissing() const { return kiss >= 0.f; }
    // 0 her head on his shoulder .. 1 her lips on his
    float kissShare() const
    {
        if (kiss < 0.f)
            return 0.f;
        const auto smooth = [](float t) {
            t = std::clamp(t, 0.f, 1.f);
            return t * t * t * (t * (t * 6.f - 15.f) + 10.f);
        };
        return smooth(kiss / kRises) * (1.f - smooth((kiss - kRises - kKisses) / kSinks));
    }
    void kissNow()
    {
        if (kiss < 0.f && near >= 1.f)
            kiss = 0.f;
    }
};

// `both`: the two lie there and neither is getting up. `likes`: she loves him and he has
// not hurt her. `busy`: they talk, so no kiss begins. True when a kiss begins.
inline bool cuddleStep(Cuddle& c, bool both, bool likes, bool busy, float dt)
{
    const bool wants = both && likes;
    c.lain = both ? c.lain + dt : 0.f;
    if (!wants && c.kiss >= 0.f && c.kiss < Cuddle::kRises + Cuddle::kKisses) // (broken off: from where she is)
        c.kiss = Cuddle::kRises + Cuddle::kKisses +
                 Cuddle::kSinks * (1.f - std::clamp(c.kiss / Cuddle::kRises, 0.f, 1.f));
    const bool came = c.near >= 1.f;
    if (wants && (c.lain > Cuddle::kWaits || c.near > 0.f))
        c.near = std::min(1.f, c.near + dt / Cuddle::kOver);
    else if (!wants && c.kiss < 0.f) // (first her head goes down again)
        c.near = std::max(0.f, c.near - dt / Cuddle::kBack);
    if (c.near < 1.f)
        c.held = 0.f;
    else if (!came)
        c.next = Cuddle::kFirst;
    bool begins = false;
    if (c.near >= 1.f) {
        c.held += dt;
        if (c.kiss < 0.f && wants && !busy && (c.next -= dt) <= 0.f)
            c.kiss = 0.f;
        begins = c.kiss == 0.f;
    }
    if (c.kiss >= 0.f && (c.kiss += dt) >= Cuddle::kRises + Cuddle::kKisses + Cuddle::kSinks) {
        c.kiss = -1.f;
        c.next = Cuddle::kEvery + 20.f * float(++c.kisses % 3);
    }
    return begins;
}

} // namespace vf::game
