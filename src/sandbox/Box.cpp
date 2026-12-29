#include "Box.h"
#include "AppHome.h"
#include "Wire.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>

#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>
#else
#include <csignal>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <libproc.h>
#endif

namespace Sandbox {

namespace {
const char *roleName(Policy::Role role)
{
    switch (role) {
    case Policy::Job: return "--job";
    case Policy::Player: return "--player";
    case Policy::Sidecar: return "--sidecar";
    }
    return "--job";
}

#ifdef _WIN32
constexpr wchar_t ContainerName[] = L"Cinevale.Box"; // one AppContainer profile for every box

// The container's SID, made once (CreateAppContainerProfile) and looked up after. The caller frees it with FreeSid.
PSID containerSid()
{
    PSID sid = nullptr;
    const HRESULT made = CreateAppContainerProfile(ContainerName, L"Cinevale media box", L"Decodes media with no access", nullptr, 0, &sid);
    if (SUCCEEDED(made))
        return sid;
    if (made == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) && SUCCEEDED(DeriveAppContainerSidFromAppContainerName(ContainerName, &sid)))
        return sid;
    return nullptr;
}

// The app's folder readable (and its programs runnable) by the container: it has no access to anything by default.
bool grantAppDir(PSID sid, const std::wstring &dir)
{
    PACL old = nullptr, updated = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &old, nullptr, &sd) != ERROR_SUCCESS)
        return false;
    EXPLICIT_ACCESSW ea{};
    ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea.Trustee.ptstrName = static_cast<LPWSTR>(sid);
    bool ok = SetEntriesInAclW(1, &ea, old, &updated) == ERROR_SUCCESS
              && SetNamedSecurityInfoW(const_cast<LPWSTR>(dir.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                       nullptr, updated, nullptr) == ERROR_SUCCESS;
    LocalFree(updated);
    LocalFree(sd);
    return ok;
}
#endif
} // namespace

namespace {
QString &helperOverride()
{
    static QString path; // set once by a test before any box starts
    return path;
}
} // namespace

void Box::useHelper(const QString &path) { helperOverride() = path; }

namespace {
QList<QByteArray> &extraArgs()
{
    static QList<QByteArray> args; // set by a test between boxes
    return args;
}
} // namespace

void Box::testArgs(const QStringList &args)
{
    extraArgs().clear();
    for (const QString &a : args)
        extraArgs().append(a.toUtf8());
}

QString Box::helperPath()
{
    if (!helperOverride().isEmpty())
        return helperOverride();
#ifdef _WIN32
    return QCoreApplication::applicationDirPath() + QStringLiteral("/cinevale-media.exe");
#else
    return QCoreApplication::applicationDirPath() + QStringLiteral("/cinevale-media");
#endif
}

bool Box::unsandboxedAllowed()
{
    return QSettings(AppHome::configFile(), QSettings::IniFormat).value(QStringLiteral("sandbox/allowUnsandboxed")).toBool();
}

Box::~Box() { kill(); }

bool Box::start(Policy::Role role, bool strict, QString *error)
{
    const QString helper = helperPath();
    if (!QFileInfo(helper).isExecutable()) {
        *error = QCoreApplication::translate("Sandbox", "The sandboxed player (cinevale-media) is missing from this build.");
        return false;
    }
    Pair pair;
    if (!makePair(&pair)) {
        *error = QCoreApplication::translate("Sandbox", "The sandboxed player couldn't be started (no link to it).");
        return false;
    }
    const QByteArray path = QFile::encodeName(helper);
    const QByteArray appDir = QFile::encodeName(QCoreApplication::applicationDirPath());
#ifdef _WIN32
    PSID sid = containerSid();
    const std::wstring dir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).toStdWString();
    if (!sid || !grantAppDir(sid, dir)) {
        if (sid)
            FreeSid(sid);
        Channel::closeHandle(pair.ours), Channel::closeHandle(pair.oursOut), Channel::closeHandle(pair.theirs), Channel::closeHandle(pair.theirsOut);
        *error = QCoreApplication::translate("Sandbox", "Windows couldn't make the sandbox (AppContainer) for the player.");
        return false;
    }
    SECURITY_CAPABILITIES caps{};
    caps.AppContainerSid = sid; // and no capabilities: no network, no libraries, no user files
    HANDLE inherit[2] = {reinterpret_cast<HANDLE>(pair.theirs), reinterpret_cast<HANDLE>(pair.theirsOut)};
    DWORD childPolicy = PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
    std::vector<char> attrs(size);
    auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());
    bool ok = InitializeProcThreadAttributeList(list, 3, 0, &size)
              && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof(caps), nullptr, nullptr)
              && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr)
              && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY, &childPolicy, sizeof(childPolicy), nullptr, nullptr);
    std::wstring cmd = L"\"" + QDir::toNativeSeparators(helper).toStdWString() + L"\" " + QString::fromLatin1(roleName(role)).toStdWString()
                       + (strict ? L" --strict" : L"") + L" --in " + std::to_wstring(uintptr_t(pair.theirs)) + L" --out "
                       + std::to_wstring(uintptr_t(pair.theirsOut));
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    wchar_t emptyEnv[2] = {0, 0}; // nothing from our environment
    ok = ok && CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                              EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                              emptyEnv, nullptr, &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(list);
    FreeSid(sid);
    Channel::closeHandle(pair.theirs);
    Channel::closeHandle(pair.theirsOut);
    if (!ok) {
        Channel::closeHandle(pair.ours), Channel::closeHandle(pair.oursOut);
        *error = QCoreApplication::translate("Sandbox", "Windows couldn't start the sandboxed player (error %1).").arg(GetLastError());
        return false;
    }
    // One process, 4 GB, gone when we are (the job's handle closes with the app).
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS
                                            | JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = SIZE_T(MemoryCap);
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))
        || !AssignProcessToJobObject(job, pi.hProcess)) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
        if (job)
            CloseHandle(job);
        Channel::closeHandle(pair.ours), Channel::closeHandle(pair.oursOut);
        *error = QCoreApplication::translate("Sandbox", "Windows couldn't limit the sandboxed player.");
        return false;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    m_pid = intptr_t(pi.hProcess);
    m_job = intptr_t(job);
    m_channel = std::make_unique<Channel>(pair.ours, pair.oursOut, intptr_t(pi.hProcess));
#else
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attr);
    posix_spawn_file_actions_adddup2(&actions, int(pair.theirs), 3); // its end of the link, as fd 3; dup2 clears CLOEXEC
#ifdef __APPLE__
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT); // nothing else of ours goes with it
#endif
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setsigdefault(&attr, &all);
#ifdef __APPLE__
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
#else
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
#endif
    QByteArray strictArg = strict ? QByteArrayLiteral("--strict") : QByteArray();
    std::vector<char *> argv{const_cast<char *>(path.constData()), const_cast<char *>(roleName(role)),
                             const_cast<char *>("--app"), const_cast<char *>(appDir.constData())};
    if (strict)
        argv.push_back(strictArg.data());
    for (QByteArray &a : extraArgs())
        argv.push_back(a.data());
    argv.push_back(nullptr);
    char *envp[] = {nullptr}; // nothing from our environment
    pid_t pid = -1;
    const int r = posix_spawn(&pid, path.constData(), &actions, &attr, argv.data(), envp);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    Channel::closeHandle(pair.theirs);
    if (r != 0) {
        Channel::closeHandle(pair.ours);
        *error = QCoreApplication::translate("Sandbox", "The sandboxed player couldn't be started (%1).").arg(QString::fromLocal8Bit(strerror(r)));
        return false;
    }
    m_pid = pid;
    m_channel = std::make_unique<Channel>(pair.ours);
#endif

    // Its Hello: what the lockdown achieved. Anything else first is a box not to trust.
    std::string frame;
    if (m_channel->receive(&frame, nullptr, 10000) != Channel::Ok) {
        kill();
        *error = QCoreApplication::translate("Sandbox", "The sandboxed player didn't start in time.");
        return false;
    }
    Wire::Reader in(frame);
    const uint32_t version = in.u32();
    const bool sandboxed = in.u8() == 1;
    const std::string what = in.str();
    if (in.type() != Wire::Hello || !in.done() || version != Wire::Version) {
        kill();
        *error = QCoreApplication::translate("Sandbox", "The sandboxed player answered wrongly, so it was stopped.");
        return false;
    }
    m_sandboxed = sandboxed;
    m_lockdown = QString::fromUtf8(what.data(), qsizetype(what.size())).left(300);
    m_lastBeat = m_movedAt = nowMs();
    if (!sandboxed && !unsandboxedAllowed()) {
        kill();
        *error = QCoreApplication::translate("Sandbox", "Playback isn't sandboxed on this computer: %1. Nothing is opened until it is, "
                                                        "or until you allow it in Settings → Player.").arg(m_lockdown);
        return false;
    }
    return true;
}

long long Box::memory() const
{
    if (m_pid == -1)
        return -1;
#if defined(__APPLE__)
    rusage_info_v2 ri{};
    if (proc_pid_rusage(int(m_pid), RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t *>(&ri)) != 0)
        return -1;
    return (long long)ri.ri_phys_footprint;
#elif defined(__linux__)
    FILE *f = std::fopen(QStringLiteral("/proc/%1/statm").arg(m_pid).toLatin1().constData(), "r");
    if (!f)
        return -1;
    long long pages = 0, resident = 0;
    const int n = std::fscanf(f, "%lld %lld", &pages, &resident);
    std::fclose(f);
    return n == 2 ? resident * sysconf(_SC_PAGESIZE) : -1;
#else
    return -1; // Windows: the job object enforces the cap itself
#endif
}

bool Box::alive(QString *error)
{
    if (m_pid == -1)
        return false;
    if (const long long used = memory(); used > MemoryCap) {
        kill();
        *error = QCoreApplication::translate("Sandbox", "This file made the player use more than 4 GB of memory, so it was closed safely.");
        return false;
    }
    if (nowMs() - m_lastBeat > HeartbeatMs) {
        kill();
        *error = QCoreApplication::translate("Sandbox", "This file stopped the player answering, so it was closed safely.");
        return false;
    }
    return true;
}

bool Box::next(std::string *frame, QString *error)
{
    const auto broken = [this, error](const char *why) {
        kill();
        *error = QCoreApplication::translate("Sandbox", why);
        return false;
    };
    for (;;) {
        if (!m_channel)
            return broken("The sandboxed player isn't running.");
        const Channel::Result r = m_channel->receive(frame, nullptr, 500);
        if (r == Channel::Timeout) {
            if (!alive(error))
                return false;
            if (nowMs() - m_movedAt > StuckMs)
                return broken("This file stopped the player making progress, so it was closed safely.");
            continue;
        }
        if (r != Channel::Ok)
            return broken("This file stopped the player and was closed safely.");
        Wire::Reader in(*frame);
        if (in.type() == Wire::Heartbeat) {
            const uint64_t done = in.u64();
            if (!in.done())
                return broken("The sandboxed player answered wrongly, so it was stopped.");
            beat();
            if (done != m_work) {
                m_work = done;
                m_movedAt = nowMs();
            }
            continue;
        }
        if (in.type() == Wire::Fail) {
            const std::string why = in.str();
            kill();
            *error = QCoreApplication::translate("Sandbox", "The sandboxed player refused the job: %1")
                         .arg(QString::fromUtf8(why.data(), qsizetype(why.size())).left(200));
            return false;
        }
        beat();
        m_movedAt = nowMs(); // an answer is progress
        return true;
    }
}

void Box::kill()
{
    if (m_channel)
        m_channel->close();
    if (m_pid == -1)
        return;
#ifdef _WIN32
    TerminateProcess(reinterpret_cast<HANDLE>(m_pid), 1);
    WaitForSingleObject(reinterpret_cast<HANDLE>(m_pid), 5000);
    CloseHandle(reinterpret_cast<HANDLE>(m_pid));
    if (m_job)
        CloseHandle(reinterpret_cast<HANDLE>(m_job));
    m_job = 0;
#else
    ::kill(pid_t(m_pid), SIGKILL);
    while (waitpid(pid_t(m_pid), nullptr, 0) < 0 && errno == EINTR) {}
#endif
    m_pid = -1;
}

} // namespace Sandbox
