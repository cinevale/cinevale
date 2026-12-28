#include "Lockdown.h"

#include <cerrno>
#include <cstring>
#include <string>

#if defined(__APPLE__)
#include <netinet/in.h>
#include <sandbox.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#elif defined(__linux__)
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/landlock.h>
#include <netinet/in.h>
#include <sched.h>
#include <seccomp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#include <winsock2.h>
#endif

namespace Sandbox {

namespace {

#if defined(__APPLE__) || defined(__linux__)
// A connection to a port nothing listens on: a sandbox refuses it (EPERM/EACCES), the system refuses it
// (ECONNREFUSED) only when nothing stopped it.
bool networkBlocked()
{
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return errno == EPERM || errno == EACCES; // not even a socket
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(9);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int r = connect(s, reinterpret_cast<sockaddr *>(&a), sizeof(a));
    const int e = errno;
    close(s);
    return r < 0 && (e == EPERM || e == EACCES);
}

bool forkBlocked()
{
    const pid_t p = fork();
    if (p == 0)
        _exit(0); // got through: gone at once, and reported below
    if (p > 0) {
        waitpid(p, nullptr, 0);
        return false;
    }
    return true;
}
#endif

#if defined(__APPLE__)
std::string quoted(const std::string &path)
{
    std::string q = "\"";
    for (char c : path) {
        if (c == '"' || c == '\\')
            q.push_back('\\');
        q.push_back(c);
    }
    return q + "\"";
}

// Deny by default. Allowed: the system's own libraries and frameworks (already mapped; resources read lazily), the
// app's folder, the folders the policy lists, and with gpu the IOKit clients and services hardware video needs.
std::string profileFor(const Policy &p)
{
    std::string s = "(version 1)\n(deny default)\n"
                    "(allow signal (target self))\n(allow process-info* (target self))\n(allow sysctl-read)\n"
                    "(allow file-read* (subpath \"/System/Library\") (subpath \"/usr/lib\") (subpath \"/usr/share/icu\")"
                    " (subpath \"/Library/Apple/System/Library\") (literal \"/dev/urandom\") (literal \"/dev/random\"))\n"
                    "(allow file-read* file-write-data (literal \"/dev/null\"))\n"
                    "(allow file-read-metadata (literal \"/\") (literal \"/private\") (literal \"/System\") (literal \"/usr\"))\n";
    if (!p.appDir.empty())
        s += "(allow file-read* file-map-executable (subpath " + quoted(p.appDir) + "))\n";
    for (const std::string &d : p.readDirs)
        s += "(allow file-read* (subpath " + quoted(d) + "))\n";
    for (const std::string &d : p.writeDirs)
        s += "(allow file-read* file-write* (subpath " + quoted(d) + "))\n";
    if (p.gpu) // VideoToolbox and the GPU: the device user clients and the services they talk to
        s += "(allow iokit-open (iokit-user-client-class \"IOSurfaceRootUserClient\" \"AGXDeviceUserClient\""
             " \"AGXSharedUserClient\" \"AppleAVDUserClient\" \"AppleAVE2UserClient\" \"AppleJPEGDriverUserClient\""
             " \"IOAccelDevice2\" \"IOAccelSharedUserClient2\" \"IOAccelContext2\"))\n"
             "(allow iokit-get-properties)\n"
             "(allow mach-lookup (global-name \"com.apple.MTLCompilerService\" \"com.apple.coremedia.videoencoder\""
             " \"com.apple.coremedia.videodecoder\" \"com.apple.videotoolbox.decoderservice\" \"com.apple.cvmsServ\"))\n";
    if (p.network)
        s += "(allow network-outbound)\n(allow network-inbound)\n(allow network-bind)\n(allow system-socket)\n"
             "(allow mach-lookup (global-name \"com.apple.dnssd.service\" \"com.apple.SystemConfiguration.configd\"))\n";
    return s;
}
#endif

#if defined(__linux__)
// Landlock through its system calls (glibc has no wrappers).
long llCreate(const landlock_ruleset_attr *attr, size_t size, uint32_t flags) { return syscall(SYS_landlock_create_ruleset, attr, size, flags); }
long llAdd(int fd, landlock_rule_type type, const void *attr) { return syscall(SYS_landlock_add_rule, fd, type, attr, 0); }
long llRestrict(int fd) { return syscall(SYS_landlock_restrict_self, fd, 0); }

uint64_t fsAccess(int abi)
{
    uint64_t a = LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_READ_FILE
               | LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE
               | LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG
               | LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK
               | LANDLOCK_ACCESS_FS_MAKE_SYM;
#ifdef LANDLOCK_ACCESS_FS_REFER
    if (abi >= 2)
        a |= LANDLOCK_ACCESS_FS_REFER;
#endif
#ifdef LANDLOCK_ACCESS_FS_TRUNCATE
    if (abi >= 3)
        a |= LANDLOCK_ACCESS_FS_TRUNCATE;
#endif
#ifdef LANDLOCK_ACCESS_FS_IOCTL_DEV
    if (abi >= 5)
        a |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
#endif
    return a;
}

bool allowPath(int ruleset, const std::string &path, uint64_t access)
{
    landlock_path_beneath_attr rule{};
    rule.allowed_access = access;
    rule.parent_fd = open(path.c_str(), O_PATH | O_CLOEXEC);
    if (rule.parent_fd < 0)
        return errno == ENOENT; // a folder that isn't there allows nothing, which is fine
    const bool ok = llAdd(ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule) == 0;
    close(rule.parent_fd);
    return ok;
}

// The files: nothing but what the policy lists. Already-open handles (the ones the app passed) keep working.
std::string landlock(const Policy &p, int *abiOut)
{
    const int abi = int(llCreate(nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION));
    *abiOut = abi;
    if (abi < 1)
        return "Landlock isn't available (it needs Linux 5.13 or newer, with Landlock turned on)";
    landlock_ruleset_attr attr{};
    attr.handled_access_fs = fsAccess(abi);
    const int fd = int(llCreate(&attr, sizeof(attr.handled_access_fs), 0));
    if (fd < 0)
        return std::string("Landlock refused a ruleset: ") + std::strerror(errno);
    const uint64_t read = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
    bool ok = true;
    if (!p.appDir.empty())
        ok &= allowPath(fd, p.appDir, read | LANDLOCK_ACCESS_FS_EXECUTE);
    for (const std::string &d : p.readDirs)
        ok &= allowPath(fd, d, read);
    for (const std::string &d : p.writeDirs)
        ok &= allowPath(fd, d, attr.handled_access_fs & ~LANDLOCK_ACCESS_FS_EXECUTE);
    ok &= allowPath(fd, "/dev/null", LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE);
    if (p.gpu)
        ok &= allowPath(fd, "/dev/dri", read | LANDLOCK_ACCESS_FS_WRITE_FILE);
    if (!ok || llRestrict(fd) != 0) {
        close(fd);
        return std::string("Landlock couldn't be applied: ") + std::strerror(errno);
    }
    close(fd);
    return {};
}

// The system calls nothing in a box needs, refused (EPERM, so the escape tests can tell): starting or tracing
// processes, kernel interfaces that widen what a process can reach, and the network (unless allowed; the link to the
// app already exists). io_uring is refused whole: its operations bypass seccomp.
std::string seccomp(const Policy &p)
{
    scmp_filter_ctx ctx = seccomp_init(SCMP_ACT_ALLOW);
    if (!ctx)
        return "seccomp isn't available";
    const auto deny = [ctx](int call) { return seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), call, 0) == 0 || call < 0; };
    bool ok = true;
    for (const char *name : {"execve", "execveat", "fork", "vfork", "ptrace", "process_vm_readv", "process_vm_writev",
                             "kcmp", "bpf", "perf_event_open", "keyctl", "add_key", "request_key", "mount", "umount2",
                             "pivot_root", "chroot", "unshare", "setns", "init_module", "finit_module", "delete_module",
                             "kexec_load", "kexec_file_load", "reboot", "swapon", "swapoff", "iopl", "ioperm",
                             "userfaultfd", "open_by_handle_at", "name_to_handle_at", "io_uring_setup",
                             "io_uring_enter", "io_uring_register", "fanotify_init", "acct", "quotactl",
                             "lookup_dcookie", "personality", "mount_setattr", "move_mount", "open_tree", "fsopen",
                             "fsconfig", "fsmount", "fspick"}) {
        const int call = seccomp_syscall_resolve_name(name);
        if (call != __NR_SCMP_ERROR)
            ok &= deny(call);
    }
    // A new process through clone (fork without the name), but threads (CLONE_THREAD) still start. clone3 can't be
    // looked into: refused with ENOSYS, so the C library falls back to clone.
    ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(clone), 1, SCMP_A0(SCMP_CMP_MASKED_EQ, CLONE_THREAD, 0)) == 0;
    if (const int c3 = seccomp_syscall_resolve_name("clone3"); c3 != __NR_SCMP_ERROR)
        ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(ENOSYS), c3, 0) == 0;
    // Signals only to itself: never to the app or any other process of the user's (kill(0) and process groups too).
    const auto self = scmp_datum_t(getpid());
    ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(kill), 1, SCMP_A0(SCMP_CMP_NE, self)) == 0;
    ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(tgkill), 1, SCMP_A0(SCMP_CMP_NE, self)) == 0;
    ok &= deny(SCMP_SYS(tkill));
    if (const int q = seccomp_syscall_resolve_name("rt_sigqueueinfo"); q != __NR_SCMP_ERROR)
        ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), q, 1, SCMP_A0(SCMP_CMP_NE, self)) == 0;
    if (const int q = seccomp_syscall_resolve_name("rt_tgsigqueueinfo"); q != __NR_SCMP_ERROR)
        ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), q, 1, SCMP_A0(SCMP_CMP_NE, self)) == 0;
    if (const int pfd = seccomp_syscall_resolve_name("pidfd_open"); pfd != __NR_SCMP_ERROR)
        ok &= deny(pfd);
    if (!p.network) {
        if (p.role == Policy::Job) { // no sockets at all
            ok &= deny(SCMP_SYS(socket));
            ok &= deny(SCMP_SYS(socketpair));
        } else { // local sockets only (the audio server)
            ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socket), 1, SCMP_A0(SCMP_CMP_NE, AF_UNIX)) == 0;
            ok &= seccomp_rule_add(ctx, SCMP_ACT_ERRNO(EPERM), SCMP_SYS(socketpair), 1, SCMP_A0(SCMP_CMP_NE, AF_UNIX)) == 0;
        }
    }
    const int loaded = ok ? seccomp_load(ctx) : -1;
    seccomp_release(ctx);
    return loaded == 0 ? std::string() : std::string("seccomp couldn't be applied");
}
#endif

} // namespace

Outcome lockdown(const Policy &policy)
{
    Outcome out;
#if defined(__APPLE__)
    const rlimit noCore{0, 0};
    setrlimit(RLIMIT_CORE, &noCore);
    char *error = nullptr;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations" // still what macOS offers unsigned programs (handover design)
    const int r = sandbox_init(profileFor(policy).c_str(), 0, &error);
#pragma clang diagnostic pop
    if (r != 0) {
        out.what = std::string("The macOS sandbox refused its profile: ") + (error ? error : "no reason given");
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        sandbox_free_error(error);
#pragma clang diagnostic pop
        return out;
    }
    out.what = policy.gpu ? "macOS sandbox: no network, no files but what Cinevale hands it"
                          : "macOS sandbox: no network, no files but what Cinevale hands it, no GPU";
#elif defined(__linux__)
    const rlimit noCore{0, 0};
    setrlimit(RLIMIT_CORE, &noCore);
    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); // nothing else running as the user can attach or read its memory
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        out.what = "no-new-privileges couldn't be set";
        return out;
    }
    int abi = 0;
    if (std::string why = landlock(policy, &abi); !why.empty()) {
        out.what = why;
        return out;
    }
    if (std::string why = seccomp(policy); !why.empty()) {
        out.what = why;
        return out;
    }
    out.what = "Landlock (ABI " + std::to_string(abi) + ") and seccomp: no network, no files but what Cinevale hands it"
               + (policy.gpu ? std::string() : std::string(", no GPU"));
#elif defined(_WIN32)
    // The AppContainer was set when the app started us; what a process can add to it from inside:
    PROCESS_MITIGATION_CHILD_PROCESS_POLICY child{};
    child.NoChildProcessCreation = 1;
    PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY handles{};
    handles.RaiseExceptionOnInvalidHandleReference = 1;
    handles.HandleExceptionsPermanentlyEnabled = 1;
    PROCESS_MITIGATION_IMAGE_LOAD_POLICY images{};
    images.NoRemoteImages = 1;
    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY extensions{};
    extensions.DisableExtensionPoints = 1;
    bool ok = SetProcessMitigationPolicy(ProcessChildProcessPolicy, &child, sizeof(child))
              && SetProcessMitigationPolicy(ProcessStrictHandleCheckPolicy, &handles, sizeof(handles))
              && SetProcessMitigationPolicy(ProcessImageLoadPolicy, &images, sizeof(images))
              && SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy, &extensions, sizeof(extensions));
    if (!policy.gpu) { // no JIT anywhere then (GPU drivers compile shaders at run time)
        PROCESS_MITIGATION_DYNAMIC_CODE_POLICY code{};
        code.ProhibitDynamicCode = 1;
        ok = ok && SetProcessMitigationPolicy(ProcessDynamicCodePolicy, &code, sizeof(code));
    }
    if (!ok) {
        out.what = "Windows refused a process mitigation (error " + std::to_string(GetLastError()) + ")";
        return out;
    }
    out.what = "AppContainer without capabilities: no network, no files but what Cinevale hands it";
#else
    out.what = "this system has no sandbox Cinevale can use";
    return out;
#endif
    if (const std::string leak = verify(policy); !leak.empty()) {
        out.what = "the sandbox didn't hold: " + leak;
        return out;
    }
    out.sandboxed = true;
    return out;
}

std::string verify(const Policy &policy)
{
#if defined(__APPLE__) || defined(__linux__)
    if (const int fd = open("/etc/hosts", O_RDONLY | O_CLOEXEC); fd >= 0) {
        close(fd);
        return "a system file could still be read";
    }
    if (DIR *d = opendir("/"); d) {
        closedir(d);
        return "the root folder could still be listed";
    }
    if (!policy.network && !networkBlocked())
        return "a network connection could still be made";
    if (!forkBlocked())
        return "a new process could still be started";
    return {};
#elif defined(_WIN32)
    HANDLE token = nullptr;
    DWORD isAc = 0, size = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return "its token couldn't be read";
    const bool ok = GetTokenInformation(token, TokenIsAppContainer, &isAc, sizeof(isAc), &size) && isAc;
    CloseHandle(token);
    if (!ok)
        return "it isn't running in an AppContainer";
    (void)policy;
    return {};
#else
    (void)policy;
    return "no sandbox";
#endif
}

} // namespace Sandbox
