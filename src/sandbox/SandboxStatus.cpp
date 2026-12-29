#include "SandboxStatus.h"
#include "AppHome.h"
#include "Box.h"

#include <QCoreApplication>
#include <QPointer>
#include <QSettings>

SandboxStatus::SandboxStatus(QObject *parent) : QObject(parent)
{
    m_pool.setMaxThreadCount(1);
}

SandboxStatus::~SandboxStatus()
{
    m_pool.waitForDone(); // a check's box is killed by its Box when the task ends; at most its 10 s start
}

bool SandboxStatus::strict() const
{
    return QSettings(AppHome::configFile(), QSettings::IniFormat).value(QStringLiteral("sandbox/strict")).toBool();
}

bool SandboxStatus::allowUnsandboxed() const { return Sandbox::Box::unsandboxedAllowed(); }

bool SandboxStatus::windows() const
{
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

void SandboxStatus::save(const QString &key, bool on)
{
    QSettings settings(AppHome::configFile(), QSettings::IniFormat);
    settings.setValue(key, on);
    settings.sync();
    m_error = settings.status() == QSettings::NoError ? QString() : tr("The setting couldn't be saved: config.ini can't be written.");
    emit settingsChanged();
}

void SandboxStatus::setStrict(bool on)
{
    if (on == strict())
        return;
    save(QStringLiteral("sandbox/strict"), on);
    check(); // what holds changes with it (the GPU is in the box or not)
}

void SandboxStatus::setAllowUnsandboxed(bool on)
{
    if (on == allowUnsandboxed())
        return;
    save(QStringLiteral("sandbox/allowUnsandboxed"), on);
}

void SandboxStatus::check()
{
    const int generation = ++m_generation;
    m_checking = true;
    emit statusChanged();
    const bool strictMode = strict();
    m_pool.start([this, generation, strictMode] {
        Lifetime::check(this, "SandboxStatus");
        Sandbox::Box box;
        QString error;
        // Started as a job box would be, but only for its Hello: start() refuses an unsandboxed one unless allowed,
        // and says why, which is what we show either way.
        const bool started = box.start(Sandbox::Policy::Job, strictMode, &error);
        const bool sandboxed = started && box.sandboxed();
        const QString what = started ? box.lockdown() : error;
        QPointer<SandboxStatus> self(this);
        QMetaObject::invokeMethod(qApp, [self, generation, sandboxed, what] {
            if (!Lifetime::alive(self) || generation != self->m_generation)
                return;
            self->m_checking = false;
            self->m_sandboxed = sandboxed;
            self->m_status = what;
            emit self->statusChanged();
        });
    });
}
