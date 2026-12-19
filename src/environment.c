// Port of Cinema's EnvironmentController (github.com/Kevga/BeatSaberCinema, Environment/EnvironmentController.cs).
//
// The level's objects are listed once (Resources.FindObjectsOfTypeAll(GameObject), kept if they belong to the
// environment's scene or the gameplay scenes), with their names, parent names and whether they were active then, as
// Cinema's EnvironmentObject caches them. "Last" below is Cinema's LastOrDefault over that list. Unity's getters and
// setters are called through their function pointers: a scan touches thousands of objects.

#include "environment.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "bridge/il2cpp_bridge.h"
#include "fsutil.h"
#include "log.h"

#define CLONE_SUFFIX   " (CinemaClone)"
#define CLONE_Z_OFFSET 200.0f
#define MAX_MODS       256

// Dump RVAs (2.04).
#define RVA_OBJ_GET_NAME       0x02E69820
#define RVA_OBJ_SET_NAME       0x02E69920
#define RVA_OBJ_INSTANTIATE_P  0x02E6A9C0 // Object.Instantiate(Object, Transform)
#define RVA_RES_FIND_ALL       0x02E5AED0 // Resources.FindObjectsOfTypeAll(Type)
#define RVA_GO_TRANSFORM       0x02E63AB0
#define RVA_GO_ACTIVE_IN_HIER  0x02E63D10
#define RVA_GO_SCENE           0x02E64B30
#define RVA_GO_SET_ACTIVE      0x02E63C60
#define RVA_GO_GET_COMPONENT   0x02E5D5C0 // GameObject.GetComponent(Type)
#define RVA_COMP_GAME_OBJECT   0x02E5D4E0
#define RVA_TR_GET_POSITION    0x02E74380
#define RVA_TR_SET_POSITION    0x02E74480
#define RVA_TR_GET_LOCAL_POS   0x02E74570
#define RVA_TR_SET_LOCAL_POS   0x02E74670
#define RVA_TR_GET_EULER       0x02E74A60
#define RVA_TR_SET_EULER       0x02E74C70
#define RVA_TR_GET_LOCAL_SCALE 0x02E75C40
#define RVA_TR_SET_LOCAL_SCALE 0x02E75D40
#define RVA_TR_GET_PARENT      0x02E75E30
#define RVA_TR_CHILD_COUNT     0x02E79CE0
#define RVA_TR_GET_CHILD       0x02E7A550
#define RVA_SM_SCENE_BY_NAME   0x02E83480 // SceneManager.GetSceneByName(string)
#define RVA_LIGHT_REGISTER     0x019A6D40 // LightWithIdManager.RegisterLight(ILightWithId)
#define MOVEMENT_START_LOCAL_POSITIONS 0x60 // MovementBeatmapEventEffect._startLocalPositions

typedef struct {
    float x, y, z;
} V3;

typedef Il2CppString *(*get_str_fn)(void *self, const MethodInfo *m);
typedef void *(*get_obj_fn)(void *self, const MethodInfo *m);
typedef uint8_t (*get_bool_fn)(void *self, const MethodInfo *m);
typedef int32_t (*get_int_fn)(void *self, const MethodInfo *m);
typedef void (*set_bool_fn)(void *self, uint8_t value, const MethodInfo *m);
typedef V3 (*get_v3_fn)(void *self, const MethodInfo *m);
typedef void (*set_v3_fn)(void *self, V3 value, const MethodInfo *m);
typedef void *(*get_child_fn)(void *self, int32_t index, const MethodInfo *m);

static struct {
    const MethodInfo *get_name, *set_name, *instantiate, *find_all, *go_transform, *go_active, *go_scene, *go_set_active,
        *get_component, *comp_game_object, *get_pos, *set_pos, *get_lpos, *set_lpos, *get_euler, *set_euler,
        *get_scale, *set_scale, *get_parent, *child_count, *get_child, *scene_by_name, *light_register;
    Il2CppClass *game_object_class, *movement_effect_class, *light_manager_class, *light_class,
        *vector3_class;
} M;

// Direct calls.
#define CALL(fn_type, m, ...) ((fn_type)(m)->methodPointer)(__VA_ARGS__, (m))

typedef struct {
    void *go, *tr;
    int name, parent; // offsets into the pool; parent -1 for a root
    int active;       // activeInHierarchy when listed
    int clone;
} EnvObj;

static struct {
    EnvObj *o;
    int count, cap;
    char *pool;
    size_t pool_used, pool_cap;
    const char *environment;
} E;

static char g_err[1024];

static Il2CppObject *invoke(const char *what, const MethodInfo *m, void *obj, void **params)
{
    if (!m)
        return NULL;
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("environment: %s threw: %.500s", what, g_err);
    return r;
}

int environment_init(void)
{
    int missing = 0;
#define R(field, ns, klass, rva)                                                                                       \
    do {                                                                                                               \
        M.field = bridge_find_method_rva(NULL, ns, klass, rva);                                                        \
        if (!M.field) {                                                                                                \
            LOG("environment: %s.%s (0x%08X) not found", klass, #field, (unsigned)(rva));                              \
            missing++;                                                                                                 \
        }                                                                                                              \
    } while (0)
    R(get_name, "UnityEngine", "Object", RVA_OBJ_GET_NAME);
    R(set_name, "UnityEngine", "Object", RVA_OBJ_SET_NAME);
    R(instantiate, "UnityEngine", "Object", RVA_OBJ_INSTANTIATE_P);
    R(find_all, "UnityEngine", "Resources", RVA_RES_FIND_ALL);
    R(go_transform, "UnityEngine", "GameObject", RVA_GO_TRANSFORM);
    R(go_active, "UnityEngine", "GameObject", RVA_GO_ACTIVE_IN_HIER);
    R(go_scene, "UnityEngine", "GameObject", RVA_GO_SCENE);
    R(go_set_active, "UnityEngine", "GameObject", RVA_GO_SET_ACTIVE);
    R(get_component, "UnityEngine", "GameObject", RVA_GO_GET_COMPONENT);
    R(comp_game_object, "UnityEngine", "Component", RVA_COMP_GAME_OBJECT);
    R(get_pos, "UnityEngine", "Transform", RVA_TR_GET_POSITION);
    R(set_pos, "UnityEngine", "Transform", RVA_TR_SET_POSITION);
    R(get_lpos, "UnityEngine", "Transform", RVA_TR_GET_LOCAL_POS);
    R(set_lpos, "UnityEngine", "Transform", RVA_TR_SET_LOCAL_POS);
    R(get_euler, "UnityEngine", "Transform", RVA_TR_GET_EULER);
    R(set_euler, "UnityEngine", "Transform", RVA_TR_SET_EULER);
    R(get_scale, "UnityEngine", "Transform", RVA_TR_GET_LOCAL_SCALE);
    R(set_scale, "UnityEngine", "Transform", RVA_TR_SET_LOCAL_SCALE);
    R(get_parent, "UnityEngine", "Transform", RVA_TR_GET_PARENT);
    R(child_count, "UnityEngine", "Transform", RVA_TR_CHILD_COUNT);
    R(get_child, "UnityEngine", "Transform", RVA_TR_GET_CHILD);
    R(scene_by_name, "UnityEngine.SceneManagement", "SceneManager", RVA_SM_SCENE_BY_NAME);
    R(light_register, "", "LightWithIdManager", RVA_LIGHT_REGISTER);
#undef R
    M.game_object_class = bridge_find_class(NULL, "UnityEngine", "GameObject");
    M.vector3_class = bridge_find_class(NULL, "UnityEngine", "Vector3");
    M.movement_effect_class = bridge_find_class(NULL, "", "MovementBeatmapEventEffect");
    M.light_manager_class = bridge_find_class(NULL, "", "LightWithIdManager");
    M.light_class = bridge_find_class(NULL, "", "LightWithIdMonoBehaviour");
    if (!M.game_object_class || !M.vector3_class) {
        LOG("environment: a class is missing");
        missing++;
    }
    return missing;
}

// ---- The object list ----

static int pool_add(const char *s)
{
    size_t n = strlen(s) + 1;
    if (E.pool_used + n > E.pool_cap) {
        size_t cap = E.pool_cap ? E.pool_cap * 2 : 64 * 1024;
        while (cap < E.pool_used + n)
            cap *= 2;
        char *p = realloc(E.pool, cap);
        if (!p)
            return -1;
        E.pool = p;
        E.pool_cap = cap;
    }
    memcpy(E.pool + E.pool_used, s, n);
    int at = (int)E.pool_used;
    E.pool_used += n;
    return at;
}

static const char *obj_name(void *obj, char *buf, size_t cap)
{
    Il2CppString *s = obj ? CALL(get_str_fn, M.get_name, obj) : NULL;
    buf[0] = 0;
    if (s)
        bridge_string_utf8(s, buf, cap);
    return buf;
}

static void *tr_parent(void *tr) { return CALL(get_obj_fn, M.get_parent, tr); }

static int list_add(void *go, int clone)
{
    if (E.count == E.cap) {
        int cap = E.cap ? E.cap * 2 : 4096;
        EnvObj *o = realloc(E.o, sizeof(EnvObj) * (size_t)cap);
        if (!o)
            return -1;
        E.o = o;
        E.cap = cap;
    }
    char name[256];
    EnvObj *e = &E.o[E.count];
    e->go = go;
    e->tr = CALL(get_obj_fn, M.go_transform, go);
    e->name = pool_add(obj_name(go, name, sizeof(name)));
    void *parent = e->tr ? tr_parent(e->tr) : NULL;
    e->parent = parent ? pool_add(obj_name(parent, name, sizeof(name))) : -1;
    e->active = CALL(get_bool_fn, M.go_active, go) != 0;
    e->clone = clone;
    if (e->name < 0 || !e->tr)
        return -1;
    return E.count++;
}

static void list_free(void)
{
    free(E.o);
    free(E.pool);
    memset(&E, 0, sizeof(E));
}

static int list_build(void)
{
    // Handles of the scenes we want (Scene is a struct holding one int; 0 if not loaded): the environment's own and
    // the gameplay scenes ("GameCore" holds the player's place and the HUD), as Cinema's filter on the active scene and
    // the environment's.
    const char *names[] = {E.environment, "GameCore", "StandardGameplay"};
    int32_t wanted[3];
    int nwanted = 0;
    char line[300];
    size_t lp = 0;
    for (size_t k = 0; k < 3; k++) {
        void *a[] = {il2cpp.string_new(names[k])};
        Il2CppObject *boxed = invoke("SceneManager.GetSceneByName", M.scene_by_name, NULL, a);
        int32_t handle = boxed ? *(int32_t *)il2cpp.object_unbox(boxed) : 0;
        if (handle)
            wanted[nwanted++] = handle;
        lp += (size_t)snprintf(line + lp, lp < sizeof(line) ? sizeof(line) - lp : 0, "%s%s %d", k ? ", " : "",
                               names[k], handle);
    }
    LOG("environment: scenes: %s", line);
    if (!nwanted)
        return -1;

    void *at[] = {bridge_type_object(M.game_object_class)};
    Il2CppArray *all = (Il2CppArray *)invoke("Resources.FindObjectsOfTypeAll(GameObject)", M.find_all, NULL, at);
    if (!all)
        return -1;
    uintptr_t n = il2cpp.array_length(all);
    void **items = bridge_array_data(all);
    for (uintptr_t i = 0; i < n; i++) {
        void *go = items[i];
        if (!go)
            continue;
        int32_t scene = CALL(get_int_fn, M.go_scene, go);
        int keep = 0;
        for (int k = 0; k < nwanted && !keep; k++)
            keep = scene == wanted[k];
        if (keep && list_add(go, 0) < 0) {
            LOG("environment: out of memory listing objects");
            return -1;
        }
    }
    LOG("environment: %d of %u objects listed", E.count, (unsigned)n);
    return 0;
}

// ---- Helpers for the changes ----

#define NAME(i)   (E.pool + E.o[i].name)
#define PARENT(i) (E.o[i].parent >= 0 ? E.pool + E.o[i].parent : NULL)
#define ACTIVE(i) (E.o[i].active)
#define IS(i, s)  (strcmp(NAME(i), (s)) == 0)
#define HAS(i, s) (strstr(NAME(i), (s)) != NULL)
#define PARENT_IS(i, s) (PARENT(i) && strcmp(PARENT(i), (s)) == 0)
// Cinema's x.transform.parent.name != "…" (a root counts as different here, where Cinema would throw).
#define PARENT_ISNT(i, s) (!PARENT_IS(i, s))
#define EACH(cond) for (int i = 0; i < E.count; i++) if (cond)
#define LAST(var, cond)                                                                                                \
    int var = -1;                                                                                                      \
    for (int i = 0; i < E.count; i++)                                                                                  \
        if (cond)                                                                                                      \
    var = i

static V3 v3(float x, float y, float z)
{
    V3 v = {x, y, z};
    return v;
}
static V3 tr_pos(void *tr) { return CALL(get_v3_fn, M.get_pos, tr); }
static int g_changes; // calls that changed an object, for the log
static void tr_set_pos(void *tr, V3 v) { g_changes++; CALL(set_v3_fn, M.set_pos, tr, v); }
static V3 pos(int i) { return tr_pos(E.o[i].tr); }
static void set_pos(int i, V3 v) { tr_set_pos(E.o[i].tr, v); }
static V3 lpos(int i) { return CALL(get_v3_fn, M.get_lpos, E.o[i].tr); }
static void set_lpos(int i, V3 v) { g_changes++; CALL(set_v3_fn, M.set_lpos, E.o[i].tr, v); }
static V3 euler(int i) { return CALL(get_v3_fn, M.get_euler, E.o[i].tr); }
static void set_euler(int i, V3 v) { g_changes++; CALL(set_v3_fn, M.set_euler, E.o[i].tr, v); }
static V3 scale(int i) { return CALL(get_v3_fn, M.get_scale, E.o[i].tr); }
static void set_scale(int i, V3 v) { g_changes++; CALL(set_v3_fn, M.set_scale, E.o[i].tr, v); }
static void set_active(int i, int active) { g_changes++; CALL(set_bool_fn, M.go_set_active, E.o[i].go, (uint8_t)(active != 0)); }
static int child_count(int i) { return CALL(get_int_fn, M.child_count, E.o[i].tr); }
static void *child(int i, int c) { return CALL(get_child_fn, M.get_child, E.o[i].tr, c); }

// Moves each child of i to x = ±new_x (sign of its current x), keeping y and z.
static void spread_children(int i, float new_x)
{
    int n = child_count(i);
    for (int c = 0; c < n; c++) {
        void *tr = child(i, c);
        V3 p = tr_pos(tr);
        tr_set_pos(tr, v3(p.x < 0 ? -new_x : new_x, p.y, p.z));
    }
}

// Index n of "<prefix> (n)" (one digit, at the end of the name), 0 for the bare prefix, else -1.
static int index_suffix(const char *name, const char *prefix, int anchored)
{
    size_t pl = strlen(prefix), nl = strlen(name);
    const char *at = anchored ? (strncmp(name, prefix, pl) == 0 ? name : NULL) : NULL;
    if (!anchored && nl >= pl + 4 && strncmp(name + nl - pl - 4, prefix, pl) == 0)
        at = name + nl - pl - 4;
    if (anchored && at && nl == pl)
        return 0;
    if (!at || strlen(at) != pl + 4 || at[pl] != ' ' || at[pl + 1] != '(' || at[pl + 2] < '0' || at[pl + 2] > '9' ||
        at[pl + 3] != ')')
        return -1;
    return at[pl + 2] - '0';
}

// ---- Clones ----

static void register_light(void *manager, void *go)
{
    void *a[] = {bridge_type_object(M.light_class)};
    void *light = invoke("GameObject.GetComponent(LightWithIdMonoBehaviour)", M.get_component, go, a);
    if (light) {
        void *r[] = {light};
        invoke("LightWithIdManager.RegisterLight", M.light_register, manager, r);
    }
}

// Cinema's CloneObject: a copy of object `orig` under the same parent, named `<name> (CinemaClone)`, moved `z_offset`
// back (so Chroma's prop IDs don't change), its lights registered. Returns its index in the list, or -1.
static int clone_object(int orig, const char *name, float z_offset)
{
    if (!M.instantiate)
        return -1;
    void *parent = tr_parent(E.o[orig].tr);
    void *a[] = {E.o[orig].go, parent};
    void *clone = invoke("Object.Instantiate", M.instantiate, NULL, a);
    if (!clone)
        return -1;
    char clone_name[300];
    snprintf(clone_name, sizeof(clone_name), "%s%s", name && *name ? name : NAME(orig), CLONE_SUFFIX);
    void *an[] = {il2cpp.string_new(clone_name)};
    invoke("Object.name", M.set_name, clone, an);
    int i = list_add(clone, 1);
    if (i < 0)
        return -1;
    V3 p = pos(i);
    set_pos(i, v3(p.x, p.y, p.z + z_offset));

    // Lights on the clone and its children (Cinema's RegisterLights; mirrors and spectrograms aren't handled).
    LAST(manager, IS(i, "LightWithIdManager"));
    if (manager >= 0 && M.light_class && M.light_register) {
        void *ac[] = {bridge_type_object(M.light_manager_class)};
        void *mgr = invoke("GameObject.GetComponent(LightWithIdManager)", M.get_component, E.o[manager].go, ac);
        if (mgr) {
            register_light(mgr, clone);
            int n = child_count(i);
            for (int c = 0; c < n; c++)
                register_light(mgr, CALL(get_obj_fn, M.comp_game_object, child(i, c)));
        }
    }
    return i;
}

// ---- Cinema's default changes ----

static void bts_movement_effect(const V3 *starts, int n)
{
    if (!M.movement_effect_class)
        return;
    void *at[] = {bridge_type_object(M.movement_effect_class)};
    Il2CppArray *all = (Il2CppArray *)invoke("Resources.FindObjectsOfTypeAll(MovementBeatmapEventEffect)", M.find_all,
                                             NULL, at);
    void *effect = NULL;
    char name[64];
    for (uintptr_t k = 0; all && k < il2cpp.array_length(all); k++)
        if (strcmp(obj_name(bridge_array_data(all)[k], name, sizeof(name)), "PillarsMovementEffect") == 0)
            effect = bridge_array_data(all)[k];
    if (!effect) {
        LOG("environment: BTS movement effect not found");
        return;
    }
    Il2CppArray *arr = il2cpp.array_new(M.vector3_class, (uintptr_t)n);
    V3 *dst = (V3 *)bridge_array_data(arr);
    for (int k = 0; k < n; k++)
        dst[k] = starts[n - 1 - k]; // Cinema reverses the list
    void **field = (void **)((uint8_t *)effect + MOVEMENT_START_LOCAL_POSITIONS);
    if (il2cpp.gc_wbarrier_set_field)
        il2cpp.gc_wbarrier_set_field(effect, field, arr);
    else
        *field = arr;
}

static void default_changes(void)
{
    const char *env = E.environment;

    // FrontLights appear in many environments and block the screen.
    LAST(front, (IS(i, "FrontLights") || IS(i, "FrontLight")) && ACTIVE(i));
    if (front >= 0)
        set_active(front, 0);
    // Cinema also turns off the last CoreLighting/DirectionalLight, to light the environment from the screen
    // instead (its LightController). We have no screen light, so the game's light stays.

    if (!strcmp(env, "NiceEnvironment") || !strcmp(env, "BigMirrorEnvironment")) {
        EACH(HAS(i, "DoubleColorLaser") && ACTIVE(i))
        {
            int n = index_suffix(NAME(i), "DoubleColorLaser", 1);
            if (n < 0)
                continue;
            float sign = n % 2 == 0 ? -1.0f : 1.0f;
            V3 p = pos(i);
            set_pos(i, v3(p.x + 18.0f * sign, p.y, p.z - 28.5f));
        }
        EACH(HAS(i, "RotatingLasersPair") && ACTIVE(i)) spread_children(i, 20);
    } else if (!strcmp(env, "BTSEnvironment")) {
        LAST(door, IS(i, "MagicDoorSprite") && ACTIVE(i));
        if (door >= 0)
            set_active(door, 0);
        V3 starts[32];
        int nstarts = 0;
        EACH(HAS(i, "PillarPair") && ACTIVE(i))
        {
            int pair = i;
            int n = !strcmp(NAME(pair), "PillarPair") || !strcmp(NAME(pair), "SmallPillarPair")
                        ? 0
                        : index_suffix(NAME(pair), "PillarPair", 0);
            if (n < 0)
                continue;
            int small = strstr(NAME(pair), "SmallPillarPair") != NULL;
            for (int c = 0; c < E.count; c++) {
                if (!strstr(NAME(c), "Pillar") || !PARENT_IS(c, NAME(pair)) || !ACTIVE(c))
                    continue;
                V3 p = pos(c);
                float x = (16.0f + n * 2.3f) * (IS(c, "PillarL") ? -1.0f : 1.0f);
                set_pos(c, v3(x, p.y, p.z));
                if (small && nstarts < 32)
                    starts[nstarts++] = v3(x, 0, 0);
            }
            V3 p = pos(pair);
            set_pos(pair, v3(p.x, p.y - 2.0f, p.z));
        }
        bts_movement_effect(starts, nstarts);
    } else if (!strcmp(env, "OriginsEnvironment")) {
        EACH(IS(i, "Spectrogram") && ACTIVE(i))
        {
            V3 p = pos(i);
            set_pos(i, v3(p.x < 0 ? -12.0f : 12.0f, p.y, p.z));
        }
    } else if (!strcmp(env, "KDAEnvironment")) {
        LAST(construction, IS(i, "Construction") && PARENT_ISNT(i, "PlayersPlace") && ACTIVE(i));
        if (construction >= 0)
            set_scale(construction, v3(1, 2, 1));
        EACH(HAS(i, "Tentacle") && ACTIVE(i))
        {
            V3 p = pos(i), r = euler(i);
            float sign = p.x < 0 ? -1.0f : 1.0f;
            set_pos(i, v3(15 * sign, p.y, p.z));
            set_euler(i, v3(r.x, -135 * sign, r.z));
        }
        EACH(HAS(i, "Laser") && !HAS(i, "RotatingLasersPair") && ACTIVE(i))
        {
            V3 p = pos(i);
            set_pos(i, v3(p.x < 0 ? -10.0f : 10.0f, p.y, p.z));
        }
        EACH(HAS(i, "GlowTopLine") && ACTIVE(i))
        {
            V3 p = pos(i);
            set_pos(i, v3(p.x, 20, p.z));
        }
        EACH(HAS(i, "RotatingLasersPair") && ACTIVE(i)) spread_children(i, 18);
    } else if (!strcmp(env, "RocketEnvironment")) {
        EACH(HAS(i, "RocketCar") && ACTIVE(i))
        {
            V3 p = pos(i);
            set_pos(i, v3(p.x < 0 ? -16.0f : 16.0f, p.y, p.z));
        }
        LAST(arena, IS(i, "RocketArena") && ACTIVE(i));
        if (arena >= 0)
            set_scale(arena, v3(2.38f, 2, 1));
        LAST(arena_light, IS(i, "RocketArenaLight") && ACTIVE(i));
        if (arena_light >= 0) {
            set_pos(arena_light, v3(0, 5.8f, 42.4f));
            set_scale(arena_light, v3(2.38f, 1, 1));
            set_euler(arena_light, v3(90, 180, 0));
        }
        LAST(gate_light, IS(i, "RocketGateLight") && ACTIVE(i));
        if (gate_light >= 0) {
            set_pos(gate_light, v3(0, -3, 64));
            set_scale(gate_light, v3(2.6f, 1, 4.5f));
        }
    } else if (!strcmp(env, "DragonsEnvironment")) {
        EACH(IS(i, "Spectrogram") && ACTIVE(i))
        {
            V3 p = pos(i);
            set_pos(i, v3(p.x < 0 ? -16.0f : 16.0f, p.y, p.z));
        }
        EACH(HAS(i, "RotatingLasersPair") && ACTIVE(i)) spread_children(i, 20);
        EACH(HAS(i, "TopConstruction") && ACTIVE(i))
        {
            V3 p = pos(i);
            set_pos(i, v3(p.x, 27, p.z));
        }
        LAST(hall, IS(i, "HallConstruction") && ACTIVE(i));
        if (hall >= 0) {
            V3 p = pos(hall);
            set_pos(hall, v3(p.x, 22, p.z));
        }
        EACH(HAS(i, "PanelsTrackLaneRing") && ACTIVE(i)) set_active(i, 0);
    } else if (!strcmp(env, "Dragons2Environment")) {
        LAST(left, IS(i, "Left") && PARENT_IS(i, "CoreLighting"));
        if (left >= 0)
            set_active(left, 0);
        LAST(right, IS(i, "Right") && PARENT_IS(i, "CoreLighting"));
        if (right >= 0)
            set_active(right, 0);
        EACH(IS(i, "Spectrogram") && ACTIVE(i))
        {
            V3 p = pos(i);
            int neg = p.x < 0;
            set_pos(i, v3(neg ? -18.0f : 18.0f, p.y, p.z));
            set_euler(i, v3(0, neg ? 170.0f : 10.0f, 0));
        }
        LAST(hall, IS(i, "HallConstruction") && ACTIVE(i));
        if (hall >= 0) {
            V3 p = pos(hall);
            set_pos(hall, v3(p.x, 17.2f, p.z));
            set_scale(hall, v3(1, 0.7f, 1));
        }
        EACH(HAS(i, "PanelsTrackLaneRing") && ACTIVE(i)) set_active(i, 0);
    } else if (!strcmp(env, "LinkinParkEnvironment")) {
        LAST(logo, IS(i, "Logo") && PARENT_IS(i, "Environment") && ACTIVE(i));
        if (logo >= 0)
            set_active(logo, 0);
        V3 inverted = v3(1 / 4.0f, 1 / 3.0f, 1 / 3.0f);
        LAST(environment, IS(i, "Environment") && ACTIVE(i));
        if (environment >= 0)
            set_scale(environment, v3(4, 3, 3));
        LAST(track, IS(i, "TrackConstruction") && ACTIVE(i));
        if (track >= 0) {
            set_pos(track, v3(0.9f, 0, 106.5f));
            set_scale(track, inverted);
        }
        LAST(mirror, IS(i, "TrackMirror") && ACTIVE(i));
        if (mirror >= 0) {
            set_pos(mirror, v3(0.3f, 0, 6.55f));
            set_scale(mirror, inverted);
        }
        LAST(shadow, IS(i, "TrackShadow") && ACTIVE(i));
        if (shadow >= 0) {
            set_pos(shadow, v3(0, -0.3f, 126.1f));
            set_scale(shadow, inverted);
        }
        LAST(place, IS(i, "PlayersPlace") && ACTIVE(i));
        if (place >= 0)
            set_scale(place, inverted);
        LAST(place_shadow, IS(i, "PlayersPlaceShadow") && ACTIVE(i));
        if (place_shadow >= 0)
            set_scale(place_shadow, inverted);
        LAST(hud, IS(i, "NarrowGameHUD") && ACTIVE(i));
        if (hud >= 0)
            set_scale(hud, inverted);
    } else if (!strcmp(env, "KaleidoscopeEnvironment")) {
        LAST(construction, IS(i, "Construction") && PARENT_ISNT(i, "PlayersPlace") && ACTIVE(i));
        if (construction >= 0)
            set_active(construction, 0);
        LAST(mirror, IS(i, "TrackMirror") && ACTIVE(i));
        if (mirror >= 0)
            set_active(mirror, 0);
        EACH(IS(i, "Cone") && PARENT_IS(i, "ConeRing(Clone)") && ACTIVE(i))
        {
            V3 p = lpos(i);
            set_lpos(i, v3(p.x, p.y + 2.5f, p.z));
        }
        EACH(IS(i, "Cone (1)") && PARENT_IS(i, "ConeRing(Clone)") && ACTIVE(i))
        {
            V3 p = lpos(i);
            set_lpos(i, v3(p.x, p.y - 2.5f, p.z));
        }
    } else if (!strcmp(env, "GlassDesertEnvironment")) {
        // Cinema makes the screen follow the HUD here (360° levels); not done yet.
    } else if (!strcmp(env, "InterscopeEnvironment")) {
        LAST(ceiling_front, IS(i, "Plane (1)") && ACTIVE(i));
        if (ceiling_front >= 0)
            set_active(ceiling_front, 0);
        LAST(ceiling_back, IS(i, "Plane (4)") && ACTIVE(i));
        if (ceiling_back >= 0)
            set_active(ceiling_back, 0);
        EACH(HAS(i, "NeonTop") && ACTIVE(i)) set_active(i, 0);
    } else if (!strcmp(env, "CrabRaveEnvironment") || !strcmp(env, "MonstercatEnvironment")) {
        EACH(IS(i, "SmallTrackLaneRing(Clone)") && ACTIVE(i)) set_scale(i, v3(3, 3, 1));
        static const struct {
            const char *name;
            V3 pos;
        } glow_lines[] = {
            {"GlowLineL", {-10, -1.5f, 9.5f}},  {"GlowLineR", {10, -1.5f, 9.5f}},
            {"GlowLineL (1)", {-12, 1.5f, -20}}, {"GlowLineR (1)", {12, 1.5f, -20}},
        };
        for (size_t k = 0; k < sizeof(glow_lines) / sizeof(glow_lines[0]); k++) {
            LAST(o, IS(i, glow_lines[k].name) && ACTIVE(i));
            if (o >= 0)
                set_pos(o, glow_lines[k].pos);
        }
        EACH(HAS(i, "MonstercatLogo") && ACTIVE(i)) set_active(i, 0);
        EACH(HAS(i, "GlowTopLine") && ACTIVE(i)) set_scale(i, v3(2, 2, 2));
        static const struct {
            const char *name;
            V3 pos;
        } top_lines[] = {
            {"GlowTopLine (5)", {0, 12, 0}},  {"GlowTopLine (6)", {-3, 12, 0}}, {"GlowTopLine (7)", {3, 12, 0}},
            {"GlowTopLine (8)", {-6, 12, 0}}, {"GlowTopLine (9)", {6, 12, 0}},  {"GlowTopLine (10)", {-9, 12, 1}},
            {"GlowTopLine (11)", {9, 12, 1}},
        };
        for (size_t k = 0; k < sizeof(top_lines) / sizeof(top_lines[0]); k++) {
            LAST(o, IS(i, top_lines[k].name) && ACTIVE(i));
            if (o >= 0)
                set_pos(o, top_lines[k].pos);
        }
        EACH(HAS(i, "RotatingLasersPair") && ACTIVE(i)) set_euler(i, v3(-15, 0, 180));
        LAST(far, IS(i, "FarBuildings") && ACTIVE(i));
        if (far >= 0) {
            set_scale(far, v3(1.1f, 1, 1));
            set_pos(far, v3(0, -5, -30));
        }
        LAST(construction, IS(i, "Construction") && PARENT_ISNT(i, "PlayersPlace") && ACTIVE(i));
        if (construction >= 0) {
            set_pos(construction, v3(0, -1, 2));
            set_scale(construction, v3(1.5f, 1, 1));
        }
        LAST(vconstruction, IS(i, "VConstruction") && ACTIVE(i));
        if (vconstruction >= 0) {
            set_pos(vconstruction, v3(0, 2, -1));
            set_scale(vconstruction, v3(1, 1, 0.7f));
        }
        LAST(mirror, IS(i, "TrackMirror") && ACTIVE(i));
        if (mirror >= 0) {
            set_pos(mirror, v3(0, -1, 9.75f));
            set_scale(mirror, v3(1.8f, 1, 1));
        }
        static const struct {
            const char *name;
            V3 pos;
            float rot_z;
        } lasers[] = {
            {"Laser (4)", {12.4f, 10, 9.9f}, -30},  {"Laser (5)", {-12.4f, 10, 9.9f}, 30},
            {"Laser (7)", {12.4f, 10, 9.7f}, -30},  {"Laser (8)", {-12.4f, 10, 9.7f}, 30},
            {"Laser (9)", {12.4f, 10, 9.5f}, -30},  {"Laser (10)", {-12.4f, 10, 9.5f}, 30},
            {"Laser (11)", {12.4f, 10, 9.3f}, -30}, {"Laser (12)", {-12.4f, 10, 9.3f}, 30},
        };
        for (size_t k = 0; k < sizeof(lasers) / sizeof(lasers[0]); k++) {
            LAST(o, IS(i, lasers[k].name) && ACTIVE(i));
            if (o >= 0) {
                set_pos(o, lasers[k].pos);
                set_euler(o, v3(0, 0, lasers[k].rot_z));
            }
        }
    } else if (!strcmp(env, "SkrillexEnvironment")) {
        LAST(top, IS(i, "SkrillexLogo") && ACTIVE(i));
        if (top >= 0)
            set_pos(top, v3(-0.23f, 15.5f, 60));
        LAST(bottom, IS(i, "SkrillexLogo (1)") && ACTIVE(i));
        if (bottom >= 0)
            set_pos(bottom, v3(-0.23f, -15.5f, 60));
    } else if (!strcmp(env, "PyroEnvironment")) {
        LAST(logo, IS(i, "PyroLogo") && ACTIVE(i));
        if (logo >= 0)
            set_active(logo, 0);
        LAST(left, IS(i, "LightGroupLeft") && ACTIVE(i));
        if (left >= 0) {
            set_pos(left, v3(-11.1f, 0.99f, 59));
            set_scale(left, v3(0.7f, 0.7f, 0.7f));
        }
        LAST(right, IS(i, "LightGroupRight") && ACTIVE(i));
        if (right >= 0) {
            set_pos(right, v3(11.1f, 0.99f, 59));
            set_scale(right, v3(0.7f, 0.7f, 0.7f));
        }
        LAST(video, IS(i, "Video") && ACTIVE(i));
        if (video >= 0)
            set_active(video, 0);
        EACH(HAS(i, "ScreenSetup") && ACTIVE(i)) set_active(i, 0);
        static const struct {
            const char *name;
            V3 pos;
        } moves[] = {
            {"LightBoxesScaffoldingLeft", {-37.65f, -2.92f, 50.54f}}, {"LightBoxesScaffoldingRight", {37.65f, -2.92f, 50.54f}},
            {"LightGroupCloserLeft", {-35.13f, -0.02f, 66.74f}},      {"LightGroupCloserRight", {35.13f, -0.02f, 66.74f}},
            {"Stairs", {0, -1, 51.31f}},                              {"CrowdFlipbookGroup", {-4.83f, -0.40f, -1.80f}},
        };
        for (size_t k = 0; k < sizeof(moves) / sizeof(moves[0]); k++) {
            LAST(o, IS(i, moves[k].name) && ACTIVE(i));
            if (o >= 0)
                set_pos(o, moves[k].pos);
        }
        // Taller scaffolding: a stretched copy of each side's (Cinema's first match, not the last).
        static const char *scaffolds[] = {"ScafoldTriangularLeft", "ScafoldTriangularRight"};
        for (size_t k = 0; k < 2; k++) {
            int orig = -1;
            for (int i = 0; i < E.count && orig < 0; i++)
                if (IS(i, scaffolds[k]))
                    orig = i;
            if (orig < 0)
                continue;
            V3 p = pos(orig), s = scale(orig);
            int c = clone_object(orig, NULL, 0);
            if (c >= 0) {
                set_pos(c, v3(p.x, 0.97f, p.z));
                set_scale(c, v3(s.x, 4, s.z));
            }
        }
    } else if (!strcmp(env, "LizzoEnvironment")) {
        LAST(rainbow, IS(i, "Rainbow") && ACTIVE(i));
        if (rainbow >= 0) {
            set_pos(rainbow, v3(0, 2.1f, 65.51f));
            set_scale(rainbow, v3(2, 2, 2));
        }
        LAST(lights, IS(i, "BehindRainbowSpotlights") && ACTIVE(i));
        if (lights >= 0) {
            set_pos(lights, v3(0, 2.1f, 62.24f));
            set_scale(lights, v3(2, 2, 2));
        }
    } else if (!strcmp(env, "WeaveEnvironment")) {
        LAST(left, IS(i, "LightGroup14") && ACTIVE(i));
        if (left >= 0)
            set_pos(left, v3(-3.85f, 1.50f, 20.90f));
        LAST(right, IS(i, "LightGroup15") && ACTIVE(i));
        if (right >= 0)
            set_pos(right, v3(3.85f, 1.50f, 20.90f));
    } else if (!strcmp(env, "EDMEnvironment")) {
        LAST(spectrograms, IS(i, "Spectrograms") && ACTIVE(i));
        if (spectrograms >= 0)
            set_pos(spectrograms, v3(0, -2, 1.2f));
    }
}

// ---- The config's environment[] ----

// Cinema's TranslateNameForBackwardsCompatibility: names from older versions of two environments.
static void translate_name(EnvMod *m)
{
    char *name = m->clone_from[0] ? m->clone_from : m->name;
    const char *to = NULL;
    if (!strcmp(E.environment, "BigMirrorEnvironment")) {
        if (!strcmp(name, "GlowLineL"))
            to = "NeonTubeDirectionalL";
        else if (!strcmp(name, "GlowLineL2"))
            to = "NeonTubeDirectionalFL";
        else if (!strcmp(name, "GlowLineR"))
            to = "NeonTubeDirectionalR";
        else if (!strcmp(name, "GlowLineR2"))
            to = "NeonTubeDirectionalFR";
        if (!strcmp(m->parent_name, "Buildings"))
            strcpy(m->parent_name, "Environment");
    } else if (!strcmp(E.environment, "NiceEnvironment")) {
        if (!strcmp(name, "TrackLaneRing(Clone)"))
            to = "SmallTrackLaneRing(Clone)";
    }
    if (to)
        snprintf(name, sizeof(m->name), "%s", to);
}

static int matches(int i, const char *name, const char *parent)
{
    return IS(i, name) && (!parent[0] || PARENT_IS(i, parent));
}

static void config_changes(EnvMod *mods, int n, const VideoConfig *cfg, int clones_only)
{
    for (int k = 0; k < n; k++) {
        EnvMod *m = &mods[k];
        if (clones_only) {
            if (!m->clone_from[0])
                continue;
            LAST(orig, matches(i, m->clone_from, m->parent_name));
            if (orig < 0) {
                LOG("environment: object to clone not found: %s (parent %s)", m->clone_from,
                    m->parent_name[0] ? m->parent_name : "any");
                continue;
            }
            V3 p = pos(orig);
            if (clone_object(orig, m->name, cfg->merge_prop_groups ? 0 : CLONE_Z_OFFSET) >= 0 && !m->has_position) {
                // No position given: the clone goes back to where the original is.
                m->has_position = 1;
                m->position[0] = p.x, m->position[1] = p.y, m->position[2] = p.z;
            }
            continue;
        }
        char name[160];
        snprintf(name, sizeof(name), "%s%s", m->name, m->clone_from[0] ? CLONE_SUFFIX : "");
        int found = 0;
        EACH(matches(i, name, m->parent_name))
        {
            found++;
            // Configs made before Pyro's light groups moved.
            if (!strcmp(E.environment, "PyroEnvironment") && !strncmp(NAME(i), "LightGroup", 10) && m->has_position &&
                m->position[1] > 1.89f && m->position[1] < 2.09f)
                continue;
            if (m->active >= 0)
                set_active(i, m->active);
            if (m->has_position)
                set_pos(i, v3(m->position[0], m->position[1], m->position[2]));
            if (m->has_rotation)
                set_euler(i, v3(m->rotation[0], m->rotation[1], m->rotation[2]));
            if (m->has_scale)
                set_scale(i, v3(m->scale[0], m->scale[1], m->scale[2]));
        }
        if (!found)
            LOG("environment: object not found: %s (parent %s)", name, m->parent_name[0] ? m->parent_name : "any");
    }
}

// For development: with `/data/beatsaber/cinema/dump-env` present, each level writes its listed objects (before the
// changes) to `/data/beatsaber/cinema/env-<environment>.txt`: name, parent, active, world position.
static void dump_list(void)
{
    if (fs_file_size(CN_PRIVATE_DIR "/dump-env") < 0)
        return;
    char path[160];
    snprintf(path, sizeof(path), CN_PRIVATE_DIR "/env-%s.txt", E.environment);
    size_t cap = (size_t)E.count * 160 + 64, len = 0;
    char *buf = malloc(cap);
    if (!buf)
        return;
    for (int i = 0; i < E.count && len + 160 < cap; i++) {
        V3 p = pos(i);
        len += (size_t)snprintf(buf + len, cap - len, "%.60s\t%.40s\t%d\t%.2f %.2f %.2f\n", NAME(i),
                                PARENT(i) ? PARENT(i) : "-", ACTIVE(i), p.x, p.y, p.z);
    }
    fs_write_file(path, buf, len);
    free(buf);
    LOG("environment: object list written to %s", path);
}

void environment_apply(const char *environment, const char *map_dir, const VideoConfig *cfg)
{
    uint64_t t0 = sceKernelGetProcessTime();
    memset(&E, 0, sizeof(E));
    E.environment = environment;
    if (list_build() != 0) {
        list_free();
        return;
    }
    uint64_t t1 = sceKernelGetProcessTime();
    dump_list();

    EnvMod *mods = NULL;
    int n = 0;
    if (cfg->environment_count > 0) {
        mods = calloc(MAX_MODS, sizeof(EnvMod));
        if (mods)
            n = videoconfig_environment(map_dir, mods, MAX_MODS);
        for (int k = 0; k < n; k++)
            translate_name(&mods[k]);
    }
    // Cinema's order: clones, default changes, the config's changes.
    g_changes = 0;
    config_changes(mods, n, cfg, 1);
    int clones = g_changes;
    if (!cfg->disable_default_modifications)
        default_changes();
    int defaults = g_changes - clones;
    config_changes(mods, n, cfg, 0);
    LOG("environment: %d changes from clones, %d default, %d from the config", clones, defaults,
        g_changes - clones - defaults);
    free(mods);
    LOG("environment: %s changed (%d config entries%s): listing %.1f ms, changes %.1f ms", environment, n,
        cfg->disable_default_modifications ? ", no default changes" : "", (t1 - t0) / 1000.0,
        (sceKernelGetProcessTime() - t1) / 1000.0);
    list_free();
}
