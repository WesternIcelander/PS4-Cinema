#include "sync.h"

#include <math.h>

#include <orbis/libkernel.h>

#include "log.h"

#define RESYNC_SECONDS      0.3
#define SEEK_COOLDOWN_US    (1000 * 1000)
#define FADE_SECONDS        1.0
#define STALL_US            (100 * 1000)
// Seeks land on keyframes, up to ~0.6 s before the target: aim that far ahead, and let a video that is ahead wait
// for the song (up to HOLD_MAX_SECONDS) rather than seek again.
#define SEEK_AHEAD_SECONDS  0.6
#define HOLD_MAX_SECONDS    2.0
#define NUDGE_START_SECONDS 0.05 // drift that starts a speed correction
#define NUDGE_STOP_SECONDS  0.01
#define NUDGE               0.02f // +-2 %: 50 ms in 2.5 s

static void set_speed(VideoSync *S, Screen *screen, float speed)
{
    if (speed != S->speed) {
        screen_set_speed(screen, speed);
        S->speed = speed;
    }
}

void videosync_step(VideoSync *S, Screen *screen, const VideoConfig *cfg, int song_playing, float song_time,
                    float time_scale, float stall_after)
{
    uint64_t now = sceKernelGetProcessTime();
    // When the song ends, the level finishes with the clock still "playing" but its time stopped: the video would run
    // on, then be seeked back. A song time that hasn't moved for 0.1 s counts as paused.
    if (song_time != S->last_song_time) {
        S->last_song_time = song_time;
        S->song_moved_us = now;
    }
    int stalled = song_playing && song_time > stall_after && now - S->song_moved_us > STALL_US;
    if (stalled != S->stalled) {
        if (stalled)
            LOG("%s: song time stopped at %.2f s", S->tag, song_time);
        S->stalled = stalled;
    }

    double length = screen_length(screen);
    double target = song_time * cfg->playback_speed + cfg->offset_ms / 1000.0 + S->lag;
    double end = length;
    if (cfg->end_video_at > 0 && cfg->end_video_at < end)
        end = cfg->end_video_at;
    if (cfg->loop && target >= 0 && length > 0) {
        target = fmod(target, length);
        end = length + 1; // no end, no fade
    }

    int playing = screen_is_playing(screen);
    if (!song_playing || stalled || target < 0 || target >= end) {
        // Paused, stopped or stalled song, before the video's start or after its end: hold the picture.
        if (playing)
            screen_pause(screen);
        S->hold_until = 0;
        if (target < 0 || target >= end)
            screen_set_brightness(screen, 0);
        return;
    }

    screen_set_brightness(screen, !S->synced ? 0.0f
                                  : (float)(end - target < FADE_SECONDS ? (end - target) / FADE_SECONDS : 1.0));
    float base_speed = time_scale * (float)cfg->playback_speed;
    if (S->hold_until) {
        if (now < S->hold_until)
            return;
        S->hold_until = 0;
        screen_play(screen);
        S->seek_cooldown = now + 300 * 1000;
        return;
    }
    if (!playing) {
        // A seek in the frame the video starts is ignored the first time (the video then runs from 0), so the drift
        // check comes early, and the screen stays dark until the video is in sync. After a pause the video is still
        // where it stopped.
        S->nudge = 0;
        set_speed(S, screen, base_speed);
        screen_play(screen);
        screen_seek(screen, target);
        if (!S->started) {
            S->started = 1;
            S->synced = target < 0.5;
            S->seek_cooldown = now + 200 * 1000;
        } else {
            S->seek_cooldown = now + SEEK_COOLDOWN_US;
        }
        LOG("%s: video plays from %.2f s (song %.2f s)", S->tag, target, song_time);
        return;
    }
    if (now < S->seek_cooldown) {
        set_speed(S, screen, base_speed * (1.0f + S->nudge));
        return;
    }
    double drift = target - screen_time(screen);
    if (now >= S->next_drift_log) {
        LOG("%s: song %.2f s, video target %.2f s, drift %+.3f s%s", S->tag, song_time, target, drift,
            S->nudge > 0 ? ", catching up" : S->nudge < 0 ? ", slowing down" : "");
        S->next_drift_log = now + 10000 * 1000;
    }
    if (fabs(drift) > RESYNC_SECONDS || (!S->synced && fabs(drift) > 0.1)) {
        S->nudge = 0;
        set_speed(S, screen, base_speed);
        if (drift < 0 && -drift < HOLD_MAX_SECONDS) {
            // Ahead of the song: hold the picture until the song gets there.
            LOG("%s: video %.2f s ahead at %.2f s: holding", S->tag, -drift, target);
            screen_pause(screen);
            S->hold_until = now + (uint64_t)(-drift / (base_speed > 0.01f ? base_speed : 1.0f) * 1e6);
        } else {
            LOG("%s: drift %+.2f s at video %.2f s: seeking", S->tag, drift, target);
            screen_seek(screen, target + SEEK_AHEAD_SECONDS * base_speed);
            S->seek_cooldown = now + SEEK_COOLDOWN_US;
        }
        return;
    }
    if (!S->synced) {
        S->synced = 1;
        LOG("%s: video in sync (drift %+.3f s)", S->tag, drift);
    }
    if (fabs(drift) > NUDGE_START_SECONDS) {
        // The video clock runs slightly off the song's (about 1 ms per second): a small speed change brings it back
        // without the jump of a seek.
        S->nudge = drift > 0 ? NUDGE : -NUDGE;
    } else if (fabs(drift) < NUDGE_STOP_SECONDS) {
        S->nudge = 0;
    }
    set_speed(S, screen, base_speed * (1.0f + S->nudge));
}
