#pragma once
// Keeps a screen's video in sync with a song clock: the level's AudioTimeSyncController in gameplay, the song
// preview's AudioSource in the menu. Seeks aim ahead, a video that is ahead waits for the song, small drift is
// corrected by playing slightly faster or slower, and the screen stays dark until the video is in sync once.
// Main thread only.

#include <stdint.h>

#include "screen.h"
#include "videoconfig.h"

typedef struct VideoSync {
    const char *tag;   // log prefix ("player", "preview")
    double lag;        // added to the video target (Cinema's lag compensation in gameplay)
    float speed;       // last speed given to the player
    uint64_t seek_cooldown, next_drift_log;
    float last_song_time;
    uint64_t song_moved_us;
    int stalled;
    float nudge;       // speed correction for drift (0, +NUDGE, -NUDGE)
    int started;       // the video has been started once
    int synced;        // the video has been in sync once (until then the screen stays dark)
    uint64_t hold_until; // the video is held (paused) until then, to let the song catch up (process time, us)
} VideoSync;

// One frame. song_playing: the clock runs (not paused or stopped); time_scale: the song's speed.
// stall_after: song times past this count as stalled if they stop moving while "playing" (the end of a level).
void videosync_step(VideoSync *S, Screen *screen, const VideoConfig *cfg, int song_playing, float song_time,
                    float time_scale, float stall_after);
