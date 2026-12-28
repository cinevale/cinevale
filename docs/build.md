# Building Cinevale

Cinevale is published as source only: there are no prebuilt downloads, so this is how you get it. Build it on the
machine you'll use it on, with the parts you want: the player is always in, and rooms, the media library, web videos
and extensions are [build features](#build-features) you choose.

- [General](#general): what every system needs, and the steps they share
- [With Docker](#with-docker): a Linux AppImage or Flatpak, or a Windows build, with nothing to install but Docker
- [Linux](#linux)
- [macOS](#macos)
- [Windows](#windows)

## General

### What you need

| | Version | What for |
|---|---|---|
| **Qt** | 6.8 or newer, with Qt Quick, Qt Quick Controls, Qt SVG and Qt Network | the app and its interface |
| **libmpv** | any recent mpv | playing video inside the window |
| **FFmpeg's libraries** (libavformat, libavcodec, libavutil) with headers | the ones libmpv uses | cutting a recording to start at a keyframe (macOS: come with mpv) |
| **CMake** | 3.21 or newer | configuring the build |
| **Ninja** | any | building |
| **A C++17 compiler** | Clang, GCC or MSVC | |
| **Node.js and npm** | any current LTS | only with rooms, web videos or extensions: installing their Bare packages, including the Bare runtime they run on (only needed while building) |
| **python3** | 3.6 or newer | `make build` and `make test`: the feature menu and the checks of everything else here (`scripts/setup.py`); also `tests/watch_party.sh` |
| **libtorrent-rasterbar** | 2.0 or newer | only with `downloads`: the built-in torrent client |
| **libseccomp** | any | only with `sandbox`, on Linux: the helper's system-call filter (Debian/Ubuntu `libseccomp-dev`, Fedora `libseccomp-devel`); the sandbox also needs Linux 5.13 or newer (Landlock) |
| **ffmpeg** | any | only for `tests/watch_party.sh` and the watching-while-it-downloads part of `tests/downloads_local.py` |

Qt must be **6.8 or newer**. If your system's Qt is older, install Qt from the
[Qt online installer](https://www.qt.io/download-qt-installer) and point CMake at it with
`-DCMAKE_PREFIX_PATH=<path to Qt>/6.x.y/<compiler>` (for example `~/Qt/6.8.3/gcc_64`).

### Steps

From the top of the source tree, one command:

```sh
make build
```

1. It asks which features to include, with a checkbox menu (`make build FEATURES="rooms library"` skips it).
2. It checks what those features need (`scripts/setup.py`): the compiler, CMake, Ninja, Qt 6.8+ with its QML
   modules, libmpv, and Node.js with npm for rooms, web videos and extensions.
3. What's missing and your package manager (Homebrew, apt, dnf or pacman) can install, it shows as one command and
   runs only if you say yes. What it can't install for you, it explains: the Xcode command line tools on macOS
   (`xcode-select --install`), a Qt older than 6.8 from your distribution (use the Qt online installer and
   `CMAKE_PREFIX_PATH`), Homebrew itself, and on Windows everything (see [Windows](#windows)). Without a terminal it
   only checks.
4. It installs the features' Bare packages itself (`npm ci` in `p2p/` for rooms and extensions, `resolver/` for web
   videos), when they aren't installed or are out of date.
5. It builds and packages the app in `dist/`.

`make test` does the same checks for its dev build. Or with CMake directly, after installing what's above and running
`npm ci --prefix p2p` / `npm ci --prefix resolver` yourself, naming the features as options (see
[Build features](#build-features)):

```sh
cmake -S . -B build -G Ninja -DCINEVALE_ROOMS=ON -DCINEVALE_LIBRARY=ON   # add -DCMAKE_PREFIX_PATH=... if Qt isn't found
cmake --build build
```

That build is optimised (Release unless you pass `-DCMAKE_BUILD_TYPE`) and runs `p2p/` and `resolver/` only from inside
the app, so install it (`cmake --install build --prefix <folder>`) before using rooms or web videos. To run it straight
from the build folder instead, add `-DCINEVALE_RUN_FROM_SOURCE=ON` (on by default in Debug builds, such as `make test`'s).

### Build features

Some parts of Cinevale are optional and **left out unless you name them**, code and all: CMake compiles a feature's
C++, QML and icons only when it's on (the lists in `CMakeLists.txt`), and what's shared reaches a feature's parts only
through `BuildFeatures` in C++ or the `Features` singleton in QML, loading its QML files by name.

| Feature | CMake option | What it adds |
|---|---|---|
| `rooms` | `-DCINEVALE_ROOMS=ON` | Watching together, peer to peer: rooms, invites, chat, synced playback |
| `web-video` | `-DCINEVALE_WEB_VIDEO=ON` | Video links and trailers (still off in Settings until you turn them on) |
| `cast` | `-DCINEVALE_CAST=ON` | **Experimental.** Play on a TV over your home network: Cast devices and DLNA renderers. Converted video uses the first H.264 encoder FFmpeg has: VideoToolbox, NVENC, Quick Sync, VA-API, AMF, Media Foundation, then libx264 or OpenH264; Fedora's default `ffmpeg-free` has none of the software ones, so take FFmpeg from RPM Fusion there to convert video. A firewall must let the TVs' answers and their requests for the file in (Windows asks the first time). Links FFmpeg's libswresample and libswscale too (on Debian/Ubuntu `libswresample-dev libswscale-dev`). In progress |
| `library` | `-DCINEVALE_LIBRARY=ON` | The library screen: its header (tabs, search, Favourites) for the sections below. Without it the app opens to the player. Keeps favourites in `library.db` through Qt SQL and its SQLite driver (on Debian and Ubuntu the package `libqt6sql6-sqlite`) |
| `movies` | `-DCINEVALE_MOVIES=ON` | The library's movies and series from TMDB: Discover, Movies, Series, title pages and trailers (needs `library`). Without it the app never contacts TMDB |
| `iptv` | `-DCINEVALE_IPTV=ON` | The library's live TV section: free channels from [iptv-org](https://github.com/iptv-org/iptv), on a TV-style screen (needs `library`; no TMDB key, Node.js or Bare) |
| `available` | `-DCINEVALE_AVAILABLE=ON` | The library's Available section: recordings, and (with `movies`) movies and series linked to files, which rooms match by hash (needs `library`) |
| `requests` | `-DCINEVALE_REQUESTS=ON` | **Experimental.** Request movies and series from their pages: VOA finds and downloads them, or waits for their release; the library's Requests page lists them (needs `voa`) |
| `downloads` | `-DCINEVALE_DOWNLOADS=ON` | **Experimental.** The library's download client: torrents, built in or through your qBittorrent (needs `library`). Needs libtorrent-rasterbar 2.0 or newer (Homebrew `libtorrent-rasterbar`, Debian/Ubuntu `libtorrent-rasterbar-dev`, Fedora `rb_libtorrent-devel`, Arch `libtorrent-rasterbar`) |
| `voa` | `-DCINEVALE_VOA=ON` | **Experimental.** VOA: search your own Prowlarr's or Jackett's indexers for movies and series, download them and import them into your library (needs `movies`, `downloads` and `available`; no extra libraries) |
| `usenet` | `-DCINEVALE_USENET=ON` | **Experimental.** VOA's Usenet half: your Prowlarr's Usenet indexers, and NZB releases sent to your own SABnzbd or NZBGet on this computer (needs `voa`; no extra libraries). Without it VOA uses torrents only |
| `tray` | `-DCINEVALE_TRAY=ON` | **Experimental.** A tray (menu bar) icon: closing the window keeps Cinevale running, with what runs in the background, shortcuts and Quit there; start at login. Links Qt Widgets (in Qt's base package) and uses the `Qt.labs.platform` QML module (Debian/Ubuntu `qml6-module-qt-labs-platform`). GNOME shows tray icons only with the AppIndicator extension |
| `extensions` | `-DCINEVALE_EXTENSIONS=ON` | Extensions from `~/.cinevale/extensions`, each turned on in Settings: mpv scripts, video sources, UI ([features](features.md#extensions-extensions)) |
| `sandbox` | `-DCINEVALE_SANDBOX=ON` | **Experimental**, being built. What decodes media runs in a separate helper, `cinevale-media`, locked down so it has no network and no access to your files (macOS sandbox profile; Linux Landlock and seccomp; Windows AppContainer). So far it covers casting files and cutting recordings, not yet the player itself ([features](features.md#sandbox-sandbox-experimental)). Linux needs libseccomp. Not yet checked on Linux or Windows |
| `hooks` | `-DCINEVALE_HOOKS=ON` | **Experimental**, things can break. Testing and automation: tests and agents control the running app over a local socket ([below](#controlling-the-app-hooks)). Never in a build for everyday use. `make test` always has it |

`rooms`, `web-video` and `extensions` run on the Bare runtime. Rooms and web videos each have their own package
(`p2p/` and `resolver/`, each with its own `npm ci`); extensions take the runtime from whichever of the two is
installed. A build ships only the packages of its features, and the runtime once; with none of the three, the app has
no Bare inside and you can skip `npm ci`.

A plain `make build` asks: a checkbox menu opens in the terminal (↑/↓ to move, Space to select, `a` all, `n` none,
Enter to build, `q` to cancel), and the build goes on with what you picked. Picking a library section picks the library
too (with plain CMake, a section without `-DCINEVALE_LIBRARY=ON` stops the configure). To skip the menu (scripts, CI), list features in `FEATURES` yourself; an unknown name stops the build, and with no
terminal the build includes none. `make test` includes all of them unless you name some:

```sh
make build                                      # asks which features to include
make build FEATURES="rooms web-video library movies"   # watch together, with movies and series and web videos
make build FEATURES="rooms library iptv"        # watch live TV together: the library has just its IPTV section
make build FEATURES=rooms                       # a player with rooms
make test FEATURES="library movies"             # dev build with only movies and series
make test-run                                   # the same dev build, opened at once without the tests (a quick look)
```

Then run it (the path differs by system, see below). Settings, your identity and the library cache live in
`~/.cinevale`; to keep a second copy apart, start it with `CINEVALE_HOME=/some/other/folder`.

To try a room on one machine, start two copies with separate folders, create a room in one, join with its code in the
other and click **Allow**:

```sh
CINEVALE_HOME=/tmp/a <path to cinevale>
CINEVALE_HOME=/tmp/b <path to cinevale>
```

### Other ways to build

```sh
make test      # a dev build with the test hooks (build/test): runs the unit tests, then opens the app (takes FEATURES too)
make check-memory   # every test with AddressSanitizer + UBSan (build/asan), then ThreadSanitizer (build/tsan)
make check-threads  # only the ThreadSanitizer run
make build     # a self-contained package for this machine, in dist/ (asks which features to include)
make clean
```

`make build` puts everything the app needs inside the package (Qt, libmpv, ffmpeg, and the Bare runtime and packages
of the features you chose) and tunes it for
this exact CPU (`-march`/`-mcpu=native` and link-time optimisation), so it may not start on an older CPU of the same
kind. It's meant for your own machines: build it on the oldest one you'll run it on.

### Tests

```sh
ctest --test-dir build                  # unit tests: C++ (including IPTV's list, stream pick and tile colours, casting, the cast file server, redirect checks, the download client's data, VOA's release names, Torznab, profiles, automation and Usenet answers), extension manifests, and the feature menu and setup (with Python)
cd p2p && npx bare test.js --offline    # P2P core, quick checks; `npm test` runs the full one over the real DHT
cd resolver && npm test                 # web-video stream pick, offline
sh tests/watch_party.sh [host|free|video|request|channel|linked|torrent] build/test   # two app copies in one room (needs `make test`; torrent: libtorrent's Python bindings)
python3 tests/fake_cast_tv.py [--show] [--mkv]   # a pretend Cast TV on this computer, for casting without a TV (needs openssl, ffprobe; mpv for --show)
python3 tests/fake_dlna_tv.py [--show] [--mkv]   # a pretend DLNA TV (needs ffprobe; mpv for --show)
python3 tests/cast_fake_tv.py build/test/cinevale.app/Contents/MacOS/cinevale   # casting end to end against both (make test runs it)
python3 tests/cast_room.py build/test/cinevale.app/Contents/MacOS/cinevale   # casting in a room: two copies, two pretend TVs, over the DHT
python3 tests/voa_auto_local.py build/test/cinevale.app/Contents/MacOS/cinevale   # VOA's automation: grab on add, RSS upgrades, the cutoff, dead downloads (make test runs it)
python3 tests/voa_usenet_local.py build/test/cinevale.app/Contents/MacOS/cinevale # VOA's Usenet (usenet): a pretend SABnzbd and NZBGet (make test runs it)
python3 tests/voa_local.py build/test/cinevale.app/Contents/MacOS/cinevale   # VOA search, grab and import, with a pretend Prowlarr and Jackett (make test runs it)
python3 tests/voa_qbt_local.py build/test/cinevale.app/Contents/MacOS/cinevale   # VOA imports only from a qBittorrent on this computer (make test runs it)
python3 tests/tray_local.py build/test/cinevale.app/Contents/MacOS/cinevale   # the tray: its menu, closing to it, a start at login, a room kept (make test runs it)
python3 tests/downloads_local.py build/test/cinevale.app/Contents/MacOS/cinevale   # the torrent client, seeded on this computer only, sharing a title, and watching one while it downloads (make test runs it; needs libtorrent's Python bindings, and ffmpeg for the last part)
```

The torrent and VOA end-to-end tests need libtorrent's Python bindings (`python3 -c "import libtorrent"`); without
them they're skipped, except `voa_usenet_local.py`, which needs no torrents.

Object lifetimes are checked on every build and test run. The compiler rejects a `connect()` to a lambda without a
context object (`QT_NO_CONTEXTLESS_CONNECT`) and references that outlive what they point to (`-Werror=dangling`).
`ctest` runs `tests/lifetime_lint.py` (the patterns the compiler can't see: lambdas without an owner, the global
thread pool, tasks that use an object nobody waits for, detached threads, C callbacks never cleared),
`tests/clang_tidy.py` (the Clang static analyzer on `src/`: use after move or delete, null dereferences; skipped
without clang-tidy, `brew install llvm` or `apt install clang-tidy`), `lifetime_test` (the owner checks of
`src/app/Lifetime.h`, which stop a debug build the moment a task uses an object already gone) and
`tests/quit_midway.py` (quits in the middle of casting, imports, loads, torrents and playback; run it in the ASan build
to catch a use after free; a hang saves every thread's stack in its logs). Every test that drives the app also fails
if the app's log holds a sanitizer report. `make check-threads` reads `tests/tsan.supp`, which lists only false
reports from Qt not being built with ThreadSanitizer, and writes each report to a file in `build/tsan/reports/` rather
than the app's log: any file there fails the run, even when every test passed (a passing test deletes its logs). AGENTS.md section 6 has the rules.

`ctest` also runs `tests/feature_builds.py`, which builds a few feature sets beside the test build (in
`build/test/feature-builds/`) and checks that each holds only its own parts and starts without QML errors. The first run
builds them all, so it takes a few minutes; later runs only rebuild what changed.

### Controlling the app (hooks)

A build with the `hooks` feature (every `make test` build) can be driven by tests and agents while it runs. It
listens on a local socket that only your user can open, and writes the socket's name and a random token to
`~/.cinevale/hooks.json` (or `$CINEVALE_HOME/hooks.json`), readable only by you, removed when the app quits. A client
sends the token as its first line, then one command per line, and gets one answer per command (`ok ...` or
`error ...`). For example, with `nc` and `jq`:

```sh
build/test/cinevale.app/Contents/MacOS/cinevale &          # or build/test/cinevale on Linux and Windows
H=~/.cinevale/hooks.json
{ printf '%s\nstate\nsection=iptv\n' "$(jq -r .token $H)"; sleep 1; } | nc -U "$(jq -r .socket $H)"   # nc stops when its input ends: give the answers a moment
```

Agents use the `cinevale:hooks` skill (`skills/hooks/SKILL.md`), which describes the protocol, every command and how
to work with them. This repository is a Claude Code plugin that provides it:
`/plugin install cinevale --marketplace cinevale/cinevale`.

Commands (`name` or `name=value`), everything the app does except Settings:

| Kind | Commands |
|---|---|
| Reading | `state` (section, focus, player with its video size, e.g. `704x396`, room, IPTV), `tracks`, `favorites`, `links` (linked titles), `channels=<text>`, `peers`, `live`, `shot=<file.png>` |
| Input | `key=` (Left Right Up Down Enter Space Tab I F M Escape), `click=<objectName>`, `drag=<objectName>`, `type=<text>` |
| Playing | `open=<link>`, `file=<path>`, `channel=<iptv-org id>`, `stream=<n>`, `play`, `pause`, `toggle`, `seek=<s>`, `skip=<±s>` (not on live TV), `golive`, `rate=`, `volume=<0-100>`, `mute[=on\|off]`, `audio=<id>`, `sub=<id>`, `subfile=<path>`, `quality=<height>`, `aspect=`, `crop=`, `fill=on\|off`, `fullscreen[=on\|off]`, `size=<w>x<h>`, `player`, `stop` |
| Library | `section=<tab>`, `search=<text>`, `category=<id>`, `title=movie/<id>` or `tv/<id>`, `trailer`, `favorite` (what's showing) or `favorite=movie/<id>`, `tv/<id>`, `channel/<id>`, `link=<path>` (a file, or a series' folder, to the title page showing, as its link button does), `back`, `country=<code>`, `showall=on\|off` |
| Downloads | `torrents` (the queue as JSON, with the client and any problem), `torrent=add:<magnet or .torrent path>`, `torrent=pause:<id>`, `torrent=resume:<id>`, `torrent=remove:<id>[:delete]`, `torrent=stream:<id>|<file size>` (that file opened in the player while it downloads); click `torrentPause:<id>`, `torrentRemove:<id>` |
| Sharing | With available and downloads: `share=offer:<kind>|<tmdb>|<season>|<episode>` (the offer for a title's linked file that came from a torrent, as JSON; `{}` if none), `share=copy:<the same>` (the magnet, copied; answers with it), `share=room:<the same>|<title>` (shared with the room, as the link menu's Share to the room), `share=download:<offer JSON>` and `share=grab:<offer JSON>` (an offer taken without VOA, or through VOA, as the room card's Add to collection); click `takeOffer` on a card |
| VOA | `indexers` (the indexer manager, `prowlarr` or `jackett`, its indexers as VOA sees them, and VOA's list of titles), `imports` (what was grabbed and how its import went), `voa=scan:movie\|tv` (the library folder, as the page's scan reads it), `voa=add:<kind>\|<tmdb>\|<title>\|<year>`, `voa=monitor:<kind>\|<tmdb>\|on\|off`, `voa=missing:<kind>\|<tmdb>` (search for what it wants now), `voa=anime:<tmdb>[\|on\|off]` (read or set a series' type), `voa=names:<kind>\|<tmdb>\|<name>;<name>` (other names), `voa=rss` (the 15-minute check, now), `voa=backlog` (one backlog step: the title searched longest ago), `voa=request:<kind>\|<tmdb>\|<title>\|<year>[\|all\|latest\|future]`, `voa=unrequest:<kind>\|<tmdb>`, `voa=requests` (requests, with their state; with `requests`), `voa=episodes:<tmdb>[\|all\|latest\|future]` (which of a series' episodes VOA wants), `voa=availability:<tmdb>[\|announced\|cinemas\|released]` (a movie's minimum availability); with `usenet`, `indexers` also shows `usenet` (the client) and `usenetProblem`, `releases` (the last search: pending, failures, results best first), `voa=movie:<tmdb>\|<imdb>\|<title>\|<year>[\|<alias>;…]`, `voa=episode:<tmdb>\|<tvdb>\|<title>\|<season>\|<episode or -1>[\|<alias>;…]`, `voa=grab:<key>`; click `voaTab:movie\|tv`, `voaAddField`, `voaFound:<tmdb id>`, `voaTitle:<tmdb id>`, `voaRemove:<tmdb id>`, `voaSearchMovie`, `voaSeason:<n>`, `voaSearchSeason`, `voaSearchEpisode:<n>`, `grab:<key>`, `showAllReleases`. Prowlarr's and the Usenet client's addresses and keys are Settings', so not hooks' |
| Cast | `cast` (the TVs found), `cast=to:<id>`, `cast=file:<path>` (with `\|start=<s>`, `\|audio=<stream>`, `\|subs=<file>` or `\|subs=#<stream>`), `cast=play`, `cast=pause`, `cast=seek:<s>`, `cast=volume:<0-100>`, `cast=stop`, `cast=state`; `click=castButton`, `castTo:<TV name>`, `castHere`, `castStop` |
| Rooms | `room=create[:host\|all\|free]`, `room=join:<code>`, `room=leave`, `room=chat:<text>`, `room=approve:<id>`, `room=deny:<id>`, `room=kick:<id>`, `room=host:<id>`, `room=end`, `room=newcode`, `room=close`, `room=sync`, `room=panel:on\|off` |
| App | `close` (as the window's close button: it may ask first, e.g. while casting; with downloads or the tray it hides the window), `quit` (as Ctrl+Q); with `tray`, `tray` (its menu as a JSON list: `-` a separator, `(…)` a status line) and `tray=<item>` (press one by its text, e.g. `tray=Downloads`, `tray=Quit Cinevale`) |

Settings stay the user's. While they're open, every command except the reading ones is refused, and **Allow hooks**
there (on by default) closes the socket and removes `hooks.json` the moment it's turned off. The same commands work at
set times from start through `CINEVALE_STEPS`, `CINEVALE_SETTINGS_TAB=<tab>` starts with Settings open on a tab (to look at it, not change it), and `src/app/DevHooks.h` lists the other `CINEVALE_*` variables (rooms,
scripted playback, screenshots). A command for a part the build doesn't have (`room=` without rooms, `channel=`
without IPTV, `title=` without movies) answers `error <name>: not in this build`. The download client's options can be set for a test in the scratch home's `config.ini` (`[downloads]`, as listed in
features.md). `CINEVALE_VOA_STALL_SECONDS=<s>` shortens how long VOA waits on a download nobody seeds (30 minutes) for tests.
`CINEVALE_TORRENT_OFFLINE=<port>` keeps the built-in
torrent client off the DHT, trackers and the router, listening on that port of 127.0.0.1 only (tests).
`CINEVALE_TORRENT_SLOW_QUIT=<s>` makes the torrent client's shutdown thread take that long, to check that quitting doesn't
wait more than its 5 s for it and still ends cleanly (tests). Builds without `hooks` have none of this.

## With Docker

Docker builds the Linux and Windows apps in a container, with every tool and library they need inside, so nothing
else goes on your machine, on any system Docker runs on. Leave out `FEATURES` and each of `make linux`, `make flatpak` and `make windows` shows the same
feature menu as `make build`, before anything starts building. A Mac app can't be built this way (Apple's tools run only on
macOS): see [macOS](#macos).

**Linux** leaves an AppImage in `dist/`: one file with Qt, libmpv, FFmpeg and the Bare packages inside, that runs
without installing anything.

```sh
make linux FEATURES="rooms web-video library movies iptv"
chmod +x dist/Cinevale-*.AppImage && dist/Cinevale-*.AppImage
```

It's built for the machine's own architecture (x86_64 or aarch64); on an Apple Silicon Mac, `ARCH=amd64` builds for
x86_64 PCs, slowly (emulated). The AppImage runs on Linux with glibc 2.41 or newer (Debian 13, Ubuntu 25.04,
Fedora 42 and later) and needs what every desktop has: X11 or Wayland, OpenGL, fonts and sound. The first build
downloads about 1 GB; later ones reuse it. The container files are in `packaging/linux/`.

**Flatpak** leaves a `.flatpak` bundle in `dist/`, small because Qt comes from KDE's Flatpak runtime, which Flatpak
fetches from Flathub when you install it. It runs sandboxed, with your home folder, the network and sound, and keeps
its own `~/.cinevale` (in `~/.var/app/io.github.cinevale.Cinevale/`).

```sh
make flatpak FEATURES="rooms web-video library movies iptv"
flatpak install --user dist/cinevale-*.flatpak && flatpak run io.github.cinevale.Cinevale
```

Flatpak builds in a sandbox of its own, so this container runs with `--privileged`. It builds libmpv and what it needs
beyond the runtime (libass, libplacebo) the first time, and keeps them in the Docker volume `cinevale-flatpak-cache`
(`docker volume rm cinevale-flatpak-cache` frees the space). The manifest is `packaging/linux/cinevale.flatpak.yml`.

**Windows** leaves a zip in `dist/`: unzip it anywhere and run `Cinevale\cinevale.exe` (Windows 10 or 11, x86_64).

```sh
make windows FEATURES="rooms web-video library movies iptv"
```

It's cross-built: the compiler is [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), and Qt, libmpv and FFmpeg are
[MSYS2](https://www.msys2.org)'s Windows builds, taken at their current versions when the image is first built (Qt's
build tools come from a Linux Qt of the same version). The first build downloads about 3 GB. The container files are
in `packaging/windows/`.

## Linux

Package names differ between distributions and versions; these are the usual ones. Check that your Qt is 6.8 or
newer (`qmake6 --version` or your package manager); if not, use the Qt online installer as above.

**Debian / Ubuntu** (Ubuntu 25.04+ and Debian 13+ ship Qt 6.8):

```sh
sudo apt install build-essential patchelf cmake ninja-build nodejs npm libmpv-dev libavformat-dev \
    libswresample-dev libswscale-dev libtorrent-rasterbar-dev qt6-base-dev qt6-declarative-dev qt6-svg-dev qt6-svg-plugins \
    qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-layouts \
    qml6-module-qtquick-dialogs qml6-module-qtquick-window qml6-module-qtcore qml6-module-qtqml-workerscript qml6-module-qt-labs-platform
```

**Fedora** (libmpv's and FFmpeg's headers come from [RPM Fusion](https://rpmfusion.org)):

```sh
sudo dnf install gcc-c++ patchelf cmake ninja-build nodejs npm mpv-devel ffmpeg-devel rb_libtorrent-devel \
    qt6-qtbase-devel qt6-qtdeclarative-devel qt6-qtsvg-devel
```

**Arch:**

```sh
sudo pacman -S base-devel patchelf cmake ninja nodejs npm mpv qt6-base qt6-declarative qt6-svg libtorrent-rasterbar
```

Then follow the [steps](#steps) and run:

```sh
./build/cinevale
```

Cinevale draws with OpenGL, so it needs working OpenGL drivers (Mesa is fine). `make build` makes a `.tar.gz` in
`dist/`.

## macOS

With [Homebrew](https://brew.sh):

```sh
xcode-select --install                  # the compiler, if you don't have it yet
brew install qt mpv cmake ninja node libtorrent-rasterbar   # libtorrent only for downloads
```

Then follow the [steps](#steps) and run:

```sh
./build/cinevale.app/Contents/MacOS/cinevale
```

Running it from a terminal like this shows its log; you can also open `build/cinevale.app` from Finder.

`make build` makes a `.dmg` in `dist/` with everything inside, ad-hoc signed. That's fine on the Mac that built it;
another Mac's Gatekeeper warns about it. If you have an Apple Developer ID, you can sign and notarise your own build:

```sh
make build CODESIGN_ID='Developer ID Application: Your Name (TEAMID)' NOTARY_PROFILE=cinevale
# NOTARY_PROFILE is set up once with: xcrun notarytool store-credentials cinevale
```

That signs everything inside, the P2P core's binaries included, with the hardened runtime and only the JIT permission
the two JavaScript engines need (`scripts/macos.entitlements`). The hardened runtime stops LuaJIT, so in such a
build extensions' Lua scripts don't run (their JavaScript ones do), and native add-ons inside an extension's folder
aren't signed. To try a hardened app without an ID:
`HARDENED=1 scripts/sign-macos-bundle.sh dist/darwin/cinevale.app -`.

## Windows

You'll need:

- **Visual Studio 2022** (or its Build Tools) with the *Desktop development with C++* workload, which includes CMake
  and Ninja.
- **Qt 6.8+** for MSVC 2022 64-bit, from the [Qt online installer](https://www.qt.io/download-qt-installer).
- **Node.js** LTS from [nodejs.org](https://nodejs.org).
- **libmpv** for Windows: a `mpv-dev` build (for example from the
  [mpv-winbuild](https://github.com/shinchiro/mpv-winbuild-cmake/releases) project) gives you `include/mpv/`,
  `libmpv-2.dll` and either `mpv.lib` or a `mpv.def`. With only the `.def`, make the import library in the developer
  shell: `lib /def:mpv.def /machine:x64 /out:mpv.lib`.
- **libtorrent** (only for `downloads`): `vcpkg install libtorrent:x64-windows`, and add vcpkg's
  `installed\x64-windows` to `CMAKE_PREFIX_PATH`.
- **FFmpeg** for Windows: a *shared* build with headers (for example `ffmpeg-...-win64-gpl-shared` from
  [FFmpeg-Builds](https://github.com/BtbN/FFmpeg-Builds/releases)), for `include\libavformat\` and the import
  libraries `avformat.lib`, `avcodec.lib` and `avutil.lib`. libmpv-2.dll has its own FFmpeg inside, with no headers.

In a **x64 Native Tools Command Prompt for VS 2022**:

```bat
npm ci --prefix p2p
npm ci --prefix resolver
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64 ^
      -DMPV_INCLUDE_DIR=C:\mpv-dev\include -DMPV_LIBRARY=C:\mpv-dev\mpv.lib ^
      -DCMAKE_LIBRARY_PATH=C:\ffmpeg\lib -DCMAKE_INCLUDE_PATH=C:\ffmpeg\include ^
      -DCINEVALE_ROOMS=ON -DCINEVALE_WEB_VIDEO=ON -DCINEVALE_LIBRARY=ON
cmake --build build
```

Copy `libmpv-2.dll` and the FFmpeg build's `bin\*.dll` next to `build\cinevale.exe`, then make Qt's own files available once with
`C:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe --qmldir src\qml build\cinevale.exe`, and run `build\cinevale.exe`.

`make build` (which makes a `.zip` in `dist\`) needs `make` and a Unix-style shell, so run it from Git Bash or MSYS2
started inside that developer prompt. Cinevale needs OpenGL; on a machine without a working OpenGL driver it says so
and exits.
