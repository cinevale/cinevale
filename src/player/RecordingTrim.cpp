#include "RecordingTrim.h"
#ifdef CINEVALE_MEDIA_BOX
#include "HandleAvio.h"
#endif

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace {
struct CloseInput {
    void operator()(AVFormatContext *c) const
    {
#ifdef CINEVALE_MEDIA_BOX
        AVIOContext *io = (c && (c->flags & AVFMT_FLAG_CUSTOM_IO)) ? c->pb : nullptr; // the handle's (HandleAvio)
        avformat_close_input(&c);
        HandleAvio::close(io);
#else
        avformat_close_input(&c);
#endif
    }
};
using Input = std::unique_ptr<AVFormatContext, CloseInput>;

Input open(const QString &file)
{
    AVFormatContext *c = nullptr;
#ifdef CINEVALE_MEDIA_BOX
    c = avformat_alloc_context(); // in the box only a handle the app passed opens, never a name
    if (!c || !HandleAvio::attach(c, QFile::encodeName(file).constData())) {
        avformat_free_context(c);
        return {};
    }
    AVIOContext *io = c->pb;
    if (avformat_open_input(&c, "", nullptr, nullptr) < 0) {
        HandleAvio::close(io);
        return {};
    }
#else
    if (avformat_open_input(&c, QFile::encodeName(file).constData(), nullptr, nullptr) < 0)
        return {};
#endif
    Input in(c);
    if (avformat_find_stream_info(c, nullptr) < 0) // also sets up the parsers that give packets their decode times,
        return {};                                 // which an .mkv doesn't store and the muxer needs (B-frames)
    return in;
}

int64_t timeOf(const AVPacket *p) { return p->pts != AV_NOPTS_VALUE ? p->pts : p->dts; }

// The muxer writes through these into a QSaveFile, so the recording is replaced only once the new one is complete.
#if LIBAVFORMAT_VERSION_MAJOR >= 61
int writeTo(void *file, const uint8_t *data, int size)
#else
int writeTo(void *file, uint8_t *data, int size)
#endif
{
    return static_cast<QSaveFile *>(file)->write(reinterpret_cast<const char *>(data), size) == size ? size : AVERROR(EIO);
}

int64_t seekIn(void *opaque, int64_t offset, int whence)
{
    auto *file = static_cast<QSaveFile *>(opaque);
    switch (whence & ~AVSEEK_FORCE) {
    case AVSEEK_SIZE: return file->size();
    case SEEK_SET: break;
    case SEEK_CUR: offset += file->pos(); break;
    case SEEK_END: offset += file->size(); break;
    default: return AVERROR(EINVAL);
    }
    return file->seek(offset) ? offset : AVERROR(EIO);
}
}

void RecordingTrim::waitUntilWritten(const QString &file, bool parse)
{
    qint64 size = -1;
    for (int tick = 0, still = 0; tick < 100 && still < 10; ++tick) {
        AVFormatContext *c = nullptr; // the header only: the .mkv muxer writes the length there as it closes the file
        if (parse && avformat_open_input(&c, QFile::encodeName(file).constData(), nullptr, nullptr) >= 0) {
            const bool done = c->duration != AV_NOPTS_VALUE && c->duration > 0;
            avformat_close_input(&c);
            if (done)
                return;
        }
        const qint64 now = QFileInfo(file).size();
        still = now == size ? still + 1 : 0; // an empty recording never gets a length: not growing will do
        size = now;
        QThread::msleep(100);
    }
}

namespace {
// Where the cut copy goes: an AVIOContext to write it through (null if it can't be made), then commit (true once the
// copy is complete and in place). The app: a QSaveFile over the recording. The box: the handle the app passed.
struct Output {
    std::function<AVIOContext *()> open;
    std::function<bool(AVIOContext *)> commit;
};

double trim(const QString &file, const Output &output, double from, double to, double endsAt, bool *rewritten);
} // namespace

double RecordingTrim::toFirstKeyframe(const QString &file, double from, double to, double endsAt)
{
    std::unique_ptr<QSaveFile> save;
    Output output;
    output.open = [&save, &file]() -> AVIOContext * {
        save = std::make_unique<QSaveFile>(file);
        if (!save->open(QIODevice::WriteOnly))
            return nullptr;
        constexpr int bufferSize = 1 << 16;
        auto *buffer = static_cast<unsigned char *>(av_malloc(bufferSize));
        AVIOContext *io = buffer ? avio_alloc_context(buffer, bufferSize, 1, save.get(), nullptr, writeTo, seekIn) : nullptr;
        if (!io)
            av_free(buffer);
        return io;
    };
    output.commit = [&save](AVIOContext *io) {
        avio_flush(io);
        return io->error >= 0 && save->commit();
    };
    bool rewritten = false;
    return trim(file, output, from, to, endsAt, &rewritten);
}

#ifdef CINEVALE_MEDIA_BOX
double RecordingTrim::toFirstKeyframe(intptr_t in, intptr_t out, double from, double to, double endsAt, bool *rewritten)
{
    Output output;
    output.open = [out]() { return HandleAvio::open(out, true); };
    output.commit = [](AVIOContext *io) {
        avio_flush(io);
        return io->error >= 0;
    };
    return trim(QStringLiteral("cinevale-fd:%1").arg(qint64(in)), output, from, to, endsAt, rewritten);
}
#endif

namespace {
double trim(const QString &file, const Output &output, double from, double to, double endsAt, bool *rewritten)
{
    using namespace RecordingTrim;
    *rewritten = false;
    Input in = open(file);
    if (!in)
        return 0;
    const double length = in->duration > 0 ? double(in->duration) / AV_TIME_BASE : 0;
    if (endsAt >= 0) { // onto the file's own timeline, which starts where endsAt - length is
        from -= endsAt - length;
        to -= endsAt - length;
    }
    const double start = in->start_time != AV_NOPTS_VALUE ? double(in->start_time) / AV_TIME_BASE : 0;
    const auto seconds = [&](const AVPacket *p) { return timeOf(p) * av_q2d(in->streams[p->stream_index]->time_base) - start; };
    const int video = av_find_best_stream(in.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    std::unique_ptr<AVPacket, void (*)(AVPacket *)> pkt(av_packet_alloc(), [](AVPacket *p) { av_packet_free(&p); });
    if (!pkt)
        return 0;

    // First pass: where the first keyframe at or after `from` is, and whether anything comes before it. Sound only:
    // every packet stands on its own, so it starts at `from`.
    int64_t key = AV_NOPTS_VALUE;
    double cut = std::max(0.0, from);
    bool before = from > 0.0005;
    while (video >= 0 && key == AV_NOPTS_VALUE && av_read_frame(in.get(), pkt.get()) >= 0) {
        if (pkt->stream_index == video) {
            if ((pkt->flags & AV_PKT_FLAG_KEY) && seconds(pkt.get()) >= from - 0.0005) {
                key = timeOf(pkt.get());
                cut = seconds(pkt.get());
            } else {
                before = true;
            }
        }
        av_packet_unref(pkt.get());
    }
    if ((video >= 0 && key == AV_NOPTS_VALUE) || cut > to)
        return NoPicture; // no keyframe before where it stopped (a dump goes on past it): no picture to keep
    if (!before && to >= length)
        return length; // already starts at a keyframe and ends where asked: not worth rewriting

    // Second pass: copy that stretch into a new file that replaces this one.
    in = open(file);
    if (!in)
        return 0;
    AVFormatContext *outRaw = nullptr;
    if (avformat_alloc_output_context2(&outRaw, nullptr, "matroska", nullptr) < 0)
        return 0;
    std::unique_ptr<AVFormatContext, void (*)(AVFormatContext *)> out(outRaw, avformat_free_context);
    for (unsigned i = 0; i < in->nb_streams; ++i) {
        AVStream *o = avformat_new_stream(out.get(), nullptr);
        if (!o || avcodec_parameters_copy(o->codecpar, in->streams[i]->codecpar) < 0)
            return 0;
        o->codecpar->codec_tag = 0;
        o->time_base = in->streams[i]->time_base;
        o->disposition = in->streams[i]->disposition;
        av_dict_copy(&o->metadata, in->streams[i]->metadata, 0); // track languages and names
    }
    AVIOContext *io = output.open();
    if (!io)
        return 0;
    std::unique_ptr<AVIOContext, void (*)(AVIOContext *)> ioOwner(io, [](AVIOContext *c) {
#ifdef CINEVALE_MEDIA_BOX
        if (c->opaque && c->write_packet == HandleAvio::writeAt) { // the box's: HandleAvio owns its opaque
            HandleAvio::close(c);
            return;
        }
#endif
        av_freep(&c->buffer);
        avio_context_free(&c);
    });
    out->pb = io;
    if (avformat_write_header(out.get(), nullptr) < 0)
        return 0; // QSaveFile drops what was written: the recording stays as it was

    bool started = video < 0;
    bool ok = true;
    while (ok && av_read_frame(in.get(), pkt.get()) >= 0) {
        const int s = pkt->stream_index;
        const double t = seconds(pkt.get());
        bool keep;
        if (s == video) {
            started = started || ((pkt->flags & AV_PKT_FLAG_KEY) && timeOf(pkt.get()) == key);
            keep = started && (pkt->pts == AV_NOPTS_VALUE || pkt->pts >= key); // not frames shown before the keyframe
        } else {
            keep = timeOf(pkt.get()) != AV_NOPTS_VALUE && t >= cut - 0.0005;
        }
        if (!keep || t > to) {
            av_packet_unref(pkt.get());
            continue;
        }
        const int64_t shift = int64_t(std::llround((cut + start) / av_q2d(in->streams[s]->time_base)));
        if (pkt->pts != AV_NOPTS_VALUE)
            pkt->pts -= shift;
        if (pkt->dts != AV_NOPTS_VALUE)
            pkt->dts -= shift;
        av_packet_rescale_ts(pkt.get(), in->streams[s]->time_base, out->streams[s]->time_base);
        pkt->pos = -1;
        ok = av_interleaved_write_frame(out.get(), pkt.get()) >= 0; // takes the packet
    }
    if (!ok || av_write_trailer(out.get()) < 0)
        return 0;
    if (!output.commit(io))
        return 0;
    *rewritten = true;
    return std::max(0.0, std::min(to, length) - cut);
}
} // namespace
