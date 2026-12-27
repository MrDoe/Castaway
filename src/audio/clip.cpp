#include "audio/clip.hpp"

#include "audio/synth.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <cmath>

namespace vf::audio {

bool decodeClip(const std::string& path, int channels, Clip& out, std::string& err)
{
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, ma_uint32(channels),
                                                   ma_uint32(kSampleRate));
    ma_decoder dec;
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS) {
        err = "cannot decode '" + path + "'";
        return false;
    }
    out = {};
    out.channels = channels;
    int16_t buf[4096 * 2];
    for (;;) {
        ma_uint64 got = 0;
        const ma_result r = ma_decoder_read_pcm_frames(&dec, buf, 4096, &got);
        out.pcm.insert(out.pcm.end(), buf, buf + got * ma_uint64(channels));
        if (r != MA_SUCCESS || got < 4096)
            break;
    }
    ma_decoder_uninit(&dec);
    if (out.pcm.empty()) {
        err = "'" + path + "' holds no audio";
        return false;
    }
    return true;
}

void levelSpeech(Clip& clip)
{
    constexpr float kLoud = 0.158f;              // -16 dB: the middle of the recorded lines
    constexpr float kMost = 12.f;                // a breath stays a breath
    constexpr float kKnee = 0.6f, kTop = 0.89f;  // above it peaks are rounded, below this they stay
    const size_t part = size_t(kSampleRate) / 20 * size_t(clip.channels);
    std::vector<float> power;
    for (size_t at = 0; at < clip.pcm.size(); at += part) {
        const size_t end = std::min(at + part, clip.pcm.size());
        float sum = 0.f;
        for (size_t i = at; i < end; ++i) {
            const float v = float(clip.pcm[i]) / 32768.f;
            sum += v * v;
        }
        power.push_back(sum / float(end - at));
    }
    // (twice: first without silence, then without what is 10 dB below the rest)
    float floor = 1e-5f, mean = 0.f;
    for (int pass = 0; pass < 2; ++pass) {
        float sum = 0.f;
        int n = 0;
        for (const float p : power)
            if (p > floor)
                sum += p, ++n;
        if (n == 0)
            return;
        mean = sum / float(n);
        floor = std::max(floor, 0.1f * mean);
    }
    const float gain = std::min(kMost, kLoud / std::sqrt(mean));
    for (int16_t& s : clip.pcm) {
        const float v = float(s) / 32768.f * gain, size = std::abs(v);
        const float held = size <= kKnee ? size : kKnee + (kTop - kKnee) * std::tanh((size - kKnee) / (kTop - kKnee));
        s = int16_t(std::lround(std::copysign(held, v) * 32767.f));
    }
}

Clip clipFromSamples(const std::vector<float>& samples)
{
    Clip c;
    c.pcm.reserve(samples.size());
    for (const float v : samples)
        c.pcm.push_back(int16_t(std::lround(std::clamp(v, -1.f, 1.f) * 32767.f)));
    return c;
}

} // namespace vf::audio
