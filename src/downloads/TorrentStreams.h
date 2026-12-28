#pragma once

#include "TorrentStream.h"

#include <QString>
#include <memory>

struct mpv_handle;

// How mpv reads a torrent's file while it downloads (build feature "downloads"): the client hands out a
// cinevale-torrent://<token> address for each TorrentStream, and a player that installed the protocol opens it like a
// file. Reads wait for the pieces they need (TorrentStream::wait); mpv's cache then reports buffering, which holds the
// room. The token is random and lives only in this process: nothing outside it can name a stream.
namespace TorrentStreams {

inline constexpr char Scheme[] = "cinevale-torrent";

// The address of a stream, registered for as long as anyone holds the stream (the registry keeps only a weak pointer).
QString urlFor(const std::shared_ptr<TorrentStream> &stream);
// The stream an address names, or null when it's unknown, gone or closed.
std::shared_ptr<TorrentStream> find(const QString &url);
// Let this mpv open those addresses. Once per handle, before any load.
void install(mpv_handle *mpv);

} // namespace TorrentStreams
