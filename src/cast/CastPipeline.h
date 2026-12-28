#pragma once

#include "CastFormats.h"

#include <QByteArray>
#include <QIODevice>
#include <QList>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

// FFmpeg's side of casting: what's in a file (probe), its subtitles as WebVTT, and CastStream, the
// repackaged or converted stream a TV fetches (CastFormats::Plan says which streams are copied and which converted).
namespace CastPipeline {

// What a stream is made from: a file or a link, and for a web video its sound from a second link.
struct Source {
    QString video; // a path or an http(s) link
    QString audio; // a second link for the sound, or ""
    QByteArray referrer, userAgent; // what some hosts want with each request (line breaks already stripped)
    bool live = false; // live TV: no seeking, sent to the TV as live
};

// FFmpeg's options for opening a link: its host's headers, a reconnect after a drop, a timeout, and a new connection
// for each HLS segment. With connections kept for the next segment, FFmpeg 9.1's HLS reader can reach a check
// (hls.c, "Assertion v->input failed") that aborts the whole app, which it did once while casting; without them that
// check is never reached. A file gets none.
inline QList<std::pair<QByteArray, QByteArray>> openOptions(const QString &path, const Source &source)
{
    if (!path.startsWith(QLatin1String("http://")) && !path.startsWith(QLatin1String("https://")))
        return {};
    using Option = std::pair<QByteArray, QByteArray>;
    QList<Option> options;
    if (!source.referrer.isEmpty())
        options.append(Option("referer", source.referrer));
    if (!source.userAgent.isEmpty())
        options.append(Option("user_agent", source.userAgent));
    options.append(Option("reconnect", "1")); // a dropped connection mid-film picks up again
    options.append(Option("reconnect_streamed", "1"));
    options.append(Option("rw_timeout", "15000000")); // 15 s without data: give up rather than hang
    options.append(Option("http_persistent", "0"));
    return options;
}

// Cast work on threads of its own (a stream being made, a probe) is counted, so the app can wait for it at quit instead
// of leaving it running while its statics are torn down (audit THR-9). waitForWorkers gives up after ms.
void workerStarted();
void workerDone();
void waitForWorkers(int ms);

// What's in a file or link: its container and streams (a web video's: the picture's, with the sound's audio). nullopt
// if FFmpeg can't open it.
std::optional<CastFormats::Probe> probe(const Source &source);
inline std::optional<CastFormats::Probe> probe(const QString &path) { return probe(Source{path, {}, {}, {}, false}); }

// A subtitle stream as WebVTT, its times moved back by offset seconds (a stream that starts later in the film).
// stream -1: the first subtitle stream (an .srt or .ass file has just the one). Empty if there's none.
QByteArray webvtt(const QString &input, int stream, double offset = 0);

// The H.264 encoder converted video uses: the system's hardware one where there is one, else a software one.
QString videoEncoder();
// Software encoders only (Strict mode in the sandbox: no GPU there, handover design decision 8).
void setSoftwareOnly(bool on);

} // namespace CastPipeline

// A stream for a TV, made as it's read: the input from start seconds, as fragmented MP4, with each stream copied or
// converted as the plan says. A worker thread fills a small buffer and waits while it's full, so it runs only as fast
// as the TV takes it. Read it like a pipe (sequential); readyRead when there's more, atEnd once it's all read.
class CastStream : public QIODevice
{
    Q_OBJECT

public:
    CastStream(const CastPipeline::Source &source, const CastFormats::Plan &plan, double start, int maxHeight = 1080,
               QObject *parent = nullptr);
    ~CastStream() override;

    // The same stream made on this thread, handed to sink as it's made (the sandbox's box sends it on to the app; a
    // false from sink stops it). The error, "" when it finished.
    static QString convert(const CastPipeline::Source &source, const CastFormats::Plan &plan, double start, int maxHeight,
                           std::function<bool(const uint8_t *, int)> sink);

    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override;
    bool atEnd() const override;
    QString error() const;

protected:
    qint64 readData(char *data, qint64 max) override;
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    // What the worker thread and the stream share. The thread holds it too, so a stream that's gone (the TV stopped,
    // a seek) doesn't wait for the thread: it lets go, the thread finishes the read it's in and ends. (Cancelling that
    // read instead makes FFmpeg's HLS reader abort the whole app.)
    struct State {
        CastPipeline::Source source;
        CastFormats::Plan plan;
        double start = 0;
        int maxHeight = 1080;
        QMutex mutex;
        QWaitCondition space;
        QByteArray buffer;
        bool done = false; // the worker has finished (or failed)
        QString error;
        std::atomic<bool> stop{false};
        CastStream *owner = nullptr; // told there's more to read; null once the stream is gone (under mutex)
        std::function<bool(const uint8_t *, int)> sink; // convert(): where the stream goes instead of the buffer
        bool push(const uint8_t *data, int size); // waits while the buffer is full; false once stopped
        void notify();
    };
    static void run(const std::shared_ptr<State> &s);
    static void runInBox(const std::shared_ptr<State> &s); // the sandbox: a file converted in a box (MediaJobs)
    static int write(void *opaque, const uint8_t *data, int size);

    std::shared_ptr<State> m_state;
};
