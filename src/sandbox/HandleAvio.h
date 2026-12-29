#pragma once

// FFmpeg reading and writing through an OS handle the app passed to the box (build feature "sandbox"). Only in
// cinevale-media (CINEVALE_MEDIA_BOX): there a "cinevale-fd:<n>" path means that handle, and nothing in the box opens
// files by name. In the app the prefix means nothing, so a hostile link can never name one of the app's handles.
#ifdef CINEVALE_MEDIA_BOX

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/mem.h>
}

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace HandleAvio {

inline constexpr char Prefix[] = "cinevale-fd:";

// Work done in this box (bytes read and written), for its heartbeat: a decoder stuck in a loop stops it counting.
inline std::atomic<uint64_t> *work = nullptr;

// A handle's value from "cinevale-fd:<n>", -1 if the path isn't one.
inline intptr_t parse(const char *path)
{
    if (!path || std::strncmp(path, Prefix, sizeof(Prefix) - 1) != 0)
        return -1;
    char *end = nullptr;
    const unsigned long long v = std::strtoull(path + sizeof(Prefix) - 1, &end, 10);
    return end && *end == '\0' ? intptr_t(v) : -1;
}

struct File
{
    intptr_t handle = -1;
    int64_t pos = 0;
};

inline int64_t sizeOf(intptr_t h)
{
#ifdef _WIN32
    LARGE_INTEGER s{};
    return GetFileSizeEx(reinterpret_cast<HANDLE>(h), &s) ? int64_t(s.QuadPart) : -1;
#else
    struct stat st{};
    return fstat(int(h), &st) == 0 ? int64_t(st.st_size) : -1;
#endif
}

inline int readAt(void *opaque, uint8_t *buf, int size)
{
    auto *f = static_cast<File *>(opaque);
#ifdef _WIN32
    OVERLAPPED at{};
    at.Offset = DWORD(f->pos);
    at.OffsetHigh = DWORD(uint64_t(f->pos) >> 32);
    DWORD n = 0;
    if (!ReadFile(reinterpret_cast<HANDLE>(f->handle), buf, DWORD(size), &n, &at))
        return GetLastError() == ERROR_HANDLE_EOF ? AVERROR_EOF : AVERROR(EIO);
#else
    const ssize_t n = pread(int(f->handle), buf, size_t(size), off_t(f->pos));
    if (n < 0)
        return AVERROR(EIO);
#endif
    if (n == 0)
        return AVERROR_EOF;
    f->pos += int64_t(n);
    if (work)
        *work += uint64_t(n);
    return int(n);
}

#if LIBAVFORMAT_VERSION_MAJOR >= 61
inline int writeAt(void *opaque, const uint8_t *buf, int size)
#else
inline int writeAt(void *opaque, uint8_t *buf, int size)
#endif
{
    auto *f = static_cast<File *>(opaque);
    int done = 0;
    while (done < size) {
#ifdef _WIN32
        OVERLAPPED at{};
        at.Offset = DWORD(f->pos);
        at.OffsetHigh = DWORD(uint64_t(f->pos) >> 32);
        DWORD n = 0;
        if (!WriteFile(reinterpret_cast<HANDLE>(f->handle), buf + done, DWORD(size - done), &n, &at) || n == 0)
            return AVERROR(EIO);
#else
        const ssize_t n = pwrite(int(f->handle), buf + done, size_t(size - done), off_t(f->pos));
        if (n <= 0)
            return AVERROR(EIO);
#endif
        done += int(n);
        f->pos += int64_t(n);
    }
    if (work)
        *work += uint64_t(size);
    return size;
}

inline int64_t seekTo(void *opaque, int64_t offset, int whence)
{
    auto *f = static_cast<File *>(opaque);
    const int64_t size = sizeOf(f->handle);
    switch (whence & ~AVSEEK_FORCE) {
    case AVSEEK_SIZE: return size;
    case SEEK_SET: break;
    case SEEK_CUR: offset += f->pos; break;
    case SEEK_END: offset += size; break;
    default: return AVERROR(EINVAL);
    }
    if (offset < 0)
        return AVERROR(EINVAL);
    f->pos = offset;
    return offset;
}

// A reading (or, with write, writing) AVIOContext on the handle; freed with close(). Null if FFmpeg can't make one.
inline AVIOContext *open(intptr_t handle, bool write = false)
{
    constexpr int bufferSize = 1 << 16;
    auto *buffer = static_cast<unsigned char *>(av_malloc(bufferSize));
    auto file = std::make_unique<File>(File{handle, 0}); // ours until the context holds it (close() frees it)
    AVIOContext *io = buffer ? avio_alloc_context(buffer, bufferSize, write ? 1 : 0, file.get(), write ? nullptr : readAt,
                                                  write ? writeAt : nullptr, seekTo)
                             : nullptr;
    if (!io) {
        av_free(buffer);
        return nullptr;
    }
    file.release(); // the context's opaque now
    return io;
}

inline void close(AVIOContext *&io)
{
    if (!io)
        return;
    std::unique_ptr<File>(static_cast<File *>(io->opaque)).reset();
    av_freep(&io->buffer);
    avio_context_free(&io);
}

// An input context on "cinevale-fd:<n>" (ctx already allocated): its pb set, and no protocol allowed for anything a
// demuxer would open by name inside it (an HLS or concat file listing other files). The caller frees pb with close()
// after avformat_close_input (AVFMT_FLAG_CUSTOM_IO keeps FFmpeg from freeing it).
inline bool attach(AVFormatContext *ctx, const char *path)
{
    const intptr_t h = parse(path);
    if (h < 0)
        return false;
    ctx->pb = open(h);
    if (!ctx->pb)
        return false;
    ctx->flags |= AVFMT_FLAG_CUSTOM_IO;
    ctx->protocol_whitelist = av_strdup("none-allowed"); // names no protocol: every nested open fails
    return ctx->protocol_whitelist != nullptr;
}

} // namespace HandleAvio

#endif
