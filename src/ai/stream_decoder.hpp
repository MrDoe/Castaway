#pragma once
// The bytes of an HTTP response as they come in, turned into the text a chat
// model is writing (OpenAI-compatible server-sent events). Pure: no socket.
#include <string>
#include <string_view>

namespace vf::ai {

class StreamDecoder {
public:
    void add(std::string_view bytes);
    std::string take();                        // the answer's text since the last take()
    int status() const { return m_status; }    // 0 until the header is read
    bool streaming() const { return m_events; } // an event stream; else see body()
    bool done() const { return m_done; }       // nothing more will come
    const std::string& body() const { return m_body; }

private:
    void header();
    void unchunk();
    void payload(std::string_view data);
    void line(const std::string& l);

    std::string m_in;   // header, then what of a chunk is not complete yet
    std::string m_line; // of the event stream, until its end is there
    std::string m_text, m_body;
    int m_status = 0;
    long m_length = -1; // Content-Length, < 0 = not told
    size_t m_left = 0;  // bytes the current chunk still has
    bool m_chunked = false, m_events = false, m_done = false;
};

} // namespace vf::ai
