#pragma once

#include <QString>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <vector>

// One file of a torrent watched while it downloads (build feature "downloads"). The torrent client marks the pieces
// that are on disk (GUI thread, TorrentEngine); mpv's reading thread waits here for the bytes it needs
// (TorrentStreams.cpp), which is what holds the player, and so the room, at the download's edge. Shared through
// std::shared_ptr by the client and each open reader: close() (the torrent removed, the client gone) wakes every reader
// with an error, so no reader waits on a download that will never come. Unit-tested in tests/downloads_test.cpp.
class TorrentStream
{
public:
    // offset: where the file starts in the torrent's data; size: its length (> 0); pieceLength: the torrent's (> 0).
    TorrentStream(const QString &path, const QString &name, qint64 offset, qint64 size, qint64 pieceLength)
        : m_path(path), m_name(name), m_offset(offset), m_size(size), m_pieceLength(pieceLength),
          m_first(int(offset / pieceLength)), m_have(size_t(int((offset + size - 1) / pieceLength) - m_first + 1), false)
    {
    }

    QString path() const { return m_path; } // where the client writes it
    QString name() const { return m_name; }
    qint64 size() const { return m_size; }
    int firstPiece() const { return m_first; }
    int lastPiece() const { return m_first + int(m_have.size()) - 1; }
    int pieceOf(qint64 pos) const { return int((m_offset + std::clamp<qint64>(pos, 0, m_size - 1)) / m_pieceLength); }
    qint64 pieceLength() const { return m_pieceLength; }
    bool has(int piece) const
    {
        std::lock_guard lock(m_lock);
        return piece >= m_first && piece <= lastPiece() && m_have[size_t(piece - m_first)];
    }

    // A piece of the torrent is on disk; pieces outside this file are ignored. Pieces are only ever added.
    void setHave(int piece)
    {
        {
            std::lock_guard lock(m_lock);
            if (piece >= m_first && piece <= lastPiece())
                m_have[size_t(piece - m_first)] = true;
        }
        m_changed.notify_all();
    }
    // The same for many: has(piece) for each of this file's pieces.
    template <typename Has>
    void setHaveWhere(Has has)
    {
        {
            std::lock_guard lock(m_lock);
            for (int p = m_first; p <= lastPiece(); ++p)
                if (has(p))
                    m_have[size_t(p - m_first)] = true;
        }
        m_changed.notify_all();
    }
    void setAll() { setHaveWhere([](int) { return true; }); }

    // Bytes from pos that are on disk in one run, looking no further than max: 0 if pos's piece isn't there yet.
    qint64 available(qint64 pos, qint64 max) const
    {
        std::lock_guard lock(m_lock);
        return availableLocked(pos, max);
    }
    bool complete() const
    {
        std::lock_guard lock(m_lock);
        return std::all_of(m_have.begin(), m_have.end(), [](bool b) { return b; });
    }

    // mpv's thread: wait until the bytes at pos are on disk. How many can be read from pos now (at most max), 0 at the
    // end of the file, or -1 once the stream is closed or cancelled turns true (with wake() called after).
    qint64 wait(qint64 pos, qint64 max, const std::atomic<bool> &cancelled)
    {
        if (pos < 0 || max <= 0)
            return -1;
        if (pos >= m_size)
            return 0;
        m_wanted.store(pos);
        std::unique_lock lock(m_lock);
        qint64 n = 0;
        m_changed.wait(lock, [&] { return m_closed || cancelled.load() || (n = availableLocked(pos, max)) > 0; });
        return m_closed || cancelled.load() ? -1 : n;
    }
    // A reader was cancelled (its flag already set): let its wait see it. The lock orders it after the wait's check.
    void wake()
    {
        { std::lock_guard lock(m_lock); }
        m_changed.notify_all();
    }
    void close()
    {
        {
            std::lock_guard lock(m_lock);
            m_closed = true;
        }
        m_changed.notify_all();
    }
    bool closed() const
    {
        std::lock_guard lock(m_lock);
        return m_closed;
    }

    // Where a reader last asked for bytes (in the file): the client fetches the pieces from there first.
    qint64 wanted() const { return m_wanted.load(); }
    std::atomic<int> readers{0}; // open in a player now (TorrentStreams.cpp counts them)

private:
    qint64 availableLocked(qint64 pos, qint64 max) const
    {
        if (pos < 0 || pos >= m_size)
            return 0;
        const qint64 want = std::min(m_size, pos + max);
        qint64 end = pos;
        for (int p = pieceOf(pos); p <= lastPiece() && end < want && m_have[size_t(p - m_first)]; ++p)
            end = std::min(m_size, qint64(p + 1) * m_pieceLength - m_offset);
        return std::min(end, want) - pos;
    }

    const QString m_path, m_name;
    const qint64 m_offset, m_size, m_pieceLength;
    const int m_first;
    mutable std::mutex m_lock;
    std::condition_variable m_changed;
    std::vector<bool> m_have; // this file's pieces, from m_first
    bool m_closed = false;
    std::atomic<qint64> m_wanted{0};
};
