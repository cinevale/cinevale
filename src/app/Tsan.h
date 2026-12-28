#pragma once

// ThreadSanitizer can't see the locks inside Qt (Homebrew's Qt isn't built with TSan), so a task handed to a
// QThreadPool looks unordered with the code that made it: what the task captured is "written" on one thread and "read"
// on another with nothing between. These tell TSan about the hand-off the pool's queue already makes; outside TSan
// builds they're nothing. Use the pool as the token:
//
//   Tsan::handOff(&m_writes);
//   m_writes.start([data = std::move(bytes)] { Tsan::received(&m_writes); ... });
//
// Only for a real hand-off through a queue; never to quiet a report about data two threads share (AGENTS.md 10).

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define CINEVALE_TSAN 1
#endif
#endif
#if !defined(CINEVALE_TSAN) && defined(__SANITIZE_THREAD__)
#define CINEVALE_TSAN 1
#endif

#ifdef CINEVALE_TSAN
extern "C" void __tsan_acquire(void *addr);
extern "C" void __tsan_release(void *addr);
#endif

namespace Tsan {

// Before handing work over: everything this thread did so far happens before the receiver's received().
inline void handOff([[maybe_unused]] const void *token)
{
#ifdef CINEVALE_TSAN
    __tsan_release(const_cast<void *>(token));
#endif
}

// First thing in the task.
inline void received([[maybe_unused]] const void *token)
{
#ifdef CINEVALE_TSAN
    __tsan_acquire(const_cast<void *>(token));
#endif
}

} // namespace Tsan
