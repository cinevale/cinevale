#pragma once

#include <string>
#include <vector>

// The box locking itself down (build feature "sandbox"), called once it has finished starting (libraries loaded,
// devices opened) and before it reads one byte of anything untrusted. After it, the box can't open files beyond what
// the policy lists (it works on handles the app passed), can't reach the network, can't start or trace processes.
// macOS: a deny-by-default sandbox profile (sandbox_init). Linux: Landlock (files) + seccomp (system calls) +
// no-new-privileges. Windows: the AppContainer the app started it in (Box.cpp) + process mitigations set here.
// verify() then tries what must now fail; only if all of it fails does the box tell the app it's sandboxed.
namespace Sandbox {

struct Policy
{
    enum Role { Job, Player, Sidecar } role = Job;
    bool gpu = false; // the GPU device and its services (hardware decoding and encoding); off in Strict mode
    bool network = false; // sidecars only
    std::string appDir; // the app's own files: read and execute
    std::vector<std::string> readDirs; // more read-only folders (fonts, a sidecar's package)
    std::vector<std::string> writeDirs; // read-write folders (a sidecar's cache)
};

struct Outcome
{
    bool sandboxed = false;
    std::string what; // what's in force, or why it isn't: shown in Settings
};

Outcome lockdown(const Policy &policy);

// What must fail inside a locked box: reading a file outside the policy, a network connection (unless allowed),
// starting a process. "" when all of that failed; else what got through.
std::string verify(const Policy &policy);

} // namespace Sandbox
