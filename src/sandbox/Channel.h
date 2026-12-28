#pragma once

#include <cstdint>
#include <string>
#include <vector>

// One end of the link between the app and a box (build feature "sandbox"): frames (Wire.h) and, from the app to the box
// only, OS handles (open files) with them. Only an end made with Accept::Handles (the box's) takes handles: a frame
// claiming any at the app's end is refused before anything in it is read, and nothing it names is ever touched (on
// Windows a handle is only a number the sender wrote, and closing it would close one of the app's own). Unix: a socket
// pair, handles as SCM_RIGHTS. Windows: two anonymous pipes; the app duplicates each handle into the box's process and
// sends its value. Plain C++ (no Qt): the box uses it too.
// Not thread-safe: one thread sends, one thread receives (they may be different threads).
namespace Sandbox {

using Handle = intptr_t; // a file descriptor (Unix) or a HANDLE (Windows); -1 for none

constexpr int MaxHandles = 4; // per frame: more are closed and the frame is refused

class Channel
{
public:
    enum Result { Ok, Timeout, Closed, Broken };
    enum class Accept { Nothing, Handles }; // the box's end: Handles; the app's end: Nothing (the default)

    Channel() = default;
#ifdef _WIN32
    // in, out: our ends of the pipes; peer: the other process (the app duplicates handles into it; null in the box).
    Channel(Handle in, Handle out, Handle peer, Accept accept = Accept::Nothing) : m_in(in), m_out(out), m_peer(peer), m_accept(accept) {}
#else
    explicit Channel(Handle socket, Accept accept = Accept::Nothing) : m_in(socket), m_out(socket), m_accept(accept) {}
#endif
    ~Channel(); // closes its ends
    Channel(const Channel &) = delete;
    Channel &operator=(const Channel &) = delete;

    // One frame (Wire::Writer::frame) and the handles that go with it (the caller keeps and closes its own). False if
    // the link is gone.
    bool send(const std::string &frame, const std::vector<Handle> &handles = {});
    // Waits up to timeoutMs (-1: no limit) for one frame: its type and payload (for Wire::Reader) and the handles that
    // came with it (the caller closes them). A frame over Wire::MaxFrame, or with too many handles, is Broken.
    Result receive(std::string *frame, std::vector<Handle> *handles, int timeoutMs);
    void close(); // both ends; a receive waiting on another thread returns Closed

    static void closeHandle(Handle h);

private:
    Result readExactly(char *out, size_t n, std::vector<Handle> *handles, long long deadlineMs);
    Handle m_in = -1, m_out = -1;
#ifdef _WIN32
    Handle m_peer = 0;
#endif
    Accept m_accept = Accept::Nothing;
};

// A connected pair for a new box: ours, and the box's end(s), inheritable. Unix: theirs is one socket, passed as fd 3.
struct Pair
{
    Handle ours = -1, theirs = -1;
#ifdef _WIN32
    Handle oursOut = -1, theirsOut = -1;
#endif
};
bool makePair(Pair *pair);

long long nowMs(); // a monotonic clock, for deadlines

} // namespace Sandbox
