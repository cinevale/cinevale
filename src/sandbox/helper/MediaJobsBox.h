#pragma once

#include "Channel.h"
#include "Lockdown.h"
#include "Wire.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// The jobs a box does (build feature "sandbox"), on the box's side: what's in a file (probe), its subtitles as WebVTT,
// a recording cut to its first keyframe, a stream converted for a TV. Each works only on the handles the app passed
// (HandleAvio), after the lockdown. The app's side, and the format of each reply: src/sandbox/MediaJobs.cpp.
namespace MediaJobsBox {

using Send = std::function<bool(const Wire::Writer &)>;
using Receive = std::function<bool(std::string *, int)>;

// Tests only (--lie): answers as a broken-into box might, so the app's checks of what it says can be tested.
inline bool lieForTests = false;

// Before the lockdown: what must be loaded or listed while files can still be opened.
void prepare(const Sandbox::Policy &policy);

// One request (already read up to its type) and its handles; replies through send. Closes the handles.
void run(Wire::Reader &request, std::vector<Sandbox::Handle> &handles, bool strict, const Send &send, const Receive &receive,
         std::atomic<uint64_t> &work);

} // namespace MediaJobsBox
