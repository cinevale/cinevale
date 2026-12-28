# Cinevale

**A modular video player: a fast, simple player, plus only the features you choose.**

Pick features when you build it; what you leave out isn't in the app at all. *Early days: expect rough edges.*
Formerly OpenRave: your data moves to `~/.cinevale` at the first start.

## Always included

- The player: almost any file or link, subtitles and audio tracks, speed, crop, full screen, recording

## Optional features

- **library**: a home screen to browse, search and keep favourites
- **movies**: movies and series from TMDB, with trailers; link titles to your own files
- **iptv**: free live TV channels from around the world
- **available**: your linked movies, series and recordings in one place
- **rooms**: watch together, in step, peer to peer; share a title you have with the room
- **cast**: play on a TV on your network (Cast and DLNA) *(experimental)*
- **downloads**: a torrent client, built in or through your qBittorrent, and a room can watch a shared title while it downloads *(experimental)*
- **voa**: find and file movies and series through your own Prowlarr or Jackett *(experimental)*
- **usenet**: VOA's Usenet releases, through your SABnzbd or NZBGet *(experimental)*
- **requests**: request a title from its page and VOA gets it *(experimental)*
- **web-video**: play web video links and trailers, off until you turn it on
- **tray**: a tray icon; closing the window keeps it running *(experimental)*
- **extensions**: add-ons: player scripts, video sources, buttons and pages
- **sandbox**: media is opened in a locked-down helper with no network and no access to your files *(experimental; so far casting and recordings)*
- **hooks**: for tests and developers only *(experimental)*

## Build it

Source only: build it yourself. `make build` asks which features you want, then builds for your system (macOS,
Linux or Windows). `make linux`, `make flatpak` and `make windows` build in Docker instead.

## Learn more

- [docs/features.md](docs/features.md): what each feature does, where data is kept, security notes
- [docs/build.md](docs/build.md): building in detail, options and tests
- [docs/development.md](docs/development.md): project layout, for people changing the code
- [CONTRIBUTING.md](CONTRIBUTING.md): bugs, ideas and changes

## License

[GPL-3.0](LICENSE), source code only.

- Not affiliated with any video site; web videos are left out unless built in, and what you watch is up to you.
- VOA comes with no indexers and suggests none; what you download is up to you and your local laws.
- This product uses the TMDB API but is not endorsed or certified by TMDB.
- Live TV's channel list comes from [iptv-org](https://github.com/iptv-org/api) (CC0); streams belong to their
  broadcasters.
- [Phosphor Icons](https://phosphoricons.com) (MIT) and [Be Vietnam Pro](https://github.com/bettergui/BeVietnamPro)
  (SIL OFL 1.1); their licences are in `src/assets/`.
