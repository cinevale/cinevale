#pragma once

#include "Channel.h"
#include "Lockdown.h"

#include <QString>
#include <QStringList>
#include <memory>
#include <string>

// One sandboxed helper process, from the app's side (build feature "sandbox"): cinevale-media started with a role, its
// end of a Channel and nothing else (no other handles, an empty environment). Blocking: used from worker threads only,
// never the GUI thread. The box dies with the Box (killed and reaped in the destructor), with the app (its link closes,
// and it exits), and when it's over its limits: 4 GB of memory, or 10 s without a heartbeat (call alive() while
// waiting). Everything it sends is untrusted (Wire::Reader checks it; MediaJobs.cpp reads it).
namespace Sandbox {

class Box
{
public:
    static constexpr long long MemoryCap = 4LL << 30; // bytes
    static constexpr int HeartbeatMs = 10000; // without a heartbeat for this long, it's stuck: killed

    Box() = default;
    ~Box(); // kills it if it's still running, and reaps it
    Box(const Box &) = delete;
    Box &operator=(const Box &) = delete;

    // Starts the box and waits for its Hello (up to 10 s). false with *error (said to the user) when it can't start,
    // doesn't answer, or isn't sandboxed and the user hasn't allowed that.
    bool start(Policy::Role role, bool strict, QString *error);
    bool sandboxed() const { return m_sandboxed; }
    QString lockdown() const { return m_lockdown; } // what the box said is in force (for Settings)
    Channel &channel() { return *m_channel; }

    // Between receives while waiting on a box: false (and the box killed) if it's over its memory cap or its last
    // heartbeat is older than HeartbeatMs. A Heartbeat frame received counts as one: call beat() for it.
    bool alive(QString *error);
    void beat() { m_lastBeat = nowMs(); }
    void kill();

    // The box's next answer that isn't a heartbeat. False (the box killed, *error said to the user) if it crashed,
    // sent something malformed or a Fail, went over its limits, or stopped making progress (its work counter didn't
    // move for StuckMs while we waited). progress(): something outside the box moved on (the TV took what it sent).
    static constexpr int StuckMs = 30000;
    bool next(std::string *frame, QString *error);
    void progress() { m_movedAt = nowMs(); }

    static QString helperPath(); // cinevale-media next to the app (or the one useHelper set)
    static void useHelper(const QString &path); // tests: a helper elsewhere
    // Tests: arguments for the next boxes ("--no-lockdown", "--lie"); the helper obeys them only in test builds.
    static void testArgs(const QStringList &args);
    // The user allowed playback without the sandbox (Settings → Sandbox). Read from config.ini at each start.
    static bool unsandboxedAllowed();

private:
    long long memory() const; // its memory use in bytes, -1 if unknown

    std::unique_ptr<Channel> m_channel;
    intptr_t m_pid = -1; // a pid (Unix) or a process HANDLE (Windows)
#ifdef _WIN32
    intptr_t m_job = 0;
#endif
    bool m_sandboxed = false;
    QString m_lockdown;
    long long m_lastBeat = 0;
    long long m_movedAt = 0; // when its work counter last moved
    uint64_t m_work = 0;
};

} // namespace Sandbox
