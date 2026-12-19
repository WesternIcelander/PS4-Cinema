#include "screen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge/il2cpp_bridge.h"
#include "fsutil.h"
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
#define RVA_MESH_CTOR           0x02E24740
#define RVA_MESH_SET_VERTICES   0x02E27C60
#define RVA_MESH_SET_UV         0x02E27EA0
#define RVA_MESH_SET_TRIANGLES  0x02E31750
#define RVA_MF_SET_SHARED_MESH  0x02E236D0 // MeshFilter.sharedMesh
#define RVA_TR_SET_PARENT       0x02E760D0 // SetParent(Transform, bool)
#define RVA_TR_SET_LOCAL_POS    0x02E74670
#define RVA_MAT_SET_RENDER_QUEUE 0x02E1CF00

// Bloom: Beat Saber's bloom on PS4 comes from the framebuffer alpha. A glow layer over the screen writes alpha only,
// GLOW_ALPHA * sqrt(intensity) (Cinema scales its bloom by sqrt(intensity) too).
#define GLOW_ALPHA 0.15f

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
    const MethodInfo *mesh_ctor, *mesh_set_vertices, *mesh_set_uv, *mesh_set_triangles, *mf_set_shared_mesh;
    const MethodInfo *set_parent, *set_local_pos, *set_render_queue;
    Il2CppClass *vp_class, *renderer_class, *material_class, *rt_class, *error_handler_class;
    Il2CppClass *mesh_class, *mesh_filter_class, *collider_class, *vector3_class, *vector2_class, *int_class;
    void *shader; // UI/Default
    uint32_t shader_handle;
} M;

struct Screen {
    uint32_t h_quad, h_material, h_vp, h_rt, h_mesh, h_body, h_body_material; // GC handles
    void *quad, *transform, *renderer, *material, *vp, *rt, *mesh, *mesh_filter;
    void *body, *body_renderer, *body_material, *body_mesh_filter; // NULL without a body
    uint32_t h_glow, h_glow_material;
    void *glow, *glow_renderer, *glow_material, *glow_mesh_filter; // NULL without a glow
    float glow_alpha;
    int visible;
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
    R(mesh_ctor, "UnityEngine", "Mesh", RVA_MESH_CTOR);
    R(mesh_set_vertices, "UnityEngine", "Mesh", RVA_MESH_SET_VERTICES);
    R(mesh_set_uv, "UnityEngine", "Mesh", RVA_MESH_SET_UV);
    R(mesh_set_triangles, "UnityEngine", "Mesh", RVA_MESH_SET_TRIANGLES);
    R(mf_set_shared_mesh, "UnityEngine", "MeshFilter", RVA_MF_SET_SHARED_MESH);
    R(set_parent, "UnityEngine", "Transform", RVA_TR_SET_PARENT);
    R(set_local_pos, "UnityEngine", "Transform", RVA_TR_SET_LOCAL_POS);
    R(set_render_queue, "UnityEngine", "Material", RVA_MAT_SET_RENDER_QUEUE);
#undef R
    M.vp_class = bridge_find_class(NULL, "UnityEngine.Video", "VideoPlayer");
    M.renderer_class = bridge_find_class(NULL, "UnityEngine", "Renderer");
    M.material_class = bridge_find_class(NULL, "UnityEngine", "Material");
    M.rt_class = bridge_find_class(NULL, "UnityEngine", "RenderTexture");
    M.mesh_class = bridge_find_class(NULL, "UnityEngine", "Mesh");
    M.mesh_filter_class = bridge_find_class(NULL, "UnityEngine", "MeshFilter");
    M.collider_class = bridge_find_class(NULL, "UnityEngine", "Collider");
    M.vector3_class = bridge_find_class(NULL, "UnityEngine", "Vector3");
    M.vector2_class = bridge_find_class(NULL, "UnityEngine", "Vector2");
    M.int_class = bridge_find_class(NULL, "System", "Int32");
    if (!M.mesh_class || !M.mesh_filter_class || !M.vector3_class || !M.vector2_class || !M.int_class) {
        LOG("screen: a mesh class is missing");
        missing++;
    }
    FieldInfo *f = M.vp_class ? il2cpp.class_get_field_from_name(M.vp_class, "errorReceived") : NULL;
    M.error_handler_class = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL;
    if (!M.vp_class || !M.renderer_class || !M.material_class || !M.rt_class || !M.error_handler_class) {
        LOG("screen: a class is missing");
        missing++;
    }
    return missing;
}

// UI/Default. Cinema's colour blending (soft additive) needs blend factors as material properties: the game's
// Custom/CustomUI has them, but draws nothing on a plain mesh (tried 2026-12-19: a new material, a copy of UINoGlow
// without its split-alpha keyword, vertex colours, ImageView's extra UV channels), so the screen stays opaque, as
// Cinema's colorBlending off.
static void *screen_shader(void)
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

static void set_float(void *material, const char *name, float value)
{
    void *a[] = {il2cpp.string_new(name), &value};
    call("Material.SetFloat", M.set_float, material, a);
}

static void set_color(void *material, float r, float g, float b, float a)
{
    float color[4] = {r, g, b, a};
    void *args[] = {color};
    call("Material.color", M.set_color, material, args);
}

// A UI/Default material writing RGB only: Beat Saber uses the framebuffer alpha as bloom strength (alpha 1 glows
// white), so the alpha of what's behind is left alone.
static void *new_material(void)
{
    void *material = il2cpp.object_new(M.material_class);
    void *ash[] = {M.shader};
    call("Material(Shader)", M.mat_ctor, material, ash);
    if (g_err[0])
        return NULL;
    set_float(material, "_ColorMask", 14);
    return material;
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
    set_color(s->material, c, c, c, 1.0f);
}

// Cinema shows the body only while the screen is fully faded in.
static void apply_body(Screen *s)
{
    if (s->glow_material)
        set_color(s->glow_material, 1, 1, 1, s->glow_alpha * s->brightness);
    if (s->glow_renderer)
        set_bool("Renderer.enabled", M.renderer_set_enabled, s->glow_renderer, s->visible && s->brightness > 0);
    if (s->body_renderer)
        set_bool("Renderer.enabled", M.renderer_set_enabled, s->body_renderer, s->visible && s->brightness >= 1.0f);
}

static void destroy_component(void *go, Il2CppClass *klass)
{
    if (!klass)
        return;
    void *a[] = {bridge_type_object(klass)};
    void *c = call("GameObject.GetComponent", M.get_component, go, a);
    if (c) {
        void *d[] = {c};
        call("Object.Destroy(Component)", M.destroy, NULL, d);
    }
}

// Cinema's screen body: the screen's surface again, 1% larger, a little behind it, black. It hides what's behind the
// screen's edges (with the opaque screen it shows as a thin black frame).
static void create_body(Screen *s)
{
    int32_t quad_type = 5;
    void *aq[] = {&quad_type};
    s->body = call("GameObject.CreatePrimitive", M.create_primitive, NULL, aq);
    if (!s->body)
        return;
    s->h_body = keep(s->body);
    void *an[] = {il2cpp.string_new("CinemaScreenBody")};
    call("Object.name", M.set_name, s->body, an);
    destroy_component(s->body, M.collider_class);
    void *tr = call("GameObject.transform", M.get_transform, s->body, NULL);
    uint8_t world_stays = 0;
    void *apar[] = {s->transform, &world_stays};
    call("Transform.SetParent", M.set_parent, tr, apar);
    const float *p = s->placement.position;
    float distance = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
    float local[3] = {0, 0, distance / 250.0f > 0.05f ? distance / 250.0f : 0.05f};
    void *alp[] = {local};
    call("Transform.localPosition", M.set_local_pos, tr, alp);
    float scale[3] = {1.01f, 1.01f, 1.01f};
    void *asc[] = {scale};
    call("Transform.localScale", M.set_local_scale, tr, asc);
    void *amf[] = {bridge_type_object(M.mesh_filter_class)};
    s->body_mesh_filter = call("GameObject.GetComponent(MeshFilter)", M.get_component, s->body, amf);
    s->body_material = new_material();
    if (!s->body_material || !s->body_mesh_filter)
        return;
    s->h_body_material = keep(s->body_material);
    set_color(s->body_material, 0, 0, 0, 1);
    set_i32("Material.renderQueue", M.set_render_queue, s->body_material, 2999); // before the screen
    void *ar[] = {bridge_type_object(M.renderer_class)};
    s->body_renderer = call("GameObject.GetComponent(Renderer)", M.get_component, s->body, ar);
    if (!s->body_renderer)
        return;
    void *amat[] = {s->body_material};
    call("Renderer.material", M.set_material, s->body_renderer, amat);
    set_bool("Renderer.enabled", M.renderer_set_enabled, s->body_renderer, 0);
}

// A copy of the screen's surface as a child of the screen (the mesh is set in build_mesh). NULL on failure.
static void *child_surface(Screen *s, const char *name, float z, float scale_factor, void **mesh_filter, void **renderer,
                           void **material, uint32_t *h_obj, uint32_t *h_material)
{
    int32_t quad_type = 5;
    void *aq[] = {&quad_type};
    void *go = call("GameObject.CreatePrimitive", M.create_primitive, NULL, aq);
    if (!go)
        return NULL;
    *h_obj = keep(go);
    void *an[] = {il2cpp.string_new(name)};
    call("Object.name", M.set_name, go, an);
    destroy_component(go, M.collider_class);
    void *tr = call("GameObject.transform", M.get_transform, go, NULL);
    uint8_t world_stays = 0;
    void *apar[] = {s->transform, &world_stays};
    call("Transform.SetParent", M.set_parent, tr, apar);
    float local[3] = {0, 0, z};
    void *alp[] = {local};
    call("Transform.localPosition", M.set_local_pos, tr, alp);
    float scale[3] = {scale_factor, scale_factor, scale_factor};
    void *asc[] = {scale};
    call("Transform.localScale", M.set_local_scale, tr, asc);
    void *amf[] = {bridge_type_object(M.mesh_filter_class)};
    *mesh_filter = call("GameObject.GetComponent(MeshFilter)", M.get_component, go, amf);
    *material = new_material();
    if (!*material || !*mesh_filter)
        return go;
    *h_material = keep(*material);
    void *ar[] = {bridge_type_object(M.renderer_class)};
    *renderer = call("GameObject.GetComponent(Renderer)", M.get_component, go, ar);
    if (*renderer) {
        void *amat[] = {*material};
        call("Renderer.material", M.set_material, *renderer, amat);
        set_bool("Renderer.enabled", M.renderer_set_enabled, *renderer, 0);
    }
    return go;
}

// The glow layer: alpha only, drawn after the screen.
static void create_glow(Screen *s)
{
    float intensity = s->placement.bloom < 0 ? 1.0f : s->placement.bloom > 2 ? 2.0f : s->placement.bloom;
    float k = GLOW_ALPHA;
    char *data = NULL;
    size_t len = 0;
    // For development: /data/beatsaber/cinema/bloom-test holds a value for GLOW_ALPHA.
    if (fs_read_file(CN_PRIVATE_DIR "/bloom-test", 64, &data, &len) == 0 && data) {
        k = strtof(data, NULL);
        free(data);
        LOG("screen: bloom test: glow alpha %.3f", k);
    }
    s->glow_alpha = k * sqrtf(intensity);
    if (s->glow_alpha <= 0.0f)
        return;
    s->glow = child_surface(s, "CinemaScreenGlow", 0, 1, &s->glow_mesh_filter, &s->glow_renderer,
                            &s->glow_material, &s->h_glow, &s->h_glow_material);
    if (!s->glow_material)
        return;
    set_float(s->glow_material, "_ColorMask", 1); // alpha only
    set_i32("Material.renderQueue", M.set_render_queue, s->glow_material, 3001);
    LOG("screen: glow alpha %.3f (bloom %.2f)", s->glow_alpha, intensity);
}

// The screen surface, as Cinema's CurvedSurface: `segments` strips along an arc of `degrees`, centred on the
// object's origin, facing -z (the player). Automatic curvature: the arc's radius is the screen's distance from the
// origin, so the screen bends around the player.
static void build_mesh(Screen *s, float width, float height)
{
    const ScreenPlacement *p = &s->placement;
    int n = p->subsurfaces > 0 ? p->subsurfaces : 32;
    if (n > 512)
        n = 512;
    float length = p->curve_y_axis ? height : width;
    float degrees, radius;
    if (p->curvature < 0) {
        radius = sqrtf(p->position[0] * p->position[0] + p->position[1] * p->position[1] +
                       p->position[2] * p->position[2]);
        if (radius < 0.01f)
            radius = 0.01f;
        degrees = (float)(360.0 / (2 * M_PI * radius / length));
    } else {
        degrees = p->curvature < 0.0001f ? 0.0001f : p->curvature > 360 ? 360 : p->curvature;
        radius = (float)(360.0 / degrees / (2 * M_PI)) * length;
    }
    float arc = degrees * (float)M_PI / 180.0f;

    Il2CppArray *verts = il2cpp.array_new(M.vector3_class, (uintptr_t)(n + 2) * 2);
    Il2CppArray *uvs = il2cpp.array_new(M.vector2_class, (uintptr_t)(n + 2) * 2);
    Il2CppArray *tris = il2cpp.array_new(M.int_class, (uintptr_t)n * 6);
    float(*v)[3] = (float(*)[3])bridge_array_data(verts);
    float(*uv)[2] = (float(*)[2])bridge_array_data(uvs);
    int32_t *t = (int32_t *)bridge_array_data(tris);
    for (int i = 0, j = 0; i <= n; i++) {
        float theta = -0.5f + (float)i / n;
        float z = cosf(theta * arc) * radius - radius;
        float side = sinf(theta * arc) * radius;
        float u = (float)i / n;
        if (p->curve_y_axis) {
            float x = width / 2;
            v[i + n + 1][0] = x, v[i + n + 1][1] = side, v[i + n + 1][2] = z;
            v[i][0] = -x, v[i][1] = side, v[i][2] = z;
            uv[i + n + 1][0] = 1, uv[i + n + 1][1] = u;
            uv[i][0] = 0, uv[i][1] = u;
        } else {
            float y = height / 2;
            v[i][0] = side, v[i][1] = y, v[i][2] = z;
            v[i + n + 1][0] = side, v[i + n + 1][1] = -y, v[i + n + 1][2] = z;
            uv[i][0] = u, uv[i][1] = 1;
            uv[i + n + 1][0] = u, uv[i + n + 1][1] = 0;
        }
        if (i < n) {
            t[j++] = i, t[j++] = i + 1, t[j++] = i + n + 1;
            t[j++] = i + 1, t[j++] = i + n + 2, t[j++] = i + n + 1;
        }
    }

    void *mesh = il2cpp.object_new(M.mesh_class);
    call("Mesh()", M.mesh_ctor, mesh, NULL);
    void *a[] = {verts};
    call("Mesh.vertices", M.mesh_set_vertices, mesh, a);
    a[0] = uvs;
    call("Mesh.uv", M.mesh_set_uv, mesh, a);
    a[0] = tris;
    call("Mesh.triangles", M.mesh_set_triangles, mesh, a);
    a[0] = mesh;
    call("MeshFilter.sharedMesh", M.mf_set_shared_mesh, s->mesh_filter, a);
    if (s->body_mesh_filter)
        call("MeshFilter.sharedMesh", M.mf_set_shared_mesh, s->body_mesh_filter, a);
    if (s->glow_mesh_filter)
        call("MeshFilter.sharedMesh", M.mf_set_shared_mesh, s->glow_mesh_filter, a);
    if (s->mesh) {
        void *d[] = {s->mesh};
        call("Object.Destroy(Mesh)", M.destroy, NULL, d);
        il2cpp.gchandle_free(s->h_mesh);
    }
    s->mesh = mesh;
    s->h_mesh = keep(mesh);
    LOG("screen: %.1f x %.1f, %.1f degrees of arc (radius %.1f), %d segments", width, height, degrees, radius, n);
}

Screen *screen_create(const char *path, const ScreenPlacement *placement)
{
    void *shader = screen_shader();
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
    // The mesh is in world units (built once the video's aspect ratio is known); the primitive's collider would only
    // catch pointers and sabers.
    void *amf[] = {bridge_type_object(M.mesh_filter_class)};
    s->mesh_filter = call("GameObject.GetComponent(MeshFilter)", M.get_component, s->quad, amf);
    if (!s->mesh_filter)
        goto fail;
    if (M.collider_class) {
        void *acl[] = {bridge_type_object(M.collider_class)};
        void *collider = call("GameObject.GetComponent(Collider)", M.get_component, s->quad, acl);
        if (collider) {
            void *d[] = {collider};
            call("Object.Destroy(Collider)", M.destroy, NULL, d);
        }
    }

    s->material = new_material();
    if (!s->material)
        goto fail;
    s->h_material = keep(s->material);
    apply_color(s);
    void *ar[] = {bridge_type_object(M.renderer_class)};
    s->renderer = call("GameObject.GetComponent(Renderer)", M.get_component, s->quad, ar);
    if (!s->renderer)
        goto fail;
    void *amat[] = {s->material};
    call("Renderer.material", M.set_material, s->renderer, amat);
    set_bool("Renderer.enabled", M.renderer_set_enabled, s->renderer, 0);
    if (placement->body)
        create_body(s);
    create_glow(s);
    if (s->body)
        LOG("screen: with a body");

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
    if (s->body_material) {
        void *a[] = {s->body_material};
        call("Object.Destroy(Material)", M.destroy, NULL, a);
    }
    if (s->glow_material) {
        void *a[] = {s->glow_material};
        call("Object.Destroy(Material)", M.destroy, NULL, a);
    }
    if (s->quad) { // the body goes with it (child)
        void *a[] = {s->quad};
        call("Object.Destroy(GameObject)", M.destroy, NULL, a);
    }
    if (s->mesh) {
        void *a[] = {s->mesh};
        call("Object.Destroy(Mesh)", M.destroy, NULL, a);
    }
    uint32_t handles[] = {s->h_quad, s->h_material, s->h_vp, s->h_rt, s->h_mesh, s->h_body, s->h_body_material, s->h_glow, s->h_glow_material};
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
    build_mesh(s, s->placement.height * (float)w / (float)h, s->placement.height);
    LOG("screen: prepared %ux%u, %.2f s", w, h, s->length);
    s->state = SCREEN_READY;
    return s->state;
}

double screen_length(Screen *s) { return s->length; }

void screen_set_visible(Screen *s, int visible)
{
    s->visible = visible;
    set_bool("Renderer.enabled", M.renderer_set_enabled, s->renderer, visible);
    apply_body(s);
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
    apply_body(s);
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
