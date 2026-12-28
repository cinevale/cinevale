# Cinevale

**A modular video player. Start with a fast, simple player and add only the features you want.**

Cinevale plays almost any video file or stream. Everything beyond that is a feature you pick when you build it: a
movie and series library, live TV, watching together with friends, playing on your TV, extensions and more. Pick none
and you get a clean, lightweight player; pick them all and you get a full media centre. What you leave out isn't
in the app at all, not even hidden.

> **Early days.** Everything below works, but it's young: expect rough edges.

> **Formerly OpenRave.** Your data moves from `~/.openrave` to `~/.cinevale` at the first start; rooms don't mix with
> builds from before the rename ([details](docs/features.md#where-data-is-stored)).

## The player

Always included. Plays almost any format, from a file on your computer or a link. Subtitles and audio tracks, speed,
aspect ratio and crop, full screen, keyboard shortcuts, and recording what you watch.

## Features you can add

| Feature | What it adds |
|---|---|
| **library** | A home screen to browse, search and keep Favourites. The features below marked 📚 live in it. |
| **movies** 📚 | Movies and series with posters, trailers and details from TMDB. Link a title to your own file and play it from its page. |
| **iptv** 📚 | Free live TV channels from around the world, on a TV-style screen. |
| **available** 📚 | Everything on this computer in one place: your linked movies and series, and your recordings. |
| **downloads** 📚 | *Experimental.* A torrent client: add a magnet link or a .torrent file, watch it download and seed, with speed limits, seeding, queue and network options. Built in, or through your own qBittorrent. Closing the window keeps it (and VOA) running; quit with Ctrl+Q. |
| **voa** 📚 | *Experimental.* Find movies and series on your own indexers (through your Prowlarr or Jackett), download them and file them into your library, like Radarr and Sonarr in one. It files only what it downloaded, never touches your own files, and imports only from a download client on this computer. Cinevale comes with no indexers. |
| **usenet** 📚 | *Experimental.* VOA's Usenet releases, sent to your own SABnzbd or NZBGet on this computer. Off unless you ask: VOA uses torrents only without it. |
| **requests** 📚 | *Experimental.* A round **+** on movie and series pages, the Discover hero and posters: VOA finds and downloads what you request, or waits for its release; a Requests page shows where each one is. Needs `voa`. |
| **rooms** | Watch together with friends, in step, peer to peer: no accounts, no servers. Invite with a code; chat included. Nobody can take over the room while its host is there. With downloads, share a movie or episode you have from a torrent: members add the very same file to their collection. |
| **cast** | *Experimental.* Play on a TV on your home network: Cast devices and DLNA smart TVs. |
| **web-video** | Play links from the video site, and trailers on title pages. Off until you turn it on. |
| **tray** | *Experimental.* A tray (menu bar) icon, like a desktop app's: close the window and Cinevale runs on, with downloads, VOA, a TV or a room showing there; shortcuts to Downloads, Requests, VOA and Settings; Quit; start at login. |
| **extensions** | Add-ons you write or install: player scripts, new video sources, extra buttons and pages. |
| **hooks** | *Experimental, for developers.* Lets tests and AI agents drive the running app: open things, press keys, take screenshots. Not for everyday use. |

## Build it

Cinevale is source only: there are no downloads, so you build it yourself. One command does it. It asks which
features you want, then builds.

```sh
make build
```

This builds for the system you're on: an app and a `.dmg` on macOS, a `.tar.gz` on Linux, a `.zip` on Windows. It
uses that system's build tools, checks what's missing and offers to install it.

For Linux and Windows there's also a way with nothing to install but [Docker](https://www.docker.com), on any system
(macOS apps can only be built on a Mac):

| Run | You get |
|---|---|
| `make linux` | a Linux AppImage: one file that runs anywhere |
| `make flatpak` | a Linux Flatpak |
| `make windows` | a Windows zip with `cinevale.exe` |

## Learn more

- **[docs/features.md](docs/features.md)**: everything each part does, where your data is kept, and security notes
- **[docs/build.md](docs/build.md)**: building in detail, on every system, and the build options
- **[docs/development.md](docs/development.md)**: for people changing the code: project layout and tests
- **[CONTRIBUTING.md](CONTRIBUTING.md)**: how to report a bug, suggest an idea or send a change

## License

[GPL-3.0](LICENSE). Published as source code only.

Cinevale is a general-purpose player and is **not affiliated with any video site**. Web videos are left out unless you
build them in, and off until you turn them on; what you watch with them, and following the sites' terms and your local
laws, is up to you. More in [docs/features.md](docs/features.md#web-videos-web-video).

VOA comes with no indexers and suggests none: like Radarr and Sonarr, it searches only what you connect through your
own Prowlarr or Jackett, and what you download with it is up to you and the law where you live.

This product uses the TMDB API but is not endorsed or certified by TMDB.

Live TV's channel list comes from [iptv-org](https://github.com/iptv-org/api) (CC0). The streams belong to their
broadcasters; Cinevale only plays links that list publishes, and is not affiliated with iptv-org or any channel.

Third-party assets: [Phosphor Icons](https://phosphoricons.com) (MIT, `src/assets/icons/LICENSE-phosphor`) and
[Be Vietnam Pro](https://github.com/bettergui/BeVietnamPro) (SIL OFL 1.1, `src/assets/fonts/LICENSE-BeVietnamPro.txt`).
