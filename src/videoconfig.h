#pragma once
// A map's video config: cinema-video.json (PC Cinema), else theater-video.json (BeatSaberTheater). Same format. Parsed
// as Newtonsoft does on PC: trailing commas and // or /* */ comments are accepted, unknown fields ignored. Any thread.

#include <stddef.h>

#include "screen.h"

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
    // Screen (step 4). has_* or a negative value: not set, the defaults apply.
    int has_position, has_rotation;
    float position[3], rotation[3]; // screenPosition, screenRotation (Euler degrees)
    float height;                   // screenHeight, < 0 if not set
    float curvature;                // screenCurvature (degrees), < 0 if not set
    int subsurfaces;                // screenSubsurfaces, 0 if not set
    int curve_y_axis;               // curveYAxis
    int transparency;               // transparency: 1, 0, or -1 if not set (0: an opaque black body behind the screen)
    float bloom;                    // bloom, < 0 if not set
    int vignette;                   // vignette (step 9): 0 none, VIGNETTE_RECTANGULAR or VIGNETTE_ELLIPTICAL
    float vignette_radius, vignette_softness; // its radius (default 1) and softness (default 0.005), 0..1
    // Environment (step 4).
    int disable_default_modifications;   // disableDefaultModifications: skip Cinema's per-environment changes
    int force_environment_modifications; // forceEnvironmentModifications: change the environment without a video
    int merge_prop_groups;               // mergePropGroups (clones stay in place)
    int environment_count;               // entries in environment[] (read them with videoconfig_environment)
    char environment_name[64];           // environmentName: the environment to play in when the video plays, or ""
    // Step 6.
    int bundled;                         // the config is the bundled one (step 7), not a file in the map folder
    int additional_screen_count;         // entries in additionalScreens[] (read them with videoconfig_additional_screens)
} VideoConfig;

// One entry of the config's environment[]: objects named `name` (with a parent named `parent_name`, if set), or a
// clone of the object named `clone_from`, get the values that are set.
typedef struct EnvMod {
    char name[128], parent_name[128], clone_from[128];
    int active; // 1, 0, or -1 if not set
    int has_position, has_rotation, has_scale;
    float position[3], rotation[3], scale[3]; // world position, Euler angles, local scale
} EnvMod;

// Reads up to `max` entries of environment[] from the config in map_dir. Returns the number read.
int videoconfig_environment(const char *map_dir, EnvMod *out, int max);

// Reads up to `max` entries of additionalScreens[] from the config in map_dir. Returns the number read.
int videoconfig_additional_screens(const char *map_dir, ScreenCopy *out, int max);

// Loads the config in `map_dir` (absolute path). Returns 0 on success; -1 if there is none; -2 if it can't be parsed
// (reason in err). video_file: the config's videoFile (".mp4" added if missing, characters Windows forbids replaced
// with '_', as Cinema does); without one, the title, else the video ID, else "video".
int videoconfig_load(const char *map_dir, VideoConfig *out, char *err, size_t errcap);

// Bundled configs (step 7): a map folder without a config file gets the one Cinema bundles for it, if any. Custom
// maps are found by their SongCore hash: fn is CustomMaps' custommaps_map_hash (without it, only official songs).
void videoconfig_set_hash_fn(void *fn);
// The folder for an official song's video (it has no map folder): CN_OST_DIR/<song name>, with the characters Windows
// forbids and '.' replaced by '_' (as Cinema's CinemaOSTVideos/<song name>). The folder may not exist yet.
void videoconfig_ost_folder(const char *song_name, char *out, size_t cap);

// Absolute path of the video file: map_dir/video_file.
void videoconfig_video_path(const char *map_dir, const VideoConfig *cfg, char *out, size_t cap);
