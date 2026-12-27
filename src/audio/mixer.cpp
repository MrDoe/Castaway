#include "audio/mixer.hpp"

#include "audio/synth.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace vf::audio {

namespace {

constexpr size_t kMaxShots = 32;
constexpr float kFadeSeconds = 2.5f; // music cross-fade
constexpr size_t kLineGap = size_t(kSampleRate) * 35 / 100;
constexpr float kDuckMusic = 0.35f, kDuckEffects = 0.6f;
constexpr float kBlockSeconds = float(kBlock) / float(kSampleRate);
constexpr float kPcm = 1.f / 32768.f;
// The spatialiser's last slot is the speaker's: no effect may take her place.
constexpr int kSpeakerSlot = kSpatialSlots - 1;
constexpr size_t kEffectSlots = size_t(kSpatialSlots - 1);
// A placed sound ahead is some 3 dB below one in the head. Speech is made up
// for it, so that a line is as loud from her as it is in his head.
constexpr float kSpeakerMakeup = 1.4f;

// Behind a wall: only what is below some 600 Hz comes through, and 5 dB less of it.
constexpr float kWallTreble = 0.082f;
constexpr float kWallLevel = 0.55f;

// Above 0.9 the mix bends instead of clipping.
float soften(float v)
{
    const float a = std::abs(v);
    if (a <= 0.9f)
        return v;
    return std::copysign(0.9f + 0.1f * std::tanh((a - 0.9f) * 10.f), v);
}

} // namespace

float distanceGain(float distance, float nearDist, float farDist)
{
    if (distance <= nearDist)
        return 1.f;
    if (distance >= farDist || farDist <= nearDist)
        return 0.f;
    const float t = (farDist - distance) / (farDist - nearDist);
    return t * t;
}

void Mixer::Muffle::begin(float wanted)
{
    wanted = std::clamp(wanted, 0.f, 1.f);
    from = wall < 0.f ? wanted : wall;
    // walking round a corner takes a moment, whatever the rays say
    want = from + (wanted - from) * (kBlockSeconds / 0.1f);
    wall = want;
}

float Mixer::Muffle::operator()(float v, int i)
{
    low += kWallTreble * (v - low);
    const float w = from + (want - from) * float(i + 1) / kBlock;
    return (v + (low - v) * w) * (1.f - (1.f - kWallLevel) * w);
}

Mixer::Mixer()
    : m_echoIn(kBlock, 0.f), m_pan(makePanSpatializer()),
      m_slotBuf(size_t(kSpatialSlots * kBlock), 0.f),
      m_left(kBlock, 0.f), m_right(kBlock, 0.f)
{
}

void Mixer::define(const std::string& name, std::vector<Clip> variants)
{
    std::erase_if(variants, [](const Clip& c) { return c.frames() == 0; });
    const auto plays = [&](const Sound& s) { return s.name == name; };
    std::erase_if(m_shots, plays);
    std::erase_if(m_loops, [&](const auto& kv) { return plays(kv.second); });
    std::erase_if(m_decks, [&](const Deck& d) { return d.name == name; });
    std::erase_if(m_speech, [&](const Line& l) { return l.name == name; });
    if (variants.empty())
        m_bank.erase(name);
    else
        m_bank[name] = std::move(variants);
}

const Clip* Mixer::pick(const std::string& name)
{
    const auto it = m_bank.find(name);
    if (it == m_bank.end())
        return nullptr;
    const std::vector<Clip>& v = it->second;
    return &v[v.size() == 1 ? 0 : size_t(m_rng() % uint32_t(v.size()))];
}

void Mixer::play(const std::string& name, float gain, bool inRoom)
{
    const Clip* c = pick(name);
    if (!c || m_shots.size() >= kMaxShots)
        return;
    ++m_played[name];
    Sound s;
    s.clip = c;
    s.name = name;
    s.gain = gain;
    s.inRoom = inRoom;
    m_shots.push_back(std::move(s));
}

void Mixer::playAt(const std::string& name, const Place& place, float gain)
{
    // a call nobody can hear is not started at all
    if (distanceGain(glm::distance(m_listener.pos, place.pos), place.nearDist,
                     place.farDist) <= 0.f)
        return;
    const size_t before = m_shots.size();
    play(name, gain);
    if (m_shots.size() == before)
        return;
    m_shots.back().placed = true;
    m_shots.back().place = place;
}

void Mixer::loop(const std::string& key, const std::string& name, float gain,
                 const Place* place)
{
    auto it = m_loops.find(key);
    if (it == m_loops.end() || it->second.name != name) {
        const Clip* c = pick(name);
        if (!c)
            return;
        ++m_played[name];
        Sound s;
        s.clip = c;
        s.name = name;
        s.loop = true;
        it = m_loops.insert_or_assign(key, std::move(s)).first;
    }
    it->second.gain = gain;
    it->second.placed = place != nullptr;
    if (place)
        it->second.place = *place;
}

void Mixer::stopLoop(const std::string& key) { m_loops.erase(key); }

void Mixer::music(const std::string& name)
{
    if (name == m_musicName)
        return;
    const Clip* c = name.empty() ? nullptr : pick(name);
    if (!name.empty() && !c)
        return;
    m_musicName = name;
    if (!c)
        return;
    // a piece that is still fading out comes back where it is
    for (const Deck& d : m_decks)
        if (d.name == name)
            return;
    m_decks.push_back({ name, c, 0, 0.f });
}

void Mixer::say(const std::string& name, bool fromSpeaker)
{
    if (const Clip* c = pick(name)) {
        ++m_played[name];
        m_speech.push_back({ name, c, fromSpeaker });
    }
}

void Mixer::placeSpeaker(const Place* place)
{
    m_hasSpeaker = place != nullptr;
    if (place)
        m_speaker = *place;
}

void Mixer::hush()
{
    m_speech.clear();
    m_speechAt = 0;
    m_speechGap = 0;
}

void Mixer::hushSpeaker(float fadeSeconds)
{
    const auto keepsFading = [&](const Line& l) {
        return &l == &m_speech.front() && m_speechAt > 0 && m_speechGap == 0;
    };
    for (size_t i = m_speech.size(); i-- > 0;) {
        Line& l = m_speech[i];
        if (!l.fromSpeaker)
            continue;
        if (!keepsFading(l))
            m_speech.erase(m_speech.begin() + long(i));
        else if (l.fade == 0)
            l.fade = l.fadeLeft = std::max(size_t(1), size_t(fadeSeconds * float(kSampleRate)));
    }
    if (m_speech.empty())
        m_speechGap = 0;
}

float Mixer::speakingShare() const
{
    if (m_speech.empty())
        return -1.f;
    const Clip* c = m_speech.front().clip;
    return c && c->frames() ? std::min(1.f, float(m_speechAt) / float(c->frames())) : 0.f;
}

std::string Mixer::speaking() const
{
    return m_speech.empty() ? std::string() : m_speech.front().name;
}

float Mixer::speakingLevel() const
{
    if (m_speech.empty())
        return -1.f;
    const Clip* c = m_speech.front().clip;
    if (!c || c->frames() == 0 || m_speechGap > 0)
        return 0.f;
    const size_t ch = size_t(c->channels);
    const auto rms = [&](size_t from, size_t to) {
        double sum = 0.0;
        size_t n = 0;
        for (size_t f = from; f < to && f < c->frames(); f += 4, ++n) {
            const double v = c->pcm[f * ch] / 32768.0;
            sum += v * v;
        }
        return n ? float(std::sqrt(sum / double(n))) : 0.f;
    };
    // the loudest 40 ms stretch of the line sets the scale
    const size_t win = size_t(kSampleRate) / 25;
    float peak = 0.f;
    for (size_t f = 0; f < c->frames(); f += win)
        peak = std::max(peak, rms(f, f + win));
    if (peak < 1e-4f)
        return 0.f;
    const size_t at = m_speechAt > win / 2 ? m_speechAt - win / 2 : 0;
    return std::clamp(rms(at, at + win) / (0.7f * peak), 0.f, 1.f);
}

bool Mixer::queued(const std::string& name) const
{
    return std::any_of(m_speech.begin(), m_speech.end(),
                       [&](const Line& l) { return l.name == name; });
}

unsigned Mixer::timesPlayed(const std::string& name) const
{
    const auto it = m_played.find(name);
    return it == m_played.end() ? 0u : it->second;
}

void Mixer::setVolumes(float music, float effects, float voice)
{
    m_musicVol = std::clamp(music, 0.f, 1.f);
    m_effectsVol = std::clamp(effects, 0.f, 1.f);
    m_voiceVol = std::clamp(voice, 0.f, 1.f);
}

void Mixer::setBinaural(std::unique_ptr<Spatializer> binaural)
{
    m_binaural = std::move(binaural);
}

void Mixer::renderBlock(float* left, float* right)
{
    std::fill(left, left + kBlock, 0.f);
    std::fill(right, right + kBlock, 0.f);
    const bool speaking = !m_speech.empty() && !m_speechPaused;
    // the duck follows in about a third of a second
    m_duck += ((speaking ? 0.f : 1.f) - m_duck) * (kBlockSeconds / 0.12f);
    const float duckMusic = kDuckMusic + (1.f - kDuckMusic) * m_duck;
    const float effects = m_effectsVol * m_worldLevel *
                          (kDuckEffects + (1.f - kDuckEffects) * m_duck);

    // ---- placed sounds: the loudest ones get the spatialiser's slots
    std::vector<std::pair<float, Sound*>> placed;
    const auto each = [&](const auto& fn) {
        for (Sound& s : m_shots)
            fn(s);
        for (auto& kv : m_loops)
            fn(kv.second);
    };
    each([&](Sound& s) {
        if (!s.placed)
            return;
        const float g = s.gain * distanceGain(glm::distance(m_listener.pos, s.place.pos),
                                              s.place.nearDist, s.place.farDist);
        if (g > 0.f)
            placed.push_back({ g, &s });
    });
    std::stable_sort(placed.begin(), placed.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    if (placed.size() > kEffectSlots)
        placed.resize(kEffectSlots);
    std::array<bool, kEffectSlots> taken {};
    const auto chosen = [&](const Sound* s) {
        return std::any_of(placed.begin(), placed.end(),
                           [&](const auto& p) { return p.second == s; });
    };
    each([&](Sound& s) {
        if (!s.placed)
            return;
        if (s.slot >= 0 && chosen(&s) && !taken[size_t(s.slot)]) {
            taken[size_t(s.slot)] = true;
        } else {
            s.slot = -1;
            s.level = -1.f;
        }
    });
    std::fill(m_slotBuf.begin(), m_slotBuf.end(), 0.f);
    for (auto& [g, s] : placed) {
        if (s->slot < 0) {
            const auto free = std::find(taken.begin(), taken.end(), false);
            s->slot = int(free - taken.begin());
            *free = true;
        }
        const glm::vec2 dir = directionOf(m_listener, s->place.pos);
        spatializer().setDirection(s->slot, dir.x, dir.y);
    }

    // ---- the room follows him in and out over a moment
    const float follow = kBlockSeconds / 0.15f;
    m_room.echo += (m_roomWanted.echo - m_room.echo) * follow;
    m_room.seconds += (m_roomWanted.seconds - m_room.seconds) * follow;
    m_room.bright += (m_roomWanted.bright - m_room.bright) * follow;
    m_room.shelter += (m_roomWanted.shelter - m_room.shelter) * follow;
    std::fill(m_echoIn.begin(), m_echoIn.end(), 0.f);

    // ---- advance every effect; unheard ones keep their time
    each([&](Sound& s) {
        const size_t n = s.clip->frames();
        float target = s.gain * effects;
        float* slot = nullptr;
        if (s.placed) {
            target *= distanceGain(glm::distance(m_listener.pos, s.place.pos),
                                   s.place.nearDist, s.place.farDist);
            if (s.slot >= 0)
                slot = m_slotBuf.data() + size_t(s.slot) * kBlock;
        }
        const float from = s.level < 0.f ? target : s.level;
        const bool heard = !s.placed || slot;
        // the surf and the wind are outside; what is placed knows its walls
        s.muffle.begin(s.placed ? s.place.wall : s.loop ? m_room.shelter : 0.f);
        // A room carries: its echo of a sound falls off less than the sound.
        const float answer =
            s.placed ? (1.f - s.place.wall) / std::max(0.35f, std::sqrt(target / std::max(s.gain * effects, 1e-6f)))
                     : s.inRoom ? 1.f : 0.f;
        for (int i = 0; i < kBlock; ++i) {
            if (s.at >= n) {
                if (!s.loop)
                    break;
                s.at = 0;
            }
            if (heard) {
                const float v = s.muffle(float(s.clip->pcm[s.at * size_t(s.clip->channels)]) *
                                             kPcm * (from + (target - from) * float(i + 1) / kBlock),
                                         i);
                m_echoIn[size_t(i)] += v * answer;
                if (slot) {
                    slot[i] += v;
                } else {
                    left[i] += v;
                    right[i] += v;
                }
            }
            ++s.at;
        }
        s.level = heard ? target : -1.f;
    });
    std::erase_if(m_shots,
                  [](const Sound& s) { return s.at >= s.clip->frames(); });

    // ---- speech, one line after another: in the head, or from the speaker
    float heard = 0.f;
    if (m_hasSpeaker) {
        heard = kSpeakerMakeup * distanceGain(glm::distance(m_listener.pos, m_speaker.pos),
                                              m_speaker.nearDist, m_speaker.farDist);
        const glm::vec2 dir = directionOf(m_listener, m_speaker.pos);
        spatializer().setDirection(kSpeakerSlot, dir.x, dir.y);
    }
    const float heardFrom = m_speakerLevel < 0.f ? heard : m_speakerLevel;
    if (!m_hasSpeaker)
        m_speakerMuffle.wall = -1.f;
    m_speakerMuffle.begin(m_hasSpeaker ? m_speaker.wall : 0.f);
    const float herAnswer = (1.f - m_speakerMuffle.want) /
                            std::max(0.35f, std::sqrt(heard / kSpeakerMakeup));
    m_speakerLevel = m_hasSpeaker ? heard : -1.f;
    float* const fromHer = m_slotBuf.data() + size_t(kSpeakerSlot) * kBlock;
    if (!m_speechPaused) {
        for (int i = 0; i < kBlock && !m_speech.empty(); ++i) {
            if (m_speechGap > 0) {
                --m_speechGap;
                continue;
            }
            const Clip& c = *m_speech.front().clip;
            if (m_speechAt >= c.frames()) {
                m_speech.pop_front();
                m_speechAt = 0;
                m_speechGap = m_speech.empty() ? 0 : kLineGap;
                continue;
            }
            float v = float(c.pcm[m_speechAt++ * size_t(c.channels)]) * kPcm * m_voiceVol;
            if (Line& l = m_speech.front(); l.fade > 0) {
                v *= float(l.fadeLeft) / float(l.fade);
                if (--l.fadeLeft == 0)
                    m_speechAt = c.frames(); // she has stopped
            }
            if (m_hasSpeaker && m_speech.front().fromSpeaker) {
                fromHer[i] = m_speakerMuffle(
                    v * (heardFrom + (heard - heardFrom) * float(i + 1) / kBlock), i);
                m_echoIn[size_t(i)] += fromHer[i] * herAnswer / kSpeakerMakeup;
                m_tail = 16;
            } else {
                left[i] += v;
                right[i] += v;
                m_echoIn[size_t(i)] += v;
            }
        }
    }

    if (!placed.empty())
        m_tail = 16;
    if (m_tail > 0) {
        --m_tail;
        std::array<const float*, kSpatialSlots> in {};
        for (int i = 0; i < kSpatialSlots; ++i)
            in[size_t(i)] = m_slotBuf.data() + size_t(i) * kBlock;
        spatializer().process(in.data(), left, right);
    }
    m_echo.process(m_room, m_echoIn.data(), left, right, kBlock);

    // ---- music
    const float step = kBlockSeconds / kFadeSeconds;
    for (Deck& d : m_decks) {
        const float from = d.level;
        d.level = std::clamp(d.level + (d.name == m_musicName ? step : -step), 0.f, 1.f);
        const size_t n = d.clip->frames();
        const int ch = d.clip->channels;
        for (int i = 0; i < kBlock; ++i) {
            if (d.at >= n)
                d.at = 0;
            const float g = (from + (d.level - from) * float(i + 1) / kBlock) *
                            m_musicVol * duckMusic * kPcm;
            left[i] += float(d.clip->pcm[d.at * size_t(ch)]) * g;
            right[i] += float(d.clip->pcm[d.at * size_t(ch) + size_t(ch - 1)]) * g;
            ++d.at;
        }
    }
    std::erase_if(m_decks, [&](const Deck& d) {
        return d.level <= 0.f && d.name != m_musicName;
    });

    for (int i = 0; i < kBlock; ++i) {
        left[i] = soften(left[i] * m_master);
        right[i] = soften(right[i] * m_master);
    }
}

void Mixer::film(std::shared_ptr<const Clip> sound)
{
    m_film = std::move(sound);
    m_filmFrame = 0;
}

double Mixer::filmAt() const
{
    return m_film ? double(m_filmFrame) / kSampleRate : -1.0;
}

void Mixer::render(float* out, size_t frames)
{
    constexpr float kStep = 1.f / (0.5f * float(kSampleRate)); // half a second to fade
    // its music, voices and effects are one: the loudest of the three settings
    const float filmVol = m_master * std::max({ m_musicVol, m_effectsVol, m_voiceVol });
    for (size_t i = 0; i < frames; ++i) {
        m_beside = std::clamp(m_beside + (m_film ? -kStep : kStep), 0.f, 1.f);
        float film[2] = { 0.f, 0.f };
        if (m_film) {
            if (m_filmFrame < m_film->frames()) {
                const size_t ch = size_t(m_film->channels), at = m_filmFrame * ch;
                film[0] = float(m_film->pcm[at]) / 32768.f * filmVol;
                film[1] = float(m_film->pcm[at + ch - 1]) / 32768.f * filmVol;
            }
            ++m_filmFrame;
            if (m_beside <= 0.f) {
                out[2 * i] = film[0];
                out[2 * i + 1] = film[1];
                continue;
            }
        }
        if (m_blockAt >= size_t(kBlock)) {
            renderBlock(m_left.data(), m_right.data());
            m_blockAt = 0;
        }
        out[2 * i] = m_left[m_blockAt] * m_beside + film[0];
        out[2 * i + 1] = m_right[m_blockAt] * m_beside + film[1];
        ++m_blockAt;
    }
}

} // namespace vf::audio
