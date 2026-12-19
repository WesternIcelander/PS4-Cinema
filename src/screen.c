#include "screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge/il2cpp_bridge.h"
#include "log.h"

// Dump RVAs (Il2CppUserAssemblies.prx, patch 2.04). Same calls as step 1's test (recon.c).
#define RVA_GO_CREATE_PRIMITIVE 0x02E62D30 // GameObject.CreatePrimitive(PrimitiveType)
#define RVA_GO_ADD_COMPONENT    0x02E63850 // GameObject.AddComponent(Type)
#define RVA_GO_GET_COMPONENT    0x02E5D5C0 // GameObject.GetComponent(Type)
#define RVA_GO_GET_TRANSFORM    0x02E63AB0
#define RVA_OBJ_SET_NAME        0x02E69920
#define RVA_OBJ_DESTROY         0x02E6AE20 // Object.Destroy(Object)
#define RVA_TR_SET_POSITION     0x02E74480
#define RVA_TR_SET_EULER        0x02E74C70
#define RVA_TR_SET_LOCAL_SCALE  0x02E75D40
#define RVA_RENDERER_SET_ENABLED 0x02E127E0
#define RVA_RENDERER_SET_MAT    0x02E13030
#define RVA_MAT_CTOR_SHADER     0x02E1AB80 // Material(Shader)
#define RVA_MAT_SET_MAIN_TEX    0x02E1B640
#define RVA_MAT_SET_COLOR       0x02E1B190
#define RVA_MAT_SET_FLOAT       0x02E20670 // SetFloat(string, float)
#define RVA_SHADER_FIND         0x02E14F10
#define RVA_RT_CTOR             0x02E46F00 // RenderTexture(int, int, int)
#define RVA_RT_RELEASE          0x02E44C90
#define RVA_VP_SET_SOURCE       0x031E96E0
#define RVA_VP_SET_URL          0x031E9840
#define RVA_VP_SET_RENDER_MODE  0x031E99A0
#define RVA_VP_SET_TARGET_TEX   0x031E9B50
#define RVA_VP_PREPARE          0x031E9F70
#define RVA_VP_IS_PREPARED      0x031E9FC0
#define RVA_VP_SET_PLAY_ON_AWAKE 0x031EA110
#define RVA_VP_PLAY             0x031EA170
#define RVA_VP_PAUSE            0x031EA1C0
#define RVA_VP_STOP             0x031EA210
#define RVA_VP_IS_PLAYING       0x031EA260
#define RVA_VP_GET_TIME         0x031EA350
#define RVA_VP_SET_TIME         0x031EA3A0
#define RVA_VP_SET_SPEED        0x031EA640
#define RVA_VP_SET_SKIP_ON_DROP 0x031EAA50
#define RVA_VP_LENGTH           0x031EAB50
#define RVA_VP_WIDTH            0x031EABA0
#define RVA_VP_HEIGHT           0x031EABF0
#define RVA_VP_SET_AUDIO_MODE   0x031EB1C0
#define RVA_VP_ADD_ERROR        0x031EB960

// Above 1080p is refused (Siggi, 2026-12-19): no setting; change the code to allow more.
#define MAX_LONG_SIDE  1920
#define MAX_SHORT_SIDE 1080

static struct {
    const MethodInfo *create_primitive, *add_component, *get_component, *get_transform, *set_name, *destroy;
    const MethodInfo *set_position, *set_euler, *set_local_scale, *renderer_set_enabled, *set_material;
    const MethodInfo *mat_ctor, *set_main_tex, *set_color, *set_float, *shader_find, *rt_ctor, *rt_release;
    const MethodInfo *set_source, *set_url, *set_render_mode, *set_target_tex, *prepare, *is_prepared,
        *set_play_on_awake, *play, *pause, *stop, *is_playing, *get_time, *set_time, *set_speed, *set_skip_on_drop,
        *length, *width, *height, *set_audio_mode, *add_error;
    Il2CppClass *vp_class, *renderer_class, *material_class, *rt_class, *error_handler_class;
    void *shader; // UI/Default
    uint32_t shader_handle;
} M;

struct Screen {
    uint32_t h_quad, h_material, h_vp, h_rt; // GC handles
    void *quad, *transform, *renderer, *material, *vp, *rt;
    ScreenPlacement placement;
    ScreenState state;
    double length;
    float brightness;
    volatile int error;
    char path[512];
};

static char g_err[1024];

static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **params)
{
    if (!m)
        return NULL;
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("screen: %s threw: %.600s", what, g_err);
    return r;
}

static int unbox_bool(Il2CppObject *o) { return o ? *(uint8_t *)il2cpp.object_unbox(o) : 0; }
static uint32_t unbox_u32(Il2CppObject *o) { return o ? *(uint32_t *)il2cpp.object_unbox(o) : 0; }
static double unbox_f64(Il2CppObject *o) { return o ? *(double *)il2cpp.object_unbox(o) : 0; }

static void set_i32(const char *what, const MethodInfo *m, void *obj, int32_t v)
{
    void *args[] = {&v};
    call(what, m, obj, args);
}

static void set_bool(const char *what, const MethodInfo *m, void *obj, int v)
{
    uint8_t b = v ? 1 : 0;
    void *args[] = {&b};
    call(what, m, obj, args);
}

int screen_init(void)
{
    int missing = 0;
#define R(field, ns, klass, rva)                                                                                       \
    do {                                                                                                               \
        M.field = bridge_find_method_rva(NULL, ns, klass, rva);                                                        \
        if (!M.field) {                                                                                                \
            LOG("screen: %s.%s (0x%08X) not found", klass, #field, (unsigned)(rva));                                   \
            missing++;                                                                                                 \
        }                                                                                                              \
    } while (0)
    R(create_primitive, "UnityEngine", "GameObject", RVA_GO_CREATE_PRIMITIVE);
    R(add_component, "UnityEngine", "GameObject", RVA_GO_ADD_COMPONENT);
    R(get_component, "UnityEngine", "GameObject", RVA_GO_GET_COMPONENT);
    R(get_transform, "UnityEngine", "GameObject", RVA_GO_GET_TRANSFORM);
    R(set_name, "UnityEngine", "Object", RVA_OBJ_SET_NAME);
    R(destroy, "UnityEngine", "Object", RVA_OBJ_DESTROY);
    R(set_position, "UnityEngine", "Transform", RVA_TR_SET_POSITION);
    R(set_euler, "UnityEngine", "Transform", RVA_TR_SET_EULER);
    R(set_local_scale, "UnityEngine", "Transform", RVA_TR_SET_LOCAL_SCALE);
    R(renderer_set_enabled, "UnityEngine", "Renderer", RVA_RENDERER_SET_ENABLED);
    R(set_material, "UnityEngine", "Renderer", RVA_RENDERER_SET_MAT);
    R(mat_ctor, "UnityEngine", "Material", RVA_MAT_CTOR_SHADER);
    R(set_main_tex, "UnityEngine", "Material", RVA_MAT_SET_MAIN_TEX);
    R(set_color, "UnityEngine", "Material", RVA_MAT_SET_COLOR);
    R(set_float, "UnityEngine", "Material", RVA_MAT_SET_FLOAT);
    R(shader_find, "UnityEngine", "Shader", RVA_SHADER_FIND);
    R(rt_ctor, "UnityEngine", "RenderTexture", RVA_RT_CTOR);
    R(rt_release, "UnityEngine", "RenderTexture", RVA_RT_RELEASE);
    R(set_source, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_SOURCE);
    R(set_url, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_URL);
    R(set_render_mode, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_RENDER_MODE);
    R(set_target_tex, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_TARGET_TEX);
    R(prepare, "UnityEngine.Video", "VideoPlayer", RVA_VP_PREPARE);
    R(is_prepared, "UnityEngine.Video", "VideoPlayer", RVA_VP_IS_PREPARED);
    R(set_play_on_awake, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_PLAY_ON_AWAKE);
    R(play, "UnityEngine.Video", "VideoPlayer", RVA_VP_PLAY);
    R(pause, "UnityEngine.Video", "VideoPlayer", RVA_VP_PAUSE);
    R(stop, "UnityEngine.Video", "VideoPlayer", RVA_VP_STOP);
    R(is_playing, "UnityEngine.Video", "VideoPlayer", RVA_VP_IS_PLAYING);
    R(get_time, "UnityEngine.Video", "VideoPlayer", RVA_VP_GET_TIME);
    R(set_time, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_TIME);
    R(set_speed, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_SPEED);
    R(set_skip_on_drop, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_SKIP_ON_DROP);
    R(length, "UnityEngine.Video", "VideoPlayer", RVA_VP_LENGTH);
    R(width, "UnityEngine.Video", "VideoPlayer", RVA_VP_WIDTH);
    R(height, "UnityEngine.Video", "VideoPlayer", RVA_VP_HEIGHT);
    R(set_audio_mode, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_AUDIO_MODE);
    R(add_error, "UnityEngine.Video", "VideoPlayer", RVA_VP_ADD_ERROR);
#undef R
    M.vp_class = bridge_find_class(NULL, "UnityEngine.Video", "VideoPlayer");
    M.renderer_class = bridge_find_class(NULL, "UnityEngine", "Renderer");
    M.material_class = bridge_find_class(NULL, "UnityEngine", "Material");
    M.rt_class = bridge_find_class(NULL, "UnityEngine", "RenderTexture");
    FieldInfo *f = M.vp_class ? il2cpp.class_get_field_from_name(M.vp_class, "errorReceived") : NULL;
    M.error_handler_class = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL;
    if (!M.vp_class || !M.renderer_class || !M.material_class || !M.rt_class || !M.error_handler_class) {
        LOG("screen: a class is missing");
        missing++;
    }
    return missing;
}

static void *ui_default_shader(void)
{
    if (!M.shader) {
        void *args[] = {il2cpp.string_new("UI/Default")};
        M.shader = call("Shader.Find", M.shader_find, NULL, args);
        if (M.shader)
            M.shader_handle = il2cpp.gchandle_new(M.shader, false);
        else
            LOG("screen: shader UI/Default not found");
    }
    return M.shader;
}

static void on_error(void *context, void *source, Il2CppString *message, const MethodInfo *method)
{
    Screen *s = context;
    char text[400];
    LOG("screen: video error: %s", message ? bridge_string_utf8(message, text, sizeof(text)) : "(null)");
    s->error = 1;
}

static uint32_t keep(void *obj) { return obj ? il2cpp.gchandle_new(obj, false) : 0; }

static void apply_color(Screen *s)
{
    float c = s->brightness;
    float color[4] = {c, c, c, 1.0f};
    void *a[] = {color};
    call("Material.color", M.set_color, s->material, a);
}

Screen *screen_create(const char *path, const ScreenPlacement *placement)
{
    void *shader = ui_default_shader();
    if (!shader)
        return NULL;
    Screen *s = calloc(1, sizeof(Screen));
    if (!s)
        return NULL;
    snprintf(s->path, sizeof(s->path), "%s", path);
    s->placement = *placement;
    s->brightness = 1.0f;

    int32_t quad_type = 5; // PrimitiveType.Quad
    void *aq[] = {&quad_type};
    s->quad = call("GameObject.CreatePrimitive", M.create_primitive, NULL, aq);
    if (!s->quad)
        goto fail;
    s->h_quad = keep(s->quad);
    void *an[] = {il2cpp.string_new("CinemaScreen")};
    call("Object.name", M.set_name, s->quad, an);
    s->transform = call("GameObject.transform", M.get_transform, s->quad, NULL);
    void *ap[] = {s->placement.position};
    call("Transform.position", M.set_position, s->transform, ap);
    void *ae[] = {s->placement.rotation};
    call("Transform.eulerAngles", M.set_euler, s->transform, ae);
    float scale[3] = {s->placement.height * 16.0f / 9.0f, s->placement.height, 1.0f};
    void *as[] = {scale};
    call("Transform.localScale", M.set_local_scale, s->transform, as);

    void *ash[] = {shader};
    s->material = il2cpp.object_new(M.material_class);
    call("Material(Shader)", M.mat_ctor, s->material, ash);
    if (g_err[0])
        goto fail;
    s->h_material = keep(s->material);
    float mask = 14.0f; // RGB: leave the framebuffer alpha (bloom) alone
    void *am[] = {il2cpp.string_new("_ColorMask"), &mask};
    call("Material.SetFloat", M.set_float, s->material, am);
    apply_color(s);
    void *ar[] = {bridge_type_object(M.renderer_class)};
    s->renderer = call("GameObject.GetComponent(Renderer)", M.get_component, s->quad, ar);
    if (!s->renderer)
        goto fail;
    void *amat[] = {s->material};
    call("Renderer.material", M.set_material, s->renderer, amat);
    set_bool("Renderer.enabled", M.renderer_set_enabled, s->renderer, 0);

    void *av[] = {bridge_type_object(M.vp_class)};
    s->vp = call("GameObject.AddComponent(VideoPlayer)", M.add_component, s->quad, av);
    if (!s->vp)
        goto fail;
    s->h_vp = keep(s->vp);
    set_bool("VideoPlayer.playOnAwake", M.set_play_on_awake, s->vp, 0);
    set_bool("VideoPlayer.skipOnDrop", M.set_skip_on_drop, s->vp, 1);
    Il2CppObject *handler = bridge_new_delegate(M.error_handler_class, (void *)on_error, s);
    if (handler) {
        void *ah[] = {handler};
        call("VideoPlayer.errorReceived +=", M.add_error, s->vp, ah);
    }
    set_i32("VideoPlayer.audioOutputMode", M.set_audio_mode, s->vp, 0); // None: the song is the audio
    set_i32("VideoPlayer.source", M.set_source, s->vp, 1);              // Url
    set_i32("VideoPlayer.renderMode", M.set_render_mode, s->vp, 2);     // RenderTexture
    void *au[] = {il2cpp.string_new(path)};
    call("VideoPlayer.url", M.set_url, s->vp, au);
    call("VideoPlayer.Prepare", M.prepare, s->vp, NULL);
    s->state = SCREEN_PREPARING;
    LOG("screen: preparing %s", path);
    return s;

fail:
    LOG("screen: couldn't build the screen");
    screen_destroy(s);
    return NULL;
}

void screen_destroy(Screen *s)
{
    if (!s)
        return;
    if (s->vp)
        call("VideoPlayer.Stop", M.stop, s->vp, NULL);
    if (s->rt) {
        call("RenderTexture.Release", M.rt_release, s->rt, NULL);
        void *a[] = {s->rt};
        call("Object.Destroy(RenderTexture)", M.destroy, NULL, a);
    }
    if (s->material) {
        void *a[] = {s->material};
        call("Object.Destroy(Material)", M.destroy, NULL, a);
    }
    if (s->quad) {
        void *a[] = {s->quad};
        call("Object.Destroy(GameObject)", M.destroy, NULL, a);
    }
    uint32_t handles[] = {s->h_quad, s->h_material, s->h_vp, s->h_rt};
    for (size_t i = 0; i < sizeof(handles) / sizeof(handles[0]); i++)
        if (handles[i])
            il2cpp.gchandle_free(handles[i]);
    free(s);
}

ScreenState screen_update(Screen *s)
{
    if (!s || s->state != SCREEN_PREPARING)
        return s ? s->state : SCREEN_FAILED;
    if (s->error) {
        s->state = SCREEN_FAILED;
        return s->state;
    }
    if (!unbox_bool(call("VideoPlayer.isPrepared", M.is_prepared, s->vp, NULL)))
        return s->state;
    uint32_t w = unbox_u32(call("VideoPlayer.width", M.width, s->vp, NULL));
    uint32_t h = unbox_u32(call("VideoPlayer.height", M.height, s->vp, NULL));
    s->length = unbox_f64(call("VideoPlayer.length", M.length, s->vp, NULL));
    uint32_t long_side = w > h ? w : h, short_side = w > h ? h : w;
    if (!w || !h || long_side > MAX_LONG_SIDE || short_side > MAX_SHORT_SIDE) {
        LOG("screen: %ux%u: %s", w, h, !w || !h ? "no video size" : "above 1080p, not played");
        call("VideoPlayer.Stop", M.stop, s->vp, NULL);
        s->state = SCREEN_FAILED;
        return s->state;
    }
    int32_t rw = (int32_t)w, rh = (int32_t)h, depth = 0;
    void *ar[] = {&rw, &rh, &depth};
    s->rt = il2cpp.object_new(M.rt_class);
    call("RenderTexture(int, int, int)", M.rt_ctor, s->rt, ar);
    if (g_err[0]) {
        s->rt = NULL;
        s->state = SCREEN_FAILED;
        return s->state;
    }
    s->h_rt = keep(s->rt);
    void *at[] = {s->rt};
    call("VideoPlayer.targetTexture", M.set_target_tex, s->vp, at);
    call("Material.mainTexture", M.set_main_tex, s->material, at);
    float scale[3] = {s->placement.height * (float)w / (float)h, s->placement.height, 1.0f};
    void *as[] = {scale};
    call("Transform.localScale", M.set_local_scale, s->transform, as);
    LOG("screen: prepared %ux%u, %.2f s", w, h, s->length);
    s->state = SCREEN_READY;
    return s->state;
}

double screen_length(Screen *s) { return s->length; }

void screen_set_visible(Screen *s, int visible)
{
    set_bool("Renderer.enabled", M.renderer_set_enabled, s->renderer, visible);
}

void screen_set_brightness(Screen *s, float brightness)
{
    if (brightness < 0)
        brightness = 0;
    if (brightness > 1)
        brightness = 1;
    if (brightness == s->brightness)
        return;
    s->brightness = brightness;
    apply_color(s);
}

void screen_play(Screen *s) { call("VideoPlayer.Play", M.play, s->vp, NULL); }
void screen_pause(Screen *s) { call("VideoPlayer.Pause", M.pause, s->vp, NULL); }
int screen_is_playing(Screen *s) { return unbox_bool(call("VideoPlayer.isPlaying", M.is_playing, s->vp, NULL)); }
double screen_time(Screen *s) { return unbox_f64(call("VideoPlayer.time", M.get_time, s->vp, NULL)); }

void screen_seek(Screen *s, double seconds)
{
    void *a[] = {&seconds};
    call("VideoPlayer.time", M.set_time, s->vp, a);
}

void screen_set_speed(Screen *s, float speed)
{
    void *a[] = {&speed};
    call("VideoPlayer.playbackSpeed", M.set_speed, s->vp, a);
}
