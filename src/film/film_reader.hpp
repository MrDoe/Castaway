#pragma once
// The pictures of a film, decoded ahead of time on a thread of its own: raw
// H.264 (baseline profile, Annex B), as tools/film/make.py --game writes it.
// Pure (no Vulkan, no window), so it is unit-tested directly.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vf::film {

struct Picture {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba; // 8 bits each, alpha 255
};

class FilmReader {
public:
    FilmReader() = default;
    ~FilmReader();
    FilmReader(const FilmReader&) = delete;
    FilmReader& operator=(const FilmReader&) = delete;

    // Reads the file and starts decoding. False with `err` when it cannot be read.
    bool open(const std::string& path, double picturesPerSecond, std::string& err);
    // The first picture is there (or it is clear that none will come).
    bool ready();
    // The picture due at `seconds` if it is another one than last time, else
    // null. Pictures whose time is over are left out. Valid until the next call.
    const Picture* due(double seconds);
    // Every picture there is has had its time.
    bool over(double seconds);

private:
    void decode();

    std::vector<uint8_t> m_file;
    double m_rate = 24.0;
    std::thread m_worker;
    std::mutex m_mutex;
    std::condition_variable m_room; // a place in the queue came free
    std::deque<Picture> m_ahead;    // decoded, not shown yet; the first is number m_next
    std::vector<Picture> m_spare;   // their memory is used again
    Picture m_shown;
    int64_t m_next = 0;
    bool m_end = false; // no more pictures will come
    std::atomic<bool> m_stop { false };
};

// Planar 4:2:0, BT.709, video range -> RGBA. `stride` and `lines` are those of
// the luma plane; the left, top part of width x height is taken.
void yuvToRgba(const uint8_t* yuv, int stride, int lines, int left, int top, int width, int height,
               std::vector<uint8_t>& rgba);

} // namespace vf::film
