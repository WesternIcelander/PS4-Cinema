#pragma once
// The user's settings: /data/beatsaber/cinema.ini (key = value, # comments). Created with empty values if missing.
// Read again on every settings_load, so edits apply without restarting the game. Any thread.

typedef struct Settings {
    char server[256]; // YTSucks base URL, without a trailing slash; empty: downloads are off
    char token[256];  // YTSucks access token; empty: no Authorization header
} Settings;

#define CN_SETTINGS_PATH "/data/beatsaber/cinema.ini"

void settings_load(Settings *out);
