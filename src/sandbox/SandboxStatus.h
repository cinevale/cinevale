#pragma once

#include "Lifetime.h"

#include <QObject>
#include <QThreadPool>
#include <QtQml/qqmlregistration.h>

// Settings → Sandbox (build feature "sandbox"): what the sandbox does on this computer, found by starting a real box
// (off the GUI thread), and its two switches, saved in config.ini's [sandbox]: strict (no GPU in any box: software
// decoding and encoding only) and allowUnsandboxed (the opt-out of decision 11: open media even when no sandbox holds).
class SandboxStatus : public QObject
{
    Q_OBJECT
    Lifetime::Tracked m_tracked{this}; // first member, so it goes last: tasks check it (Lifetime.h)
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString status READ status NOTIFY statusChanged) // what's in force, or why nothing is
    Q_PROPERTY(bool sandboxed READ sandboxed NOTIFY statusChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY statusChanged)
    Q_PROPERTY(bool strict READ strict WRITE setStrict NOTIFY settingsChanged)
    Q_PROPERTY(bool allowUnsandboxed READ allowUnsandboxed WRITE setAllowUnsandboxed NOTIFY settingsChanged)
    Q_PROPERTY(QString error READ error NOTIFY settingsChanged) // a setting that couldn't be saved, and why
    Q_PROPERTY(bool windows READ windows CONSTANT) // the Windows sandbox hasn't been checked on Windows yet

public:
    explicit SandboxStatus(QObject *parent = nullptr);
    ~SandboxStatus() override;

    QString status() const { return m_status; }
    bool sandboxed() const { return m_sandboxed; }
    bool checking() const { return m_checking; }
    bool strict() const;
    void setStrict(bool on);
    bool allowUnsandboxed() const;
    void setAllowUnsandboxed(bool on);
    QString error() const { return m_error; }
    bool windows() const;

    Q_INVOKABLE void check(); // starts a box to see what holds; statusChanged when it's known

signals:
    void statusChanged();
    void settingsChanged();

private:
    void save(const QString &key, bool on);

    QString m_status, m_error;
    bool m_sandboxed = false, m_checking = false;
    int m_generation = 0; // a check overtaken by another (the switches changed) is dropped
    QThreadPool m_pool; // the check's box runs here; waited for in the destructor
};
