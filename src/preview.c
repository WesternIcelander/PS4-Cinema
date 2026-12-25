// Step 5: the video preview in the menu, as Cinema's on PC: when a level whose video is downloaded is selected, a
// screen at Cinema's menu placement ((0, 4, 16), 8 m high) plays the video in sync with the song preview.
//
// The song preview: SongPreviewPlayer's private CrossfadeTo(clip, volume, startTime, duration, isDefault, callback)
// (both public variants and CrossfadeToDefault end there). A crossfade that isn't the default music after a selection
// starts the preview; its clock is the active channel's AudioSource.time. The default music (the preview ran out, or
// the player left the level list) ends it. Main thread only.

#include "preview.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "log.h"
#include "screen.h"
#include "sync.h"

#define AT(obj, off, type) (*(type *)((uint8_t *)(obj) + (off)))

// Fields (2.04 dump).
#define SPP_CONTROLLERS    0x68 // SongPreviewPlayer._audioSourceControllers (AudioSourceVolumeController[])
#define SPP_ACTIVE_CHANNEL 0x70 // SongPreviewPlayer._activeChannel
#define SPP_PAUSED         0x88 // SongPreviewPlayer._isActiveChannelPaused
#define ASVC_AUDIO_SOURCE  0x10 // SongPreviewPlayer.AudioSourceVolumeController.audioSource

#define RVA_SPP_CROSSFADE   0x01B487A0 // SongPreviewPlayer.CrossfadeTo(AudioClip, float, float, float, bool, Action)
#define RVA_AUDIO_TIME      0x02DE3D30 // AudioSource.get_time
#define RVA_AUDIO_IS_PLAYING 0x02DE4B90 // AudioSource.get_isPlaying

static const ScreenPlacement k_menu_placement = {{0.0f, 4.0f, 16.0f}, {0.0f, 0.0f, 0.0f}, 8.0f, -1, 0, 0};

static const MethodInfo *g_audio_time, *g_audio_is_playing;

static struct {
    char path[800];     // the selected level's video, "" if none
    VideoConfig cfg;
    Screen *screen;
    int ready, visible;
    void *player;       // the SongPreviewPlayer whose preview is the clock; NULL: no preview playing
    uint32_t player_handle;
    VideoSync sync;
} V;

static Il2CppObject *invoke(const MethodInfo *m, void *obj)
{
    char err[200];
    err[0] = 0;
    Il2CppObject *r = m && obj ? bridge_invoke(m, obj, NULL, err, sizeof(err)) : NULL;
    return err[0] ? NULL : r;
}

static void stop_clock(void)
{
    if (V.player_handle)
        il2cpp.gchandle_free(V.player_handle);
    V.player_handle = 0;
    V.player = NULL;
    if (V.screen && V.ready) {
        screen_pause(V.screen);
        if (V.visible)
            screen_set_visible(V.screen, 0);
    }
    V.visible = 0;
}

void preview_stop(void)
{
    stop_clock();
    if (V.screen)
        screen_destroy(V.screen);
    V.screen = NULL;
    V.ready = 0;
    V.path[0] = 0;
}

void preview_select(const char *video_path, const VideoConfig *cfg)
{
    if (video_path && V.screen && strcmp(video_path, V.path) == 0)
        return; // the same video: keep it (and a preview that plays)
    preview_stop();
    if (!video_path)
        return;
    snprintf(V.path, sizeof(V.path), "%s", video_path);
    V.cfg = *cfg;
    V.screen = screen_create(V.path, &k_menu_placement);
    if (V.screen && cfg) {
        ScreenVignette vignette = {cfg->vignette, cfg->vignette_radius, cfg->vignette_softness, cfg->transparency == 0};
        screen_set_vignette(V.screen, &vignette);
    }
    if (!V.screen) {
        V.path[0] = 0;
        return;
    }
    LOG("preview: preparing %s", cfg->video_file);
}

typedef void (*crossfade_fn)(void *self, void *clip, float volume, float start, float duration, uint8_t is_default,
                             void *callback, const MethodInfo *mi);
static crossfade_fn orig_crossfade;

static void hook_crossfade(void *self, void *clip, float volume, float start, float duration, uint8_t is_default,
                           void *callback, const MethodInfo *mi)
{
    orig_crossfade(self, clip, volume, start, duration, is_default, callback, mi);
    if (is_default) {
        if (V.player)
            LOG("preview: the menu music is back");
        stop_clock();
        return;
    }
    if (!V.screen)
        return;
    stop_clock();
    V.player = self;
    V.player_handle = il2cpp.gchandle_new(self, false);
    memset(&V.sync, 0, sizeof(V.sync));
    V.sync.tag = "preview";
    LOG("preview: song preview from %.1f s for %.1f s", start, duration);
}

// The active channel's AudioSource, or NULL.
static void *active_source(void)
{
    Il2CppArray *controllers = AT(V.player, SPP_CONTROLLERS, Il2CppArray *);
    int32_t channel = AT(V.player, SPP_ACTIVE_CHANNEL, int32_t);
    if (!controllers || channel < 0 || (uintptr_t)channel >= il2cpp.array_length(controllers))
        return NULL;
    void *controller = bridge_array_data(controllers)[channel];
    return controller ? AT(controller, ASVC_AUDIO_SOURCE, void *) : NULL;
}

void preview_tick(void)
{
    if (!V.screen)
        return;
    if (!V.ready) {
        ScreenState st = screen_update(V.screen);
        if (st == SCREEN_PREPARING)
            return;
        if (st == SCREEN_FAILED) {
            LOG("preview: video can't be played");
            preview_stop();
            return;
        }
        V.ready = 1;
        screen_set_brightness(V.screen, 0);
        LOG("preview: video ready");
    }
    if (!V.player)
        return;
    void *source = active_source();
    Il2CppObject *t = invoke(g_audio_time, source);
    Il2CppObject *p = invoke(g_audio_is_playing, source);
    if (!t || !p) {
        stop_clock();
        return;
    }
    float song_time = *(float *)il2cpp.object_unbox(t);
    int playing = *(uint8_t *)il2cpp.object_unbox(p) && !AT(V.player, SPP_PAUSED, uint8_t);
    if (!V.visible) {
        screen_set_visible(V.screen, 1);
        V.visible = 1;
    }
    videosync_step(&V.sync, V.screen, &V.cfg, playing, song_time, 1.0f, 0.5f);
}

int preview_install_hooks(void)
{
    g_audio_time = bridge_find_method_rva(NULL, "UnityEngine", "AudioSource", RVA_AUDIO_TIME);
    g_audio_is_playing = bridge_find_method_rva(NULL, "UnityEngine", "AudioSource", RVA_AUDIO_IS_PLAYING);
    const MethodInfo *m = bridge_find_method_rva(NULL, "", "SongPreviewPlayer", RVA_SPP_CROSSFADE);
    if (!g_audio_time || !g_audio_is_playing || !m ||
        !hook_install("SongPreviewPlayer::CrossfadeTo", (uintptr_t)m->methodPointer, (void *)hook_crossfade,
                      (void **)&orig_crossfade)) {
        LOG("preview: hooks failed: no video preview in the menu");
        return 1;
    }
    return 0;
}
