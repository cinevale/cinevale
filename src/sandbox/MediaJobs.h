#pragma once

#ifdef CINEVALE_CAST
#include "CastFormats.h"
#endif

#include <QByteArray>
#include <QString>
#include <functional>
#include <optional>

// The decoding nobody watches, done in a sandboxed box (build feature "sandbox", stage 1 of handover/sandbox-design.md):
// the app opens the file itself, read-only, hands the box only that handle, and reads the answer as untrusted (every
// field checked, counts and sizes capped). Blocking: called from worker threads, as the in-app versions were. Each call
// starts its own box, which exits when the job is done; a box that crashes, stops answering, goes over 4 GB or stops
// making progress is killed, and the call returns its error.
namespace MediaJobs {

#ifdef CINEVALE_CAST
// CastPipeline::probe for a file on this computer.
std::optional<CastFormats::Probe> probe(const QString &file, QString *error);
// CastPipeline::webvtt for a file on this computer; empty when it has no text subtitles (or on an error).
QByteArray webvtt(const QString &file, int stream, double offset, QString *error);
// CastStream's conversion for a file on this computer, made in the box: push gets each piece as it comes (false to
// stop; it may wait while the TV's buffer is full, which paces the box). The error, "" when it finished or was stopped.
QString convert(const QString &file, const CastFormats::Plan &plan, double start, int maxHeight,
                const std::function<bool(const char *, qsizetype)> &push);
#endif

// RecordingTrim::toFirstKeyframe for a recording: the cut copy is written beside it by the box and put in its place
// only once complete. The length, 0 on a failure (the recording stays as it was, *error says why), or
// RecordingTrim::NoPicture.
double trim(const QString &file, double from, double to, double endsAt, QString *error);

// Strict mode (Settings → Player): no GPU in any box. Read from config.ini at each job.
bool strict();

} // namespace MediaJobs
