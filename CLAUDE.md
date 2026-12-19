# CLAUDE.md

Cinema brings the PC mod Cinema to Beat Saber on PS4 (CUSA12878, patch 2.04): a map that comes with a
`cinema-video.json` plays its video on a screen in the environment, in sync with the song. GoldHEN plugin
`cinema.prx` (OpenOrbis C, the same setup as the other mods here). Siggi created this repo on 2026-12-19.

## Start here

- **`PLAN.md` has the agreed plan** (Siggi, 2026-12-19): decisions, steps and the console library state. Work
  through its steps in order and keep its status table current.
- **Code:** `src/main.c` starts the IL2CPP bridge and the downloader (`src/download.c`, step 2), hooks
  `Zenject.MonoKernel.Update` (per-frame tick) and the gameplay hooks (`src/player.c`: video in levels, step 3;
  the screen itself is `src/screen.c`, environment changes `src/environment.c`, step 4). Only if `/data/beatsaber/cinema/recon` exists, it runs the step 1 test
  (`src/recon.c`, plays two test videos in the main menu; kept as an RVA reference);
  the menu (step 5) is `src/menu.c` (level detail panel) and `src/preview.c` (video preview), the sync both use
  `src/sync.c`; `src/log.c` writes `/data/beatsaber/cinema.log` (read it over FTP). Build: `docker/build.sh SHARED=../Shared`
  → `bin/cinema.prx`.

## Background (checked 2026-12-19)

- **Map configs:** in Siggi's PC library, 169 map folders have a `cinema-video.json` and 69 have the video file
  next to it. Example (`11b04 (Butterfly - Ryger)`):
  `{"videoID": "xh67VWfRQU0", "title": …, "author": …, "videoFile": "<title>.mp4", "duration": 229,
  "offset": -2440, "bundledConfig": true, "transparency": true}`. On PC, Cinema downloads the video from
  YouTube (yt-dlp) into the map folder; `offset` is in ms. The full config format is in the PC mod's source
  (github.com/Kevga/BeatSaberCinema), not in `../Analysis`.
- **Unity's VideoPlayer works on PS4** (step 1, 2026-12-19): plays a local MP4 by plain path, 90 fps in VR with
  1080p. Draw it with `UI/Default` and `_ColorMask` = 14, or Beat Saber's bloom turns the screen white. Details in
  `PLAN.md` ("Console tests"); the test code is `src/recon.c`.
- **Getting videos to the console:** the plugin downloads them itself from a YTSucks server (see `PLAN.md`).
  Siggi's server is private (address and token never in git); released users run their own.
  On the console it's set in `/data/beatsaber/cinema.ini`. To test downloads without a menu, write map folder names
  to `/data/beatsaber/cinema/download-request`.

## Where things are

- PS4 game files: use only `../GameDump/CUSA12878-patch0/` (the `app0` files are the v1.00 base game). IL2CPP dump:
  `../Analysis/CUSA12878-2.04/il2cpp/redux/cs/il2cpp.cs` (RVAs); `il2cpp.json` has generic instances. File offset =
  VA + 0x4000 in `Media/Modules/Il2cppUserAssemblies.prx`. `../CustomMaps/tools/disasm.js <VA range>` disassembles.
- Decompiled PC sources: `../Analysis/PC-1.40.6/` (vanilla), `../Analysis/PC-1.40.8-mods/`.
- Custom maps: Siggi's PC library `D:\Software\BSManager\SharedContent\SharedMaps\CustomLevels`; the console has
  the same library in `/data/beatsaber/CustomLevels/` (check whether the videos are there too).

## The other mods

- **CustomMaps** (`../CustomMaps`, submodule `external/CustomMaps`) loads custom levels. Use its API through
  `external/CustomMaps/src/custommaps.h` (prx exports found with `custommaps_find`; a mod menu button with
  `custommaps_add_menu_button`). Its `json.c` is compiled in from the submodule. CustomMaps is unreleased, so its
  API can change without fallbacks: ask the CustomMaps session or Siggi for new interfaces, then move the submodule.
- Chroma (`../Chroma`), EnvironmentPorter (`../EnvironmentPorter`), BeatSaverDownloader (`../BeatSaverDownloader`)
  and FPFCMode (`../FPFCMode`, a first-person testing aid) are separate plugins with their own sessions.
- Map folders on the console also hold `256.jpg`, CustomMaps' scaled cover copy.

## Rules

- **No videos or game files in git** (`.gitignore` has the video extensions).
- **Licence** (Siggi, 2026-12-19): our source is MIT (`LICENSE`); `bundled/configs.json` is GPL v3 (from Kevga's Cinema,
  see `bundled/README.md`) and is built into the plugin, so the compiled plugin is distributed under the GPL v3.
- Python is not installed on this machine. Write helper scripts in Node (or PowerShell).
- In Git Bash, prefix `docker` commands with `MSYS_NO_PATHCONV=1`, or bind-mount paths get mangled.
- **The shared bridge:** the IL2CPP bridge, the detour and the Dockerfile live in the shared repo
  `goldhen-il2cpp-bridge` (submodule `external/goldhen-il2cpp-bridge`, working copy `../Shared`; see its README.md).
  Edit and commit in `../Shared`, then move the submodule (`git submodule update --remote`) and commit that here.
  Keep it free of project-specific code, and run its host test (`tests/host/run.sh`) after changing `hook.c`.
- **The plugin must not depend on FPFCMode.** It should load and stay harmless without CustomMaps too.
- **Commits:** commit when a step of the plan is complete, with a message naming the step, then push (Siggi: push
  after commits). Push `../Shared` first if the submodule moved.
- **Testing on the console** (PS4 MCP tools; the shared rules in `../CLAUDE.md` cover the PS4 lock, the queue and
  crashes): add `/data/GoldHEN/plugins/cinema.prx` to `/data/GoldHEN/plugins.ini` only while testing it until it is
  known to work. `fpfc.ini` is `enabled = auto` (Siggi's choice): set `on` for a test and put `auto` back. Quit test
  levels once checked; don't play them to the end.
- Custom scores must never be uploaded to PSN.
