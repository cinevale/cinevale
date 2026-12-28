#include "MediaJobsBox.h"

#ifdef CINEVALE_CAST
#include "CastPipeline.h"
#endif
#include "HandleAvio.h"
#include "RecordingTrim.h"

#include <QString>

extern "C" {
#include <libavutil/log.h>
}

namespace MediaJobsBox {

namespace {

std::string utf8(const QString &s) { return s.toUtf8().toStdString(); }

#ifdef CINEVALE_CAST
void putStream(Wire::Writer &w, const CastFormats::Stream &s)
{
    w.i32(s.index).str(utf8(s.codec)).str(utf8(s.pixelFormat)).i32(s.width).i32(s.height).i32(s.channels)
        .str(utf8(s.language)).str(utf8(s.title)).u8(s.isDefault ? 1 : 0);
}
#endif

QString handlePath(Sandbox::Handle h) { return QStringLiteral("cinevale-fd:%1").arg(qint64(h)); }

// What's made goes to the app in frames of at most this much (Wire::MaxFrame leaves room for the frame's own fields).
constexpr size_t Piece = 512 * 1024;

bool sendBytes(const Send &send, const char *data, size_t size)
{
    for (size_t at = 0; at < size; at += Piece)
        if (!send(Wire::Writer(Wire::Bytes).bytes(data + at, std::min(Piece, size - at))))
            return false;
    return true;
}

} // namespace

void prepare(const Sandbox::Policy &)
{
    av_log_set_level(AV_LOG_QUIET); // FFmpeg's messages about a hostile file aren't for anyone: errors come back as text
#ifdef CINEVALE_CAST
    (void)CastPipeline::videoEncoder(); // FFmpeg lists its codecs once, while it may still look around
#endif
}

void run(Wire::Reader &req, std::vector<Sandbox::Handle> &handles, bool strict, const Send &send, const Receive &,
         std::atomic<uint64_t> &work)
{
    HandleAvio::work = &work;
#ifdef CINEVALE_CAST
    CastPipeline::setSoftwareOnly(strict);
#else
    (void)strict;
#endif
    const auto refuse = [&send](const char *why) { send(Wire::Writer(Wire::Fail).str(why)); };
    switch (req.type()) {
#ifdef CINEVALE_CAST
    case Wire::Probe: {
        if (!req.done() || handles.size() != 1)
            return refuse("bad probe request");
        const auto p = CastPipeline::probe(handlePath(handles[0]));
        Wire::Writer w(Wire::ProbeResult);
        w.u8(p ? 1 : 0);
        if (p) {
            w.str(utf8(p->container)).f64(p->duration).u8(p->video ? 1 : 0);
            if (p->video)
                putStream(w, *p->video);
            w.u32(uint32_t(p->audio.size()));
            for (const auto &s : p->audio)
                putStream(w, s);
            w.u32(uint32_t(p->subtitles.size()));
            for (const auto &s : p->subtitles)
                putStream(w, s);
        }
        send(w);
        break;
    }
    case Wire::Webvtt: {
        const int stream = req.i32();
        const double offset = req.f64();
        if (!req.done() || handles.size() != 1)
            return refuse("bad subtitles request");
        const QByteArray text = CastPipeline::webvtt(handlePath(handles[0]), stream, offset);
        if (sendBytes(send, text.constData(), size_t(text.size())))
            send(Wire::Writer(Wire::Done).str(""));
        break;
    }
#endif
    case Wire::Trim: {
        const double from = req.f64(), to = req.f64(), endsAt = req.f64();
        if (!req.done() || handles.size() != 2)
            return refuse("bad trim request");
        bool rewritten = false;
#ifdef CINEVALE_SANDBOX_TESTS
        if (lieForTests) { // a "cut" bigger than the recording, said to be complete
            const QByteArray junk(4 * 1024 * 1024, 'x');
            AVIOContext *io = HandleAvio::open(handles[1], true);
            if (io) {
                avio_write(io, reinterpret_cast<const unsigned char *>(junk.constData()), int(junk.size()));
                avio_flush(io);
                HandleAvio::close(io);
            }
            send(Wire::Writer(Wire::TrimResult).f64(2.0).u8(1));
            break;
        }
#endif
        const double length = RecordingTrim::toFirstKeyframe(handles[0], handles[1], from, to, endsAt, &rewritten);
        send(Wire::Writer(Wire::TrimResult).f64(length).u8(rewritten ? 1 : 0));
        break;
    }
#ifdef CINEVALE_CAST
    case Wire::Cast: {
        CastFormats::Plan plan;
        const uint8_t mode = req.u8();
        plan.convertVideo = req.u8() == 1;
        plan.convertAudio = req.u8() == 1;
        plan.audio = req.i32();
        const double start = req.f64();
        const int maxHeight = req.i32();
        const bool live = req.u8() == 1;
        if (!req.done() || handles.size() != 1 || mode > CastFormats::Plan::Convert)
            return refuse("bad cast request");
        plan.mode = CastFormats::Plan::Mode(mode);
        CastPipeline::Source source{handlePath(handles[0]), {}, {}, {}, live};
        const QString error = CastStream::convert(source, plan, start, maxHeight, [&send](const uint8_t *data, int size) {
            return sendBytes(send, reinterpret_cast<const char *>(data), size_t(size));
        });
        send(Wire::Writer(Wire::Done).str(utf8(error)));
        break;
    }
#endif
    default:
        refuse("unknown request");
    }
    for (Sandbox::Handle h : handles)
        Sandbox::Channel::closeHandle(h);
    handles.clear();
}

} // namespace MediaJobsBox
