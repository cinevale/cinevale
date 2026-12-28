#include "Channel.h"
#include "Wire.h"

#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace Sandbox {

long long nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Each frame goes as: u32 length, u8 handle count, then the frame's type and payload. On Windows the handles' values
// (u64 each, already duplicated into the box) follow the count; on Unix they ride along as SCM_RIGHTS.
namespace {
void put32(std::string &s, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        s.push_back(char(v >> (8 * i)));
}
uint32_t get32(const char *p)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
        v |= uint32_t(static_cast<unsigned char>(p[i])) << (8 * i);
    return v;
}
} // namespace

Channel::~Channel() { close(); }

void Channel::closeHandle(Handle h)
{
    if (h == -1)
        return;
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(h));
#else
    ::close(int(h));
#endif
}

void Channel::close()
{
    if (m_in != -1) {
#ifndef _WIN32
        shutdown(int(m_in), SHUT_RDWR); // wakes a receive waiting in poll on another thread
#endif
        closeHandle(m_in);
    }
    if (m_out != -1 && m_out != m_in)
        closeHandle(m_out);
    m_in = m_out = -1;
}

bool Channel::send(const std::string &frame, const std::vector<Handle> &handles)
{
    if (m_out == -1 || frame.size() < 6 || handles.size() > size_t(MaxHandles))
        return false;
    // frame = Wire's: its own u32 length, then type and payload. We send ours instead: length, count, [values], body.
    const std::string body = frame.substr(4);
    std::string out;
    put32(out, uint32_t(body.size()));
    out.push_back(char(handles.size()));
#ifdef _WIN32
    for (Handle h : handles) {
        HANDLE theirs = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(h), reinterpret_cast<HANDLE>(m_peer), &theirs, 0,
                             FALSE, DUPLICATE_SAME_ACCESS))
            return false;
        const uint64_t v = uint64_t(reinterpret_cast<uintptr_t>(theirs));
        for (int i = 0; i < 8; ++i)
            out.push_back(char(v >> (8 * i)));
    }
    out += body;
    for (size_t sent = 0; sent < out.size();) {
        DWORD n = 0;
        if (!WriteFile(reinterpret_cast<HANDLE>(m_out), out.data() + sent, DWORD(out.size() - sent), &n, nullptr) || n == 0)
            return false;
        sent += n;
    }
    return true;
#else
    out += body;
    size_t sent = 0;
    while (sent < out.size()) {
        msghdr msg{};
        iovec iov{const_cast<char *>(out.data() + sent), out.size() - sent};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * MaxHandles)] = {};
        if (sent == 0 && !handles.empty()) { // the handles go with the first byte, so they arrive with this frame
            msg.msg_control = control;
            msg.msg_controllen = CMSG_SPACE(sizeof(int) * handles.size());
            cmsghdr *c = CMSG_FIRSTHDR(&msg);
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            c->cmsg_len = CMSG_LEN(sizeof(int) * handles.size());
            for (size_t i = 0; i < handles.size(); ++i) {
                const int fd = int(handles[i]);
                std::memcpy(CMSG_DATA(c) + i * sizeof(int), &fd, sizeof(int));
            }
        }
#ifdef MSG_NOSIGNAL
        const ssize_t n = sendmsg(int(m_out), &msg, MSG_NOSIGNAL);
#else
        const ssize_t n = sendmsg(int(m_out), &msg, 0); // SO_NOSIGPIPE is set on the socket (makePair)
#endif
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        sent += size_t(n);
    }
    return true;
#endif
}

Channel::Result Channel::readExactly(char *out, size_t n, std::vector<Handle> *handles, long long deadline)
{
    size_t got = 0;
    while (got < n) {
        if (m_in == -1)
            return Closed;
#ifdef _WIN32
        DWORD ready = 0;
        if (!PeekNamedPipe(reinterpret_cast<HANDLE>(m_in), nullptr, 0, nullptr, &ready, nullptr))
            return Closed;
        if (ready == 0) {
            if (deadline >= 0 && nowMs() >= deadline)
                return Timeout;
            Sleep(2);
            continue;
        }
        DWORD r = 0;
        const DWORD want = DWORD(std::min<size_t>(n - got, ready));
        if (!ReadFile(reinterpret_cast<HANDLE>(m_in), out + got, want, &r, nullptr) || r == 0)
            return Closed;
        got += r;
        (void)handles;
#else
        pollfd p{int(m_in), POLLIN, 0};
        const long long left = deadline < 0 ? -1 : deadline - nowMs();
        if (deadline >= 0 && left <= 0)
            return Timeout;
        const int pr = poll(&p, 1, int(left < 0 ? -1 : std::min<long long>(left, 1 << 30)));
        if (pr < 0 && errno == EINTR)
            continue;
        if (pr < 0)
            return Broken;
        if (pr == 0)
            return Timeout;
        msghdr msg{};
        iovec iov{out + got, n - got};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * MaxHandles)] = {};
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
#ifdef MSG_CMSG_CLOEXEC
        const ssize_t r = recvmsg(int(m_in), &msg, MSG_CMSG_CLOEXEC);
#else
        const ssize_t r = recvmsg(int(m_in), &msg, 0);
#endif
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return Closed;
        bool tooMany = (msg.msg_flags & MSG_CTRUNC) != 0; // more handles than we take: some were dropped by the kernel
        for (cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS)
                continue;
            const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < count; ++i) {
                int fd = -1;
                std::memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
#ifndef MSG_CMSG_CLOEXEC
                fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
                // Real descriptors the kernel gave us: closed at once if this end takes none, or there are too many.
                if (m_accept == Accept::Handles && handles && handles->size() < size_t(MaxHandles))
                    handles->push_back(fd);
                else {
                    ::close(fd);
                    tooMany = true;
                }
            }
        }
        if (tooMany)
            return Broken;
        got += size_t(r);
#endif
    }
    return Ok;
}

Channel::Result Channel::receive(std::string *frame, std::vector<Handle> *handles, int timeoutMs)
{
    std::vector<Handle> got;
    const long long deadline = timeoutMs < 0 ? -1 : nowMs() + timeoutMs;
    const auto fail = [&got](Result r) {
        for (Handle h : got)
            closeHandle(h);
        return r;
    };
    char head[5];
    if (const Result r = readExactly(head, 5, &got, deadline); r != Ok)
        return fail(r);
    const uint32_t size = get32(head);
    const int count = static_cast<unsigned char>(head[4]);
    if (size < 2 || size > Wire::MaxFrame || count > MaxHandles || (count > 0 && m_accept != Accept::Handles))
        return fail(Broken); // handles at an end that takes none: refused before a value is read (see Channel.h)
#ifdef _WIN32
    for (int i = 0; i < count; ++i) {
        char v[8];
        if (const Result r = readExactly(v, 8, nullptr, deadline); r != Ok)
            return fail(r);
        uint64_t h = 0;
        for (int b = 0; b < 8; ++b)
            h |= uint64_t(static_cast<unsigned char>(v[b])) << (8 * b);
        got.push_back(Handle(h));
    }
#endif
    std::string body(size, '\0');
    if (const Result r = readExactly(&body[0], size, &got, deadline); r != Ok)
        return fail(r);
    if (int(got.size()) != count) // handles promised and handles received must agree
        return fail(Broken);
    *frame = std::move(body);
    if (handles)
        *handles = std::move(got);
    else
        fail(Ok); // nobody wanted them: closed
    return Ok;
}

bool makePair(Pair *pair)
{
#ifdef _WIN32
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE toBoxRead = nullptr, toBoxWrite = nullptr, fromBoxRead = nullptr, fromBoxWrite = nullptr;
    if (!CreatePipe(&toBoxRead, &toBoxWrite, &inherit, 1 << 20))
        return false;
    if (!CreatePipe(&fromBoxRead, &fromBoxWrite, &inherit, 1 << 20)) {
        CloseHandle(toBoxRead);
        CloseHandle(toBoxWrite);
        return false;
    }
    SetHandleInformation(toBoxWrite, HANDLE_FLAG_INHERIT, 0); // our ends stay ours
    SetHandleInformation(fromBoxRead, HANDLE_FLAG_INHERIT, 0);
    pair->ours = Handle(fromBoxRead);
    pair->oursOut = Handle(toBoxWrite);
    pair->theirs = Handle(toBoxRead);
    pair->theirsOut = Handle(fromBoxWrite);
    return true;
#else
    int fds[2] = {-1, -1};
#ifdef SOCK_CLOEXEC
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0)
        return false;
#else
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
        return false;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC); // the spawn hands it on as fd 3 explicitly
#endif
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(fds[0], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    setsockopt(fds[1], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    pair->ours = fds[0];
    pair->theirs = fds[1];
    return true;
#endif
}

} // namespace Sandbox
