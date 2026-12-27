#include "ai/stream_decoder.hpp"

#include "ai/ollama_client.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace vf::ai {

void StreamDecoder::header()
{
    const size_t end = m_in.find("\r\n\r\n");
    if (end == std::string::npos)
        return;
    std::string head = m_in.substr(0, end);
    m_in.erase(0, end + 4);
    if (const size_t sp = head.find(' '); sp != std::string::npos)
        m_status = std::atoi(head.c_str() + sp + 1);
    std::transform(head.begin(), head.end(), head.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const auto value = [&](const char* name) {
        const size_t at = head.find(std::string("\r\n") + name + ":");
        if (at == std::string::npos)
            return std::string();
        const size_t from = head.find(':', at) + 1;
        return head.substr(from, head.find("\r\n", from) - from);
    };
    m_chunked = value("transfer-encoding").find("chunked") != std::string::npos;
    m_events = value("content-type").find("text/event-stream") != std::string::npos;
    if (const std::string n = value("content-length"); !n.empty() && !m_chunked)
        m_length = std::atol(n.c_str());
    m_done = m_length == 0;
}

void StreamDecoder::add(std::string_view bytes)
{
    m_in += bytes;
    if (m_status == 0)
        header();
    if (m_status == 0)
        return;
    if (m_chunked) {
        unchunk();
    } else {
        payload(m_in);
        m_in.clear();
    }
}

void StreamDecoder::unchunk()
{
    while (!m_done && !m_in.empty()) {
        if (m_left > 0) {
            const size_t n = std::min(m_left, m_in.size());
            payload(std::string_view(m_in).substr(0, n));
            m_in.erase(0, n);
            m_left -= n;
            continue;
        }
        if (m_in.compare(0, 2, "\r\n") == 0) { // the end of the chunk before
            m_in.erase(0, 2);
            continue;
        }
        const size_t eol = m_in.find("\r\n");
        if (eol == std::string::npos)
            return;
        m_left = std::strtoul(m_in.c_str(), nullptr, 16);
        m_in.erase(0, eol + 2);
        m_done = m_done || m_left == 0;
    }
}

void StreamDecoder::payload(std::string_view data)
{
    if (!m_events) {
        m_body += data;
        m_done = m_done || (m_length >= 0 && long(m_body.size()) >= m_length);
        return;
    }
    for (const char c : data) {
        if (c != '\n') {
            m_line += c;
            continue;
        }
        line(m_line);
        m_line.clear();
    }
}

void StreamDecoder::line(const std::string& l)
{
    if (l.rfind("data:", 0) != 0)
        return; // a comment that keeps the line open, or an event's name
    if (l.find("[DONE]") != std::string::npos && l.find('{') == std::string::npos) {
        m_done = true;
        return;
    }
    size_t at = l.find("\"delta\"");
    at = at == std::string::npos ? at : l.find("\"content\"", at);
    at = at == std::string::npos ? at : l.find(':', at + 9);
    at = at == std::string::npos ? at : l.find_first_not_of(" \t", at + 1);
    std::string piece;
    if (at != std::string::npos && readJsonStringAt(l, at, piece))
        m_text += piece;
}

std::string StreamDecoder::take()
{
    std::string out;
    out.swap(m_text);
    return out;
}

} // namespace vf::ai
