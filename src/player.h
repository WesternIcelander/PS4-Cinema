#pragma once
#include <stddef.h>
// Gameplay playback: for a custom level with a video config and its video file, a screen plays the video in sync with
// the song (see player.c). Main thread only.

// Installs the game hooks (call from the bridge's ready callback). Returns the number that failed.
int player_install_hooks(void);
// Every frame (from the tick).
void player_tick(void);
// CustomMaps' custommaps_level_folder (API 3), once found; without it the folder comes from the song file's path.
void player_set_level_folder_fn(void *fn);
// The map folder (absolute path) of a BeatmapLevel through CustomMaps (API 3): 1, or 0 if it isn't a custom level or
// CustomMaps can't say.
int player_level_folder(void *level, char *out, size_t cap);
