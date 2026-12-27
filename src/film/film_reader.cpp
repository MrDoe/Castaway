#include "film/film_reader.hpp"

extern "C" {
#include "h264bsd_decoder.h"
}

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>

namespace vf::film {

namespace {

// A third of a second at 24 pictures: enough for a slow one (the worst
// measured takes one picture's time), 8 MB each at full size.
constexpr size_t kAhead = 8;

uint8_t byte(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

} // namespace

void yuvToRgba(const uint8_t* yuv, int stride, int lines, int left, int top, int width, int height,
               std::vector<uint8_t>& rgba)
{
    const uint8_t* const lumas = yuv;
    const uint8_t* const blues = yuv + size_t(stride) * size_t(lines);
    const uint8_t* const reds = blues + size_t(stride / 2) * size_t(lines / 2);
    rgba.resize(size_t(width) * size_t(height) * 4);
    // the colour of each pixel of a line first, so that the sum below runs in lanes
    std::vector<int> u(static_cast<size_t>(width)), v(static_cast<size_t>(width));
    for (int y = 0; y < height; ++y) {
        const uint8_t* luma = lumas + size_t(stride) * size_t(y + top) + left;
        const size_t row = size_t(stride / 2) * size_t((y + top) / 2);
        for (int x = 0; x < width; ++x) {
            u[size_t(x)] = int(blues[row + size_t((x + left) / 2)]) - 128;
            v[size_t(x)] = int(reds[row + size_t((x + left) / 2)]) - 128;
        }
        uint8_t* out = rgba.data() + size_t(width) * 4 * size_t(y);
        const int *pu = u.data(), *pv = v.data();
        for (int x = 0; x < width; ++x) { // in 1/65536
            const int l = (int(luma[x]) - 16) * 76309 + 32768;
            out[4 * x] = byte((l + 117489 * pv[x]) >> 16);
            out[4 * x + 1] = byte((l - 13975 * pu[x] - 34925 * pv[x]) >> 16);
            out[4 * x + 2] = byte((l + 138438 * pu[x]) >> 16);
            out[4 * x + 3] = 255;
        }
    }
}

FilmReader::~FilmReader()
{
    m_stop = true;
    {
        const std::lock_guard<std::mutex> lock(m_mutex); // (not between its check and its sleep)
    }
    m_room.notify_all();
    if (m_worker.joinable())
        m_worker.join();
}

bool FilmReader::open(const std::string& path, double picturesPerSecond, std::string& err)
{
    if (m_worker.joinable()) {
        err = "a film is open already";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    m_file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (m_file.empty()) {
        err = "cannot read " + path;
        return false;
    }
    m_rate = picturesPerSecond > 0.0 ? picturesPerSecond : 24.0;
    m_worker = std::thread([this] { decode(); });
    return true;
}

void FilmReader::decode()
{
    const auto shut = [](storage_t* s) {
        h264bsdShutdown(s);
        h264bsdFree(s);
    };
    std::unique_ptr<storage_t, decltype(shut)> decoder(h264bsdAlloc(), shut);
    size_t at = 0;
    if (decoder && h264bsdInit(decoder.get(), 1) == H264BSD_RDY) {
        while (!m_stop && at < m_file.size()) {
            u32 read = 0;
            const u32 got = h264bsdDecode(decoder.get(), m_file.data() + at,
                                          u32(m_file.size() - at), 0, &read);
            at += read;
            if (got == H264BSD_MEMALLOC_ERROR || (read == 0 && got != H264BSD_PIC_RDY && got != H264BSD_HDRS_RDY))
                break; // broken: what came before is still shown
            if (got != H264BSD_PIC_RDY)
                continue;
            u32 id = 0, whole = 0, wrong = 0;
            while (const u8* yuv = h264bsdNextOutputPicture(decoder.get(), &id, &whole, &wrong)) {
                const int stride = int(h264bsdPicWidth(decoder.get())) * 16;
                const int lines = int(h264bsdPicHeight(decoder.get())) * 16;
                u32 cropped = 0, left = 0, width = 0, top = 0, height = 0;
                h264bsdCroppingParams(decoder.get(), &cropped, &left, &width, &top, &height);
                if (!cropped || left + width > u32(stride) || top + height > u32(lines)) {
                    left = top = 0;
                    width = u32(stride);
                    height = u32(lines);
                }
                Picture p;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_room.wait(lock, [this] { return m_stop || m_ahead.size() < kAhead; });
                    if (m_stop)
                        return;
                    if (!m_spare.empty()) {
                        p = std::move(m_spare.back());
                        m_spare.pop_back();
                    }
                }
                p.width = int(width);
                p.height = int(height);
                yuvToRgba(yuv, stride, lines, int(left), int(top), p.width, p.height, p.rgba);
                const std::lock_guard<std::mutex> lock(m_mutex);
                m_ahead.push_back(std::move(p));
            }
        }
    }
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_end = true;
}

bool FilmReader::ready()
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_end || m_next > 0 || !m_ahead.empty();
}

const Picture* FilmReader::due(double seconds)
{
    bool another = false;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        // (a hair early rather than a whole picture late)
        while (!m_ahead.empty() && double(m_next) <= seconds * m_rate + 0.01) {
            if (!m_shown.rgba.empty())
                m_spare.push_back(std::move(m_shown));
            m_shown = std::move(m_ahead.front());
            m_ahead.pop_front();
            ++m_next;
            another = true;
        }
    }
    if (another)
        m_room.notify_one();
    return another ? &m_shown : nullptr;
}

bool FilmReader::over(double seconds)
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_end && m_ahead.empty() && seconds * m_rate >= double(m_next);
}

} // namespace vf::film
