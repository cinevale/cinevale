---
name: hooks
description: Control a running Cinevale video player through its hooks socket - play files, links and IPTV channels, pause, seek, change volume, tracks, full screen, browse the library, star favourites, run rooms, take screenshots, and read the player's state. Use when the user asks to do something in a running Cinevale app (built with FEATURES=hooks, e.g. make test), or to check or test the app the way a user would. Not for Settings, which hooks can't touch.
---

# Controlling Cinevale with hooks

A build with the `hooks` feature (every `make test` build, or `make build FEATURES="... hooks"`) listens on a local
socket that only the user's account can open. While it runs, it writes the socket's path and a random token to
`<home>/hooks.json`, where `<home>` is `$CINEVALE_HOME` if set, else `~/.cinevale`. The file is removed when the app
quits, and when the user turns **Allow hooks** off in Settings. Hooks are experimental.

## Talking to it

1. Read `<home>/hooks.json`: `{"socket": "<path>", "token": "<hex>", "pid": <n>}`.
2. Connect to `socket` (a Unix socket on macOS and Linux; a named pipe `\\.\pipe\cinevale-hooks-<pid>` on Windows).
3. Send the token as the first line. The app answers `ok ready`, or `error bad token` and closes.
4. Send one command per line. Each gets exactly one line back: `ok <result>` or `error <why>`.

Send a batch like this (no files needed; pass the commands as arguments):

```sh
python3 - state "section=iptv" "key=Down" <<'PY'
import json, os, socket, sys
home = os.environ.get("CINEVALE_HOME") or os.path.expanduser("~/.cinevale")
try:
    info = json.load(open(os.path.join(home, "hooks.json")))
except OSError:
    sys.exit("no app to control (no hooks.json): run a hooks build, with Allow hooks on in its Settings")
if os.name == "nt":
    pipe = open(info["socket"], "r+b", buffering=0)
    send, read = pipe.write, lambda: pipe.readline().decode()
else:
    s = socket.socket(socket.AF_UNIX)
    try:
        s.connect(info["socket"])
    except OSError:
        sys.exit("the app isn't running any more (stale hooks.json)")
    send, read = s.sendall, s.makefile("r", encoding="utf-8").readline
send((info["token"] + "\n").encode())
if not read().startswith("ok"):
    sys.exit("token refused")
failed = False
for command in sys.argv[1:]:
    send((command + "\n").encode())
    answer = read().rstrip("\n")
    print(answer)
    failed |= not answer.startswith("ok")
sys.exit(1 if failed else 0)
PY
```

Without Python (macOS, Linux), `nc` works too:

```sh
H=${CINEVALE_HOME:-~/.cinevale}/hooks.json
{ printf '%s\nstate\n' "$(jq -r .token $H)"; sleep 1; } | nc -U "$(jq -r .socket $H)"  # nc quits when input ends: give it a moment
```

To start an app to control: `make test`, then run `build/test/cinevale.app/Contents/MacOS/cinevale &` (macOS) or
`build/test/cinevale &`, and wait until `hooks.json` appears. With `CINEVALE_HOME=<scratch dir>` the user's own data
stays untouched. Don't launch or quit the user's own running app unless they ask.

## Commands

Commands are `name` or `name=value`.

| Kind | Commands |
|---|---|
| Reading | `state`: JSON with section, focus, playerMode (`full`/`mini`/`hidden`), fullscreen, search, category, settingsOpen, visible (false once `close` has hidden the window, in builds with downloads), player (loaded, opening, paused, name, channel, stream, live, position, duration, `video` size like `1920x1080`, quality, volume, muted, rate, aspect, crop, liveBack and liveAhead (live TV: seconds it can rewind, at most 60, and buffered ahead; liveAhead is also what any stream has read ahead), recording, buffering (waiting for data: a slow stream, or a torrent watched at its download's edge), error), room (state, code, host, peers, open, requests: `[{id, label, answering}]` waiting for our answer), iptv (country, showAll). Also `tracks`, `favorites`, `channels=<text>` (IPTV channels with a stream, any country), `peers`, `live`, `shot=<file.png>` |
| Input | `key=` Left, Right, Up, Down, Enter, Space, Tab, I, F, M, R or Escape; `click=<objectName>`; `drag=<objectName>`; `type=<text>` (typed where the focus is) |
| Playing | `open=<link>` (as pasted), `file=<path>`, `channel=<iptv-org id>` (its best stream), `stream=<n>`, `play`, `pause`, `toggle`, `seek=<s>`, `skip=<±s>`, `golive`, `rate=<x>`, `record[=on|off]` (to `<home>/recordings`), `volume=<0-100>`, `mute[=on\|off]`, `audio=<id>`, `sub=<id>` (`sub=0` turns captions off), `subfile=<path>`, `quality=<height>`, `aspect=<w:h>` (empty for the source's), `crop=`, `fill=on\|off`, `fullscreen[=on\|off]`, `size=<w>x<h>` (the window, no longer maximised: to check narrow layouts), `player` (show the full player), `stop` |
| Library | `section=` discover, movies, series, iptv, favorites, available, requests or downloads; `search=<text>`; `category=<id>` (a TMDB genre id or an iptv-org category); `title=movie/<id>` or `tv/<id>`; `trailer`; `favorite` (stars or unstars what's showing) or `favorite=movie/<id>`, `tv/<id>`, `channel/<id>`; `link=<path>` (link a file, or a series' folder, to the title page showing) and `links` (what's linked); with cast, `cast` (the TVs found), `cast=to:<id>`, `cast=file:<path>`, `cast=play|pause|stop|state`, `cast=seek:<s>`, `cast=volume:<0-100>`, `cast=file:<path>|start=<s>|audio=<stream>|subs=<file or #stream>` (test against `tests/fake_cast_tv.py`, not someone's TV); click `castButton`, then `castTo:<TV name>`, `castHere` or `castStop`; `back` (as Esc); `country=<code>`; `showall=on\|off` |
| Downloads | `torrents` (JSON: client, problem, items with id, name, state, progress, size, down, up, eta, seeds, peers, ratio, path), `torrent=add:<magnet or .torrent path>`, `torrent=pause:<id>`, `torrent=resume:<id>`, `torrent=remove:<id>[:delete]`, `torrent=stream:<id>|<file size>` (that file opened in the player while it downloads; "(later)" at the end of an error: the torrent or its file list isn't there yet, ask again); click `torrentPause:<id>`, `torrentRemove:<id>`. Test with `tests/downloads_local.py` (seeded on this computer), not public torrents |
| Sharing | With available and downloads: `share=offer:<kind>|<tmdb>|<season>|<episode>` (the offer for a title's linked file that came from a torrent, as JSON; `{}` if none), `share=copy:<the same>` (the magnet, copied; answers with it), `share=room:<the same>|<title>` (shared with the room, as the link menu's Share to the room), `share=download:<offer JSON>` and `share=grab:<offer JSON>` (an offer taken without VOA, or through VOA, as the room card's Add to collection); click `takeOffer` on a card |
| VOA | `indexers` (with `titles`, VOA's list), `imports` (grabs and their import: downloading, importing, imported, failed), `voa=scan:movie\|tv`, `voa=add:<kind>\|<tmdb>\|<title>\|<year>`, `voa=monitor:<kind>\|<tmdb>\|on\|off`, `voa=missing:<kind>\|<tmdb>`, `voa=rss`, `voa=request:<kind>\|<tmdb>\|<title>\|<year>[\|all\|latest\|future]`, `voa=unrequest:<kind>\|<tmdb>`, `voa=requests` (JSON, each with state and progress; with `requests`), click `requestButton`, `requestEpisodes:<choice>`, `requestOpen:<tmdb>`, `requestCancel:<tmdb>`, `voa=episodes:<tmdb>[\|all\|latest\|future]` (which of a series' episodes are wanted), `voa=availability:<tmdb>[\|announced\|cinemas\|released]` (a movie's minimum availability; read answers it and `released`/`waiting`), `voa=backlog` (one backlog step; `CINEVALE_VOA_BACKLOG_MS` sets its interval and drops the day's wait, for tests); with `usenet`, `indexers` also shows `usenet` (the client) and `usenetProblem`, `voa=anime:<tmdb>[\|on\|off]`, `voa=names:<kind>\|<tmdb>\|<a>;<b>`, `releases` (JSON: pending, failures, results with key, title, quality, seeders, indexer, matches, why), `voa=movie:<tmdb>\|<imdb>\|<title>\|<year>[\|<alias>;…]`, `voa=episode:<tmdb>\|<tvdb>\|<title>\|<season>\|<episode, -1 for the season>[\|<alias>;…]`, `voa=grab:<key>`; on the page click `voaTab:movie|tv|wanted|calendar`, `voaAdd` then `voaAddKind:movie|tv`, `voaAddField` then `type=`, `voaFound:<tmdb id>`, `voaScan` (import existing), `voaSearchAll`, `voaRss`, `voaSort:title|year|added`, `voaFilter:all|monitored|missing|downloaded|waiting`, `voaTitle:<tmdb id>` (a poster: opens its page), `voaBack`; on a title's page `voaMonitored`, `voaAnime`, `voaOtherNames`, `voaProfile:<name>`, `voaEpisodes:<choice>`, `voaAvailability:<choice>`, `voaSearchMissing`, `voaRemove:<tmdb id>`, `voaSeasonRow:<n>` (opens its episodes), `voaSeasonMonitor:<n>`, `voaSeasonSearch:<n>`, `voaEpisodeMonitor:<s>:<e>`, `voaEpisodeSearch:<s>:<e>`, `voaPlay:<i>`, `voaShowFile:<i>`, `voaUnblock:<i>`, `voaSearchMovie`, `voaSeason:<n>`, `voaSearchEpisode:<n>`, `voaSearchSeason`, `grab:<key>`, `showAllReleases` (rows below the window's height need scrolling first: hooks click only what's on screen); the tabs' lists are `voaWanted` (rows `voaWantedRow:…`, `voaWantedSearch:<kind>:<id>`) and `voaCalendar`. Prowlarr's and the Usenet client's addresses and keys are set in Settings (or the scratch home's config.ini `[voa]`), never by hooks; read keys without printing them |
| Rooms | `room=create[:host\|all\|free]`, `room=join:<code>`, `room=leave`, `room=chat:<text>`, `room=approve:<id>`, `room=deny:<id>`, `room=kick:<id>`, `room=host:<id>`, `room=end`, `room=newcode`, `room=close`, `room=sync`, `room=panel:on\|off` |
| App | `close` (as the window's button; with downloads or the tray it only hides the window, and starting the app again shows it), `quit`; with the tray, `tray` (its menu: `-` separators, `(…)` status lines) and `tray=<item text>` (press it: `Open Cinevale`, `Downloads`, `Leave the room`, `Quit Cinevale`...) |

A click presses where the item is at that moment (rows that moved meanwhile are followed) and answers with what happened: `hovered`, `pressed` (the press landed), and which item took the press; for a
button in a dialog also `still pressed at release` and `dialog open after`. A dialog still fading in answers `error ...
its dialog is still opening; try again`. To know a dialog's button really ran, wait for `dialog open after 0`: a press
can be taken away before its release, so `pressed 1` alone isn't a click.

Objects `click=` can find by name include `searchField`, `headerArrow` (opens the header's drawer; click it before
`favoritesButton`, `availableButton`, `requestsButton`, `downloadsButton`, `playerButton` or `drawerRoomButton`, which
live there), `favoritesButton`, `roomButton` (beside Settings only while in a room), `roomMenuButton`, `allowButton`, `declineButton` (the oldest request's), `openAnyway` (a stream whose certificate failed), `moreButton` (opens the second row of controls: record, aspect ratio, crop, open video, extensions), `recordButton` and
`aspectButton` (in that row), `recordingBadge` (while recording: stops it), `toast` (a note; clicking opens its link, e.g. a recording's folder), `favoriteChannel` (a channel in Favourites), `recordingCard` (a recording in Available), `playButton`, `linkButton` and `favoriteButton` (on a title page), `playerStar`,
`streamButton`, `liveButton`, `tileStar`, `errorClose` and `miniClose`. For list items (IPTV tiles) it takes the first
visible match.

## Working with it

- **Wait on state, not on time.** After `channel=`, `open=` or `file=`, poll `state` until `player.loaded` is true or
  `player.error` is set, rather than sleeping a fixed time.
- **The IPTV list loads on first use** (a few seconds). `channels=` answers "still loading" until it's ready: ask
  again. `channel=` waits for it by itself.
- **Answers reflect what happened.** `volume`, `mute` and the others read back at once. Opening something answers
  `(opening)`; whether it played shows in `state`.
- **Live TV rewinds a minute.** On live streams `skip=<±s>` moves within the last minute played (and back up to live),
  as the player's own controls do; `seek` is refused, and `golive` jumps to live. `state` has `liveBack` and
  `liveAhead`: seconds it can rewind and seconds buffered ahead (the cushion, about 10).
- **Settings are the user's.** While Settings is open, every command except the reading ones (`state`, `tracks`,
  `favorites`, `channels`, `peers`, `live`, `shot`, `quit`) is refused. No command opens Settings or changes a setting,
  **Allow hooks** included. Never try to work around that.
- **Keys need the window in front.** `key=` brings the window forward first, but a window launched in the background
  may take a few seconds to get focus; check `focus` in `state`.
- **Only what the build has.** Each part is a build feature; a command for one it doesn't have (`room=` without rooms,
  `channel=` without IPTV, `title=` or `trailer` without movies, `section=` without the library) answers
  `error <name>: not in this build`, and `state` leaves out what isn't there (no `room` without rooms).
- **A failed open** leaves what was playing alone and puts the reason in `player.error`. Its dialog stays up until
  dismissed: `click=errorClose`.
- A `click=` on a button in a dialog that is still fading in answers `error ... still opening; try again` rather than
  pressing the dimmed background (which would close the dialog, as a click outside does). Retry until it answers `ok`,
  and check the reply's `pressed 1` when the press itself matters.
- **Screenshots** are of the window. Read the image back to check what the user would see.
- **Rooms** act as the user: chat is sent in their name. Only create, join, chat or approve when the user asked.
- **Done:** leave the app as you found it (`fullscreen=off`, `stop`), and `quit` only an app you started.
