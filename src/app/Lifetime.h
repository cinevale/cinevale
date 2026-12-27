#pragma once

// Owner checks for objects other threads call back into (AGENTS.md section 6). In debug builds (make test, the
// sanitizer builds) a use after the owner is gone stops the app at once, naming the class, instead of corrupting
// memory; release builds compile all of it away.
//
//   class TmdbClient : public QObject {
//       Lifetime::Tracked m_tracked{this}; // first member: counts as alive until every other member is gone
//       ...
//   m_pool.start([this] { Lifetime::check(this, "TmdbClient"); ... });   // tests/lifetime_lint.py requires it
//   QMetaObject::invokeMethod(qApp, [self] { if (Lifetime::alive(self)) self->done(); });

#include <QMutex>
#include <QPointer>
#include <QSet>
#include <QThread>
#include <QtGlobal>

namespace Lifetime {

#ifndef QT_NO_DEBUG
namespace detail {
// Never destroyed: an owner that outlives main's statics must still find them.
inline QMutex &lock()
{
    static auto *m = new QMutex;
    return *m;
}
inline QSet<const void *> &live()
{
    static auto *s = new QSet<const void *>;
    return *s;
}
} // namespace detail
#endif

// Registers its owner as alive for as long as it exists. Declare it first so it goes last.
class Tracked
{
public:
    explicit Tracked([[maybe_unused]] const void *owner)
#ifndef QT_NO_DEBUG
        : m_owner(owner)
    {
        QMutexLocker guard(&detail::lock());
        detail::live().insert(m_owner);
    }
    ~Tracked()
    {
        QMutexLocker guard(&detail::lock());
        detail::live().remove(m_owner);
    }
#else
    {
    }
#endif
    Q_DISABLE_COPY_MOVE(Tracked)

private:
#ifndef QT_NO_DEBUG
    const void *m_owner;
#endif
};

// Whether owner (a Tracked object's) is still alive; it only compares the address, never touches the object.
inline bool isAlive([[maybe_unused]] const void *owner)
{
#ifndef QT_NO_DEBUG
    QMutexLocker guard(&detail::lock());
    return detail::live().contains(owner);
#else
    return true;
#endif
}

// For a task about to use owner from another thread: stops the app if the owner is already gone.
inline void check([[maybe_unused]] const void *owner, [[maybe_unused]] const char *what)
{
#ifndef QT_NO_DEBUG
    if (!isAlive(owner))
        qFatal("lifetime: a task used %s after it was destroyed (AGENTS.md section 6)", what);
#endif
}

// A QPointer is only read on its object's thread: posted-back work checks the owner this way.
template <typename T>
bool alive(const QPointer<T> &p)
{
    Q_ASSERT_X(!p || p->thread() == QThread::currentThread(), "Lifetime::alive", "a QPointer read off its object's thread");
    return !p.isNull();
}

} // namespace Lifetime
