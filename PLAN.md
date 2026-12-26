# PLAN: Cinema

## Goal

Maps with a `cinema-video.json` (or BeatSaberTheater's `theater-video.json`) play their video on a screen in the
environment on PS4, in sync with the song, as the PC mods Cinema (github.com/Kevga/BeatSaberCinema) and its
successor BeatSaberTheater (github.com/BeatSaberTheater/BeatSaberTheater) do.

The PS4 can't run yt-dlp, so videos come from a **YTSucks** server (github.com/WesternIcelander/YTSucks): a
self-hosted service around yt-dlp that returns a finished MP4.

## Status (2026-12-19)

| Part | Status |
|---|---|
| Repository | ✅ Submodules (bridge, CustomMaps), CLAUDE.md, PS4 lock hook, plugin skeleton that builds |
| Recon (step 1) | ✅ 2026-12-19: VideoPlayer plays MP4 files on PS4, 90 fps in VR with 1080p; the screen shader is solved (below) |
| Downloader (step 2) | ✅ 2026-12-19: downloads from YTSucks on the console, resume, errors (below) |
| Gameplay playback (step 3) | ✅ 2026-12-19: video in sync in levels, 90 fps in VR (below) |
| Placement and environment (step 4) | ✅ 2026-12-19: placement, curvature, environment changes and `environmentName` on the console, checked in VR with Siggi; transparency, bloom and colour blending not possible (below) |
| Menu (step 5) | ✅ 2026-12-19: level detail panel (Download/Cancel/Retry), video preview and settings dialog, tested in FPFC and checked on screenshots; the offset tweak moved after the release (below) |
| Additional screens (step 6) | ✅ 2026-12-19: `additionalScreens` as on PC, tested in FPFC with Drip and Toothless (below) |
| Bundled configs (step 7) | ✅ 2026-12-19: Cinema's 136 bundled configs (custom maps by hash, official songs by name), tested in FPFC (below) |
| Colour correction (step 8) | ⏭️ Skipped (Siggi, 2026-12-25): no game shader can do it (below) |
| Vignette (step 9) | ✅ 2026-12-25: `vignette` with vertex colours on a grid mesh, tested in FPFC (below) |
| Multiplayer (step 10) | ✅ 2026-12-25: fixed screen, no environment changes, tested in a BeatTogether lobby (below) |
| Plan | ✅ Agreed with Siggi 2026-12-19 (decisions below) |

## What we know

### The PC mods (read 2026-12-19)

- **Config lookup** (Cinema): `cinema-video.json` in the map folder, then legacy `video.json` (MVP), then playlist
  `customData.cinema`, then configs bundled with the mod. Theater reads `cinema-video.json` if present, else
  `theater-video.json`; same format.
- **Config fields** (`VideoConfig.cs`): `videoID`, `videoUrl`, `title`, `author`, `videoFile` (file in the map
  folder; `.mp4` added if missing), `duration` (s, display only), `offset` (ms), `playbackSpeed` (multiplier),
  `loop`, `endVideoAt` (s, fade over the last second), `configByMapper`, `bundledConfig`, `transparency`,
  `screenPosition`, `screenRotation`, `screenHeight`, `screenCurvature`, `curveYAxis`, `screenSubsurfaces`, `bloom`,
  `disableDefaultModifications`, `environmentName`, `forceEnvironmentModifications`, `allowCustomPlatform`,
  `mergePropGroups`, `colorBlending`, `colorCorrection` {brightness, contrast, saturation, hue, exposure, gamma},
  `vignette` {type, radius, softness}, `environment[]` (object modifications: name, parentName, cloneFrom, active,
  position, rotation, scale), `additionalScreens[]`, `userSettings`. Unknown fields must be ignored (README examples
  have `formatVersion`, `disableBigMirrorOverride`).
- **Sync:** the clock is the game's `AudioTimeSyncController` audio time. Video time =
  `songTime * playbackSpeed + offset / 1000` (negative offset: the video starts later). Cinema adds a fixed
  0.0667 s in gameplay because the video lags. Video speed = song speed modifier × `playbackSpeed`. Pause/resume
  follow the game's pause. Drift: hard seek when the error exceeds 0.3 s (or the song time jumps by more than
  0.3 s), not within 0.5 s of the video's end; no rate nudging.
- **Placement:** default screen (solo) at (0, 12.4, 67.8), rotation (-7, 0, 0), height 25, width = height × aspect.
  Per-environment defaults in `Placement.cs` (e.g. Linkin Park (0, 6.2, 52.7) height 16; Weave (0, 1.5, 21)
  height 4.3; BTS (0, 12.4, 80) height 25; and nine more). Menu preview: (0, 4, 16), height 8. Config fields
  override these. Curvature is automatic unless the config sets it.
- **yt-dlp:** H.264 (`avc1`) video + AAC audio, capped at 1080/720/480 by a user setting.

### YTSucks (read 2026-12-19)

- FastAPI server in Docker. Auth: `Authorization: Bearer <token>` (or `?token=`).
- `GET /download?vid=<YouTube ID>&quality=<360|720|1080|…>` blocks until the MP4 is ready and returns its bytes.
  For progress: `POST /api/jobs` / `GET /api/video?vid=…&download=true&stream=true` (NDJSON), then
  `GET /api/jobs/{id}/file`. Also `/api/info` (metadata) and `/api/search` (YouTube search).
- Output: one MP4 with video and audio, stream-copied (never re-encoded). H.264 + AAC up to 1080p; above 1080p
  YouTube has no H.264, so it falls back to VP9. **We always ask for 720**, which gives H.264, the format the
  PS4's decoder is most likely to take.
- Files are cached on the server for 24 h (`RETENTION_HOURS`). No license file in the repo (we only call its API).
- **Server address and token are configuration, never defaults in code or git.** Siggi's own server is for his
  and our testing only, not for other users: its address lives in local, untracked config, the token in
  `token.txt` (excluded in `.git/info/exclude`). Released builds ship with no server set.

### The PS4 game

- `UnityEngine.Video.VideoPlayer` is in the IL2CPP code (TypeDefIndex 17863) with the full API: `url`, `source`,
  `renderMode`, `targetTexture`, `prepareCompleted`, `time`, `playbackSpeed`, `audioOutputMode`,
  `sendFrameReadyEvents`, … (RVAs 0x031E9690–0x031EBD70).
  The game itself plays video clips through `VideoPlayer` (`SongTimeSyncedVideoPlayer`, `VideoProjectionEffect`).

### Console tests (step 1, 2026-12-19; `src/recon.c`)

- **VideoPlayer plays a local MP4 by plain path** (`url` = `/data/beatsaber/CustomLevels/<folder>/<file>.mp4`,
  spaces and all; `source = Url`, `renderMode = RenderTexture`, `audioOutputMode = None`). No `file://` needed.
  Prepared in 0.3–0.45 s; 720p50 and 1080p24 (H.264 + AAC, the copied videos) both decode at full rate, no
  `errorReceived`. Created from C: `GameObject.CreatePrimitive(Quad)` + `AddComponent(VideoPlayer)`, all through
  `bridge_invoke` from the `MonoKernel.Update` tick (RVAs in `src/recon.c`).
- **Performance in VR (main menu):** 90 fps (11.1 ms per frame) with no video, with 720p and with 1080p; no extra
  frame drops while playing. Preparing a video costs one hitch (one frame of about 55 ms): prepare before the
  song starts, never mid-song. Gameplay is still to measure (step 3).
- **Bloom:** Beat Saber uses the framebuffer alpha as bloom strength. Shaders that write alpha 1 (`Unlit/Texture`,
  `Standard`, `Legacy Shaders/Diffuse`, `UI/Default` as is) turn the screen glowing white. **`UI/Default` with
  `_ColorMask` = 14 (RGB only)** shows the video correctly (Siggi checked in the headset). `Shader.Find` only finds
  the built-in shaders; the game's own (`Custom/CustomUI`, `Custom/SimpleLit`, …) must be taken from
  `Resources.FindObjectsOfTypeAll(Shader)`. Their property lists are in the recon log, if we need more control
  (e.g. `Custom/CustomUI` has `_BlendSrc`…, fog and edge fading).
- **HTTPS from a plugin works on this console:** BeatSaverDownloader's `src/https.c` (libSceHttp/libSceSsl, extra
  root certificates incl. ISRG/Let's Encrypt, date checks on). Step 2 starts from it.
  (NV12) into a texture with a small YUV→RGB step. Much more work; only if needed.

## Decisions (Siggi, 2026-12-19)

1. **The PS4 makes the requests itself.** The plugin downloads videos from YTSucks on the console; no PC step.
2. **Quality: 720p.** Downloads always request `quality=720`; there is no option to download 1080p. A video that is
   already in the map folder plays up to 1080p. **Above 1080p is blocked** (not played; logged and shown as
   unsupported), with no setting to allow it: whoever wants it can change the code and build it themselves.
3. **Maps without a `videoID`** can't be fetched from YTSucks with an ID, so their videos are copied to the console
   by hand. Done 2026-12-19, see "Console library" below.
4. **First version:** steps 1–10, then the release (step 11). Siggi changed this on 2026-12-19: first it was steps
   1–5, then steps 1–6 with one "Later" step, which Siggi split into steps 6–9; on 2026-12-25 multiplayer moved
   before the release (step 10). Environment changes belong to step 4.
5. **It will be released.** Siggi's YTSucks server is private: other users run their own. No server address or
   token in code, git or release builds; the README explains how to set up YTSucks and configure the plugin.
6. **Plain HTTP is allowed** for the YTSucks server (Siggi, 2026-12-19): some users run it on their LAN, where
   HTTPS would be a pain. The plugin uses the address in `cinema.ini` as given; with `https://` the certificate is
   always checked. The README should say that over `http://` the token is sent unencrypted, so plain HTTP is only
   for a server on the home network.

## Console library (2026-12-19)

- The console's `/data/beatsaber/CustomLevels/` had the maps but none of the Cinema configs or videos. Copied all
  169 `cinema-video.json` from the PC library (every one of those map folders exists on the console).
- 10 configs have no `videoID`. Copied the 7 whose video is in the PC library (all H.264 + AAC MP4; six 1920×1080,
  one 1280×720; some have extra subtitle/`gpmd`/text tracks, which the player must ignore):
  `39383`, `39a98`, `39c6c`, `3a272`, `3a7ac`, `3af78` (Hazbin Hotel songs: no `videoUrl` either) and `3da61`
  (has a `videoUrl`). The other two, `41a10` and `41bc6`, have only a YouTube `videoUrl` and no file: the
  downloader must take `videoUrl` too (YTSucks' `url=` parameter), not only `videoID`.
- The other 62 videos in the PC library were not copied: they have a `videoID`, so the plugin fetches them.
- Configs are not always strict JSON: `1656c (MONTERO …)` has a trailing comma (accepted by Newtonsoft on PC). The
  parser must tolerate trailing commas, a BOM and CRLF line endings.

### Downloader (step 2, 2026-12-19)

- `src/download.c` (thread, queue, status per map folder for the menu), `src/https.c` (generic GET/POST with
  headers; setup and root certificates from BeatSaverDownloader), `src/settings.c` (`cinema.ini`: `server`,
  `token`; created empty if missing, read again before each download), `src/videoconfig.c` (config reader).
- **Tested on the console with Siggi's server:** by `videoID` (Butterfly, 24.7 MB in 37 s: about 0.65 MB/s), by
  `videoUrl` (Drip), video already there (ABCD: skipped), resume of a 2 MB `.part` with a UTF-8 (Japanese) file
  name (20fd6: same MD5 as the server's file), MONTERO's config with a trailing comma, no server set, and an
  unavailable video (error_type `unavailable` → "The video is unavailable or private").
- **YTSucks API as used:** `POST /api/jobs` `{"vid"|"url": …, "quality": "720"}` → job `id`; poll
  `GET /api/jobs/{id}` each second (`status` queued/downloading/processing/done/error, `progress` 0–100,
  `error_type`, `file_url`); `GET file_url` with `Range` (206) to resume. Missing job: 404 `{"detail": …}`.
  From Siggi's LAN a wrong token was still accepted (probably an `allow` rule in the server's access.txt), so the
  401/403 message is untested.
- **CustomMaps' `json.c` rejects trailing commas:** `videoconfig.c` strips trailing commas and comments first.
- **File name without `videoFile`:** the title, else the video ID, else `video` (+ `.mp4`; Windows-forbidden
  characters → `_`). Not checked against what Cinema does on PC.
- For development: folder names written to `/data/beatsaber/cinema/download-request` (one per line) are queued.
  The step 1 test runs only if `/data/beatsaber/cinema/recon` exists.

### Gameplay playback (step 3, 2026-12-19)

- `src/player.c`: `GameplayCoreInstaller.InstallBindings` (pre) finds the level's folder with CustomMaps'
  `custommaps_level_folder` (API 3; older CustomMaps: the folder of `FileSystemBeatmapLevelData._audioClipPath`)
  and checks for a config and its video file. `AudioTimeSyncController.Start` builds the screen and prepares the
  video while the level loads (0.2–0.45 s); `OnDestroy` removes it. Each frame (once per `Time.frameCount`) the
  video follows `_songTime`/`_state`/`_timeScale`. `src/screen.c`: quad, `UI/Default` + `_ColorMask` 14, VideoPlayer
  into a RenderTexture of the video's size, the 1080p limit, brightness through the material colour.
- **Sync:** video time = song time × `playbackSpeed` + `offset`/1000 + 0.0667 s (Cinema's lag compensation); black
  before the video's start; seek when |drift| > 0.3 s. **The VideoPlayer clock runs about 1 ms/s slower than the
  song** (+23 ms after 23 s), which Cinema's 0.3 s threshold would let grow to ~0.25 s over a song. So past 50 ms
  of drift the video plays ±2 % faster/slower until it's back under 10 ms: drift then stays under 40 ms, no seeks.
- **Tested on the console in FPFC:** Butterfly (offset −2440 ms: video starts at song 2.38 s; drift 5–40 ms over
  140 s, also with Super Fast Song ×1.5), ABCD (offset +120 ms: starts at once; 0.2 s ahead after the first seek,
  corrected in ~6 s), pause/resume, restart (screen rebuilt), quit, level failed. Fade at the end, `endVideoAt` and
  `loop` are in the code but untested.
- **VR run with Siggi (2026-12-19):** ABCD (1280×720) and Respectless (1920×1080), played in the headset. Steady
  90 fps: 900 frames per 10 s, average 11.12 ms, 0–2 frames over 13 ms per 10 s. One 60–70 ms frame in the
  first 10 s of each level (when the video starts or the level begins; not traced) and a 0.2 s frame when a level
  ended (the game's transition). Drift stayed at 0–20 ms through both songs.
- **End of song:** the clock stays "playing" with its time stopped while the level finishes, so the video ran on
  and was seeked back 0.3 s just before the results. Fixed: a song time that hasn't moved for 0.1 s counts as
  paused. Not yet checked on the console (needs a level played to its end).
- For tests: `/data/beatsaber/Playlists/cinema-test.bplist` on the console lists the six maps with videos; with
  FPFC the Solo → All Songs search reaches them (`click` the on-screen keyboard's letters).

## Architecture

1. **`cinema.prx`** (this repo) on the console:
   - Finds the config for the selected custom level (through CustomMaps' API): `cinema-video.json`, else
     `theater-video.json`. Reads it with CustomMaps' `json.c`, tolerant as above; unknown fields ignored.
   - Plays `videoFile` from the map folder with Unity's `VideoPlayer` into a `RenderTexture` on a quad in the
     environment; video audio muted (`audioOutputMode = None`). Refuses videos taller than 1080 or wider than
     1920 (checked from `width`/`height` once prepared, or from the MP4 header before that).
   - Syncs to `AudioTimeSyncController` as Cinema does; follows pause, resume, restart, fail, practice speed.
   - Stays harmless without CustomMaps, without a config or without the video file.
2. **Downloader** (in `cinema.prx`): calls the user's YTSucks server over HTTP(S) (`libSceHttp`/`libSceSsl`) with
   `Authorization: Bearer <token>`: `vid=<videoID>` or `url=<videoUrl>`, always `quality=720`. Starts a job
   (`POST /api/jobs`), polls `GET /api/jobs/{id}` for progress, then streams `GET /api/jobs/{id}/file` into
   `<map folder>/<videoFile>.part` and renames it when complete. One download at a time, in a background thread.
   - Settings in `/data/beatsaber/cinema.ini`: `server = ` and `token = ` (both empty by default: no download button
     until set), plus playback settings. For our tests the ini on the console holds Siggi's server and the token
     from `token.txt`; that file is never committed.
   - Videos download only when the player presses Download (as on PC), never automatically (Siggi, 2026-12-19).

### Placement and environment (step 4, 2026-12-19)

- **Screen:** `src/player.c` picks Cinema's placement (solo default, or per environment from `Placement.cs`), then
  the config's `screenPosition`/`Rotation`/`Height`/`Curvature`/`Subsurfaces`/`curveYAxis`. `src/screen.c` builds
  Cinema's curved mesh (`CurvedSurface`): automatic curvature = the arc of a circle through the origin, 32 segments.
- **Environment:** `src/environment.c`, 3 frames after `AudioTimeSyncController.Start`: the objects of the
  environment's scene, GameCore and StandardGameplay (scene handles from `SceneManager.GetSceneByName`; `Scene.name`
  through runtime_invoke returns ""), then as Cinema: the config's clones, Cinema's default changes per environment
  (unless `disableDefaultModifications`), the config's `environment[]`. Listing 2–2.4 k of ~9 k objects takes
  16–46 ms, the changes 1–15 ms (while the level loads). Without a video, only with `forceEnvironmentModifications`.
  With `/data/beatsaber/cinema/dump-env` present, each level writes its object list to `cinema/env-<environment>.txt`.
- **`environmentName`:** `StandardLevelScenesTransitionSetupDataSO.InitEnvironmentInfo` (post): if the map's video
  file is there, `targetEnvironmentInfo` becomes the config's environment (same environment type only).
- **Start of the video:** a seek in the frame the video first plays is ignored (the video then ran from 0 and was
  seeked a second later). The screen now stays dark until the video is in sync. Seeks land on keyframes, up to
  ~0.6 s off. They aim 0.6 s ahead, and a video that is ahead pauses until the song catches up (up to 2 s), so no
  seek loop.
- **Tested on the console in FPFC:** Poison 39383 (LinkinPark: 8 default changes, flat screen in the tunnel's end,
  in sync 2 s after the start), ABCD (BTS, curved 31.5°), MONTERO (BigMirror), Pastel Rain (map Panic, config
  BigMirror: loaded in BigMirror), Chain My Heart (29 config entries with 3 clones: 3 + 19 default + 51 config
  changes, every name found), TAKE (Monstercat, 32 entries, `disableDefaultModifications`: 77 changes). Drift
  0–35 ms. Mope Mope (`environment[]`, BigMirror) needs Noodle Extensions, which isn't on PS4 yet.
- **Transparency and colour blending:** Cinema's default draws the screen soft-additively (`OneMinusDstColor, One`:
  lights behind show through dark parts of the video). That needs blend factors as material properties.
  `Custom/CustomUI` has them (`_BlendSrcFactor`…; recon: `/data/beatsaber/cinema/recon` + `recon-shaders` logs the
  game's shaders and their properties), but on a plain mesh it drew nothing or black (tried: a new material, a copy
  of `UINoGlow` without its `ETC1_EXTERNAL_ALPHA` keyword, vertex colours, ImageView's TEXCOORD1/2). So the
  screen stays `UI/Default`, opaque, as Cinema with colour blending off. `transparency: false` (Cinema's black body
  behind a see-through screen) is ignored: with the opaque screen the body was only a 0.5% black edge, which Siggi
  didn't see in VR (YY, 2026-12-19); removed.
- **Bloom:** not done. Beat Saber's bloom on PS4 comes from the framebuffer alpha, and alpha over the screen also
  lifts the video's blacks to grey. A glow layer writing alpha 0.15 × √`bloom` (2026-12-19): Siggi saw no glow in
  VR, only Chain My Heart's (`bloom` 2) black background turning grey. Removed; the config's `bloom` is ignored.
- **VR run with Siggi (2026-12-19):** YY, Pastel Rain, Hell Is Forever, Poison (Linkin Park), Chain My Heart, TAKE
  (twice, once restarted). Siggi: "I haven't noticed anything wrong." 90 fps throughout (avg 11.12 ms per 10 s;
  a 190 ms frame as the first level of the session began, otherwise ≤ 75 ms at level starts). Videos in sync within
  2 s of the start. The end-of-song stall detection (step 3) worked at every song's end.

### Menu (step 5, 2026-12-19)

- **Level detail panel** (`src/menu.c`, as Cinema's `LevelDetailViewController`): after
  `StandardLevelDetailView.RefreshContent` (CustomMaps hooks it too; the detour chains), a copy of the ActionButtons
  row ("CinemaPanel": the Play button's copy as our button, a copy of its text as the status line) at 70 %, raised
  8.3 units into the gap between the difficulty row and Practice/Play (LevelDetail's VerticalLayoutGroup doesn't move
  its children). Texts as on PC: "Video available" + Download Video, "Preparing download (n%)" / "Downloading (n%)" +
  Cancel, the error + Retry, "Video ready!". No panel for built-in levels, maps without a config, or configs without
  a video ID/URL and no file; "Video available (no server set)" without a button if `cinema.ini` has no server.
- `download_cancel`: a queued download leaves the queue; a running one stops at the next poll or write (the
  `.part` file stays, so the next Download resumes).
- **Tested in FPFC (2026-12-19):** Aria Math (11f8e): Download → server job → Cancel at 53 % → Download again →
  saved (58 MB) → "Video ready!", no button. Measured in world space: difficulty row 0.62–0.86 m, our button
  0.45–0.61 m, Practice/Play 0.21–0.45 m. Screenshots (FPFC, 2026-12-19): the panel fits between the difficulty row and Practice/Play, the preview plays behind the level list, the dialog reads well. The status colours needed `TMP_Text.color` (0x02D361F0): TMP ignores `Graphic.color`.
- **Video preview** (`src/preview.c`): selecting a level whose video is downloaded prepares a screen at Cinema's menu
  placement ((0, 4, 16), 8 m high, automatic curvature). SongPreviewPlayer's private `CrossfadeTo` (0x01B487A0,
  every crossfade ends there): a non-default crossfade starts the preview, with the active channel's
  `AudioSource.time` as the clock; the default music (preview over, or back to the menus) hides it. A level start
  removes it. The sync core is shared with gameplay (`src/sync.c`, moved out of `player.c`).
- **Tested in FPFC (2026-12-19):** Aria Math: preview from 67.6 s, in sync 2.2 s after selection (drift +0.012 s),
  hidden when the menu music came back. ABCD: preview in sync at once; then the level played with drift −0.02 s
  (the shared sync unchanged), and the preview came back after the level.
- **Settings:** a "Cinema" button in CustomMaps' mod menu opens the main menu's own dialog
  (`MainFlowCoordinator._simpleDialogPromptViewController`): "Cinema is on/off", "Video server: set / not set (add
  yours to /data/beatsaber/cinema.ini)", buttons Turn off/on and Close. Saved as `enabled = on|off` in
  `cinema.ini` (only that line is rewritten). Off: no panel, no preview, no video or environment changes in levels
  (`environmentName` too: the map plays in its own environment). Tested in FPFC: off, kept after a restart, on again.
- **Left out:** Cinema's per-map offset tweak (on PC in its video menu, a tab beside the level list, which also
  searches YouTube and deletes videos). Siggi, 2026-12-19: leave it out for now (step 12).
- For development: with `/data/beatsaber/cinema/dump-ui` present, the level detail view's object tree (names,
  anchors, positions, components) and the rows' positions go to the log.

### Additional screens (step 6, 2026-12-19)

- As Cinema's `CreateAdditionalScreens`: one copy of the screen per `additionalScreens` entry, sharing its surface mesh
  and material (one video, one fade). Position and rotation are world space; unset ones keep the main screen's; a
  `scale` replaces the copy's local scale of 1 (Drip's 0.05 makes 1.75 m copies of its 35 m screen). Built when the
  video is prepared (`screen_set_copies`, `build_copies` in `src/screen.c`); in levels only, not in the preview (as
  on PC). At most 32.
- In Siggi's library 3 maps use it: Drip (41a10) and IYKYK (41bc6), two small screens at the player's sides, and
  Toothless Dancing Meme (38bcd), eleven unscaled ones.
- Tested in FPFC: Drip in KDAEnvironment showed both copies at the sides, in sync (drift +0.03 s), frame time as
  before (3.5 ms average). Toothless: all eleven placed as logged; its video is a "chroma keyed" cat on a dark
  background meant to be see-through, and the PS4 screen is opaque (step 4), so its three screens 1 m in front of
  the player are dark boxes that block much of the view. Not specific to step 6.
- Without `additionalScreens` (a test copy of the config, 2026-12-19) Toothless still shows one dark box 1 m to the
  right of the player: the main screen is at (1, 0.5, 1), 3 m tall. Seen from 3 m back, the cat dances on a dark grey
  rectangle. **Open:** Siggi checks the map in PC Cinema; ask Siggi what the check found.

### Bundled configs (step 7, 2026-12-19)

- **Licence** (Siggi, 2026-12-19): the plugin's source is MIT (`LICENSE`); `bundled/configs.json` is copied unchanged
  from Kevga's Cinema (commit 9c8bcb8) and stays GPL v3 (`bundled/LICENSE`, `bundled/README.md`). It is built into
  `cinema.prx` (`src/bundled.c`, `.incbin`), so the compiled plugin as a whole is distributed under the GPL v3.
- As Cinema's `GetConfigFromBundledConfigs`: a map folder without a config file gets the bundled one, if any. 136
  entries: 110 custom maps by `custom_level_<SongCore hash>` (CustomMaps' `custommaps_map_hash`, cached for the last
  16 folders; it took under 20 ms on the console), 26 official songs by song name (both packs and OST: Linkin Park,
  Imagine Dragons, Lizzo, Crab Rave…). All 110 custom maps are in Siggi's library, 93 of them without a config of
  their own.
- **Official songs** have no map folder: their video goes to `/data/beatsaber/cinema/OST/<song name>` (the
  characters Windows forbids and '.' become '_', as Cinema's `CinemaOSTVideos/<song name>`), made on the first
  download. The panel, preview, player and downloader take that folder like a map folder (the downloader accepts it
  as an absolute path, nothing outside the OST folder).
- Tested in FPFC: Feel Invincible (121f, no config of its own) showed "Video available", downloaded 20 MB and
  played in sync (drift -0.03 s). Crab Rave (official) did the same into the OST folder (31 MB) and played on its
  config's screen (40 m away, 15 m high) from video 35 s, in sync (drift -0.01 s). The bundled `colorCorrection`
  and `vignette` values wait for steps 8 and 9.

### Colour correction (step 8, skipped 2026-12-25)

- Cinema does `colorCorrection` (brightness, contrast, saturation, hue, exposure, gamma) in its own screen shader
  (shipped compiled in `bscinema.bundle`; no source in Cinema or BeatSaberTheater). The PS4 plugin can only use the
  game's shaders: all 65 loaded ones (menu and a level, listed 2026-12-19 with `Resources.FindObjectsOfTypeAll` and
  `Shader.GetPropertyName`) have nothing for saturation, contrast, hue or gamma. `UI/Default`'s tint could do
  exposure and brightness; `Custom/OverlayQuad` (a colour and blend factors) might do contrast by blending over the
  screen (untested).
- Usage: 34 configs have `colorCorrection` (18 bundled, 16 in Siggi's library), mostly saturation (28), gamma (22)
  and exposure (24), usually small tweaks (1.05-1.2). Siggi chose to skip the step rather than do exposure alone.

### Vignette (step 9, 2026-12-25)

- No game shader has Cinema's vignette, but `UI/Default` multiplies the video by the mesh's vertex colours and blends
  with their alpha (writing RGB only, so bloom stays off). With a `vignette` in the config the screen surface becomes
  a grid (at least 64 x 36, plus lines at the vignette's edges; `build_mesh` in `src/screen.c`) whose vertices carry
  it: alpha (see-through edges), or black edges when the config has `transparency: false` (where Cinema shows its
  black body). Copies (step 6) share the mesh; the menu preview gets it too. Without a vignette the surface is as
  before (Cinema's default 0.005 softness, its edge antialiasing, is left out).
- The curve: Cinema computes it in its compiled shader, so it follows the README: rectangular: `radius` the edge's
  distance from the centre (1: the screen edge), `softness` the fade inside it; elliptical (also "oval", "ellipse"):
  a rounded rectangle, radius 1 square corners to 0 a full ellipse. The fade is a smoothstep, interpolated linearly
  between grid lines.
- Library: 18 configs have one (4 with their video on the console). Tested in FPFC: MONTERO (elliptical 0.5) shows
  a rounded screen fading to see-through in the preview; TAKE (rectangular 0.95, transparency false) dark edges in
  the preview and in the level (69 x 41 grid, drift +0.03 s, frame time as before).

### Multiplayer (step 10, 2026-12-25)

- As Cinema on PC: in a multiplayer level the screen always uses Cinema's multiplayer placement (0, 5, 67), rotation
  (-5, 0, 0), height 17, whatever the config says; no environment changes, no additionalScreens (environment changes
  on PC), no environmentName (the solo transition only). The vignette stays. The lobby's song list has the same panel,
  download button and preview as Solo (as on PC).
- Telling it apart: `MultiplayerLevelScenesTransitionSetupDataSO.Init` has `InitAndSetupScenes` inlined, so the hook is
  on `GetOrLoadMultiplayerEnvironmentInfo` (0x01BF7550, called from Init only). It marks the next `InstallBindings`
  as multiplayer; the solo setup (`InitEnvironmentInfo`) clears the mark. Other players run
  `MultiplayerConnectedPlayerSongTimeSyncController`, not an AudioTimeSyncController, so the video follows the local
  player's song as in Solo.
- Tested in FPFC with BeatTogether and its own test server (a one-player lobby): Crab Rave (bundled config, OST video)
  played on the multiplayer screen in the MultiplayerEnvironment, drift +0.014 s; failing ends it ("level ended") and
  the results show; the multiplayer menu doesn't pause, nor does the video. After BeatTogether fixed its song info
  (2026-12-26), the custom song TAKE played there too (rectangular vignette, drift +0.02 s).

## Steps

1. ✅ **Recon on the console** (results above).
2. ✅ **Downloader** (2026-12-19, results above).
3. ✅ **Gameplay playback** (2026-12-19, results above): config parsing (both file names), a flat screen at the default solo placement, sync
   (offset, speed, 0.3 s resync, pause/resume/restart/fail), fade at the end / `endVideoAt`, `loop`, the 1080p limit.
4. ✅ **Placement and environment** (2026-12-19, results above): per-environment defaults from `Placement.cs`, config `screenPosition`/`Rotation`/
   `Height`, curvature (curved mesh), `bloom`, `transparency`; environment changes as Cinema makes them: its default
   moves and hides per environment (`EnvironmentController.cs`) and the config's `environment[]` modifications
   (Siggi, 2026-12-19); `environmentName`: a map's config environment is loaded only if the video plays; without the
   video (mod disabled, no video downloaded) the level plays in the map's own environment (Siggi, 2026-12-19).
5. ✅ **Menu** (2026-12-19, results above): video preview on the level-select screen (with song preview); in the level details "video available /
   missing / downloading n% / error" and a Download button above Practice and Play, as on PC (videos download only
   when the player presses it; Siggi, 2026-12-19); a settings page through `custommaps_add_menu_button`
   (enable; server and token shown as set or not).

Steps 6–9 were one "Later" step until Siggi split them and set this order (2026-12-19). No automatic downloads
(Siggi, 2026-12-19): only the Download button (step 5).

6. ✅ **`additionalScreens`** (2026-12-19, results above): the extra screens a config places around the environment.
7. ✅ **Bundled configs** for maps without one (2026-12-19, results above).
8. ⏭️ **`colorCorrection`**: skipped (Siggi, 2026-12-25; results above).
9. ✅ **`vignette`** (2026-12-25, results above).
10. ✅ **Multiplayer** (Siggi, 2026-12-25: before the release; it was after it; results above), as Cinema on PC (multiplayer
   placement (0, 5, 67), height 17, no environment changes). Needs CustomMaps to allow custom levels in multiplayer
   (it kept them off). A PS4-BeatTogether session works on the BeatTogether mod (multiplayer servers; 2026-12-25).
11. **Release (first version):** README with YTSucks setup (Docker, token) and `cinema.ini`.
12. **After the first release:** the per-map offset tweak (Siggi, 2026-12-19: "leave it out for now").
