// Gameplay playback (see player.h).
//
// GameplayCoreInstaller.InstallBindings (every gameplay scene load, restarts included): the level being played. For a
// custom level with a video config and its video file, the plan is noted. AudioTimeSyncController.Start (the song
// clock, before the song starts): the screen is built and the video prepared, so preparing (one hitch of about 55 ms)
// happens while the level loads. Every frame: the video follows the clock as Cinema does it on PC:
//     video time = song time * playbackSpeed + offset / 1000 (+ Cinema's 0.0667 s: "video always lags behind")
// with a seek when it drifts more than 0.3 s, pause and resume with the game, and the song's speed (practice,
// modifiers) applied to the video. AudioTimeSyncController.OnDestroy (leaving the level, restart): the screen goes.
//
// StandardLevelScenesTransitionSetupDataSO.InitEnvironmentInfo (before a solo level's scenes load): a config's
// environmentName replaces the level's environment, only when the video will play (Siggi, 2026-12-19: without the
// video, the map's own environment).

#include "player.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "custommaps.h"
#include "environment.h"
#include "fsutil.h"
#include "log.h"
#include "screen.h"
#include "videoconfig.h"

// Offsets (2.04 dump).
#define INSTALLER_SETUP_DATA   0x78 // GameplayCoreInstaller._sceneSetupData
#define SETUP_BEATMAP_LEVEL    0x30 // GameplayCoreSceneSetupData.beatmapLevel
#define SETUP_LEVEL_DATA       0x88 // GameplayCoreSceneSetupData.<beatmapLevelData>k__BackingField
#define SETUP_TARGET_ENV       0x58 // GameplayCoreSceneSetupData.targetEnvironmentInfo
#define ENV_INFO_SCENE_INFO    0x28 // EnvironmentInfoSO._sceneInfo
#define SCENE_INFO_NAME        0x18 // SceneInfo._sceneName
#define LEVEL_ID               0x18 // BeatmapLevel.levelID
#define FS_LEVEL_DATA_AUDIO    0x10 // FileSystemBeatmapLevelData._audioClipPath
#define ATSC_TIME_SCALE        0x80 // AudioTimeSyncController._timeScale
#define ATSC_SONG_TIME         0x84 // AudioTimeSyncController._songTime
#define ATSC_STATE             0x90 // AudioTimeSyncController._state: Playing 0, Paused 1, Stopped 2
#define RVA_TIME_FRAME_COUNT   0x02E6ED00
#define TRANSITION_USING_OVERRIDE 0x90 // StandardLevelScenesTransitionSetupDataSO.<usingOverrideEnvironment>
#define TRANSITION_TARGET_ENV     0x98 // StandardLevelScenesTransitionSetupDataSO.<targetEnvironmentInfo>
#define TRANSITION_BEATMAP_LEVEL  0x70 // StandardLevelScenesTransitionSetupDataSO.<beatmapLevel>
#define ENV_LIST_INFOS            0x10 // EnvironmentsListModel._envInfos (EnvironmentInfoSO[])
#define ENV_INFO_SERIALIZED_NAME  0x30 // EnvironmentInfoSO._serializedName
#define ENV_INFO_TYPE             0x3C // EnvironmentInfoSO._environmentType

#define CUSTOM_PREFIX  "custom_level_"
#define LAG_SECONDS    0.0667 // Cinema's PlaybackController adds this in gameplay
#define RESYNC_SECONDS 0.3
#define SEEK_COOLDOWN_US (1000 * 1000)
#define FADE_SECONDS   1.0
#define STALL_US       (100 * 1000)
// Seeks land on a keyframe, up to about half a second either side of the time asked for. They aim this far ahead, so
// the video lands ahead of the song, and is then held until the song catches up.
#define SEEK_AHEAD_SECONDS 0.6
#define HOLD_MAX_SECONDS   2.0
#define NUDGE_START_SECONDS 0.05 // drift that starts a speed correction
#define NUDGE_STOP_SECONDS  0.01
#define NUDGE               0.02f // +-2 %: 50 ms in 2.5 s

// Cinema's placements (Placement.cs): the default for solo play, and per environment. Curvature -1: automatic.
static const ScreenPlacement k_solo_placement = {{0.0f, 12.4f, 67.8f}, {-7.0f, 0.0f, 0.0f}, 25.0f, -1, 0, 0, -1, 0};
static const struct {
    const char *environment;
    ScreenPlacement placement;
} k_environment_placements[] = {
    {"LinkinParkEnvironment", {{0, 6.2f, 52.7f}, {0, 0, 0}, 16, 0, 0, 0, -1, 0}},
    {"BTSEnvironment", {{0, 12.4f, 80}, {-7, 0, 0}, 25, -1, 0, 0, -1, 0}},
    {"OriginsEnvironment", {{0, 12.4f, 66.7f}, {-7, 0, 0}, 25, -1, 0, 0, -1, 0}},
    {"KaleidoscopeEnvironment", {{0, -0.5f, 35}, {0, 0, 0}, 12, -1, 0, 0, -1, 0}},
    {"InterscopeEnvironment", {{0, 6.3f, 37}, {0, 0, 0}, 12.5f, -1, 0, 0, -1, 0}},
    {"CrabRaveEnvironment", {{0, 5.46f, 40}, {-5, 0, 0}, 13, -1, 0, 0, -1, 0}},
    {"MonstercatEnvironment", {{0, 5.46f, 40}, {-5, 0, 0}, 13, -1, 0, 0, -1, 0}},
    {"SkrillexEnvironment", {{0, 1.5f, 40}, {0, 0, 0}, 12, -1, 0, 0, -1, 0}},
    {"WeaveEnvironment", {{0, 1.5f, 21}, {0, 0, 0}, 4.3f, 0, 0, 0, -1, 0}},
    {"PyroEnvironment", {{0, 12, 60}, {0, 0, 0}, 24, 0, 0, 0, -1, 0}},
    {"EDMEnvironment", {{0, 1.5f, 25}, {0, 0, 0}, 8, -1, 0, 0, -1, 0}},
    {"LizzoEnvironment", {{0, 8, 63}, {0, 0, 0}, 16, -1, 0, 0, -1, 0}},
    {"Dragons2Environment", {{0, 5.8f, 67}, {0, 0, 0}, 33, -1, 0, 0, -1, 0}},
};

// Placement for a level: the environment's default, then the config's screen fields (Placement.CreatePlacementForConfig).
static ScreenPlacement placement_for(const char *environment, const VideoConfig *cfg)
{
    ScreenPlacement p = k_solo_placement;
    for (size_t i = 0; i < sizeof(k_environment_placements) / sizeof(k_environment_placements[0]); i++)
        if (strcmp(environment, k_environment_placements[i].environment) == 0)
            p = k_environment_placements[i].placement;
    if (cfg->has_position)
        memcpy(p.position, cfg->position, sizeof(p.position));
    if (cfg->has_rotation)
        memcpy(p.rotation, cfg->rotation, sizeof(p.rotation));
    if (cfg->height > 0)
        p.height = cfg->height;
    if (cfg->curvature >= 0)
        p.curvature = cfg->curvature;
    p.subsurfaces = cfg->subsurfaces;
    p.curve_y_axis = cfg->curve_y_axis;
    return p;
}

typedef void (*method0_fn)(void *self, const MethodInfo *mi);

static method0_fn orig_install_bindings, orig_atsc_start, orig_atsc_on_destroy;
static custommaps_level_folder_fn g_level_folder; // CustomMaps API 3, else NULL
static Il2CppClass *g_fs_level_data_class;
static const MethodInfo *g_frame_count;

// The level about to be played (set by InstallBindings, used by the next AudioTimeSyncController.Start).
static struct {
    int valid; // 1: video and environment, 2: environment only (forceEnvironmentModifications, no video file)
    char folder[512];
    char video_path[800];
    char environment[64]; // scene name, e.g. "BTSEnvironment"
    VideoConfig cfg;
} g_next;

// The level being played.
static struct {
    void *atsc;
    uint32_t atsc_handle;
    Screen *screen;
    VideoConfig cfg;
    char folder[512], environment[64];
    int env_frames; // frames to wait before changing the environment (0: done)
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
    int started;      // the video has been started once
    int synced;       // the video has been in sync once (until then the screen stays dark)
    uint64_t hold_until; // the video is held (paused) until then, to let the song catch up (process time, us)
    int32_t last_frame;
    int last_state;
} P;

void player_set_level_folder_fn(void *fn) { g_level_folder = (custommaps_level_folder_fn)fn; }

// The map folder of `level` (a BeatmapLevel), through CustomMaps (API 3), or 0 if it isn't a custom level.
static int level_folder_by_id(void *level, char *out, size_t cap)
{
    Il2CppString *id = level ? *(Il2CppString **)((uint8_t *)level + LEVEL_ID) : NULL;
    char level_id[256];
    if (!g_level_folder || !id ||
        strncmp(bridge_string_utf8(id, level_id, sizeof(level_id)), CUSTOM_PREFIX, strlen(CUSTOM_PREFIX)) != 0)
        return 0;
    return g_level_folder(level_id, out, cap) == 0;
}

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
    g_next.environment[0] = 0;
    void *env_info = setup ? *(void **)((uint8_t *)setup + SETUP_TARGET_ENV) : NULL;
    void *scene_info = env_info ? *(void **)((uint8_t *)env_info + ENV_INFO_SCENE_INFO) : NULL;
    Il2CppString *scene = scene_info ? *(Il2CppString **)((uint8_t *)scene_info + SCENE_INFO_NAME) : NULL;
    if (scene)
        bridge_string_utf8(scene, g_next.environment, sizeof(g_next.environment));
    if (setup && level_folder(setup, g_next.folder, sizeof(g_next.folder))) {
        int rc = videoconfig_load(g_next.folder, &g_next.cfg, err, sizeof(err));
        if (rc == 0) {
            videoconfig_video_path(g_next.folder, &g_next.cfg, g_next.video_path, sizeof(g_next.video_path));
            if (fs_file_size(g_next.video_path) > 0)
                g_next.valid = 1;
            else if (g_next.cfg.force_environment_modifications)
                g_next.valid = 2;
            if (g_next.valid != 1)
                LOG("player: %s: video %s not downloaded%s", g_next.folder, g_next.cfg.video_file,
                    g_next.valid ? " (environment changed anyway)" : "");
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
    int with_video = g_next.valid == 1;
    g_next.valid = 0;
    end_level();
    if (with_video) {
        ScreenPlacement placement = placement_for(g_next.environment, &g_next.cfg);
        placement.body = g_next.cfg.transparency == 0;
        placement.bloom = g_next.cfg.bloom;
        P.screen = screen_create(g_next.video_path, &placement);
        if (!P.screen)
            return;
    }
    snprintf(P.folder, sizeof(P.folder), "%s", g_next.folder);
    snprintf(P.environment, sizeof(P.environment), "%s", g_next.environment);
    P.env_frames = 3; // Cinema waits two frames and 50 ms for Chroma
    P.atsc = self;
    P.atsc_handle = il2cpp.gchandle_new(self, false);
    P.cfg = g_next.cfg;
    P.last_frame = -1;
    P.last_state = -1;
    LOG("player: %s in %s: video %s, offset %.0f ms, speed %.2f%s", g_next.folder, g_next.environment, P.cfg.video_file,
        P.cfg.offset_ms,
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
    if (!P.atsc)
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

    if (P.env_frames > 0 && --P.env_frames == 0)
        environment_apply(P.environment, P.folder, &P.cfg);
    if (!P.screen)
        return;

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
    int stalled = state == 0 && song_time > 1.0f && frame_us - P.song_moved_us > STALL_US;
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
        P.hold_until = 0;
        if (target < 0 || target >= end)
            screen_set_brightness(P.screen, 0);
        return;
    }

    screen_set_brightness(P.screen, !P.synced ? 0.0f
                                    : (float)(end - target < FADE_SECONDS ? (end - target) / FADE_SECONDS : 1.0));
    uint64_t now = sceKernelGetProcessTime();
    float base_speed = time_scale * (float)P.cfg.playback_speed;
    if (P.hold_until) {
        if (now < P.hold_until)
            return;
        P.hold_until = 0;
        screen_play(P.screen);
        P.seek_cooldown = now + 300 * 1000;
        return;
    }
    if (!playing) {
        // A seek in the frame the video starts is ignored the first time (the video then runs from 0), so the drift
        // check comes early, and the screen stays dark until the video is in sync. After a pause the video is still
        // where it stopped.
        P.nudge = 0;
        set_speed(base_speed);
        screen_play(P.screen);
        screen_seek(P.screen, target);
        if (!P.started) {
            P.started = 1;
            P.synced = target < 0.5;
            P.seek_cooldown = now + 200 * 1000;
        } else {
            P.seek_cooldown = now + SEEK_COOLDOWN_US;
        }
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
    if (fabs(drift) > RESYNC_SECONDS || (!P.synced && fabs(drift) > 0.1)) {
        P.nudge = 0;
        set_speed(base_speed);
        if (drift < 0 && -drift < HOLD_MAX_SECONDS) {
            // Ahead of the song: hold the picture until the song gets there.
            LOG("player: video %.2f s ahead at %.2f s: holding", -drift, target);
            screen_pause(P.screen);
            P.hold_until = now + (uint64_t)(-drift / (base_speed > 0.01f ? base_speed : 1.0f) * 1e6);
        } else {
            LOG("player: drift %+.2f s at video %.2f s: seeking", drift, target);
            screen_seek(P.screen, target + SEEK_AHEAD_SECONDS * base_speed);
            P.seek_cooldown = now + SEEK_COOLDOWN_US;
        }
        return;
    }
    if (!P.synced) {
        P.synced = 1;
        LOG("player: video in sync (drift %+.3f s)", drift);
    }
    if (fabs(drift) > NUDGE_START_SECONDS) {
        // The video clock runs slightly off the song's (about 1 ms per second): a small speed change brings it back
        // without the jump of a seek.
        P.nudge = drift > 0 ? NUDGE : -NUDGE;
    } else if (fabs(drift) < NUDGE_STOP_SECONDS) {
        P.nudge = 0;
    }
    set_speed(base_speed * (1.0f + P.nudge));
}

typedef void (*init_env_info_fn)(void *self, void *override_settings, void *environments, const MethodInfo *mi);
static init_env_info_fn orig_init_env_info;

static void hook_init_env_info(void *self, void *override_settings, void *environments, const MethodInfo *mi)
{
    orig_init_env_info(self, override_settings, environments, mi);
    void **target = (void **)((uint8_t *)self + TRANSITION_TARGET_ENV);
    char folder[512], path[800], err[128];
    static VideoConfig cfg; // large; main thread only
    if (!*target || !environments ||
        !level_folder_by_id(*(void **)((uint8_t *)self + TRANSITION_BEATMAP_LEVEL), folder, sizeof(folder)) ||
        videoconfig_load(folder, &cfg, err, sizeof(err)) != 0 || !cfg.environment_name[0])
        return;
    videoconfig_video_path(folder, &cfg, path, sizeof(path));
    if (fs_file_size(path) <= 0) {
        LOG("player: environmentName %s not used: no video file", cfg.environment_name);
        return;
    }
    Il2CppArray *infos = *(Il2CppArray **)((uint8_t *)environments + ENV_LIST_INFOS);
    int n = infos ? (int)il2cpp.array_length(infos) : 0;
    void **items = n ? bridge_array_data(infos) : NULL;
    for (int i = 0; i < n; i++) {
        char name[64];
        Il2CppString *s = items[i] ? *(Il2CppString **)((uint8_t *)items[i] + ENV_INFO_SERIALIZED_NAME) : NULL;
        if (!s || strcmp(bridge_string_utf8(s, name, sizeof(name)), cfg.environment_name) != 0)
            continue;
        // As an override does it on PC: only for an environment of the same type (no normal one for a 360 level).
        if (*(int32_t *)((uint8_t *)items[i] + ENV_INFO_TYPE) != *(int32_t *)((uint8_t *)*target + ENV_INFO_TYPE)) {
            LOG("player: environmentName %s not used: another environment type", name);
            return;
        }
        if (items[i] == *target)
            return;
        if (il2cpp.gc_wbarrier_set_field)
            il2cpp.gc_wbarrier_set_field((Il2CppObject *)self, target, items[i]);
        else
            *target = items[i];
        *(uint8_t *)((uint8_t *)self + TRANSITION_USING_OVERRIDE) = 1;
        LOG("player: environment %s from the video config", name);
        return;
    }
    LOG("player: environmentName %s: no such environment", cfg.environment_name);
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
    if (screen_init() != 0 || environment_init() != 0)
        return 1;
    g_fs_level_data_class = bridge_find_class(NULL, "", "FileSystemBeatmapLevelData");
    g_frame_count = bridge_find_method_rva(NULL, "UnityEngine", "Time", RVA_TIME_FRAME_COUNT);
    int failed = 0;
    failed += hook("GameplayCoreInstaller", "InstallBindings", 0x01D251D0, (void *)hook_install_bindings,
                   (void **)&orig_install_bindings);
    // Without it, a config's environmentName is ignored; the video still plays.
    if (hook("StandardLevelScenesTransitionSetupDataSO", "InitEnvironmentInfo", 0x01BF7ED0,
             (void *)hook_init_env_info, (void **)&orig_init_env_info) != 0)
        LOG("player: environmentName not supported");
    failed += hook("AudioTimeSyncController", "Start", 0x01B3DEC0, (void *)hook_atsc_start, (void **)&orig_atsc_start);
    failed += hook("AudioTimeSyncController", "OnDestroy", 0x01B3E2F0, (void *)hook_atsc_on_destroy,
                   (void **)&orig_atsc_on_destroy);
    return failed;
}
