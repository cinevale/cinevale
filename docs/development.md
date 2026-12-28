# Developing Cinevale

For people changing the code. The rules for working on it, for people and agents alike, are in
[`AGENTS.md`](../AGENTS.md); building is in [build.md](build.md).

## Project layout

| Path | What |
|---|---|
| `src/app/` | `main.cpp`, `AppHome` (data folder, and its one-time move from `~/.openrave`: `tests/apphome_test.cpp`), `Features` (build features), `BareRuntime` (finding Bare), `DevHooks` (test hooks), `Lifetime` (owner checks for objects other threads call back into), `Tsan` (marks thread-pool hand-offs for ThreadSanitizer), `ReplyCap` and `PublicHost` (network reply limits and redirect checks) |
| `src/player/` | `MpvPlayer` (libmpv in QML, web-video lookups), `PlayerControl` (play, pause, seek as the buttons use them), `VideoLink` (video IDs from links) |
| `src/room/` | `P2PBridge` (runs the P2P core), `SyncController` + `Drift` (a `PlayerControl` that keeps the room in step), `NodeKey` (identity file), `PeerName` (cleans names from peers), `ShareData` (a title shared in a room: checked as it's sent and as it arrives) |
| `src/library/` | `TmdbClient` (TMDB requests, cached), `ArtworkProvider` (artwork and logo cache), `IptvClient` and `IptvData` (the channel list, stream checks, tile colours), `Favorites` (starred titles and channels), `LibraryDb` (`library.db`, SQLite), `MediaLinks` (titles linked to files: Available), `Sharing` (a linked title's torrent: offered to a room, copied as a magnet, or an offer taken as a download and linked), `Recordings`, `PublicHost` (keeps network data off local addresses) |
| `src/cast/` | Casting to TVs: `CastDevices` (finding them, mDNS and SSDP), `CastV2Client` (Cast), `DlnaClient` (DLNA), `CastSession` (what QML sees), `MediaServer` (serves the file to the TV), `CastPipeline` and `CastFormats` (converting what a TV can't play) |
| `src/downloads/` | `Downloads` (the client QML sees, its settings), `TorrentEngine` (built in, libtorrent), `QbtClient` (the user's qBittorrent, Web API), `DownloadsData` (magnets, seeding limits, states; unit-tested) |
| `src/voa/` | `Indexers` (VOA: Prowlarr's or Jackett's indexers, searching, ranking, grabbing, and VOA's list of titles), `TorznabData` (reading Torznab/Newznab answers), `ReleaseParser` (release names, after Radarr and Sonarr), `VoaImport` (library names and which files to import), `VoaProfiles` (quality profiles and custom formats), `VoaAuto` (what automation grabs, anime and daily-show numbering; `VoaAuto.cpp` runs it), `VoaUsenet` (SABnzbd and NZBGet, only with `usenet`); unit-tested in `tests/voa_test.cpp`, end to end in `tests/voa_local.py`, `voa_auto_local.py` and `voa_usenet_local.py` |
| `src/tray/` | `Autostart` (Start at login: the login item for each system, and one from before the rename carried over; unit-tested in `tests/tray_test.cpp`); the tray itself is QML, `src/qml/tray/Tray.qml` (menu, status, notifications) and `TraySettings.qml`; end to end in `tests/tray_local.py` |
| `src/extensions/` | `Extensions` (the folder, switches, sources), `ExtensionManifest` (reading and checking `extension.json`) |
| `src/qml/` | UI: `Main.qml` and `Theme.qml`, then `components/` (buttons, fields, dialogs), `player/`, `room/`, `library/`, `iptv/` (the TV screen), `cast/`, `downloads/`, `voa/`, `settings/`, `extensions/` |
| `src/assets/` | `icons/` (Phosphor), `images/` (logos), `fonts/` (Be Vietnam Pro), `app-icon/` |
| `p2p/` | P2P core (Bare package, `rooms`): rooms, invite codes, authentication, join approval, signed room ledger (`roomstate.js`) |
| `resolver/` | Web-video lookup (Bare package, `web-video`): `resolve.mjs` and `playlist.js`, run in its own process |
| `docs/` | `build.md` (building), `features.md` (what each part does), `development.md` (this page) |
| `AGENTS.md` | The rules for developing Cinevale, for people and agents (`CLAUDE.md` points to it) |
| `skills/`, `.claude-plugin/` | A Claude Code plugin: the `cinevale:hooks` skill controls a running app (a build with `hooks`). Install with `/plugin install cinevale --marketplace cinevale/cinevale` |
| `tests/` | C++ unit tests (`*_test.cpp`: IPTV, casting, downloads, VOA, extension manifests and more), the feature menu's and setup's tests, `feature_builds.py` (each feature set holds only its own parts), `watch_party.sh` (two app instances watching together) and `fake_resolve.mjs` (its stand-in for web-video lookups), pretend TVs (`fake_cast_tv.py`, `fake_dlna_tv.py`) and the casting tests, `downloads_local.py` (torrents seeded here), and the VOA tests with a pretend Prowlarr, SABnzbd and NZBGet (`voa_*.py`) |
| `scripts/` | `choose_features.py` (the feature menu), `setup.py` (what a build needs), and macOS packaging: removing Qt add-ons that can't load, signing |
| `packaging/` | The container builds: `linux/` (AppImage and Flatpak), `windows/` (the cross-build) |

## Tests

`make test` builds a dev build with every feature and runs them all; [build.md](build.md#tests) has the details. The
`watch_party.sh` room tests (`host`, `free`, `video`, `request`, `channel`, `linked`) run two app copies in one room
and check they stay in step; the `video` and `request` modes stream a generated film from a local server through a
stand-in for the lookup (`tests/fake_resolve.mjs`), so they never contact a video site. Casting is tested against
pretend TVs on this computer (`tests/fake_cast_tv.py`, `tests/fake_dlna_tv.py`). The download client is tested with
torrents seeded on this computer, and VOA against a pretend Prowlarr and Jackett (and SABnzbd and NZBGet), so neither needs the
internet.
