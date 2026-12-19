#pragma once
// A map's video config: cinema-video.json (PC Cinema), else theater-video.json (BeatSaberTheater). Same format. Parsed
// as Newtonsoft does on PC: trailing commas and // or /* */ comments are accepted, unknown fields ignored. Any thread.

#include <stddef.h>

typedef struct VideoConfig {
    char video_id[64];    // YouTube ID, or ""
    char video_url[512];  // other link (videoUrl), or ""
    char video_file[256]; // file name in the map folder (always set, see videoconfig_load)
    char title[256], author[128];
    int duration;         // s, display only
    double offset_ms;     // video time = song time * playback_speed + offset_ms / 1000
    double playback_speed;
    int loop;
    double end_video_at;  // s of video time, < 0 if not set
} VideoConfig;

// Loads the config in `map_dir` (absolute path). Returns 0 on success; -1 if there is none; -2 if it can't be parsed
// (reason in err). video_file: the config's videoFile (".mp4" added if missing, characters Windows forbids replaced
// with '_', as Cinema does); without one, the title, else the video ID, else "video".
int videoconfig_load(const char *map_dir, VideoConfig *out, char *err, size_t errcap);

// Absolute path of the video file: map_dir/video_file.
void videoconfig_video_path(const char *map_dir, const VideoConfig *cfg, char *out, size_t cap);
