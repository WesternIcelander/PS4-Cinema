// Gameplay playback (see player.h).
//
// GameplayCoreInstaller.InstallBindings (every gameplay scene load, restarts included): the level being played. For a
// custom level with a video config and its video file, the plan is noted. AudioTimeSyncController.Start (the song
// clock, before the song starts): the screen is built and the video prepared, so preparing (one hitch of about 55 ms)
// happens while the level loads. Every frame: the video follows the clock as Cinema does it on PC:
//     video time = song time * playbackSpeed + offset / 1000 (+ Cinema's 0.0667 s: "video always lags behind")
// with a seek when it drifts more than 0.3 s, pause and resume with the game, and the song's speed (practice,
// modifiers) applied to the video. AudioTimeSyncController.OnDestroy (leaving the level, restart): the screen goes.

#include "player.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "custommaps.h"
#include "fsutil.h"
#include "log.h"
#include "screen.h"
#include "videoconfig.h"

// Offsets (2.04 dump).
#define INSTALLER_SETUP_DATA   0x78 // GameplayCoreInstaller._sceneSetupData
#define SETUP_BEATMAP_LEVEL    0x30 // GameplayCoreSceneSetupData.beatmapLevel
#define SETUP_LEVEL_DATA       0x88 // GameplayCoreSceneSetupData.<beatmapLevelData>k__BackingField
#define LEVEL_ID               0x18 // BeatmapLevel.levelID
#define FS_LEVEL_DATA_AUDIO    0x10 // FileSystemBeatmapLevelData._audioClipPath
#define ATSC_TIME_SCALE        0x80 // AudioTimeSyncController._timeScale
#define ATSC_SONG_TIME         0x84 // AudioTimeSyncController._songTime
#define ATSC_STATE             0x90 // AudioTimeSyncController._state: Playing 0, Paused 1, Stopped 2
#define RVA_TIME_FRAME_COUNT   0x02E6ED00

#define CUSTOM_PREFIX  "custom_level_"
#define LAG_SECONDS    0.0667 // Cinema's PlaybackController adds this in gameplay
#define RESYNC_SECONDS 0.3
#define SEEK_COOLDOWN_US (1000 * 1000)
#define FADE_SECONDS   1.0
#define STALL_US       (100 * 1000)
#define NUDGE_START_SECONDS 0.05 // drift that starts a speed correction
#define NUDGE_STOP_SECONDS  0.01
#define NUDGE               0.02f // +-2 %: 50 ms in 2.5 s

// Cinema's default solo placement (Placement.cs); per-environment placements come in step 4.
static const ScreenPlacement k_solo_placement = {{0.0f, 12.4f, 67.8f}, {-7.0f, 0.0f, 0.0f}, 25.0f};

typedef void (*method0_fn)(void *self, const MethodInfo *mi);

static method0_fn orig_install_bindings, orig_atsc_start, orig_atsc_on_destroy;
static custommaps_level_folder_fn g_level_folder; // CustomMaps API 3, else NULL
static Il2CppClass *g_fs_level_data_class;
static const MethodInfo *g_frame_count;

// The level about to be played (set by InstallBindings, used by the next AudioTimeSyncController.Start).
static struct {
    int valid;
    char folder[512];
    char video_path[800];
    VideoConfig cfg;
} g_next;

// The level being played.
static struct {
    void *atsc;
    uint32_t atsc_handle;
    Screen *screen;
    VideoConfig cfg;
    int ready;
    float speed;            // last speed given to the player
    uint64_t seek_cooldown; // no drift check before this (process time, us)
    uint64_t next_drift_log;
    uint64_t ft_last_us, ft_sum, ft_max; // frame times (us)
    uint32_t ft_frames, ft_slow;
    float last_song_time;
    uint64_t song_moved_us;
    int stalled;
    float nudge; // speed correction for drift (0, +NUDGE, -NUDGE)
    int32_t last_frame;
    int last_state;
} P;

void player_set_level_folder_fn(void *fn) { g_level_folder = (custommaps_level_folder_fn)fn; }

// The map folder of the level in `setup_data`, or 0 if it isn't a custom level.
static int level_folder(void *setup_data, char *out, size_t cap)
{
    void *level = *(void **)((uint8_t *)setup_data + SETUP_BEATMAP_LEVEL);
    Il2CppString *id = level ? *(Il2CppString **)((uint8_t *)level + LEVEL_ID) : NULL;
    char level_id[256];
    if (!id || strncmp(bridge_string_utf8(id, level_id, sizeof(level_id)), CUSTOM_PREFIX, strlen(CUSTOM_PREFIX)) != 0)
        return 0;
    if (g_level_folder) {
        if (g_level_folder(level_id, out, cap) == 0)
            return 1;
        LOG("player: CustomMaps doesn't know %s", level_id);
        return 0;
    }
    // Older CustomMaps: the folder of the level's song file.
    void *data = *(void **)((uint8_t *)setup_data + SETUP_LEVEL_DATA);
    if (!data || !g_fs_level_data_class || bridge_object_class(data) != g_fs_level_data_class)
        return 0;
    Il2CppString *audio = *(Il2CppString **)((uint8_t *)data + FS_LEVEL_DATA_AUDIO);
    if (!audio)
        return 0;
    bridge_string_utf8(audio, out, cap);
    char *slash = strrchr(out, '/');
    if (!slash)
        return 0;
    *slash = 0;
    return 1;
}

static void hook_install_bindings(void *self, const MethodInfo *mi)
{
    g_next.valid = 0;
    void *setup = *(void **)((uint8_t *)self + INSTALLER_SETUP_DATA);
    char err[128];
    if (setup && level_folder(setup, g_next.folder, sizeof(g_next.folder))) {
        int rc = videoconfig_load(g_next.folder, &g_next.cfg, err, sizeof(err));
        if (rc == 0) {
            videoconfig_video_path(g_next.folder, &g_next.cfg, g_next.video_path, sizeof(g_next.video_path));
            if (fs_file_size(g_next.video_path) > 0)
                g_next.valid = 1;
            else
                LOG("player: %s: video %s not downloaded", g_next.folder, g_next.cfg.video_file);
        } else if (rc == -2) {
            LOG("player: %s: video config broken: %s", g_next.folder, err);
        }
    }
    orig_install_bindings(self, mi);
}

static void end_level(void)
{
    if (P.screen)
        screen_destroy(P.screen);
    if (P.atsc_handle)
        il2cpp.gchandle_free(P.atsc_handle);
    memset(&P, 0, sizeof(P));
}

static void hook_atsc_start(void *self, const MethodInfo *mi)
{
    orig_atsc_start(self, mi);
    if (!g_next.valid)
        return;
    g_next.valid = 0;
    end_level();
    P.screen = screen_create(g_next.video_path, &k_solo_placement);
    if (!P.screen)
        return;
    P.atsc = self;
    P.atsc_handle = il2cpp.gchandle_new(self, false);
    P.cfg = g_next.cfg;
    P.last_frame = -1;
    P.last_state = -1;
    LOG("player: %s: video %s, offset %.0f ms, speed %.2f%s", g_next.folder, P.cfg.video_file, P.cfg.offset_ms,
        P.cfg.playback_speed, P.cfg.loop ? ", loop" : "");
}

static void hook_atsc_on_destroy(void *self, const MethodInfo *mi)
{
    if (self == P.atsc) {
        LOG("player: level ended");
        end_level();
    }
    orig_atsc_on_destroy(self, mi);
}

static void set_speed(float speed)
{
    if (speed != P.speed) {
        screen_set_speed(P.screen, speed);
        P.speed = speed;
    }
}

static int32_t frame_count(void)
{
    char err[200];
    Il2CppObject *o = g_frame_count ? bridge_invoke(g_frame_count, NULL, NULL, err, sizeof(err)) : NULL;
    return o ? *(int32_t *)il2cpp.object_unbox(o) : -1;
}

void player_tick(void)
{
    if (!P.screen)
        return;
    int32_t frame = frame_count();
    if (frame == P.last_frame) // several MonoKernels tick per frame
        return;
    P.last_frame = frame;
    // Frame times while a video level runs (90 fps in VR: 11.1 ms a frame), logged every 10 s.
    uint64_t frame_us = sceKernelGetProcessTime();
    if (P.ft_last_us) {
        uint64_t dt = frame_us - P.ft_last_us;
        P.ft_sum += dt;
        P.ft_frames++;
        if (dt > P.ft_max)
            P.ft_max = dt;
        if (dt > 13000)
            P.ft_slow++;
        if (P.ft_sum >= 10000000) {
            LOG("player: frames: %u in %.1f s, avg %.2f ms, max %.1f ms, %u over 13 ms", P.ft_frames, P.ft_sum / 1e6,
                P.ft_sum / 1000.0 / P.ft_frames, P.ft_max / 1000.0, P.ft_slow);
            P.ft_sum = P.ft_max = 0;
            P.ft_frames = P.ft_slow = 0;
        }
    }
    P.ft_last_us = frame_us;

    if (!P.ready) {
        ScreenState st = screen_update(P.screen);
        if (st == SCREEN_PREPARING)
            return;
        if (st == SCREEN_FAILED) {
            LOG("player: video can't be played, no screen for this level");
            screen_destroy(P.screen);
            P.screen = NULL;
            return;
        }
        P.ready = 1;
        screen_set_brightness(P.screen, 0); // black until the video starts
        screen_set_visible(P.screen, 1);
    }

    uint8_t *atsc = P.atsc;
    int state = *(int32_t *)(atsc + ATSC_STATE);
    float song_time = *(float *)(atsc + ATSC_SONG_TIME);
    float time_scale = *(float *)(atsc + ATSC_TIME_SCALE);
    if (state != P.last_state) {
        LOG("player: song %s at %.2f s", state == 0 ? "playing" : state == 1 ? "paused" : "stopped", song_time);
        P.last_state = state;
    }
    // When the song ends, the level finishes with the clock still "playing" but its time stopped: the video would run
    // on, then be seeked back. A song time that hasn't moved for 0.1 s counts as paused.
    if (song_time != P.last_song_time) {
        P.last_song_time = song_time;
        P.song_moved_us = frame_us;
    }
    int stalled = state == 0 && frame_us - P.song_moved_us > STALL_US;
    if (stalled != P.stalled) {
        if (stalled)
            LOG("player: song time stopped at %.2f s", song_time);
        P.stalled = stalled;
    }

    double length = screen_length(P.screen);
    double target = song_time * P.cfg.playback_speed + P.cfg.offset_ms / 1000.0 + LAG_SECONDS;
    double end = length;
    if (P.cfg.end_video_at > 0 && P.cfg.end_video_at < end)
        end = P.cfg.end_video_at;
    if (P.cfg.loop && target >= 0 && length > 0) {
        target = fmod(target, length);
        end = length + 1; // no end, no fade
    }

    int playing = screen_is_playing(P.screen);
    if (state != 0 || stalled || target < 0 || target >= end) {
        // Paused, stopped or stalled song, before the video's start or after its end: hold the picture.
        if (playing)
            screen_pause(P.screen);
        if (target < 0 || target >= end)
            screen_set_brightness(P.screen, 0);
        return;
    }

    screen_set_brightness(P.screen, (float)(end - target < FADE_SECONDS ? (end - target) / FADE_SECONDS : 1.0));
    uint64_t now = sceKernelGetProcessTime();
    float base_speed = time_scale * (float)P.cfg.playback_speed;
    if (!playing) {
        screen_seek(P.screen, target);
        P.nudge = 0;
        set_speed(base_speed);
        screen_play(P.screen);
        P.seek_cooldown = now + SEEK_COOLDOWN_US;
        LOG("player: video plays from %.2f s (song %.2f s)", target, song_time);
        return;
    }
    if (now < P.seek_cooldown) {
        set_speed(base_speed * (1.0f + P.nudge));
        return;
    }
    double drift = target - screen_time(P.screen);
    if (now >= P.next_drift_log) {
        LOG("player: song %.2f s, video target %.2f s, drift %+.3f s%s", song_time, target, drift,
            P.nudge > 0 ? ", catching up" : P.nudge < 0 ? ", slowing down" : "");
        P.next_drift_log = now + 10000 * 1000;
    }
    if (fabs(drift) > RESYNC_SECONDS) {
        LOG("player: drift %.2f s at video %.2f s: seeking", drift, target);
        screen_seek(P.screen, target);
        P.nudge = 0;
        P.seek_cooldown = now + SEEK_COOLDOWN_US;
    } else if (fabs(drift) > NUDGE_START_SECONDS) {
        // The video clock runs slightly off the song's (about 1 ms per second): a small speed change brings it back
        // without the jump of a seek.
        P.nudge = drift > 0 ? NUDGE : -NUDGE;
    } else if (fabs(drift) < NUDGE_STOP_SECONDS) {
        P.nudge = 0;
    }
    set_speed(base_speed * (1.0f + P.nudge));
}

static int hook(const char *klass, const char *method, uint32_t rva, void *replacement, void **orig)
{
    const MethodInfo *m = bridge_find_method_rva(NULL, "", klass, rva);
    char name[128];
    snprintf(name, sizeof(name), "%s::%s", klass, method);
    if (!m || !hook_install(name, (uintptr_t)m->methodPointer, replacement, orig)) {
        LOG("player: hook %s failed", name);
        return 1;
    }
    return 0;
}

int player_install_hooks(void)
{
    if (screen_init() != 0)
        return 1;
    g_fs_level_data_class = bridge_find_class(NULL, "", "FileSystemBeatmapLevelData");
    g_frame_count = bridge_find_method_rva(NULL, "UnityEngine", "Time", RVA_TIME_FRAME_COUNT);
    int failed = 0;
    failed += hook("GameplayCoreInstaller", "InstallBindings", 0x01D251D0, (void *)hook_install_bindings,
                   (void **)&orig_install_bindings);
    failed += hook("AudioTimeSyncController", "Start", 0x01B3DEC0, (void *)hook_atsc_start, (void **)&orig_atsc_start);
    failed += hook("AudioTimeSyncController", "OnDestroy", 0x01B3E2F0, (void *)hook_atsc_on_destroy,
                   (void **)&orig_atsc_on_destroy);
    return failed;
}
