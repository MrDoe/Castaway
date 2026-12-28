#include "game/gesture.hpp"

#include "game/sophia_regard.hpp"

#include <algorithm>
#include <cmath>

namespace vf::game {

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kNod = 0.7f, kShake = 1.1f; // s

// 0 -> 1 -> 0 while t goes from 0 to `length`, soft at both ends.
float bump(float t, float length)
{
    if (t <= 0.f || t >= length)
        return 0.f;
    const float s = std::sin(kPi * t / length);
    return s * s;
}

float ease(float x)
{
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

} // namespace

const SophGazeDef& sophiaGazeNow(const GameData& data, const GameState& state)
{
    static const SophGazeDef plain;
    if (data.sophiaGaze.empty())
        return plain;
    const SophGazeDef* now = &data.sophiaGaze.front();
    if (!regardCool(data.sophiaChat.regard, state.regard) && state.quarrel.stage == SophQuarrel::None)
        for (const SophGazeDef& g : data.sophiaGaze)
            if (g.flag.empty() || state.has(g.flag))
                now = &g;
    return *now;
}

BodyLanguage::BodyLanguage(uint32_t seed) : m_seed(seed | 1u) { }

float BodyLanguage::roll(float lo, float hi)
{
    m_seed ^= m_seed << 13;
    m_seed ^= m_seed >> 17;
    m_seed ^= m_seed << 5;
    return lo + (hi - lo) * float(m_seed >> 8) / 16777216.f;
}

void BodyLanguage::nod() { m_nodAt = 0.f; }
void BodyLanguage::shake() { m_shakeAt = 0.f; }

BodyTalk BodyLanguage::step(Attention now, const SophGazeDef& gaze, const SophFeelDef& feel, float strength,
                            float loudness, float dt)
{
    const bool talks = now != Attention::None;
    m_live = std::clamp(m_live + (talks ? dt : -dt) / 0.4f, 0.f, 1.f);
    const bool turnsFromHim = strength > 0.3f && (feel.eyes == "down" || feel.eyes == "away");

    // ---- a flirt: her eyes on his, a smile, her lids a little lower, her head
    // aside; once her eyes go down and up to him again
    const bool mayFlirt = talks && gaze.flirtEvery.y > 0.f && (strength < 0.05f || feel.flirts);
    if (mayFlirt) {
        if (m_flirtIn < 0.f)
            m_flirtIn = roll(gaze.flirtEvery.x, gaze.flirtEvery.y);
        m_flirtIn -= dt;
        if (m_flirtIn < 0.f && m_flirt < 0.f) {
            m_flirt = 0.f;
            m_flirtLasts = roll(2.6f, 3.4f);
            m_flirtKeeps = 1.f;
            m_side = roll(0.f, 1.f) < 0.5f ? -1.f : 1.f;
            m_flirts = gaze;
            m_flirtIn = roll(gaze.flirtEvery.x, gaze.flirtEvery.y);
        }
    } else if (m_flirt >= 0.f) {
        m_flirtKeeps -= dt / 0.4f;
    }
    if (m_flirt >= 0.f) {
        m_flirt += dt;
        if (m_flirt > m_flirtLasts || m_flirtKeeps <= 0.f)
            m_flirt = -1.f;
    }
    const float flirt = m_flirt < 0.f ? 0.f
        : m_flirtKeeps * ease(m_flirt / 0.5f) * ease((m_flirtLasts - m_flirt) / 0.6f);

    // ---- her eyes: on him for a while, off him for a moment
    if (now == Attention::Thinking && m_was != Attention::Thinking && gaze.aside > 0.f && !turnsFromHim &&
        feel.eyes != "hold") {
        m_off = true; // what to say?
        m_eyesFor = roll(0.6f, 1.2f);
        m_offTo = glm::vec2((roll(0.f, 1.f) < 0.5f ? -1.f : 1.f) * 0.24f, 0.07f) * gaze.aside;
    } else if (now == Attention::Speaking && m_was != Attention::Speaking && !turnsFromHim) {
        m_off = false; // her first word is to him
        m_eyesFor = roll(1.f, 2.5f);
    } else if (turnsFromHim && !m_turned) {
        m_eyesFor = 0.f;
        m_off = false;
    }
    m_turned = turnsFromHim;
    const float share = turnsFromHim ? 0.3f
        : strength > 0.3f && feel.eyes == "hold" ? 1.f
        : now == Attention::Listening ? gaze.listen : gaze.speak;
    m_eyesFor -= dt;
    if (m_eyesFor <= 0.f) {
        m_off = !m_off && share < 1.f;
        const float off = turnsFromHim ? 3.2f : 1.3f; // s, on average
        m_eyesFor = m_off ? off * roll(0.6f, 1.4f)
                          : off * share / std::max(1.f - share, 0.02f) * roll(0.6f, 1.4f);
        if (m_off) {
            const float side = roll(0.f, 1.f) < 0.5f ? -1.f : 1.f;
            m_offTo = !turnsFromHim ? glm::vec2(side * roll(0.14f, 0.26f), roll(-0.14f, 0.05f))
                : feel.eyes == "down" ? glm::vec2(side * 0.06f, -0.2f)
                                      : glm::vec2(side * 0.28f, -0.06f);
        }
    }
    const bool away = talks && m_off && m_flirt < 0.f && (share < 1.f || now == Attention::Thinking);
    m_eyes += ((away ? m_offTo : glm::vec2(0.f)) - m_eyes) * std::min(1.f, dt * 14.f);

    // ---- her head: how she feels, small nods as she listens, a beat to the
    // stressed syllables as she speaks, and a little of the way her eyes go
    m_mean += (loudness - m_mean) * std::min(1.f, dt * 1.5f);
    const float stressed = now == Attention::Speaking ? std::clamp((loudness - m_mean) * 2.f, 0.f, 1.f) : 0.f;
    m_stress += (stressed - m_stress) * std::min(1.f, dt * 8.f);
    if (now == Attention::Listening) {
        const bool keen = strength > 0.3f && feel.eyes == "hold";
        m_nodIn -= dt;
        if (m_nodIn < 0.f) {
            m_nodIn = roll(10.f, keen ? 13.f : 20.f);
            m_nodDepth = 5.f;
            m_smallNod = 0.f;
        }
    }
    const auto run = [dt](float& t, float length) { // s into it, < 0 when it is over
        if (t >= 0.f && (t += dt) > length)
            t = -1.f;
    };
    run(m_nodAt, kNod);
    run(m_smallNod, kNod);
    run(m_shakeAt, kShake);
    m_sway += dt;
    const float felt = talks ? strength : 0.f;
    const glm::vec3 pose(feel.headDown * felt,
                         glm::degrees(m_eyes.x) * 0.35f,
                         (now == Attention::Listening || now == Attention::Thinking ? feel.tilt * felt : 0.f) +
                             0.8f * std::sin(m_sway * 0.9f));
    m_pose += (pose * (talks ? 1.f : 0.f) - m_pose) * std::min(1.f, dt * (talks ? 4.f : 9.f));

    BodyTalk b;
    b.eyes = m_eyes + glm::vec2(0.f, -m_flirts.dip * bump(m_flirt - 0.4f, 1.1f) * (m_flirt < 0.f ? 0.f : m_flirtKeeps));
    b.head = m_pose;
    b.head.x += 2.5f * m_stress * m_live + std::max(8.f * bump(m_nodAt, kNod), m_nodDepth * bump(m_smallNod, kNod)) * m_live;
    if (m_shakeAt >= 0.f)
        b.head.y += 5.f * std::sin(2.f * kPi * m_shakeAt / 0.55f) * std::sqrt(bump(m_shakeAt, kShake)) * m_live;
    b.head.z += m_side * m_flirts.tilt * flirt;
    for (int k = 0; k < 3; ++k) { // never a jerk
        const float most = 85.f * dt;
        b.head[k] = m_now.head[k] + std::clamp(b.head[k] - m_now.head[k], -most, most);
    }
    b.smile = m_flirts.smile * flirt;
    b.lids = 1.f - (1.f - m_flirts.lids) * flirt;
    m_was = now;
    return m_now = b;
}

glm::vec2 faceHim(glm::vec2 off, float aside)
{
    constexpr float kShare = 0.88f, kUp = 0.49f, kDown = 0.31f;
    // he gets behind her: she looks ahead again, and gently, from 65 to 105 degrees on
    const float gone = std::clamp((std::abs(off.x) - 1.13f) / 0.70f, 0.f, 1.f);
    const float with = 1.f - gone * gone * (3.f - 2.f * gone);
    return with * glm::vec2(std::clamp(kShare * off.x, -aside, aside), std::clamp(kShare * off.y, -kDown, kUp));
}

// ---- her hands

bool sophiaGestureKnown(const std::string& when)
{
    static const char* const known[] = { "explains", "you", "seated", "listens", "asked",
                                         "worried", "back", "laughs", "tender", "shy", "closed" };
    return std::find(std::begin(known), std::end(known), when) != std::end(known);
}

Hands::Hands(uint32_t seed) : m_seed(seed | 1u) { }

float Hands::roll(float lo, float hi)
{
    m_seed ^= m_seed << 13;
    m_seed ^= m_seed >> 17;
    m_seed ^= m_seed << 5;
    return lo + (hi - lo) * float(m_seed >> 8) / 16777216.f;
}

void Hands::sentence()
{
    ++m_sentences;
    m_may = roll(0.f, 1.f) < 0.75f; // not with every one that offers it
    m_wait = 0.f;
    m_since = 0.f;
}

void Hands::drewBack() { m_away = true; }

void Hands::talkOver()
{
    m_away = false;
    m_flirts = 0;
    m_lastIn = m_sentences - 9;
}

HandNow Hands::step(const std::vector<SophGestureDef>& all, const GameState& state, const SophGazeDef& gaze,
                    const HandScene& s, float dt)
{
    m_selfIn = std::max(0.f, m_selfIn - dt);
    m_himIn = std::max(0.f, m_himIn - dt);
    if (s.attention != m_was) {
        m_since = 0.f;
        // the first moment of listening is his; what she does with her hands comes a little later
        m_wait = s.attention == Attention::Listening ? roll(0.4f, 2.f) : 0.f;
        m_was = s.attention;
    }
    m_since += dt;

    const auto free = [&](const SophGestureDef& g) { // her arms, in the pose she has
        return std::find(g.notOver.begin(), g.notOver.end(), s.pose) == g.notOver.end();
    };
    const bool angry = s.feel == "angry";
    const bool closed = !s.full && (s.cool || angry || s.feel == "hurt") &&
                        (s.attention != Attention::None || m_loops);
    m_openFor = closed ? 0.f : m_openFor + dt;
    const float size = angry ? 1.2f : gaze.soft;
    const auto begin = [&](const SophGestureDef& g) {
        m_now = { g.id, 0.f, size, (angry ? 1.2f : gaze.soft) * s.rhythm * (g.quick ? 2.f : 1.f) };
        m_lasts = g.seconds;
        m_loops = g.when == "closed";
        m_last = g.id;
        m_lastIn = m_sentences;
        if (g.self)
            m_selfIn = g.again;
        if (g.within > 0.f)
            m_himIn = g.again;
    };

    // ---- the one under way
    if (!m_now.id.empty()) {
        m_now.t += dt * m_now.speed;
        // closed arms stay as long as there is reason for them, and a breath longer
        const bool over = m_loops ? m_openFor > 1.5f || s.full : m_now.t >= m_lasts;
        const bool sat = std::any_of(all.begin(), all.end(), [&](const SophGestureDef& g) { return g.id == m_now.id && !free(g); });
        if (over || sat || s.full || (!m_loops && s.attention == Attention::None)) {
            m_now = {};
            m_loops = false;
        }
    }
    if (closed && !m_loops)
        for (const SophGestureDef& g : all)
            if (g.when == "closed" && free(g) && (g.from.empty() || state.has(g.from))) {
                begin(g);
                break;
            }
    const bool flirtBegins = s.flirting && !m_flirted;
    m_flirted = s.flirting;
    if (flirtBegins)
        ++m_flirts;
    if (!m_now.id.empty() || closed || m_openFor < 3.f || s.full || s.attention == Attention::None ||
        s.attention == Attention::Thinking || m_sentences - m_lastIn < 2)
        return m_now;

    // ---- a new one: what the moment offers
    const bool speaks = s.attention == Attention::Speaking, listens = s.attention == Attention::Listening;
    const bool hand = flirtBegins && gaze.flirtHand && m_flirts % 2 == 1;
    const bool worried = s.feel == "worried";
    const auto fits = [&](const SophGestureDef& g) {
        if (g.id == m_last || !free(g) || (!g.from.empty() && !state.has(g.from)) || (g.self && m_selfIn > 0.f) ||
            (g.within > 0.f && (m_away || m_himIn > 0.f || s.apart > g.within)))
            return false;
        const std::string& w = g.when;
        if (w == "explains")
            return speaks && s.loudness > 0.5f;
        if (w == "you")
            return speaks && s.aboutHim && s.loudness > 0.f;
        if (w == "laughs")
            return speaks && (s.feel == "teasing" || s.feel == "glad" || s.feel == "tender");
        if (w == "tender")
            return speaks && s.feel == "tender";
        if (w == "worried")
            return worried;
        if (w == "shy")
            return s.feel == "shy";
        if (w == "back")
            return s.back;
        if (w == "seated")
            return listens && s.seated;
        if (w == "asked")
            return listens && s.asked && !worried;
        return w == "listens" && listens && !worried;
    };
    if (!hand && (!m_may || m_since < m_wait))
        return m_now;
    std::vector<const SophGestureDef*> offered;
    for (const SophGestureDef& g : all)
        if (fits(g) && (!hand || (g.self && g.when == "listens")))
            offered.push_back(&g);
    // (a hand on his arm is the rarest: when it fits, it comes first)
    for (const SophGestureDef* g : offered)
        if (g->within > 0.f && (g->when == "tender" || offered.size() < 2 || roll(0.f, 1.f) < 0.5f)) {
            begin(*g);
            return m_now;
        }
    if (!offered.empty())
        begin(*offered[std::min(offered.size() - 1, size_t(roll(0.f, float(offered.size()))))]);
    return m_now;
}

float talkRhythm(const std::vector<float>& hisPauses, bool fond)
{
    if (!fond || hisPauses.empty())
        return 1.f;
    float mean = 0.f;
    for (const float p : hisPauses)
        mean += std::min(p, 15.f) / float(hisPauses.size());
    return mean < 6.f ? 1.2f - 0.2f * std::max(0.f, mean - 2.f) / 4.f : 1.f - 0.2f * (mean - 6.f) / 9.f;
}

bool stepsNearer(float apart, const SophGazeDef& gaze, bool cool, bool seated)
{
    return !cool && !seated && apart > gaze.nearTo + 0.15f;
}

bool comesAlong(float apart, bool walking)
{
    return apart > (walking ? 1.9f : 3.f);
}

} // namespace vf::game
