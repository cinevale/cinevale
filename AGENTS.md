# Developing Cinevale

Rules for anyone, person or agent, changing this repository. Cinevale is a Qt 6 / QML video player built on libmpv,
with optional parts chosen at build time: P2P rooms (a Bare package in `p2p/`), web videos (`resolver/`), a TMDB
library with IPTV, Available and favourites, casting to TVs, a torrent client (Downloads), VOA (finding and filing
movies and series through the user's own Prowlarr or Jackett, with Usenet as its own feature), a tray icon,
extensions, and hooks. `docs/development.md` has the project layout; `docs/build.md` has the build.

These rules are mandatory. They come from real bugs found in this code: crashes from callbacks that outlived their
objects, a room takeover, imports that deleted or stranded files, a window frozen for seconds, servers open to the
whole network, and fixes that caused new bugs. Each rule below prevents one of those from happening again. When a rule
and a deadline disagree, the rule wins; when you can't follow one, say so, and say what wasn't checked.

**Priorities, in order:** correctness, security, memory safety, data integrity (never lose or touch the user's files),
concurrency safety, reliability, performance, maintainability. Never trade an earlier one for a later one.

---

## 1. Workflow

- Work on a branch named for the change, never on `main` directly. Before reusing an old branch name, check it isn't
  stale (`git log main..<branch>`); start fresh branches from the current `main`.
- `main` is protected: every change reaches it through a pull request, never by merging into `main` locally and
  pushing it (direct and force pushes to `main` are refused). When the work is done and checked, and when asked, push
  the branch and open a pull request; it's merged on GitHub (squash or rebase: `main`'s history stays linear), then the
  branch is deleted.
- Commit and push only when asked. Never force-push, rewrite published history, or delete a remote branch without
  asking first; when asked, use `--force-with-lease` against the exact commit you expect.
- Every command that creates or rewrites a commit runs with `TZ=UTC`: `commit`, `commit --amend`, `rebase`,
  `cherry-pick`, merges that make a commit. A rebase or amend rewrites the committer date even when the author date
  stays UTC, so after any of them check `git log -1 --format='%ad | %cd' --date=iso` shows `+0000` twice before
  pushing. Commit with the repository's configured no-reply identity: no personal email, no local time zone, no
  machine or OS details in commits or docs.
- Commit messages: a plain subject saying what changed for the user, then a body saying why, in full sentences.
  Separate unrelated work into separate commits. Commit only the files of the change, named explicitly: never
  `__pycache__/`, build output, secrets, local design references (`dist-css/`) or local notes.
- Never install software on someone's machine yourself (brew, apt, npm -g, pip...). Say what to run. `make build`
  installs only after asking the user (`scripts/setup.py`).
- Never touch the user's own data (`~/.cinevale`, their config and keys) or their running app unless asked. Test in a
  scratch `CINEVALE_HOME`. Don't read the user's keys to make a test work: make the test not need them (a pretend
  service, cached answers).

## 2. Before writing code

- Read the code you change and everything that calls it. Before changing a function, find all its callers.
- Work out, and write down in one line where the code can't say it, the invariants you rely on: who owns this object,
  which thread touches it, what keeps it alive, what state it may be in after a crash.
- Check the trust boundary (section 5): where does each input come from, and who could have made it?
- Check the scale (section 9): how big can this list, folder, library or answer get, and what does that cost?
- Check the way out: what happens if the app quits, the network drops or the user stops halfway through this?
- Reuse what's here before adding anything (helpers listed in section 4). No new dependency for a few lines.

## 3. Build features

Every optional part is a build feature, off unless asked for (`make build` builds just the player with none; `make
test` turns on all). A new optional part gets a feature from its first commit:

1. `src/app/Features.h`: a `BuildFeatures` constant and a property on the QML `Features` singleton.
2. `CMakeLists.txt`: a `CINEVALE_<NAME>` option, the name in `CINEVALE_FEATURES`, and its C++, QML and icons in its
   own `if(CINEVALE_<NAME>)` lists; `tests/feature_builds.py`: its types in `OWNER`.
3. `Makefile`: the name in `KNOWN_FEATURES`.
4. `scripts/choose_features.py`: its description (and `EXPERIMENTAL` if it is); `scripts/setup.py`: what it needs.
5. Its line in `README.md`'s feature list, its row in `docs/build.md`'s table, and its section in `docs/features.md`.

Code for a feature is left out of builds without it, not just hidden: shared C++ reaches it behind
`#ifdef CINEVALE_<NAME>`, and shared QML never names its types, only loads its files by name when `Features.*` says so
(a guarded one-line use of its singleton is fine). A feature's settings panel is its own QML file, loaded by name from
`SettingsPage.qml`. Keep Bare packages out of the app when no feature needs them.

## 4. Code

- Fix the root cause in the shared code, once, not in each caller and not in the hooks.
- Make the smallest change that does the whole job.
- Comments say why, in one line, where the code can't. Keep them true when the code changes: a change to ownership,
  threads or timing must re-check every comment that described the old behaviour.
- Each way of opening something in `MpvPlayer` starts with `stopResolving()`, which drops whatever the last open left
  pending, then clears the last error. Check that something can be opened before stopping what plays.
- Shared helpers to use instead of writing your own: `capped(reply, max)` (`src/app/ReplyCap.h`) for every network
  reply; `PublicHost::check` / `guardRedirects` for requests nobody clicked on; `QSaveFile` for every file written;
  `Lifetime::Tracked`/`check`/`alive` (`src/app/Lifetime.h`) for anything another thread calls back into;
  `VoaImport::same()` for comparing paths; `VoaImport::isLocal()` for "is this client on this computer";
  `Indexers::errorOf()` for errors that may carry a key.

## 5. Security

Assume every input that crosses a boundary may be malformed or hostile, however it arrived, and even if it parsed.

**Trust boundaries in this app:** room peers (`p2p/`), the network (TMDB, iptv-org, logos, streams, the video site),
the user's indexer managers and clients (Prowlarr, Jackett, qBittorrent, SABnzbd, NZBGet), devices on the local
network (Cast and DLNA TVs, mDNS and SSDP answers, anyone who can reach a listening port), extensions, and other users
on a shared computer.

- **Room peers** send IDs (a web video's ID, an iptv-org channel ID and stream index, TMDB IDs and file hashes), never
  URLs or file paths, and every ID is validated on both sides: in `p2p/index.js` and again in
  `src/room/P2PBridge.cpp`, for requests and for the host's state alike. Members open things from their own copies of
  the data.
- **Room protocol claims** (takeovers, elections, rosters, tickets) are checked against the current state, not just
  their signatures: a claim may carry valid signatures and still be stale, built on an old roster, or made by someone
  who can see the host. A change to who may become host gets a test that tries the attack (section 10).
- **Network answers** are untrusted: validate IDs before using them in paths, strip line breaks from anything that
  becomes a header, make names safe before they become file names, and cap every reply's size as it arrives with
  `capped()`, never only when reading (Qt holds the whole body until `finished`).
- **Redirects** are never followed blindly. Requests nobody clicked on go only to public hosts, and a redirect's
  target is resolved and checked like the first request (`PublicHost`). Requests that carry a secret or a body turn
  redirects off (`ManualRedirectPolicy`) and follow them by hand where they must, a few hops at most, never sending
  keys to a new host.
- **Listening sockets** (the cast file server, hooks, the single-instance socket): bind no wider than needed; check
  who connected before reading anything, and drop strangers at once; cap links per peer; close a link that doesn't
  speak in time. Local sockets live in the owner-only `AppHome`, not in a shared temp folder.
- **Devices and clients** don't get to redirect where things go: a TV keeps the address it was first heard from; a
  client's paths are used only if the client is on this computer (`VoaImport::isLocal`) and the path is a real
  download (not a whole disk or the home folder).
- **Secrets** (TMDB key, indexer and Usenet keys, qBittorrent password) live only in `config.ini` under `AppHome`,
  owner-only. Never log, print or show them: every error that might carry a URL goes through a scrubber
  (`Indexers::errorOf`). In tests and tools, print a key's length, never the key.
- **Everything Cinevale saves** lives under `AppHome` (`~/.cinevale`), owner-only, written with `QSaveFile` so a crash
  never leaves half a file. The one exception is the tray's Start at login item, where the system looks for it.
- SQL is always parameterised. No shell commands built from untrusted text: use explicit argument lists. TLS is
  verified, except where a protocol makes it impossible (Cast's self-signed certificates), and that is documented.
- **Hooks** (`src/app/DevHooks.h`) exist only in builds with that feature, listen only on a local socket with a token,
  and never change Settings.
- **Never delete or overwrite a file the app didn't create and record as its own.** A file already at a target name
  that isn't recorded as VOA's (or isn't a hardlink of this very download) is the user's: link it or fail, never
  replace it.

## 6. Memory and object lifetimes

Most crashes in this code were a callback, thread or signal touching an object that was already gone. C++ has no
borrow checker, so these rules are enforced by tools instead, on every build and every `ctest`; none of them may be
turned off to get a change through:

- **The compiler** rejects a `connect()` to a lambda without a context object (`QT_NO_CONTEXTLESS_CONNECT`), and a
  reference or view to a local or temporary that outlives it (`-Werror=dangling`, `-Werror=return-stack-address`).
- **`tests/lifetime_lint.py`** fails on what the compiler can't see: `QTimer::singleShot(ms, lambda)` without a
  context, the global pool, a pool task capturing `this` on a pool nobody waits for or without `Lifetime::check`, a
  `QPointer` posted to `qApp` and read without `Lifetime::alive`, a detached thread, a C callback never cleared. A
  real exception carries `// lifetime-ok: <why it's safe>` on the line or the one above.
- **`src/app/Lifetime.h`** checks owners at run time in debug and sanitizer builds: a class whose tasks capture
  `this` declares `Lifetime::Tracked m_tracked{this};` as its first member, each task starts with
  `Lifetime::check(this, "<Class>")`, and posted-back work reads its `QPointer` with `Lifetime::alive(self)`, which
  also asserts it's on the object's thread. A use after the owner is gone stops the app and names the class.
- **`tests/clang_tidy.py`** runs the static analyzer (use after move, use after delete, null on an error path) on
  `src/`. An exception is `// NOLINT(<check>): <why>` on the line.
- **`tests/quit_midway.py`**, in the ASan build, quits in the middle of each long operation: the moment these bugs
  happen.

- **Every asynchronous callback has an owner.** Connect network replies, timers, `QProcess` signals and
  `invokeMethod` calls with a context object (`this`, or the reply itself), or capture a `QPointer` and check it.
  Results of work that can be overtaken (a probe, a search, a load) carry a generation number, and anything that
  cancels it (Stop, a new open) bumps the number, so a late answer is dropped.
- **After Stop or close, re-check state before acting:** the client, the device or the session may be gone. Never
  dereference a member that Stop can null without checking it.
- **A `QPointer` is read only on the thread that owns the object.** From a worker, post to `qApp` and check the
  pointer there: `QMetaObject::invokeMethod(qApp, [self, ...] { if (Lifetime::alive(self)) self->done(...); })`.
- **Destruction order is part of the design.** Members are destroyed in reverse declaration order: an object whose
  children's signals use other members (a `QTcpServer` whose sockets' `destroyed` handlers use a table) is declared
  last, so it goes first. Write the reason next to the declaration.
- **C callbacks are unhooked before asynchronous teardown.** Before handing a C handle to another thread to destroy
  (mpv, FFmpeg, libtorrent), clear the callbacks that point at objects about to be freed (`mpv_set_wakeup_callback(h,
  nullptr, nullptr)`).
- **`deleteLater()` only once a reply has finished:** deleting a `QNetworkReply` still in flight aborts it. Connect
  `finished` to `deleteLater`.
- **A wait object or hook another thread may test is deleted at once (`delete`), not with `deleteLater()`**, so a
  queued cancel sees it gone.
- **C structs and handles start zeroed** (`AVChannelLayout l{}`), and every C API result is checked before use
  (allocations, `sws_getContext`, `swr_init`, `av_*` calls). A failure skips that frame or fails the operation with a
  plain message; it never dereferences null.
- **Lookups don't insert:** use `find()`/`constFind()`/`value()`, not `operator[]`, where a missing key must stay
  missing.
- **Range and iterator safety:** don't take `begin()` and `end()` from two calls that each return a temporary; don't
  keep references into a container across code that may modify it (including through signals).
- Prefer the Rule of Zero, RAII and Qt parent ownership. Never wrap a parented `QObject` in an owning smart pointer.

## 7. Threads and the event loop

- **The GUI thread never blocks.** Off it go: walking folders, reading whole files (a film to find its subtitles),
  big parses, file copies, fsync in loops, network waits, `waitFor*` calls, and anything that grows with the library.
  If it can take more than a frame on a big library or a slow disk, it runs on a worker and reports back.
- **Each component that runs background work owns its own `QThreadPool`**, waited for in its destructor. Never put
  long work (copies, teardown of a stuck stream, cache trims) on `QThreadPool::globalInstance()`, and never wait on the
  global pool: quitting would wait for everything on it, and short tasks would starve behind long ones.
- **Long work can be stopped.** Copies go in chunks into a `.part` file, renamed into place when complete, and check a
  stop flag between chunks; blocking reads take an interrupt (FFmpeg's `interrupt_callback`). A stop leaves nothing
  half-written, and the operation resumes at the next start (section 8).
- **Every thread is joined, or waited for with a bound, before the app's statics go:** a `QThread` is waited on
  `aboutToQuit`; detached `std::thread`s are counted and waited for with a timeout. No thread runs on after `main`.
- **Order matters for writes:** writes and deletes of the same file go through one single-threaded pool, so a removal
  can't be undone by a write queued before it.
- **`QSqlDatabase` stays on the GUI thread.** Workers do files and parsing; database writes happen when the result
  comes back.
- **Re-entrancy:** a slot that triggers a signal that calls it again (removing a download emits `changed`, which runs
  the check that removed it) is guarded (`QScopedValueRollback` on a flag) or defers its effect
  (`QTimer::singleShot(0, ...)`). A `waitFor*` call can deliver the socket's own signals in the middle of your
  function: block them (`QSignalBlocker`) or set the final state first.
- **QML bindings hear a signal before ordinary slots run.** A cache read by QML is cleared *before* emitting its change
  signal (a helper that clears then emits), never in a slot connected to that signal.

## 8. Error handling and data integrity

- **Check every result:** `QFile`/`QSaveFile` open, write and commit; `QDir::mkpath`; `QFile::rename`, `remove`,
  `copy`, `link`; `QSqlQuery::exec`; `QSettings::sync` and `status`; every network reply's error and HTTP status. A
  `[[nodiscard]]` warning is a bug, in tests too.
- **Never report success for a partial result.** "Imported" means every file that counts linked; settings "saved"
  means `sync()` and `status()` said so; a grab "remembered" means its row was written. Otherwise say what happened.
- **Every intermediate state survives a crash.** A state like `importing` or `downloading` is either finished by the
  next start (reset and resumed) or cleaned up; a row must never be stuck in a state nothing will ever move it out of.
- **Migrations and multi-step writes are all-or-nothing:** a transaction, committed only if every step worked, and
  marked done only after the commit.
- **Destructive steps come last and only on success:** remove a record only after deleting its file worked (or the file
  is already gone); replace a file in one step (write beside it, then rename over it).
- **Nothing is dropped silently.** An action that can't run now (logged out, offline) is queued and retried, or
  refused with a message; never a silent `return`.
- **Errors say what happened and what to do:** a timeout, an HTTP error (that's an answer, not "can't reach"), an
  answer too big, a refused login, a file on another computer. Never Qt's raw "Operation canceled", never internals,
  never a key.
- Retries are bounded. Repeating an action is safe only if it's idempotent.

## 9. Performance and scale

Write for the big case, not the test case: thousands of titles, a series with 750 episodes, folders of thousands of
files, 1,000 releases from 20 indexers, hundreds of torrents, slow network drives.

- **No query, stat or path resolve per item in a loop.** Load what the loop needs once (one query, one pass over the
  files), then look items up in memory. A per-episode query cost 8 seconds per check on a long series.
- **No items × releases (or n × m) work without a lookup:** work out per-release facts (blocked, parsed, names) once,
  and per-title facts once, not per pair.
- **A property QML reads must be cheap:** cache it, and refresh the cache when its data changes (section 7's ordering
  rule). A getter that runs a query is read on every notify, from every binding.
- **Write and notify only on change:** an `UPDATE` that doesn't change anything doesn't run (`WHERE NOT (...)`), and
  no signal fires for it.
- **Per-second timers do as little as possible;** network checks they trigger are rate-limited (Usenet history every
  15 s, not on every downloads tick).
- **Tables that grow get indexes for how they're read, and a limit** (old failed rows pruned).
- **Measure before and after** with real numbers on a realistic case (temporary timers or the hooks and pretend
  services, removed before commit). Never invent or estimate a number and present it as measured.

## 10. Testing: required checks

A change isn't done until it has been seen working the way a user would see it, and the checks below have run. Say
plainly which ran, what they showed, and what wasn't checked.

**For every change:**
- `make test` (or `cmake --build build/test` and `ctest --test-dir build/test`): every test passes.
- Look at it: drive the running app with the `cinevale:hooks` skill (`skills/hooks/SKILL.md`), read `state`, take
  screenshots and look at them. Wait on `state` rather than fixed sleeps.

**For C++ changes, also the sanitizer builds:** `make check-memory` builds and runs every test with AddressSanitizer
and UBSan (`build/asan`), then with ThreadSanitizer (`build/tsan`); `make check-threads` runs only the second. By hand
(pass each feature flag as its own argument: in zsh a `$FLAGS` string becomes a single argument and silently turns the
features off):

```sh
cmake -S . -B build/asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCINEVALE_ROOMS=ON -DCINEVALE_WEB_VIDEO=ON -DCINEVALE_CAST=ON \
  -DCINEVALE_LIBRARY=ON -DCINEVALE_MOVIES=ON -DCINEVALE_IPTV=ON -DCINEVALE_AVAILABLE=ON -DCINEVALE_REQUESTS=ON \
  -DCINEVALE_DOWNLOADS=ON -DCINEVALE_VOA=ON -DCINEVALE_USENET=ON -DCINEVALE_TRAY=ON -DCINEVALE_EXTENSIONS=ON \
  -DCINEVALE_HOOKS=ON -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build/asan && (cd build/asan && ctest)     # every test, no sanitizer report
```

- Changes to threads, pools, locks or anything crossing threads: the same with `-fsanitize=thread` in `build/tsan`, run
  with `TSAN_OPTIONS=suppressions=$PWD/tests/tsan.supp` (`make check-threads` sets it). That file lists only false
  reports from Qt not being built with TSan (a queued call handed over through Qt's event queue), each with its
  reason; anything else is a race to fix, never a line to add there. Work handed to a `QThreadPool` whose captures
  TSan reports as unordered marks the hand-off with `Tsan::handOff`/`received` (`src/app/Tsan.h`), built before it's
  queued; never for data two threads really share. A TSan build that reported anything aborts at
  exit on purpose, which macOS saves as a crash report.
- `ctest` already runs `lifetime_lint` and `clang_tidy` (skipped, and said so, where clang-tidy isn't installed: then
  install it, don't skip it). Large changes also get the wider `clang-tidy` checks (bugprone, performance,
  concurrency) and `cppcheck --library=qt` on the changed files; read every hit, fix the real ones, and say which were
  false positives and why.

**For changes to a part, its own suite:**
- Rooms (`p2p/`, `P2PBridge`, `SyncController`): `cd p2p && npx bare test.js --offline`, then the full run over the
  DHT (`npx bare test.js`, about 10 minutes; `--limits`, `--elected`, `--rollback`, `--playback` run parts) and
  `sh tests/watch_party.sh host|free|video|request|channel|linked build/test`.
- Web videos: `cd resolver && npm test`.
- Casting: `tests/cast_fake_tv.py` (pretend Cast and DLNA TVs, in `ctest`); `tests/cast_room.py` in a room. Only cast
  to someone's real TV after asking: it takes over their screen.
- Downloads and VOA: `tests/downloads_local.py`, `voa_local.py`, `voa_auto_local.py`, `voa_usenet_local.py`,
  `voa_qbt_local.py` (pretend Prowlarr, Jackett, qBittorrent, SABnzbd, NZBGet; all in `ctest`). Never grab copyrighted
  releases from real indexers while testing: use openly licensed films (Big Buck Bunny, Sintel).

**What new or changed code must be tested for**, not only the happy path:
- **Interruption:** quit, Stop or a dropped connection in the middle (mid-import, mid-transfer, mid-probe), and the
  next start after a crash.
- **Scale:** the big case from section 9, not one title and one file.
- **The user's own data being there:** files already at the target name, an existing library, settings that can't be
  saved.
- **Hostile and odd input:** oversized answers, redirects to local addresses, IDs with path characters, a remote
  client, a stranger connecting, a peer replaying old signed data.
- **Error paths:** each failure the code handles is made to happen once and its message looked at.

**Bug fixes:** every fix gets a regression test that fails without the fix and passes with it. Run it both ways (build
once with the fix taken out) and say so. If a bug truly can't be reproduced in a test (a race between threads, real
hardware), say why, and test the rule in isolation (a pure function with a unit test) where you can.

**Tests themselves:** every test that drives the app fails when the app's log holds a sanitizer report
(`sanitizer_reports()` in `tests/downloads_local.py`), since a report doesn't always stop the app. Offline and deterministic (pretend services, local seeders, hand-made cached answers), in a
scratch `CINEVALE_HOME`, with no fixed sleeps where a state can be waited on. When a test fails, find out why before
changing anything: a flaky test is a bug in the test or the code, so name its cause (load, a race, a missing wait)
before calling it flaky, and fix the race if it's in the test. Never weaken or delete a check to make it pass.

## 11. Reviewing fixes

Fixes caused new bugs here: moving teardown to a thread broke a lifetime guarantee, a new wait path raced with
cancellation, and adding elections made a takeover possible. So:

- A fix gets the same scrutiny as new code. If it changes ownership, threads, timing or who may do what, list the
  invariants the old code relied on, check each still holds, and update the comments.
- After fixing a security finding, re-run the original attack against the fixed code, and try the obvious variants
  (an older copy of the data, a fresh link, a second link).
- After a change, re-check earlier findings in the same area, not just the new one.

## 12. QML

- A binding that calls an invokable (`IptvClient.logoColor(id)`, `Favorites.has(...)`) needs a dependency on a
  property with a change signal. Write `IptvClient.revision >= 0 ? IptvClient.logoColor(id) : ""` or
  `Favorites.items.length >= 0 && Favorites.has(...)`. A comma expression loses the dependency when compiled ahead of
  time.
- Read a list-valued property once per change (`readonly property var items: Downloads.items`), not once per
  delegate.
- Don't rebuild a model that a `ListView`, `Repeater` or carousel shows on every change of an unrelated value: replace
  it only when its own data changed.
- Don't take keyboard focus while someone is typing, and don't take it when the small player comes or goes.
- A `DragHandler` grabs presses and starves the buttons on top of it; use one `MouseArea` for drag and tap.
- A dialog must close when its owner hides (another page, the tray's shortcuts), and must tell the user's own
  dismissal apart from a programmatic close. A dialog whose action fails stays open and says so.
- An item centred with `anchors.centerIn` needs a width, or its text lays out at zero width.
- Counts are spelled out per number (`n === 1 ? qsTr("1 seed") : qsTr("%1 seeds").arg(n)`): `qsTr("%n seed(s)")` shows
  "(s)" without a translation file. Every user-visible string goes through `qsTr`.
- Long work started from QML is asynchronous (an invokable that answers with a signal); a waiting state always has an
  end, including "nothing found".
- The UI follows `Theme.qml`'s design system; describe designs neutrally and never name the services they resemble.

## 13. Names and wording

- Never write the name of the web-video site in code, comments, file names, UI strings, docs or commit messages. Say
  "web video" or "the video site". The one exception is the npm package name in imports and `package.json`/lock files.
- Never name other streaming services, even as a design reference.
- Cinevale is published as source only, under GPL-3.0: no prebuilt binaries or store releases. It ships no indexers
  and suggests none.
- UI text is short, plain and specific: say what happened and what to do next.

## 14. Docs

When behaviour changes, update the README (what users get, in a line), `docs/features.md` (what each part does, in
detail, including where data is stored and the security notes), `docs/build.md` (building, tests and the hooks
commands), and `skills/hooks/SKILL.md` if hooks change. Where a local `idea.md` exists (the maintainer's design notes,
not in the repository), keep it current too.

## 15. Definition of done

Before saying a change is done, every line here is true, or the exception is said out loud:

- [ ] On its own branch from the current `main`; only the change's files touched.
- [ ] Callers found; invariants (owner, thread, lifetime, crash state) checked and commented where the code can't say
      them.
- [ ] Inputs from every trust boundary validated; replies capped; no secrets logged; no user file touched that the app
      didn't record as its own.
- [ ] Every async callback has an owner or a checked `QPointer` (`Lifetime::alive`); pool tasks capturing `this` start
      with `Lifetime::check`; teardown order checked; C results checked; `lifetime_lint` and `clang_tidy` pass.
- [ ] Nothing slow on the GUI thread; background work on an owned pool, stoppable, joined at quit.
- [ ] Every result checked; no partial success reported; intermediate states recover after a crash.
- [ ] Works at the big size; measured if it's a performance change.
- [ ] `ctest` passes in `build/test`; for C++, `make check-memory` passes (ASan/UBSan, then TSan); the part's own
      suite passes.
- [ ] A regression test for each bug fixed, seen failing without the fix and passing with it.
- [ ] Interruption, scale, the user's own data, hostile input and error paths tested where they apply.
- [ ] Seen working in the app (hooks, `state`, screenshots looked at).
- [ ] Docs updated (section 14).
- [ ] What wasn't checked is written down and told to the user.
- [ ] Commits in UTC (`+0000` for author and committer), with the no-reply identity and a plain message; pushed only
      when asked, and into `main` only through a pull request.
