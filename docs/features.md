# Cinevale's features

Everything Cinevale does, part by part. The player is always in; the rest are [build features](build.md#build-features)
you choose when you build it, and a part you leave out isn't in the app at all.

- [The player](#the-player-always-in), including playing on a TV (`cast`)
- [Media library](#media-library-library-with-movies-iptv-available-requests-downloads): movies, series, Favourites
- [Live TV](#live-tv-iptv-a-library-section)
- [Downloads](#downloads-downloads-experimental): the torrent client
- [VOA](#voa-voa-experimental): finding movies and series on your indexers
- [Rooms](#rooms-rooms): watching together
- [Web videos](#web-videos-web-video)
- [Extensions](#extensions-extensions)
- [Sandbox](#sandbox-sandbox-experimental): media opened in a locked-down helper
- [Hooks](#hooks-hooks-experimental): for tests and AI agents
- [Where data is stored](#where-data-is-stored)
- [Security notes](#security-notes)

## The player (always in)

- Plays nearly any format through libmpv, inside the window, with the controls over the picture: ±10 s, speed,
  audio and subtitle tracks (or load a subtitle file), aspect ratio and crop (as in VLC), volume and full screen. Aspect
  ratio, crop, record, open video and extensions' buttons sit in a second row, opened with the caret at the right.
- Open a file from this computer, or paste a direct link to a stream or video file (`http(s)://…`, e.g. an IPTV
  source's `.m3u8`): it plays just for you, also in a room. Links ending in `.m3u8`, `.m3u` or `.ts` play as live TV;
  others as an ordinary video. Anything that can't be played says why in a dialog.
- **Record** what plays (the ⏺ button in the second row, or <kbd>R</kbd>), as VLC does: in the same quality, with no
  re-encoding, as an `.mkv` in `~/.cinevale/recordings`. Files, live TV, stream links and web videos all record,
  picture and sound in one file, from where it plays to where you stop. A stream is recorded out of what the player
  has already downloaded, so nothing is fetched twice. A recording that caught nothing isn't kept. A recording starts
  at the first keyframe after you press record (usually within a second or two), so its picture is whole from the
  start. Opening something else, or another quality, ends the recording. While it records, a REC badge with the time
  shows above the controls (in the corner when they hide); clicking it stops. Recording what you don't have the right
  to copy is on you. With `available`, recordings show up in **Available** (the warehouse icon), laid out like
  Favourites: a hero of the latest, then rows of Live TV, Stream links and Files, each with its picture, date, length
  and size. Click one to play it; hover for Show in folder and Delete.
- **Play on a TV** (`cast`): the cast button in the control bar lists the TVs on your network: Cast devices
  (Chromecast, Google TV, Android TV, TVs with Cast built in) and DLNA smart TVs (most others), each marked which. Pick one and what plays goes to it, from where it was, and keeps going to
  it until you pick **This computer**, which carries on here from the TV's spot. Your screen shows what's playing and
  where; the control bar, keys and volume work the TV. Files on this computer are served to the TV by Cinevale: sent as
  they are when the TV plays them, repackaged (e.g. MKV) or converted (sound to AAC, video to H.264 at most 1080p)
  when it doesn't, with the subtitles and audio track you picked. A TV that disappears hands back to Cinevale, paused;
  quitting while casting asks first. IPTV channels, stream links and web videos cast too: a link the TV can fetch
  itself goes straight to it; one whose host wants headers, a web video (its picture and sound merged into one), or a
  link the TV turns down goes through Cinevale, converted as needed (fetching each HLS segment on a new connection:
  with connections kept between segments, FFmpeg 9.1 can abort the app). Your computer and the TV must be on the same
  network; the first time, allow Cinevale to find devices on the local network and to accept incoming connections.
  On a DLNA TV, streams always go through Cinevale, what it plays comes from what it says it supports, and subtitles
  aren't sent yet (each maker does them its own way). In a room, casting keeps you in step: when the host casts, the
  room follows what's on the host's TV, and a member's TV follows the host (within about a second: TVs can't speed up
  to catch up). The room's people list marks who's watching on a TV, never which TV.
- Keys: <kbd>Space</kbd> play/pause, <kbd>←</kbd>/<kbd>→</kbd> 10 s, <kbd>↑</kbd>/<kbd>↓</kbd> volume,
  <kbd>M</kbd> mute, <kbd>R</kbd> record, <kbd>F</kbd> or double-click full screen.

## Media library (`library`, with `movies`, `iptv`, `available`, `requests`, `downloads`)

- The library is a screen of sections, each a feature of its own: you get the tabs and icons of the ones you build,
  and nothing of the others. Without `library` the app opens straight to the player.
- **Movies and series** (`movies`): browse with information and artwork from [TMDB](https://www.themoviedb.org) (bring your own API
  key, in Settings): a trending hero, rows to scroll, title pages with cast, seasons and episodes, and a film's whole
  collection. A build without it never contacts TMDB.
- **Title pages** have round icons (☆ Favourite, and with `available` 🔗 Link media) over one wide button: **Play**
  when a file on this computer is linked to the title, else **Watch trailer**, else **Link media**. Once a file is
  linked, the trailer moves to a round icon of its own.
- **Link media** (`available`, with `movies`): link a movie to its file (or several, e.g. 1080p and 4K: Play asks
  which), or a series to its folder: episodes named like `S01E02` or `1x02` are linked at once, and each episode card
  has a link button for the rest. A series' Play opens the episode you last played. The link icon's menu shows what's
  linked, with Change file, Show in folder and Unlink. A file that was moved or deleted shows as Missing, and Play
  becomes **Find file**. In a room, when the host plays a linked file, members who linked the very same file (same
  size and hash) to the same title open theirs on their own; nobody's file paths leave their computer.
- **Requests** (`requests`, with `voa`): a round **+** on a movie's or series' page, on the Discover hero and on posters
  (on hover or focus) requests it. A movie is added to VOA with the profile set in **Settings → VOA → Requests**,
  searched at once, grabbed if a release is out, and otherwise monitored until one is (its minimum availability
  decides when); a series first asks which episodes: **All seasons**, **Latest season on** or **Future episodes**.
  The button then shows where the request is: 🔍 looking for it, the download's percentage, 🕒 waiting for its release
  or new episodes, ✓ available (also while a better copy downloads: you can watch it already); pressing it opens the
  title in VOA. The **Requests** page lists them newest first, with
  **Open in VOA** and **Cancel** (asked first; it takes the title off VOA's list and leaves its files). Requests are
  kept in `library.db` (`voa_requests`).
- **Favourites:** star a movie or series on its page, or a channel (the ☆ on its tile, <kbd>F</kbd>, or the ☆ in the
  player's bar while it plays); the ☆ behind the header's < arrow opens them, with a hero of the latest and rows of Movies, Series
  and Channels. A starred channel gets the backdrop of a TMDB series with exactly its name, if there is one, else its
  logo's colour (with `movies`). Kept on this computer, so the page also opens offline and without a TMDB key.
- **Pause screen:** when the full player stays paused and you leave it alone for 7 seconds, the picture fades dark on
  the left and what's playing shows there, like a hero card: a linked movie or series its title logo, year, rating,
  length, score and description (an episode its own name and description), a channel its logo and country, anything
  else its title. Any move or key only hides it. **Settings → Playback** turns it off or sets the wait (5 to 20 s).
- **The header** keeps the tabs, the category, search and Settings in view. The rest (Favourites, Available, Requests,
  the download client, the player and the room) waits behind the **<** arrow beside Settings: it slides out to the
  left, search and the category step aside meanwhile, and **>** (or <kbd>Esc</kbd>) folds it. Picking one folds it
  too, unless **Settings → Interface → Keep header buttons open** is on. In a room, its door stays beside Settings.
  **Available** shows linked movies and series (in its hero, then rows of Movies and Series) and your recordings.

## Live TV (`iptv`, a library section)

- Free-to-air channels from around the world, listed by the community project [iptv-org](https://github.com/iptv-org/iptv).
  The list is downloaded at most once a day and works offline after that; Cinevale never hosts or relays a stream.
- A TV-style screen: one country's channels (your region at first, a pill to change it) in rows by category, each a
  tile with the channel's logo on a colour picked to keep it legible. Move with the arrow keys or the mouse, Enter to
  watch. The header's search finds channels in every country, its category pill narrows the rows.
- The streams on screen are checked as you browse, and only working channels are shown unless you turn on **Show all
  channels**. Checking a stream, like watching it, shows your IP address to the broadcaster's server. A channel opens on its highest-quality working stream; the **Stream** menu in the control bar (or
  <kbd>I</kbd> / right-click on a tile) switches between its others.
- With **Live TV cushion** on (Settings → Playback; off by default), live TV plays about 10 seconds behind the
  broadcast, with those seconds already downloaded, so a slow stream doesn't freeze the picture. The last minute is kept: go back 10 seconds at a time (<kbd>←</kbd>, the buttons) or along the
  minute bar, and pause and carry on from where you left it. The **LIVE** mark shows how far behind you are and jumps
  back when clicked. In a room, rewinding is yours alone.
- In a room, picking a channel tunes everyone in to it.

## Downloads (`downloads`, experimental)

- A torrent client in the library (the ⇅ button behind the header's **<** arrow): paste a magnet link or pick a
  .torrent file, and it downloads with its progress, speed, time left, seeds and peers; pause, resume, show it in its
  folder, or remove it (keeping or deleting its files). Torrents carry on where they were after a restart. Quitting saves every torrent first, then gives
  libtorrent's goodbye to trackers, the DHT and the router at most 5 seconds, so it never hangs on a slow network.
- **Built in** by default (libtorrent), saving to `Downloads/Cinevale` in your home folder (or `Downloads/OpenRave`
  when that folder is already there, from before the rename), or a folder you pick in **Settings → Downloads**. Or
  use **your own qBittorrent**: turn on its Web UI, then give its address, username and password in Settings. Cinevale
  then lists and controls only the torrents in its `cinevale` category, never your others. Torrents in the `openrave`
  category, which the app used before the rename, are moved into `cinevale` each time it logs in.
- **Seeding** stops at a ratio of 1.0 or after 7 days, whichever comes first, and the torrent shows as Done; change
  either, turn both off, or turn seeding off altogether (a torrent then stops as soon as it's downloaded).
- **Settings → Downloads** has every option, also in `config.ini`'s `[downloads]` to edit by hand (read at start;
  a value that doesn't check out falls back to its default):

  | Option | `config.ini` | Default |
  |---|---|---|
  | Download / upload at most (KB/s; empty or 0: no limit) | `downloadLimit`, `uploadLimit` | no limit |
  | The limits for peers on your local network too | `limitLocal` | off |
  | Seed after downloading; stop at a ratio, or after days | `seeding`, `ratioLimit`, `seedDays` | on, 1.0, 7 |
  | Torrents downloading / seeding at once (the rest queue), connections at most | `maxActiveDownloads`, `maxActiveSeeds`, `maxConnections` | 3, 5, 200 |
  | Listening port (0: any), opening it on the router (UPnP, NAT-PMP) | `listenPort`, `portForwarding` | 6881, on |
  | Finding peers through the DHT, and on your local network | `dht`, `localPeers` | on, on |
  | Encryption: `prefer`, `require` or `off` | `encryption` | prefer |
  | Download in order, to play while downloading | `sequential` | off |
  | Write a log of the download client | `debugLog` | off |

  With qBittorrent, speed, seeding and download order apply to Cinevale's torrents only (per torrent); the queue
  and network are qBittorrent's own settings.
- **Debug log** (for now an option for finding out what went wrong): `~/.cinevale/downloads/client.log`, which
  becomes `client.log.1` at 10 MB. It has libtorrent's messages (errors, trackers, connections, the router, the DHT)
  and what Cinevale asked of the client; never passwords, keys or session cookies.
- **Closing the window keeps it running.** In builds with Downloads, the window's close button only hides the window:
  downloads, seeding and VOA carry on, and the video stops (and you leave a room; a TV you're casting to plays on).
  Opening Cinevale again (its Dock icon on macOS, or starting it again) brings the window back: a second start only
  shows the copy that's running, one per data folder. **Quit** with Ctrl+Q (Cmd+Q), the Dock's Quit, or **Quit
  Cinevale** in Settings → Downloads. Builds with `tray` add an icon for all of this (below).
- **Watching while it downloads** (built-in client only; qBittorrent says so). The player reads the file through the
  client instead of from disk: each read waits until its pieces are there, and the client fetches the pieces from
  where the player reads first (top priority for the next few seconds' worth at the current speed, and the file's last
  piece early, where many formats keep their index), so a seek past what's downloaded plays once those pieces come.
  **Ready check:** it plays only once 30 seconds are read ahead, and again after running out. **The download's edge:**
  when playback catches up with the download it buffers there instead of running on, and in a room that holds everyone
  (the room already waits while anyone buffers), so nobody is shown a frozen picture alone. The torrent is put in
  download order while it's watched, and one waiting in the queue is started; both go back as they were a minute after
  the player lets go. Removing the torrent stops the player and says why (removing a finished one without its files
  lets it play on). In rooms it starts by itself (below); the stream's address lives only in the running app, so
  nothing outside it can read a download this way.
- Cinevale comes with no torrents, search or indexers; you bring the links. What you download, and sharing it while
  seeding, is up to you and the law where you live. Torrenting shows your IP address to the other peers.

## VOA (`voa`, experimental)

Video Organizer Automation: what Radarr does for movies and Sonarr for series, in one section of the library (the
film-strip button behind the header's **<** arrow). It's being built in stages; this is the first.

- **Your own indexers.** In **Settings → VOA**, pick your indexer manager, [Prowlarr](https://prowlarr.com) or
  [Jackett](https://github.com/Jackett/Jackett), and give its address and API key (Prowlarr's Settings → General, or
  the top of Jackett's page; an address with a base path, like `http://nas:9117/jackett/`, works). Cinevale reads its
  indexers (with Jackett, the configured ones) and searches each through its Torznab (torrents) or Newznab (Usenet) feed, with what that indexer supports: a movie by its TMDB or IMDb ID where it can, else by name
  and year. Cinevale comes with no indexers and suggests none.
- **Your list.** VOA's page has four tabs. **Movies** and **Series** show your titles as a poster grid, each with a
  thin bar and a line saying how much of it is here (its quality, "3/4 episodes", **Downloading** while a grab
  is on its way and nothing is here yet, **Missing**, **Waiting** for its release or **Unmonitored**), sorted by title, year or when added, and filtered to the monitored, missing, downloaded
  or waiting ones. **Wanted** lists every monitored episode or movie still missing, then those below their profile's
  cutoff, each with a search. **Calendar** shows what airs or comes out in the next 30 days. **Add** finds a movie or
  series on TMDB; **Search all missing** searches each title still missing something, one every 20 seconds so
  indexers' limits hold; **RSS now** reads the indexers' newest releases at once.
- **A title's page** (click its poster; Esc or the arrow goes back) has its switches and choices (below), its
  **Files** (quality, size, missing ones marked; Play and Show in folder), a series' **Seasons** newest first (each
  season monitored, partly or not, how many aired episodes are here, a season search, and its episodes with their
  status, switch and search), a search of the indexers by hand (a movie in one go; a series by season, **Whole
  season** for packs, or by episode), and its **History** of grabs and imports, where a failed release that was
  blocked can be unblocked.
- **Results** come in as each indexer answers, best first: those that match what you asked for (by title, including
  TMDB's other names for it, year, season and episode), torrents with seeds before those without, then quality (2160p
  before 1080p, then Remux, Bluray, WEB-DL, WEBRip, HDTV), PROPER and REPACK, and seeds. Each shows its quality, size,
  seeds, indexer, age and group; those that don't match are hidden, with why, until you show them. Release names are
  read with rules from Radarr and Sonarr.
- **Grab** sends a torrent to the download client (`downloads`): its magnet, or the .torrent fetched through Prowlarr
  or Jackett. Only torrent indexers are searched; Prowlarr's Usenet ones too in builds with `usenet` (below). Jackett
  has no Usenet indexers, so Usenet needs Prowlarr. `config.ini`'s `[voa]` keeps `manager` (`prowlarr` or `jackett`)
  and the manager's address and key as `prowlarrUrl` and `prowlarrKey`, whichever it is.
- **Import.** Set a Movies and a Series folder in **Settings → VOA**. When something VOA grabbed has downloaded, it
  goes there, named as Radarr and Sonarr name things: `Movies/Title (Year)/Title (Year) WEBDL-1080p.mkv`,
  `Series/Title (Year)/Season 01/Title (Year) - S01E02 - Episode Name WEBDL-1080p.mkv`. A season pack is split into
  its episodes; samples stay behind; subtitles come along, renamed the same. Each file is a hardlink of the download
  where the disk allows, so it keeps seeding with no extra space, and a copy where it doesn't. It's linked to its
  title, so Play on its page plays it. A title's **History**, on its VOA page, shows what was grabbed and how its import went.
  Without the folder set, a finished download waits and is imported once it is. An import cut short by quitting or a
  crash runs again at the next start. A file already at the name VOA would use is left alone unless VOA put it there:
  if it's the same size it's linked as it is (and stays yours: an upgrade never deletes it), if not the import fails
  and that release isn't grabbed again. A file VOA did put there is replaced by an upgrade at the same quality.
- **An existing library.** **Import existing movies** (or series), under **Add**, reads the folder, matches each entry to TMDB by
  name and year, and lists them: sure matches can be added together, the rest one by one after a look. Added ones
  join VOA's list and are linked where they are; nothing moves. The folder is read without holding up the window, and
  an empty one says so.
- **Quality profiles and custom formats**, as in Radarr: a profile is the qualities wanted (worst to best), the one
  that's good enough (the cutoff), whether to upgrade, and how custom formats score with a minimum score; a custom
  format is a named set of conditions on a release (its name or group matching a pattern, its resolution, source,
  codec or HDR; each can be required or turned around). Any, HD and Ultra-HD come built in. Edit them in
  **Settings → VOA** or in `~/.cinevale/voa-profiles.json`. Each title has its profile, picked on its VOA page;
  search results show each release's score and, when turned down, why.
- **Monitored titles** (on when added; a switch on their page) are looked after by VOA itself: a title is searched as
  soon as it's added (a series season by season), and every 15 minutes the indexers' newest releases are read for
  anything a monitored title still wants: a movie without a good enough file, each aired episode of a series without
  one, or a whole season's pack when none of it is there. The best release its profile takes is grabbed, and upgrades
  follow until the cutoff; an upgrade's import replaces the file VOA put there before (never one you put there).
  **Search now** looks again at once. The **backlog** finds what a new-releases feed never shows (a release out
  before the title was added, an old season): every 10 minutes the monitored title searched longest ago is searched
  in full again, one title at a time so indexers' limits aren't spent at once, and none sooner than a day after its
  last search by any means. A big list comes round in turn (about 144 titles a day); when each title was last searched
  is kept in `library.db`, so the round carries on after a restart.
- **What to monitor** (series), as in Sonarr: **Monitor** on a series' VOA page picks **All seasons** (every episode,
  aired and to come), **Latest season on** (its latest season with an aired episode, and every season after it) or
  **Future episodes** (only what airs from the day it's set). The choice is fixed when made, so "latest" and "future"
  don't move as time passes; a season pack is grabbed only for a season wanted whole. Changing it searches at once.
- **Minimum availability** (movies), as in Radarr: **Grab from** on a movie's VOA page says when it may be grabbed:
  **Released** (the default: once it's out to watch at home, digital, disc or TV, so cinema recordings aren't taken),
  **In cinemas** or **Announced** (any time). The dates are TMDB's release dates, the earliest in any country, fetched
  with the title and kept 12 hours. With no home date known, 90 days after the cinema date stands in; a film TMDB has
  no dates for isn't held back. A monitored movie that hasn't reached it shows **Waiting for its release**, and is
  grabbed by the 15-minute feed or the backlog once it has. A download with nobody to download from for 30 minutes is dropped, its release
  never grabbed again, and the next best taken. A grab whose torrent is gone from the download client for as long
  (removed there, or lost) is marked failed, saying so, instead of "downloading" for ever; its release isn't blocked. All of this runs while Cinevale is open, from the moment it starts,
  whatever is on screen: you don't need to open VOA, and it carries on while a video plays (full screen or in the
  small player). Closing the window doesn't stop it (see Downloads); it stops when Cinevale quits and picks up where it left off at the next start.
- **Anime and daily shows.** Releases numbered straight through (`[Group] Show - 12`, batches `01 ~ 12`) are placed
  by TMDB's "Absolute" episode group or, without one, by counting aired episodes; releases named by air date
  (`Show.2026.12.26`) by TMDB's air dates. A series is taken for anime when TMDB has it as Animation from Japan; the
  **Anime** switch on its page changes that. Anime is also searched as its indexers name it ("Title 12"). **Other
  names** on a title's page are names releases use that TMDB doesn't know (a fansub group's romanization, say
  "Sousou no Frieren"): they count like its title in searches, RSS and imports. A name carrying two titles
  ("Romaji (English)", "A | B") matches either.
- **Local clients only.** VOA imports only from a download client on this computer: with qBittorrent on another one,
  Downloads still works, but imports fail ("qBittorrent is on another computer"), and the same for one in a container
  that saves under other paths ("The files aren't on this computer"). A download the client says is a whole disk or
  your home folder isn't imported either. Prowlarr indexers set to "Redirect" work: Cinevale follows the redirect to the
  indexer's .torrent itself.
- What you search for and download is up to you and the law where you live. Prowlarr's and Jackett's links carry their API key, so
  Cinevale never shows, logs or shares them; the key is kept in `config.ini`, like the TMDB key.

## Usenet (`usenet`, with `voa`, experimental)

Off unless asked for: without it VOA searches only torrent indexers, and none of this is in the build.

- Your Prowlarr's Usenet (Newznab) indexers are searched alongside its torrent ones, and their results show as NZB.
- **Grab** fetches the .nzb through Prowlarr and hands it to your own **SABnzbd** (its API key) or **NZBGet** (its
  login), set up in **Settings → VOA → Usenet client**. Cinevale has no Usenet client of its own: SABnzbd or NZBGet
  downloads the articles from your Usenet provider, repairs and unpacks them.
- VOA reads the client's history every 15 seconds: a finished job is imported like a torrent; a failed one shows why
  (in words, like "too much of it is missing from your news server"), is blocked and, for a monitored title, the next
  best is searched for. Settings says when the client can't be reached or turns the key down. Automation takes Usenet
  releases too once a client is set up.
- The client must run on this computer (Settings and `config.ini` take only a local address), because VOA imports the
  files it saves; there are no remote path mappings. Its key is kept in `config.ini` and never shown, even in errors.

## Tray (`tray`, experimental)

An icon in the tray (the menu bar on macOS), like a desktop app's, so Cinevale can run with its window closed and be
looked after from there.

- **Closing the window** hides it to the tray, in any build with `tray`: downloads, VOA and a TV playing from
  Cinevale go on. A video stops, unless you're in a room: then you stay in the room and in step with it, sound and all,
  or muted while the window is closed (Settings → Tray); the sound comes back with the window. The first time, a
  notification says Cinevale is still running.
- **The menu:** Open or Hide Cinevale; a line for each part running in the background, with its action: the downloads
  ("2 downloading · 3.1 MB/s · 1 seeding") with **Pause all downloads** or **Resume all downloads**, Usenet jobs
  downloading, VOA's last check or what it's importing, the TV that's playing with **Stop playing on the TV**, the
  room with **Leave the room**. Then shortcuts that open the window on **Downloads**, **Requests**, **VOA** and
  **Settings**, and **Quit Cinevale**, which ends the app. Each shows only in builds with its part. No playback
  controls. On Windows and Linux a click on the icon also opens the window.
- **Notifications** when a download finishes or VOA adds a title to the library (Settings → Tray can turn them off).
- **Start at login** (Settings → Tray), and, when it starts that way, stay in the tray without opening the window.
  This writes the one file Cinevale keeps outside its home, where the system looks for login items: a LaunchAgent
  (`~/Library/LaunchAgents/io.github.cinevale.cinevale.plist`) on macOS, `~/.config/autostart/cinevale.desktop` on Linux,
  the `Run` key on Windows. Turning it off removes it. An entry from before the rename (`org.openchief.openrave.plist`,
  `openrave.desktop`, or `OpenRave` in the `Run` key) is replaced by Cinevale's when it starts, and removed only once
  Cinevale's is written.
- Starting Cinevale again, or its Dock icon, opens the running copy's window, as without the tray; Ctrl+Q (Cmd+Q)
  quits too. GNOME shows tray icons only with the AppIndicator extension; a Flatpak build can't start at login this
  way.

## Rooms (`rooms`)

- **Invite codes.** Create a room and share its code (a long random code: copy and paste it). Anyone in the room can
  approve a join request (or only the host, if the room was created that way); the first to allow it lets them in.
  Requests wait in the room panel, so nothing pops up over what you're watching; you can hide one member's messages
  just for yourself.
- **Encrypted and authenticated.** Every link is Noise-encrypted, and every member proves they know the room secret.
- **Host control.** Each install has its own key, and each room gets a key derived from it, so nobody can pass as
  another member. The host signs the room's rules: who may let people in, who may control playback, who's a member.
  The host can remove someone, end the room, or hand over; if the host leaves, the next member in line takes over,
  and nobody can take over while the host is still there: not by claiming the role, not with an election on an old,
  smaller list of members, and not by dropping and rejoining to look as if the host were gone. A member who tries while
  it can see the host is removed. Members who reconnect get straight back in.
- **Not with OpenRave.** The room protocol's names changed with the rename (each one's version went up), so Cinevale
  and builds from before it can't join each other's rooms or read each other's invite codes.
- **Limits on who gets in.** The host can make a new invite code (the old one stops working) or close invitations. Where
  anyone can let people in, each person the host let in can bring in up to 8 more, and removing someone removes
  everyone they brought in.
- **Synced playback.** Everyone opens their own copy of a video; the host's player is the room's clock and the
  others follow it to within a fraction of a second. If someone's player is buffering, the room waits for them.
  Without control you can still pause just for yourself; play catches you up with the room. Speed is shared.
- **Free play rooms.** Everyone watches the same thing at their own pace, with full control of their own player;
  **Sync to host** jumps you once to exactly where the host is.
- **Chat** with usernames, shown as `name (a1b2c3)` so lookalikes stay apart.
- **Sharing a title** (with `available` and `downloads`). A movie or an episode you have from a torrent (one VOA grabbed
  and filed, or one still in Downloads) has **Share to the room** in its title page's link menu, on the movie or on the
  episode; outside a room the same entry is **Copy magnet link** (the torrent's v1 hash and name, no trackers). Whoever
  may control playback may share: the host, or everyone in a room that lets everyone control. Members see a card in
  the room's messages with the title and file name, and **Add to collection**, or **You have it** when the very file
  (by its fingerprint) is linked already. With VOA set up (its Movies or Series folder picked), Add puts the title on
  VOA's list, unmonitored so VOA won't look for or upgrade to another release, and grabs that very torrent: VOA files
  it and links it. Without VOA it's a plain download, and once it's there the file with the shared size and
  fingerprint is linked to the title (a quit in between doesn't lose it). Either way the room can then watch it
  together, everyone on the same file, **without waiting for the download**: when the host plays the shared title, a
  member who added it but doesn't have it yet opens it as it downloads (the Downloads section above), and the room
  waits while their player reads ahead and whenever it reaches the download's edge. That uses the offers seen in this
  room (the torrent's ID comes from the offer, never from the host's playback state); someone who joins after the
  share has no offer, and opens the title only once it's downloaded and linked. Only the torrent's ID crosses the room,
  so members find peers through the DHT (on by default in Settings → Downloads), the sharer among them while it seeds. Files you linked by hand have no
  torrent behind them, so they have no Share entry.
- **Room dock:** on the right on desktop (resizable), next to the video, full screen on mobile. Toggle with the door
  button or <kbd>Ctrl</kbd>/<kbd>⌘</kbd>+<kbd>B</kbd>.

## Web videos (`web-video`)

- Off in Settings until you turn them on. Then the player also takes a video link, title pages get a **Watch
  trailer** button and can play the trailer behind their backdrop, and the control bar offers each viewer their own
  video quality. In a room, a link from whoever controls playback opens for everyone.

Web videos are **left out of the build by default** (build with `FEATURES=web-video` to include them), and even when
built in they're **off** until you turn them on; while they're off the app never contacts any video site. Turning them on in
Settings lets Cinevale look up a pasted link (or a title's trailer, as listed by TMDB) and stream it into the player.
The lookup runs in its own small process (`resolver/resolve.mjs`) and only ever handles a video's ID; rooms share that ID,
never a link. That process stays up while you use web videos, so only the first lookup pays for starting it, and it
closes itself after five idle minutes.

**Cinevale is not affiliated with, endorsed by or connected to any video site.** It is a general-purpose player.
Whether you turn web videos on, and what you watch with them, is up to you; you are responsible for using them in line
with the terms of the sites involved and the law where you live. Sites can change how they work at any time, so this
part may stop working without notice. If a site asks for a sign-in or a bot check, the player says so and offers to
open the video on the site instead.

To stay a light, steady visitor, the app keeps each lookup for three hours and reuses one session, in
`~/.cinevale/video`.

## Extensions (`extensions`)

Built with the `extensions` feature, Cinevale loads extensions from `~/.cinevale/extensions`. Each one is a folder
with an `extension.json`; Settings lists them, each with its own switch, and a new one stays off until you turn it on.
An extension can carry [mpv scripts](https://mpv.io/manual/master/#lua-scripting) (`.lua` or `.js`), which run inside
the player (subtitles, audio and picture tweaks, skipping, stats); a **video source**, which plays links from the
sites it names; and **UI** in QML: a control-bar button with its own popup, a panel in Settings, a library tab.

```
~/.cinevale/extensions/skip-intro/
  extension.json   { "name": "Skip intro", "description": "Jumps past openings", "version": "1.0",
                     "mpv": ["skip-intro.lua"], "controlsPlayback": true }
  skip-intro.lua
```

- Scripts load as the next video opens. mpv can't unload a running script, so one you turn off stays until you
  restart.
- `controlsPlayback: true` marks scripts that seek, pause or change speed. They aren't loaded for videos you open as a
  room member without control, where they'd fight the room's sync (a script loaded before you joined stays until
  restart).
- A video source is a Bare script, run as `source.mjs <link> <state dir>` for https links on its `hosts` (and their
  subdomains), that prints one JSON line: `{ "title", "video", "audio"?, "height"?, "qualities"? }` (https stream URLs,
  `audio` and `qualities` as in `resolver/resolve.mjs`) or `{ "error" }`. Paste a link in the player's link field and
  the first turned-on source for its host plays it. It plays only for you: rooms never share it. Its state dir,
  `~/.cinevale/extension-data/<folder>`, is its own to keep sessions or caches in. The `extensions` feature ships the
  Bare runtime for this.

  ```
  { "name": "My source", "source": { "script": "source.mjs", "hosts": ["example.com"] } }
  ```
- UI is QML loaded into the app, with these keys (any of them):

  ```
  "ui": { "button":   { "qml": "Panel.qml", "icon": "icon.svg", "tip": "My tool" },
          "settings": "Settings.qml",
          "section":  { "title": "Radio", "qml": "Page.qml" } }
  ```

  The button sits in the player's control bar and opens `Panel.qml` above it; `Settings.qml` shows under the
  extension's switch; `section` adds a library tab (with the `library` feature). A root item that declares
  `property var extension` gets `{ id, name, folder, dataDir }`; with `import Cinevale` it can use `Extensions.player`
  (position, paused, seek...) and `Theme` (an extension from before the rename has `import OpenRave`: change it to `import Cinevale`). UI loads and unloads as you flip its switch, no restart needed.
- Every file an extension names must be inside its own folder. Extensions run code in your player, and UI extensions run
  with the whole app's rights (files, network, your rooms): add only those you trust.
- Lua scripts need mpv's LuaJIT, which a build signed with the hardened runtime (`CODESIGN_ID`, `HARDENED=1`) blocks on
  macOS; JavaScript scripts work in every build.

## Sandbox (`sandbox`, experimental)

Being built, in stages. A media file made to exploit a decoder
(a crafted video, a subtitle, a font inside an MKV) should end up in a process that can't reach your files, Cinevale's
data or the network, instead of in Cinevale itself.

- **What's sandboxed so far:** casting a file on this computer (finding out what's in it, its subtitles, converting it
  for the TV) and cutting a finished recording. The player itself, streams from the network (live TV, web videos, links
  sent to a TV) and the room and lookup helpers come in the next stages; until then they run as before.
- **How:** a separate program, `cinevale-media`, next to the app (inside the app on macOS). Cinevale starts one for each
  job with a link to it and nothing else (no other open files, an empty environment). It finishes starting, locks
  itself down, checks the lockdown held (reading a system file, listing the root folder, a network connection and
  starting a process must all fail), and only then reads the file, through a handle Cinevale opened for it: it can't
  open anything by name. Cinevale reads its answers as untrusted (a fixed format, every length and value checked).
- **Per system:** macOS: a deny-by-default sandbox profile (`sandbox_init`), with the graphics card allowed for hardware
  encoding unless Strict. Linux: Landlock (Linux 5.13 or newer) for files, seccomp for system calls (no sockets, no
  starting or tracing processes, no signals to other processes), no new privileges. Windows: an AppContainer with no
  capabilities, a job object (one process, 4 GB) and process mitigations. Checked on macOS; Linux and Windows aren't
  yet checked (Settings says so on Windows).
- **Limits:** a helper over 4 GB of memory, without a heartbeat for 10 seconds, or whose work stops moving for 30 seconds
  (a decoder in a loop) is killed; Cinevale says the file was closed safely and carries on.
- **Settings → Sandbox:** what holds on this computer (found by starting a helper), **Strict: software decoding only**
  (no graphics card in any helper: more CPU, and converting for a TV then needs a software encoder, libx264 or
  OpenH264), and **Allow opening media without the sandbox** (off): where no sandbox works (an old Linux kernel),
  nothing is opened unless this is on. Saved in `config.ini`'s `[sandbox]` (`strict`, `allowUnsandboxed`).
- **The player's badge:** top left, under the header, while the controls show: **Sandboxed** (a green shield) when
  what plays is decoded in a helper, **Not sandboxed** otherwise; hover for what that means. For now it always says Not
  sandboxed, because the player itself isn't in a helper yet; it never claims more than is true.
- **Recordings:** the cut copy is written beside the recording under a new name each time and put in its place only
  once complete; the app itself no longer parses a recording.
- **What a broken-into helper can still do:** use CPU until it's stopped, talk to the graphics driver (not in Strict),
  and send Cinevale messages, which are checked. A kernel or driver exploit from inside it is beyond what a sandbox
  stops; Strict mode closes the driver path.

## Hooks (`hooks`, experimental)

For developers, not everyday use: tests and AI agents (through the `cinevale:hooks` skill in `skills/hooks/`) control
the running app over a local socket. They open files and links, press keys, click, read the app's state and take
screenshots, so a change can be checked the way a person would see it. The socket is on this computer only and needs
a token, and hooks never change your settings; still, anything running as you can drive the app while it's on, so
build it only for testing. The commands are in [build.md](build.md#controlling-the-app-hooks).

## Where data is stored

Cinevale was called OpenRave before, and kept its data in `~/.openrave`. At the first start after the rename, it moves
that folder to `~/.cinevale` in one rename: nothing is copied or deleted. It doesn't move it when `CINEVALE_HOME` is set
or `~/.cinevale` is already there. If OpenRave is still running (seen through its `instance.sock`, so only in builds
with downloads or the tray), Cinevale shows OpenRave's window and quits, as a second copy of Cinevale would: quit
OpenRave, then start Cinevale again. If the rename fails, Cinevale uses `~/.openrave` for that run, says why in its log,
and tries again at the next start. The Flatpak has a new id, so its old data stays in
`~/.var/app/io.github.openchief.OpenRave/.openrave`: move it to `~/.var/app/io.github.cinevale.Cinevale/.cinevale`
yourself.

Everything Cinevale saves lives in `~/.cinevale` (override with `CINEVALE_HOME`), readable only by you:
`config.ini` for settings (and which extensions are on), `library.db` for your favourites, linked files, VOA's list and its grabs,
and shared titles taken as downloads until their file is linked (`shared_downloads`) (only with
`library`; an older `favorites.json` is read into it once; beside it, SQLite's `library.db-wal` and `-shm`; VOA keeps
the newest 200 failed grabs and forgets a blocked release after a year), `instance.sock` while Cinevale runs (so a
second start shows the running one; in builds with downloads or the tray), `downloads/` for the built-in torrent client's state (each
torrent's resume data, and the session; only with `downloads`; the files themselves go to the download folder; with
the debug log on, `client.log` too), `voa-profiles.json` for VOA's quality profiles and custom formats (only with
`voa`; Prowlarr's and the Usenet client's keys are in `config.ini`), `node_priv_key.json` for your identity (keep it private;
deleting it makes you a new person to every room; only with rooms), `metadata/` for TMDB artwork, `video/` for recent
web-video lookups and their session (only once web videos are on), `iptv/` for the channel list and recent stream
checks (only with `iptv`), `extensions/` for your extensions and
`extension-data/` for what they keep. Rooms and chat are kept in memory only. The one exception is the tray's Start at
login, which puts a login item where the system looks for one (see Tray).

## Security notes

Invite codes are random and long, so nobody can guess one or work it out from what the network sees, and guests and
members prove the code to each other without sending it: someone without the code can't pose as the room or turn
guests away. A code can still be forwarded, so getting in the first time takes a person in the room clicking
**Allow** (only the host, if the room was created that way); join requests show a 12-character key so you can check
who is asking. If a code gets around, the host makes a new one.

A title shared in a room carries IDs only: its TMDB IDs, the torrent's v1 hash, the file's fingerprint, and a name
and title to show (cleaned like chat). Never a URL, a tracker or a path; both ends check every field, the core and the
app alike, and only whoever may control playback can share, at most a few titles every few seconds. Nothing is
downloaded until a member presses Add.

Downloads and VOA keep their keys (qBittorrent's login, Prowlarr's API key, SABnzbd's key or NZBGet's login) in
`config.ini`, readable only by you. Prowlarr's and SABnzbd's keys travel in their URLs, so VOA never logs those URLs
and hides the keys in any error it shows. Results from indexers are untrusted: a release can only point back at your
own Prowlarr or Jackett, and the names it brings are made safe before they become file names, so nothing can land
outside your library folders.

Answers from the network (indexers, download and Usenet clients, TVs, iptv-org, TMDB) are cut off once they're bigger
than Cinevale would ever read, as they arrive. Requests nobody clicked on (IPTV checks and logos) only go to public
hosts, a redirect's target checked by the address it resolves to. While casting, Cinevale's file server answers only
the TV, a few links at a time, and a TV keeps the address it was first heard from, so another machine can't answer in
its name. In a room, a link that hasn't proved it knows the room must do so within two seconds.
