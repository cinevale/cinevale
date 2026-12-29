#pragma once

#include <cstdint>
#include <cstring>
#include <string>

// The messages between the app and a sandboxed box (build feature "sandbox"; docs/features.md, Sandbox): a frame is a 4-byte
// length, then a 2-byte type, then the payload. A payload is a fixed sequence of fields per type, written with Writer
// and read back with Reader in the same order. Once a file is being decoded the box may be hostile, so the app reads
// its messages like a network answer: Reader checks every length against what's left and against a cap, and a message
// that doesn't read exactly (a short field, bytes left over) is refused whole (Reader::done). Plain C++ (no Qt): the
// box and the app share it. Unit-tested in tests/sandbox_test.cpp.
namespace Wire {

constexpr uint32_t MaxFrame = 1u << 20; // 1 MiB: bulk data goes in more frames
constexpr uint32_t MaxText = 64 * 1024; // a string field (an error, a codec name)

// What each message is. Values are part of the protocol: only ever add.
enum Type : uint16_t {
    Hello = 1, // box -> app: { u32 version, u8 sandboxed, string what the lockdown achieved (or why it failed) }
    Fail = 2, // either way: { string why } (the box then exits; the app ends the box)
    Probe = 10, // app -> box: { } + one handle (the file); box -> app: ProbeResult
    ProbeResult = 11, // { u8 found, string container, f64 duration, u32 n, then n streams (MediaJobs.cpp) }
    Webvtt = 12, // app -> box: { i32 stream, f64 offset } + one handle; box -> app: Bytes..., Done
    Trim = 14, // app -> box: { f64 from, f64 to, f64 endsAt } + two handles (read, write); box -> app: TrimResult
    TrimResult = 15, // { f64 length (RecordingTrim's), u8 rewritten (the copy is complete: the app may put it in place) }
    // app -> box: { u8 mode, u8 convertVideo, u8 convertAudio, i32 audio, f64 start, i32 maxHeight, u8 live } + one
    // handle; box -> app: Bytes..., Done. The box's sends wait while the app (the TV) isn't reading: that's the pace.
    Cast = 16,
    Bytes = 20, // box -> app: { bytes } (one piece of what's being made)
    Done = 21, // box -> app: { string error ("" when it finished) }
    Heartbeat = 30, // box -> app: { u64 work done } (bytes read or written: a stuck decoder stops counting)
    Escape = 40, // app -> box (tests only): { string what, string argument }; box -> app: Done ("" = it was blocked)
};

constexpr uint32_t Version = 1;

class Writer
{
public:
    explicit Writer(Type type) { u8(uint8_t(type)); u8(uint8_t(uint16_t(type) >> 8)); }
    Writer &u8(uint8_t v) { m_out.push_back(char(v)); return *this; }
    Writer &u32(uint32_t v) { for (int i = 0; i < 4; ++i) m_out.push_back(char(v >> (8 * i))); return *this; }
    Writer &i32(int32_t v) { return u32(uint32_t(v)); }
    Writer &u64(uint64_t v) { for (int i = 0; i < 8; ++i) m_out.push_back(char(v >> (8 * i))); return *this; }
    Writer &f64(double v) { uint64_t b; std::memcpy(&b, &v, 8); return u64(b); }
    Writer &bytes(const void *data, size_t n) { u32(uint32_t(n)); m_out.append(static_cast<const char *>(data), n); return *this; }
    Writer &str(const std::string &s) { return bytes(s.data(), s.size() > MaxText ? MaxText : s.size()); }
    // The frame: its length (type and payload), then the type and payload. Empty if it would be over MaxFrame.
    std::string frame() const
    {
        if (m_out.size() > MaxFrame)
            return {};
        std::string f(4, '\0');
        const uint32_t n = uint32_t(m_out.size());
        for (int i = 0; i < 4; ++i)
            f[size_t(i)] = char(n >> (8 * i));
        return f + m_out;
    }

private:
    std::string m_out;
};

// Reads one frame's type and payload (without its length). A read past the end, or over a cap, makes ok() false and
// returns zeros from then on; check done() once at the end, before using anything read.
class Reader
{
public:
    Reader(const char *data, size_t size) : m_p(reinterpret_cast<const unsigned char *>(data)), m_n(size)
    {
        m_ok = m_n >= 2;
        m_type = m_ok ? uint16_t(m_p[0] | (m_p[1] << 8)) : 0;
        m_at = m_ok ? 2 : 0;
    }
    explicit Reader(const std::string &frame) : Reader(frame.data(), frame.size()) {}
    Reader(std::string &&) = delete; // it reads the string in place, without a copy: a temporary would be gone
    uint16_t type() const { return m_type; }
    uint8_t u8() { return have(1) ? m_p[m_at++] : 0; }
    uint32_t u32()
    {
        if (!have(4))
            return 0;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= uint32_t(m_p[m_at++]) << (8 * i);
        return v;
    }
    int32_t i32() { return int32_t(u32()); }
    uint64_t u64()
    {
        if (!have(8))
            return 0;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
            v |= uint64_t(m_p[m_at++]) << (8 * i);
        return v;
    }
    double f64() { const uint64_t b = u64(); double v; std::memcpy(&v, &b, 8); return v; }
    std::string bytes(uint32_t cap = MaxFrame)
    {
        const uint32_t n = u32();
        if (!m_ok || n > cap || !have(n)) {
            m_ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char *>(m_p + m_at), n);
        m_at += n;
        return s;
    }
    std::string str() { return bytes(MaxText); }
    bool ok() const { return m_ok; }
    bool done() const { return m_ok && m_at == m_n; } // read exactly: nothing short, nothing left over

private:
    bool have(size_t n)
    {
        if (!m_ok || m_n - m_at < n) {
            m_ok = false;
            return false;
        }
        return true;
    }
    const unsigned char *m_p;
    size_t m_n, m_at = 0;
    uint16_t m_type = 0;
    bool m_ok = false;
};

} // namespace Wire
