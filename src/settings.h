#pragma once
// The user's settings: /data/beatsaber/cinema.ini (key = value, # comments). Created with empty values if missing.
// Read again on every settings_load, so edits apply without restarting the game. Any thread.

typedef struct Settings {
    char server[256]; // YTSucks base URL, without a trailing slash; empty: downloads are off
    char token[256];  // YTSucks access token; empty: no Authorization header
    int enabled;      // enabled = on | off (default on): off, no videos, previews or environment changes
} Settings;

#define CN_SETTINGS_PATH "/data/beatsaber/cinema.ini"

void settings_load(Settings *out);

// "enabled" as last read or set (cheap: for every frame and hook). Any thread.
int settings_enabled(void);
// Sets "enabled" and saves it in cinema.ini (only that line changes). Returns 0 on success.
int settings_set_enabled(int on);
