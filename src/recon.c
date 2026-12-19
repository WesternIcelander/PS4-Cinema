// Step 1 recon: does Unity's VideoPlayer play an MP4 from a file path on PS4, and what does it cost per frame?
// Once the main menu is up, plays a 720p video and then a 1080p one on a quad in front of the player (Cinema's menu
// placement) and logs decoder state, errors and frame times to cinema.log. Main thread only (from the tick hook).

#include <stdio.h>
#include <string.h>

#include "bridge/il2cpp_bridge.h"
#include "fsutil.h"
#include "log.h"
#include "recon.h"

// Dump RVAs (Il2CppUserAssemblies.prx, patch 2.04).
#define RVA_GO_CTOR_NAME        0x02E641E0 // GameObject(string)
#define RVA_GO_CREATE_PRIMITIVE 0x02E62D30 // GameObject.CreatePrimitive(PrimitiveType)
#define RVA_GO_ADD_COMPONENT    0x02E63850 // GameObject.AddComponent(Type)
#define RVA_GO_GET_COMPONENT    0x02E5D5C0 // GameObject.GetComponent(Type)
#define RVA_GO_GET_TRANSFORM    0x02E63AB0
#define RVA_TR_SET_POSITION     0x02E74480
#define RVA_TR_SET_LOCAL_SCALE  0x02E75D40
#define RVA_RENDERER_SET_MAT    0x02E13030 // Renderer.material set
#define RVA_MAT_CTOR_SHADER     0x02E1AB80 // Material(Shader)
#define RVA_MAT_SET_MAIN_TEX    0x02E1B640
#define RVA_SHADER_FIND         0x02E14F10
#define RVA_RT_CTOR             0x02E46F00 // RenderTexture(int, int, int)
#define RVA_TIME_UNSCALED_DT    0x02E6EB60
#define RVA_TIME_REALTIME       0x02E6D070
#define RVA_TIME_FRAME_COUNT    0x02E6ED00
#define RVA_VP_SET_SOURCE       0x031E96E0
#define RVA_VP_SET_URL          0x031E9840
#define RVA_VP_SET_RENDER_MODE  0x031E99A0
#define RVA_VP_SET_TARGET_TEX   0x031E9B50
#define RVA_VP_PREPARE          0x031E9F70
#define RVA_VP_IS_PREPARED      0x031E9FC0
#define RVA_VP_SET_PLAY_ON_AWAKE 0x031EA110
#define RVA_VP_PLAY             0x031EA170
#define RVA_VP_STOP             0x031EA210
#define RVA_VP_IS_PLAYING       0x031EA260
#define RVA_VP_GET_TIME         0x031EA350
#define RVA_VP_GET_FRAME        0x031EA400
#define RVA_VP_FRAME_COUNT      0x031EAAB0
#define RVA_VP_FRAME_RATE       0x031EAB00
#define RVA_VP_LENGTH           0x031EAB50
#define RVA_VP_WIDTH            0x031EABA0
#define RVA_VP_HEIGHT           0x031EABF0
#define RVA_VP_SET_AUDIO_MODE   0x031EB1C0
#define RVA_VP_ADD_ERROR        0x031EB960
#define RVA_VP_SET_LOOPING      0x031EA6F0
#define RVA_RES_FIND_ALL        0x02E5AED0 // Resources.FindObjectsOfTypeAll(Type)
#define RVA_OBJ_GET_NAME        0x02E69820
#define RVA_MAT_SET_SHADER      0x02E1AE20
#define RVA_MAT_SET_COLOR       0x02E1B190
#define RVA_TEX2D_CTOR          0x02E3DD20 // Texture2D(int, int)
#define RVA_TEX2D_READ_PIXELS   0x02E3F060 // ReadPixels(Rect, int, int)
#define RVA_TEX2D_GET_PIXEL     0x02E3E3E0
#define RVA_RT_SET_ACTIVE       0x02E447C0
#define RVA_SHADER_PROP_COUNT   0x02E19E80
#define RVA_SHADER_PROP_NAME    0x02E19F30
#define RVA_SHADER_PROP_TYPE    0x02E19FF0
#define RVA_MAT_SET_FLOAT       0x02E20670 // SetFloat(string, float)

#define VIDEO_720  "/data/beatsaber/CustomLevels/3da61 (ABCD - Lalahti, Jonas_0_0)/NAYEON _ABCD_ M_V.mp4"
#define VIDEO_1080 "/data/beatsaber/CustomLevels/3af78 (Respectless - Hazbin Hotel - Meme Doggo)/Respectless.mp4"

#define PLAY_SECONDS 20.0f
#define BASELINE_SECONDS 5.0f

static struct {
    const MethodInfo *go_ctor, *create_primitive, *add_component, *get_component, *get_transform;
    const MethodInfo *set_position, *set_local_scale, *set_material, *mat_ctor, *set_main_tex, *shader_find, *rt_ctor;
    const MethodInfo *unscaled_dt, *realtime, *time_frame_count;
    const MethodInfo *set_source, *set_url, *set_render_mode, *set_target_tex, *prepare, *is_prepared, *set_play_on_awake;
    const MethodInfo *play, *stop, *is_playing, *get_time, *get_frame, *frame_count, *frame_rate, *length, *width,
        *height, *set_audio_mode, *add_error, *set_looping, *find_all, *get_name, *set_shader, *set_color, *tex_ctor, *read_pixels, *get_pixel, *rt_set_active, *prop_count, *prop_name, *prop_type, *set_float;
    Il2CppClass *vp_class, *renderer_class, *error_handler_class;
} M;

static char g_err[1024];

static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **params)
{
    if (!m) {
        LOG("recon: %s: method not found", what);
        g_err[0] = '?';
        return NULL;
    }
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("recon: %s threw: %.600s", what, g_err);
    return r;
}

static int unbox_bool(Il2CppObject *o) { return o ? *(uint8_t *)il2cpp.object_unbox(o) : -1; }
static uint32_t unbox_u32(Il2CppObject *o) { return o ? *(uint32_t *)il2cpp.object_unbox(o) : 0; }
static int64_t unbox_i64(Il2CppObject *o) { return o ? *(int64_t *)il2cpp.object_unbox(o) : -1; }
static float unbox_f32(Il2CppObject *o) { return o ? *(float *)il2cpp.object_unbox(o) : -1.0f; }
static double unbox_f64(Il2CppObject *o) { return o ? *(double *)il2cpp.object_unbox(o) : -1.0; }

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

static int resolve(void)
{
    int missing = 0;
#define R(field, ns, klass, rva)                                                                                       \
    do {                                                                                                               \
        M.field = bridge_find_method_rva(NULL, ns, klass, rva);                                                        \
        if (!M.field) {                                                                                                \
            LOG("recon: %s.%s (0x%08X) not found", klass, #field, (unsigned)(rva));                                    \
            missing++;                                                                                                 \
        }                                                                                                              \
    } while (0)
    R(go_ctor, "UnityEngine", "GameObject", RVA_GO_CTOR_NAME);
    R(create_primitive, "UnityEngine", "GameObject", RVA_GO_CREATE_PRIMITIVE);
    R(add_component, "UnityEngine", "GameObject", RVA_GO_ADD_COMPONENT);
    R(get_component, "UnityEngine", "GameObject", RVA_GO_GET_COMPONENT);
    R(get_transform, "UnityEngine", "GameObject", RVA_GO_GET_TRANSFORM);
    R(set_position, "UnityEngine", "Transform", RVA_TR_SET_POSITION);
    R(set_local_scale, "UnityEngine", "Transform", RVA_TR_SET_LOCAL_SCALE);
    R(set_material, "UnityEngine", "Renderer", RVA_RENDERER_SET_MAT);
    R(mat_ctor, "UnityEngine", "Material", RVA_MAT_CTOR_SHADER);
    R(set_main_tex, "UnityEngine", "Material", RVA_MAT_SET_MAIN_TEX);
    R(shader_find, "UnityEngine", "Shader", RVA_SHADER_FIND);
    R(rt_ctor, "UnityEngine", "RenderTexture", RVA_RT_CTOR);
    R(unscaled_dt, "UnityEngine", "Time", RVA_TIME_UNSCALED_DT);
    R(realtime, "UnityEngine", "Time", RVA_TIME_REALTIME);
    R(time_frame_count, "UnityEngine", "Time", RVA_TIME_FRAME_COUNT);
    R(set_source, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_SOURCE);
    R(set_url, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_URL);
    R(set_render_mode, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_RENDER_MODE);
    R(set_target_tex, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_TARGET_TEX);
    R(prepare, "UnityEngine.Video", "VideoPlayer", RVA_VP_PREPARE);
    R(is_prepared, "UnityEngine.Video", "VideoPlayer", RVA_VP_IS_PREPARED);
    R(set_play_on_awake, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_PLAY_ON_AWAKE);
    R(play, "UnityEngine.Video", "VideoPlayer", RVA_VP_PLAY);
    R(stop, "UnityEngine.Video", "VideoPlayer", RVA_VP_STOP);
    R(is_playing, "UnityEngine.Video", "VideoPlayer", RVA_VP_IS_PLAYING);
    R(get_time, "UnityEngine.Video", "VideoPlayer", RVA_VP_GET_TIME);
    R(get_frame, "UnityEngine.Video", "VideoPlayer", RVA_VP_GET_FRAME);
    R(frame_count, "UnityEngine.Video", "VideoPlayer", RVA_VP_FRAME_COUNT);
    R(frame_rate, "UnityEngine.Video", "VideoPlayer", RVA_VP_FRAME_RATE);
    R(length, "UnityEngine.Video", "VideoPlayer", RVA_VP_LENGTH);
    R(width, "UnityEngine.Video", "VideoPlayer", RVA_VP_WIDTH);
    R(height, "UnityEngine.Video", "VideoPlayer", RVA_VP_HEIGHT);
    R(set_audio_mode, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_AUDIO_MODE);
    R(add_error, "UnityEngine.Video", "VideoPlayer", RVA_VP_ADD_ERROR);
    R(set_looping, "UnityEngine.Video", "VideoPlayer", RVA_VP_SET_LOOPING);
    R(tex_ctor, "UnityEngine", "Texture2D", RVA_TEX2D_CTOR);
    R(read_pixels, "UnityEngine", "Texture2D", RVA_TEX2D_READ_PIXELS);
    R(get_pixel, "UnityEngine", "Texture2D", RVA_TEX2D_GET_PIXEL);
    R(rt_set_active, "UnityEngine", "RenderTexture", RVA_RT_SET_ACTIVE);
    R(prop_count, "UnityEngine", "Shader", RVA_SHADER_PROP_COUNT);
    R(prop_name, "UnityEngine", "Shader", RVA_SHADER_PROP_NAME);
    R(prop_type, "UnityEngine", "Shader", RVA_SHADER_PROP_TYPE);
    R(set_float, "UnityEngine", "Material", RVA_MAT_SET_FLOAT);
    R(find_all, "UnityEngine", "Resources", RVA_RES_FIND_ALL);
    R(get_name, "UnityEngine", "Object", RVA_OBJ_GET_NAME);
    R(set_shader, "UnityEngine", "Material", RVA_MAT_SET_SHADER);
    R(set_color, "UnityEngine", "Material", RVA_MAT_SET_COLOR);
#undef R
    M.vp_class = bridge_find_class(NULL, "UnityEngine.Video", "VideoPlayer");
    M.renderer_class = bridge_find_class(NULL, "UnityEngine", "Renderer");
    // The nested delegate type, from the event's backing field.
    FieldInfo *f = M.vp_class ? il2cpp.class_get_field_from_name(M.vp_class, "errorReceived") : NULL;
    M.error_handler_class = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL;
    if (!M.vp_class || !M.renderer_class || !M.error_handler_class) {
        LOG("recon: classes: VideoPlayer %p Renderer %p ErrorEventHandler %p", (void *)M.vp_class,
            (void *)M.renderer_class, (void *)M.error_handler_class);
        missing++;
    }
    return missing;
}

// --- State ------------------------------------------------------------------------------------------------------

enum { S_IDLE, S_BASELINE, S_PREPARING, S_PLAYING, S_SHADERS, S_DONE };

static int g_state = S_IDLE;
static int g_video;                 // 0: 720p, 1: 1080p
static int g_url_form;              // 0: plain path, 1: file:// URL
static void *g_quad, *g_material, *g_vp, *g_rt, *g_probe;
static uint32_t g_handles[8];
static int g_nhandles;
static float g_phase_start, g_last_report;
static double g_dt_sum, g_dt_max;
static int g_dt_n, g_dt_over;       // frames, frames over 1.5x the median-ish budget (16.7 ms at 60 Hz)
static volatile int g_error;        // errorReceived fired since the last check
static int64_t g_last_frame;

static void keep(void *obj)
{
    if (obj && g_nhandles < (int)(sizeof(g_handles) / sizeof(g_handles[0])))
        g_handles[g_nhandles++] = il2cpp.gchandle_new(obj, false);
}

static float now(void) { return unbox_f32(call("Time.realtimeSinceStartup", M.realtime, NULL, NULL)); }

static void reset_stats(void)
{
    g_dt_sum = g_dt_max = 0;
    g_dt_n = g_dt_over = 0;
}

static void on_error(void *context, void *source, Il2CppString *message, const MethodInfo *method)
{
    char text[512];
    LOG("recon: errorReceived: %s", message ? bridge_string_utf8(message, text, sizeof(text)) : "(null)");
    g_error = 1;
}

static void *new_object(Il2CppClass *k, const MethodInfo *ctor, void **args)
{
    void *o = il2cpp.object_new(k);
    call("ctor", ctor, o, args);
    return g_err[0] ? NULL : o;
}

static void *find_shader(void)
{
    static const char *names[] = {"Unlit/Texture", "UI/Default", "Sprites/Default", "Legacy Shaders/Diffuse",
                                  "Standard", "Custom/SimpleTexture", "Unlit/Transparent"};
    void *found = NULL;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        void *args[] = {il2cpp.string_new(names[i])};
        void *s = call("Shader.Find", M.shader_find, NULL, args);
        LOG("recon: Shader.Find(\"%s\"): %s", names[i], s ? "found" : "missing");
        if (s && !found)
            found = s;
    }
    return found;
}

static int build_scene(void)
{
    int32_t quad_type = 5; // PrimitiveType.Quad
    void *args1[] = {&quad_type};
    g_quad = call("GameObject.CreatePrimitive", M.create_primitive, NULL, args1);
    if (!g_quad)
        return 0;
    keep(g_quad);
    void *tr = call("GameObject.transform", M.get_transform, g_quad, NULL);
    float pos[3] = {0.0f, 4.0f, 16.0f}, scale[3] = {8.0f * 16.0f / 9.0f, 8.0f, 1.0f};
    void *ap[] = {pos};
    call("Transform.position", M.set_position, tr, ap);
    void *as[] = {scale};
    call("Transform.localScale", M.set_local_scale, tr, as);

    void *shader = find_shader();
    if (shader) {
        void *ac[] = {shader};
        Il2CppClass *mat_class = bridge_find_class(NULL, "UnityEngine", "Material");
        g_material = new_object(mat_class, M.mat_ctor, ac);
        keep(g_material);
        void *rtype = bridge_type_object(M.renderer_class);
        void *ag[] = {rtype};
        void *renderer = call("GameObject.GetComponent(Renderer)", M.get_component, g_quad, ag);
        if (renderer && g_material) {
            void *am[] = {g_material};
            call("Renderer.material", M.set_material, renderer, am);
        }
    }

    void *vtype = bridge_type_object(M.vp_class);
    void *av[] = {vtype};
    g_vp = call("GameObject.AddComponent(VideoPlayer)", M.add_component, g_quad, av);
    if (!g_vp)
        return 0;
    keep(g_vp);
    set_bool("VideoPlayer.playOnAwake", M.set_play_on_awake, g_vp, 0);
    set_bool("VideoPlayer.isLooping", M.set_looping, g_vp, 1);
    Il2CppObject *handler = bridge_new_delegate(M.error_handler_class, (void *)on_error, NULL);
    if (handler) {
        void *ae[] = {handler};
        call("VideoPlayer.errorReceived +=", M.add_error, g_vp, ae);
    }
    set_i32("VideoPlayer.audioOutputMode", M.set_audio_mode, g_vp, 0); // None
    set_i32("VideoPlayer.source", M.set_source, g_vp, 1);              // Url
    set_i32("VideoPlayer.renderMode", M.set_render_mode, g_vp, 2);     // RenderTexture
    LOG("recon: scene built (quad %p, material %p, player %p)", g_quad, g_material, g_vp);
    return 1;
}

static void url_escape(const char *path, char *out, size_t cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)path; *p && n + 4 < cap; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
            strchr("/-_.~", *p)) {
            out[n++] = (char)*p;
        } else {
            out[n++] = '%';
            out[n++] = hex[*p >> 4];
            out[n++] = hex[*p & 15];
        }
    }
    out[n] = 0;
}

static void start_video(void)
{
    const char *path = g_video ? VIDEO_1080 : VIDEO_720;
    char url[600];
    if (g_url_form == 0) {
        snprintf(url, sizeof(url), "%s", path);
    } else {
        char esc[560];
        url_escape(path, esc, sizeof(esc));
        snprintf(url, sizeof(url), "file://%s", esc);
    }
    LOG("recon: video %d (%s), url form %d: %s", g_video, g_video ? "1080p" : "720p", g_url_form, url);
    g_error = 0;
    call("VideoPlayer.Stop", M.stop, g_vp, NULL);
    void *au[] = {il2cpp.string_new(url)};
    call("VideoPlayer.url", M.set_url, g_vp, au);
    call("VideoPlayer.Prepare", M.prepare, g_vp, NULL);
    g_state = S_PREPARING;
    g_phase_start = now();
    g_last_report = g_phase_start;
}

static void report(const char *phase)
{
    double avg = g_dt_n ? g_dt_sum / g_dt_n * 1000.0 : 0;
    if (g_state == S_PLAYING) {
        int64_t frame = unbox_i64(call("VideoPlayer.frame", M.get_frame, g_vp, NULL));
        LOG("recon: %s: t=%.2f frame=%lld (+%lld) playing=%d | dt avg %.2f ms max %.2f ms, %d/%d frames > 20 ms (rendered frames)",
            phase, unbox_f64(call("VideoPlayer.time", M.get_time, g_vp, NULL)), (long long)frame,
            (long long)(frame - g_last_frame), unbox_bool(call("VideoPlayer.isPlaying", M.is_playing, g_vp, NULL)),
            avg, g_dt_max * 1000.0, g_dt_over, g_dt_n);
        g_last_frame = frame;
    } else {
        LOG("recon: %s: dt avg %.2f ms max %.2f ms, %d/%d frames > 20 ms", phase, avg, g_dt_max * 1000.0, g_dt_over,
            g_dt_n);
    }
    reset_stats();
}

// --- Shaders: which shader shows the video without Beat Saber's bloom washing it out? ----------------------------
// Beat Saber uses the framebuffer's alpha as bloom strength: a shader that writes alpha 1 glows white.

static Il2CppArray *all_shaders(void)
{
    Il2CppClass *shader_class = bridge_find_class(NULL, "UnityEngine", "Shader");
    void *args[] = {bridge_type_object(shader_class)};
    return (Il2CppArray *)call("Resources.FindObjectsOfTypeAll(Shader)", M.find_all, NULL, args);
}

// A loaded shader by name (Shader.Find only finds shaders the build marked as findable).
static void *loaded_shader(const char *wanted)
{
    Il2CppArray *all = all_shaders();
    uintptr_t n = all ? il2cpp.array_length(all) : 0;
    for (uintptr_t i = 0; i < n; i++) {
        char name[160];
        Il2CppString *s = (Il2CppString *)call("Object.name", M.get_name, bridge_array_data(all)[i], NULL);
        if (strcmp(bridge_string_utf8(s, name, sizeof(name)), wanted) == 0)
            return bridge_array_data(all)[i];
    }
    return NULL;
}

static void log_properties(const char *shader_name)
{
    void *shader = loaded_shader(shader_name);
    if (!shader) {
        LOG("recon: %s: not loaded", shader_name);
        return;
    }
    int32_t n = (int32_t)unbox_u32(call("Shader.GetPropertyCount", M.prop_count, shader, NULL));
    LOG("recon: %s: %d properties (type 0 color, 1 vector, 2 float, 3 range, 4 texture):", shader_name, n);
    char line[400];
    size_t len = 0;
    for (int32_t i = 0; i < n; i++) {
        void *a[] = {&i};
        char name[64];
        bridge_string_utf8((Il2CppString *)call("Shader.GetPropertyName", M.prop_name, shader, a), name, sizeof(name));
        uint32_t type = unbox_u32(call("Shader.GetPropertyType", M.prop_type, shader, a));
        if (len > 300) {
            LOG("recon:   %s", line);
            len = 0;
        }
        len += (size_t)snprintf(line + len, sizeof(line) - len, " %s:%u", name, type);
    }
    if (len)
        LOG("recon:   %s", line);
}

static void log_shaders(void)
{
    Il2CppArray *all = all_shaders();
    if (!all)
        return;
    uintptr_t n = il2cpp.array_length(all);
    LOG("recon: %u shaders loaded:", (unsigned)n);
    char line[900];
    size_t len = 0;
    for (uintptr_t i = 0; i < n; i++) {
        char name[160];
        Il2CppString *s = (Il2CppString *)call("Object.name", M.get_name, bridge_array_data(all)[i], NULL);
        bridge_string_utf8(s, name, sizeof(name));
        if (len + strlen(name) + 3 > 380) {
            LOG("recon:   %s", line);
            len = 0;
        }
        len += (size_t)snprintf(line + len, sizeof(line) - len, "%s%s", len ? " | " : "", name);
    }
    if (len)
        LOG("recon:   %s", line);
    static const char *candidates[] = {"UI/Default", "Custom/CustomUI", "Custom/SimpleLit", "Custom/OpaqueNeonLight",
                                       "Custom/Parametric3SliceSprite", "Custom/OverlayQuad", "Custom/FadeOutTexture",
                                       "Custom/BloomSkyboxQuad"};
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++)
        log_properties(candidates[i]);
}

static const struct {
    const char *shader;
    int color_mask; // -1: leave it
} k_steps[] = {
    {"UI/Default", 14}, // RGB only: alpha (bloom) left alone
};
#define STEP_SECONDS 15.0f
static int g_step = -1;
// Reads a few pixels of the video's RenderTexture back to the CPU: are decoded frames arriving in it?
static void probe_pixels(void)
{
    if (!g_rt)
        return;
    if (!g_probe) {
        Il2CppClass *tex_class = bridge_find_class(NULL, "UnityEngine", "Texture2D");
        int32_t one = 1;
        void *a[] = {&one, &one};
        g_probe = new_object(tex_class, M.tex_ctor, a);
        keep(g_probe);
        if (!g_probe)
            return;
    }
    static const float points[][2] = {{0.5f, 0.5f}, {0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}};
    char line[400];
    size_t len = 0;
    for (size_t i = 0; i < sizeof(points) / sizeof(points[0]); i++) {
        void *aa[] = {g_rt};
        call("RenderTexture.active", M.rt_set_active, NULL, aa);
        float rect[4] = {points[i][0] * 1280.0f, points[i][1] * 720.0f, 1.0f, 1.0f};
        int32_t zero = 0;
        void *ar[] = {rect, &zero, &zero};
        call("Texture2D.ReadPixels", M.read_pixels, g_probe, ar);
        void *an[] = {NULL};
        call("RenderTexture.active", M.rt_set_active, NULL, an);
        void *ap[] = {&zero, &zero};
        Il2CppObject *c = call("Texture2D.GetPixel", M.get_pixel, g_probe, ap);
        float *v = c ? (float *)il2cpp.object_unbox(c) : NULL;
        if (v)
            len += (size_t)snprintf(line + len, sizeof(line) - len, " (%.2f %.2f %.2f %.2f)", v[0], v[1], v[2], v[3]);
    }
    LOG("recon: RenderTexture pixels:%s", line);
}

static void next_step(float t)
{
    probe_pixels();
    g_step = (g_step + 1) % (int)(sizeof(k_steps) / sizeof(k_steps[0]));
    void *shader = loaded_shader(k_steps[g_step].shader);
    if (!shader)
        LOG("recon: shader %s not loaded, keeping the previous one", k_steps[g_step].shader);
    if (shader && g_material) {
        void *as[] = {shader};
        call("Material.shader", M.set_shader, g_material, as);
        float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        void *ac[] = {color};
        call("Material.color", M.set_color, g_material, ac);
        if (k_steps[g_step].color_mask >= 0) {
            float mask = (float)k_steps[g_step].color_mask;
            void *am[] = {il2cpp.string_new("_ColorMask"), &mask};
            call("Material.SetFloat", M.set_float, g_material, am);
        }
    }
    LOG("recon: step %d: shader %s, _ColorMask %d", g_step, k_steps[g_step].shader, k_steps[g_step].color_mask);
    g_phase_start = t;
}
static void finish(void)
{
    if (g_vp)
        call("VideoPlayer.Stop", M.stop, g_vp, NULL);
    LOG("recon: done");
    g_state = S_DONE;
}

void recon_tick(int menu_ready)
{
    if (g_state == S_DONE)
        return;
    if (g_state == S_IDLE) {
        if (!menu_ready)
            return;
        if (resolve() != 0) {
            LOG("recon: missing methods, giving up");
            g_state = S_DONE;
            return;
        }
        if (fs_file_size(CN_PRIVATE_DIR "/recon-shaders") >= 0) {
            // Only the shader list and the candidates' properties (no videos).
            log_shaders();
            finish();
            return;
        }
        LOG("recon: main menu up, measuring a baseline for %.0f s", BASELINE_SECONDS);
        g_state = S_BASELINE;
        g_phase_start = g_last_report = now();
        reset_stats();
        return;
    }

    // Several MonoKernels tick per frame: count each rendered frame once.
    static int32_t last_frame_count = -1;
    int32_t frame_count = (int32_t)unbox_u32(call("Time.frameCount", M.time_frame_count, NULL, NULL));
    if (frame_count != last_frame_count) {
        last_frame_count = frame_count;
        float dt = unbox_f32(call("Time.unscaledDeltaTime", M.unscaled_dt, NULL, NULL));
        g_dt_sum += dt;
        g_dt_n++;
        if (dt > g_dt_max)
            g_dt_max = dt;
        if (dt > 0.020f)
            g_dt_over++;
    }
    float t = now();

    switch (g_state) {
    case S_BASELINE:
        if (t - g_phase_start >= BASELINE_SECONDS) {
            report("baseline (no video)");
            if (!build_scene()) {
                finish();
                return;
            }
            start_video();
        }
        break;
    case S_PREPARING:
        if (g_error) {
            if (g_url_form == 0) {
                LOG("recon: plain path failed, trying a file:// URL");
                g_url_form = 1;
                start_video();
            } else {
                finish();
            }
            return;
        }
        if (unbox_bool(call("VideoPlayer.isPrepared", M.is_prepared, g_vp, NULL)) == 1) {
            uint32_t w = unbox_u32(call("VideoPlayer.width", M.width, g_vp, NULL));
            uint32_t h = unbox_u32(call("VideoPlayer.height", M.height, g_vp, NULL));
            LOG("recon: prepared in %.2f s: %ux%u, %.3f fps, %llu frames, %.2f s long", t - g_phase_start, w, h,
                unbox_f32(call("VideoPlayer.frameRate", M.frame_rate, g_vp, NULL)),
                (unsigned long long)unbox_i64(call("VideoPlayer.frameCount", M.frame_count, g_vp, NULL)),
                unbox_f64(call("VideoPlayer.length", M.length, g_vp, NULL)));
            Il2CppClass *rt_class = bridge_find_class(NULL, "UnityEngine", "RenderTexture");
            int32_t rw = (int32_t)(w ? w : 1280), rh = (int32_t)(h ? h : 720), depth = 0;
            void *ar[] = {&rw, &rh, &depth};
            void *rt = new_object(rt_class, M.rt_ctor, ar);
            keep(rt);
            g_rt = rt;
            void *at[] = {rt};
            call("VideoPlayer.targetTexture", M.set_target_tex, g_vp, at);
            if (g_material)
                call("Material.mainTexture", M.set_main_tex, g_material, at);
            report("preparing");
            call("VideoPlayer.Play", M.play, g_vp, NULL);
            g_state = S_PLAYING;
            g_last_frame = 0;
            g_phase_start = g_last_report = t;
        } else if (t - g_phase_start > 15.0f) {
            LOG("recon: not prepared after 15 s");
            finish();
        }
        break;
    case S_PLAYING:
        if (g_error)
            LOG("recon: error while playing");
        g_error = 0;
        if (t - g_last_report >= 2.0f) {
            report(g_video ? "1080p" : "720p");
            g_last_report = t;
        }
        if (t - g_phase_start >= 1.0f && g_step < 0) {
            log_shaders();
            next_step(t); // UI/Default, RGB only
        }
        if (t - g_phase_start >= 30.0f) {
            if (g_video == 0) {
                g_video = 1;
                start_video();
            } else {
                call("VideoPlayer.Stop", M.stop, g_vp, NULL);
                LOG("recon: video stopped, measuring for 15 s");
                g_state = S_SHADERS;
                g_phase_start = t;
            }
        }
        break;
    case S_SHADERS: // after the videos: no video playing
        if (t - g_last_report >= 5.0f) {
            report("stopped");
            g_last_report = t;
        }
        if (t - g_phase_start >= 15.0f)
            finish();
        break;
    }
}
