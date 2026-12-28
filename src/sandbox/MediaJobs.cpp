#include "MediaJobs.h"
#include "AppHome.h"
#include "Box.h"
#include "RecordingTrim.h"
#include "Wire.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSettings>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include <cmath>

using Sandbox::Box;
using Sandbox::Channel;
using Sandbox::Handle;

namespace MediaJobs {

namespace {

constexpr int StuckMs = 30000; // work done must move at least this often while we wait for it (a decoder in a loop)
constexpr int MaxStreams = 256; // a probe's streams of each kind: more is a lie
constexpr qsizetype MaxWebvtt = 32 * 1024 * 1024; // subtitles for a TV

QString tr(const char *text) { return QCoreApplication::translate("Sandbox", text); }

Handle openRead(const QString &file)
{
#ifdef _WIN32
    HANDLE h = CreateFileW(reinterpret_cast<const wchar_t *>(file.utf16()), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h == INVALID_HANDLE_VALUE ? -1 : Handle(h);
#else
    return open(QFile::encodeName(file).constData(), O_RDONLY | O_CLOEXEC | O_NOCTTY);
#endif
}

// A new file only we made (never an existing one: the user's files are never overwritten), read-write.
Handle createNew(const QString &file)
{
#ifdef _WIN32
    HANDLE h = CreateFileW(reinterpret_cast<const wchar_t *>(file.utf16()), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    return h == INVALID_HANDLE_VALUE ? -1 : Handle(h);
#else
    return open(QFile::encodeName(file).constData(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
#endif
}

bool flushHandle(Handle h)
{
#ifdef _WIN32
    return FlushFileBuffers(reinterpret_cast<HANDLE>(h));
#else
    return fsync(int(h)) == 0;
#endif
}

// The next frame from the box that isn't a heartbeat; false (and *error) if the box failed, died or got stuck.
bool next(Box &box, std::string *frame, QString *error, uint64_t *work, long long *movedAt)
{
    for (;;) {
        const Channel::Result r = box.channel().receive(frame, nullptr, 500);
        if (r == Channel::Timeout) {
            if (!box.alive(error))
                return false;
            if (Sandbox::nowMs() - *movedAt > StuckMs) {
                box.kill();
                *error = tr("This file stopped the player making progress, so it was closed safely.");
                return false;
            }
            continue;
        }
        if (r != Channel::Ok) {
            box.kill();
            *error = tr("This file stopped the player and was closed safely.");
            return false;
        }
        Wire::Reader in(*frame);
        if (in.type() == Wire::Heartbeat) {
            const uint64_t done = in.u64();
            if (!in.done()) {
                box.kill();
                *error = tr("The sandboxed player answered wrongly, so it was stopped.");
                return false;
            }
            box.beat();
            if (done != *work) {
                *work = done;
                *movedAt = Sandbox::nowMs();
            }
            continue;
        }
        if (in.type() == Wire::Fail) {
            const std::string why = in.str();
            box.kill();
            *error = tr("The sandboxed player refused the job: %1").arg(QString::fromUtf8(why.data(), qsizetype(why.size())).left(200));
            return false;
        }
        box.beat();
        *movedAt = Sandbox::nowMs(); // an answer is progress
        return true;
    }
}

// A box started for a job, the request sent with its handles (closed here either way).
bool begin(Box &box, const Wire::Writer &request, std::vector<Handle> handles, QString *error)
{
    const bool started = box.start(Sandbox::Policy::Job, strict(), error);
    const bool sent = started && box.channel().send(request.frame(), handles);
    for (Handle h : handles)
        Channel::closeHandle(h);
    if (started && !sent) {
        box.kill();
        *error = tr("The sandboxed player couldn't be given the file.");
    }
    return sent;
}

QString text(const std::string &s, int max = 100) { return QString::fromUtf8(s.data(), qsizetype(s.size())).left(max); }

#ifdef CINEVALE_CAST
bool readStream(Wire::Reader &in, CastFormats::Stream *s)
{
    s->index = in.i32();
    s->codec = text(in.str(), 40);
    s->pixelFormat = text(in.str(), 40);
    s->width = in.i32();
    s->height = in.i32();
    s->channels = in.i32();
    s->language = text(in.str());
    s->title = text(in.str());
    s->isDefault = in.u8() == 1;
    return in.ok() && s->index >= 0 && s->index < 100000 && s->width >= 0 && s->width <= 65536 && s->height >= 0
           && s->height <= 65536 && s->channels >= 0 && s->channels <= 64;
}
#endif

} // namespace

bool strict() { return QSettings(AppHome::configFile(), QSettings::IniFormat).value(QStringLiteral("sandbox/strict")).toBool(); }

#ifdef CINEVALE_CAST
std::optional<CastFormats::Probe> probe(const QString &file, QString *error)
{
    const Handle h = openRead(file);
    if (h == -1) {
        *error = tr("The file couldn't be opened.");
        return std::nullopt;
    }
    Box box;
    if (!begin(box, Wire::Writer(Wire::Probe), {h}, error))
        return std::nullopt;
    std::string frame;
    uint64_t work = 0;
    long long moved = Sandbox::nowMs();
    if (!next(box, &frame, error, &work, &moved))
        return std::nullopt;
    Wire::Reader in(frame);
    const bool found = in.u8() == 1;
    if (in.type() != Wire::ProbeResult || !in.ok()) {
        *error = tr("The sandboxed player answered wrongly, so it was stopped.");
        return std::nullopt;
    }
    if (!found) {
        if (!in.done())
            *error = tr("The sandboxed player answered wrongly, so it was stopped.");
        return std::nullopt;
    }
    CastFormats::Probe p;
    p.container = text(in.str());
    p.duration = in.f64();
    bool ok = in.ok() && std::isfinite(p.duration) && p.duration >= 0 && p.duration < 1e8;
    if (in.u8() == 1) {
        CastFormats::Stream v;
        ok = ok && readStream(in, &v);
        p.video = v;
    }
    for (QList<CastFormats::Stream> *list : {&p.audio, &p.subtitles}) {
        const uint32_t n = in.u32();
        ok = ok && n <= uint32_t(MaxStreams);
        for (uint32_t i = 0; ok && i < n; ++i) {
            CastFormats::Stream s;
            ok = readStream(in, &s);
            list->append(s);
        }
    }
    if (!ok || !in.done()) {
        *error = tr("The sandboxed player answered wrongly, so it was stopped.");
        return std::nullopt;
    }
    return p;
}

QByteArray webvtt(const QString &file, int stream, double offset, QString *error)
{
    const Handle h = openRead(file);
    if (h == -1) {
        *error = tr("The file couldn't be opened.");
        return {};
    }
    Box box;
    if (!begin(box, Wire::Writer(Wire::Webvtt).i32(stream).f64(offset), {h}, error))
        return {};
    QByteArray out;
    std::string frame;
    uint64_t work = 0;
    long long moved = Sandbox::nowMs();
    while (next(box, &frame, error, &work, &moved)) {
        Wire::Reader in(frame);
        if (in.type() == Wire::Bytes) {
            const std::string piece = in.bytes();
            if (!in.done() || out.size() + qsizetype(piece.size()) > MaxWebvtt)
                break;
            out.append(piece.data(), qsizetype(piece.size()));
            continue;
        }
        const std::string why = in.str();
        if (in.type() == Wire::Done && in.done() && why.empty())
            return out.startsWith("WEBVTT") || out.isEmpty() ? out : QByteArray();
        break;
    }
    if (error->isEmpty())
        *error = tr("The sandboxed player answered wrongly, so it was stopped.");
    return {};
}

QString convert(const QString &file, const CastFormats::Plan &plan, double start, int maxHeight,
                const std::function<bool(const char *, qsizetype)> &push)
{
    const Handle h = openRead(file);
    if (h == -1)
        return tr("Couldn't open the file.");
    Box box;
    QString error;
    const Wire::Writer request = std::move(Wire::Writer(Wire::Cast).u8(uint8_t(plan.mode)).u8(plan.convertVideo ? 1 : 0)
                                            .u8(plan.convertAudio ? 1 : 0).i32(plan.audio).f64(start).i32(maxHeight).u8(0));
    if (!begin(box, request, {h}, &error))
        return error;
    std::string frame;
    uint64_t work = 0;
    long long moved = Sandbox::nowMs();
    while (next(box, &frame, &error, &work, &moved)) {
        Wire::Reader in(frame);
        if (in.type() == Wire::Bytes) {
            const std::string piece = in.bytes();
            if (!in.done())
                break;
            if (!push(piece.data(), qsizetype(piece.size())))
                return {}; // stopped (the TV went, a seek): the box goes with ~Box
            moved = Sandbox::nowMs(); // however long the TV made us wait, the box isn't stuck for it
            box.beat();
            continue;
        }
        const std::string why = in.str();
        if (in.type() == Wire::Done && in.done())
            return text(why, 300);
        break;
    }
    return error.isEmpty() ? tr("The sandboxed player answered wrongly, so it was stopped.") : error;
}
#endif

double trim(const QString &file, double from, double to, double endsAt, QString *error)
{
    const Handle in = openRead(file);
    if (in == -1) {
        *error = tr("The recording couldn't be opened.");
        return 0;
    }
    // Beside it, under a name nobody else uses (a new one each time: an existing file is never replaced or removed),
    // put in its place once complete.
    const QString part = file + QStringLiteral(".cut-%1.part").arg(QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0'));
    const Handle out = createNew(part);
    if (out == -1) {
        Channel::closeHandle(in);
        *error = tr("The recording's folder can't be written to.");
        return 0;
    }
    Box box;
    // Our own copy of the write handle, to flush it once the box is done (the box's goes with it).
    Handle mine = -1;
#ifdef _WIN32
    HANDLE dup = nullptr;
    if (DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(out), GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS))
        mine = Handle(dup);
#else
    mine = fcntl(int(out), F_DUPFD_CLOEXEC, 0);
#endif
    double length = 0;
    bool rewritten = false;
    if (begin(box, Wire::Writer(Wire::Trim).f64(from).f64(to).f64(endsAt), {in, out}, error)) {
        std::string frame;
        uint64_t work = 0;
        long long moved = Sandbox::nowMs();
        if (next(box, &frame, error, &work, &moved)) {
            Wire::Reader r(frame);
            length = r.f64();
            rewritten = r.u8() == 1;
            if (r.type() != Wire::TrimResult || !r.done() || !std::isfinite(length) || length < RecordingTrim::NoPicture || length > 1e7) {
                *error = tr("The sandboxed player answered wrongly, so it was stopped.");
                length = 0;
                rewritten = false;
            }
        }
    }
    box.kill(); // done with it: nothing more is written to the copy after this
    const bool flushed = mine != -1 && flushHandle(mine);
    Channel::closeHandle(mine);
    if (rewritten && length > 0 && (!flushed || !QFileInfo(part).size())) {
        *error = tr("The cut recording couldn't be saved.");
        length = 0;
        rewritten = false;
    }
    if (rewritten && length > 0) {
#ifdef _WIN32
        const bool moved = MoveFileExW(reinterpret_cast<const wchar_t *>(part.utf16()), reinterpret_cast<const wchar_t *>(file.utf16()),
                                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
        const bool moved = ::rename(QFile::encodeName(part).constData(), QFile::encodeName(file).constData()) == 0;
#endif
        if (!moved) {
            QFile::remove(part);
            *error = tr("The cut recording couldn't be put in place.");
            return 0;
        }
        return length;
    }
    QFile::remove(part); // not needed (nothing to cut), or not complete: the recording stays as it was
    return length;
}

} // namespace MediaJobs
