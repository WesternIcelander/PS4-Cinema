# Bundled video configs

`configs.json` is copied unchanged from Kevga's Cinema for PC
(https://github.com/Kevga/BeatSaberCinema, `BeatSaberCinema/Resources/configs.json`, commit 9c8bcb8, 2024-12-23).
It is licensed under the GNU General Public License v3 (`LICENSE` in this folder), as is Cinema.

It lists video configs for maps that don't come with one: official songs by song name, custom maps by
`custom_level_<hash>`. The plugin builds it into `cinema.prx` (`src/bundled.c`), so the compiled plugin as a whole is
distributed under the GPL v3. The plugin's own source code is MIT (`../LICENSE`).
