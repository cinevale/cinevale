#include "TorrentStreams.h"

#include <QFile>
#include <QRandomGenerator>

#include <mpv/client.h>
#include <mpv/stream_cb.h>

#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {

// Never freed: mpv's threads may open an address while the app's statics are being destroyed, and a registry gone
// by then would be a use after free. It holds only weak pointers and short strings.
struct Registry
{
    std::mutex lock;
    std::unordered_map<std::string, std::weak_ptr<TorrentStream>> streams; // by address
};
Registry &registry()
{
    static auto *r = new Registry; // lifetime-ok: deliberately leaked, see Registry
    return *r;
}

// One open of an address by mpv. Its calls come on mpv's threads: read, seek, size and close one at a time, cancel at
// any moment from another thread (it only sets the flag and wakes the wait).
struct Reader
{
    std::shared_ptr<TorrentStream> stream;
    std::FILE *file = nullptr; // opened at the first read: the client creates it as the first piece lands
    qint64 pos = 0;
    std::atomic<bool> cancelled{false};
};

std::FILE *openRead(const QString &path)
{
#ifdef Q_OS_WIN
    return _wfopen(reinterpret_cast<const wchar_t *>(path.utf16()), L"rb");
#else
    return std::fopen(QFile::encodeName(path).constData(), "rb");
#endif
}

bool seekTo(std::FILE *file, qint64 pos)
{
#ifdef Q_OS_WIN
    return _fseeki64(file, pos, SEEK_SET) == 0;
#else
    return fseeko(file, off_t(pos), SEEK_SET) == 0;
#endif
}

int64_t readFn(void *cookie, char *buf, uint64_t nbytes)
{
    auto *r = static_cast<Reader *>(cookie);
    const qint64 n = r->stream->wait(r->pos, qint64(std::min<uint64_t>(nbytes, 1 << 20)), r->cancelled);
    if (n <= 0)
        return n; // 0: the end; -1: closed or cancelled
    if (!r->file && !(r->file = openRead(r->stream->path())))
        return -1;
    if (!seekTo(r->file, r->pos))
        return -1;
    const size_t got = std::fread(buf, 1, size_t(n), r->file);
    if (got == 0)
        return -1; // the pieces said it's there: a file that can't be read is an error, not the end
    r->pos += qint64(got);
    return int64_t(got);
}

int64_t seekFn(void *cookie, int64_t offset)
{
    auto *r = static_cast<Reader *>(cookie);
    if (offset < 0 || offset > r->stream->size())
        return MPV_ERROR_GENERIC;
    r->pos = offset;
    return offset;
}

int64_t sizeFn(void *cookie) { return static_cast<Reader *>(cookie)->stream->size(); }

void closeFn(void *cookie)
{
    auto *r = static_cast<Reader *>(cookie);
    if (r->file)
        std::fclose(r->file);
    --r->stream->readers;
    delete r;
}

void cancelFn(void *cookie)
{
    auto *r = static_cast<Reader *>(cookie);
    r->cancelled.store(true);
    r->stream->wake();
}

int openFn(void *, char *uri, mpv_stream_cb_info *info)
{
    std::shared_ptr<TorrentStream> stream = TorrentStreams::find(QString::fromUtf8(uri));
    if (!stream)
        return MPV_ERROR_LOADING_FAILED;
    auto *r = new Reader;
    r->stream = std::move(stream);
    ++r->stream->readers;
    info->cookie = r;
    info->read_fn = readFn;
    info->seek_fn = seekFn;
    info->size_fn = sizeFn;
    info->close_fn = closeFn;
    info->cancel_fn = cancelFn;
    return 0;
}

} // namespace

namespace TorrentStreams {

QString urlFor(const std::shared_ptr<TorrentStream> &stream)
{
    quint64 token[2];
    QRandomGenerator::system()->fillRange(token);
    const QString url = QStringLiteral("%1://%2%3").arg(QLatin1String(Scheme)).arg(token[0], 16, 16, QLatin1Char('0')).arg(token[1], 16, 16, QLatin1Char('0'));
    Registry &r = registry();
    std::lock_guard lock(r.lock);
    for (auto it = r.streams.begin(); it != r.streams.end();) // the gone ones, so it never grows
        it = it->second.expired() ? r.streams.erase(it) : std::next(it);
    r.streams[url.toStdString()] = stream;
    return url;
}

std::shared_ptr<TorrentStream> find(const QString &url)
{
    Registry &r = registry();
    std::lock_guard lock(r.lock);
    const auto it = r.streams.find(url.toStdString());
    std::shared_ptr<TorrentStream> stream = it == r.streams.end() ? nullptr : it->second.lock();
    return stream && !stream->closed() ? stream : nullptr;
}

void install(mpv_handle *mpv)
{
    // No user data: the registry is global and never freed, so nothing here can outlive what the callback reads.
    if (mpv_stream_cb_add_ro(mpv, Scheme, nullptr, openFn) < 0)
        qWarning("downloads: mpv can't read downloading torrents");
}

} // namespace TorrentStreams
