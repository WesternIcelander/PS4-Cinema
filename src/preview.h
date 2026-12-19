#pragma once
// The video preview in the menu (step 5, see preview.c). Main thread only.

#include "videoconfig.h"

// The selected level's video (absolute path and config), or NULL: none (the screen goes).
void preview_select(const char *video_path, const VideoConfig *cfg);
// Removes the screen (a level starts).
void preview_stop(void);
// Every frame (from the tick).
void preview_tick(void);
// Installs the game hooks (call from the bridge's ready callback). Returns the number that failed.
int preview_install_hooks(void);
