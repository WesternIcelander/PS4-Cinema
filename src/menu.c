// Step 5: the level detail panel, as Cinema's on PC (VideoMenu/LevelDetailViewController): for a custom level whose
// video config names a video, a line above Practice and Play says whether the video is there, downloading or failed,
// with a Download / Cancel / Retry button. Videos download only when the player presses it (Siggi, 2026-12-19).
//
// Built from the view's own parts after StandardLevelDetailView.RefreshContent (CustomMaps hooks it too: the detour
// chains): a copy of its ActionButtons row ("CinemaPanel"; only the copy of the Play button stays, as our button),
// moved up by the row's height, and a copy of the Play button's text as the status line.
//
// With /data/beatsaber/cinema/dump-ui present, the view's object tree is logged the first time it shows (a dev aid).
// Main thread only.

#include "menu.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bridge/hook.h"
#include "bridge/il2cpp_bridge.h"
#include "download.h"
#include "fsutil.h"
#include "log.h"
#include "player.h"
#include "preview.h"
#include "settings.h"
#include "videoconfig.h"

#define AT(obj, off, type) (*(type *)((uint8_t *)(obj) + (off)))

#define PANEL_NAME  "CinemaPanel"
#define BUTTON_NAME "CinemaButton"
#define LABEL_NAME  "CinemaStatus"
#define DUMP_FLAG   CN_PRIVATE_DIR "/dump-ui"

// Fields (2.04 dump).
#define DETAIL_ACTION_BUTTON      0x20 // StandardLevelDetailView._actionButton
#define DETAIL_ACTION_BUTTON_TEXT 0x28 // StandardLevelDetailView._actionButtonText
#define DETAIL_LEVEL              0xE8 // StandardLevelDetailView._beatmapLevel
#define MAINFLOW_DIALOG           0xF0 // MainFlowCoordinator._simpleDialogPromptViewController

// Unity methods by their 2.04 dump address.
#define RVA_OBJECT_GET_NAME           0x02E69820
#define RVA_OBJECT_SET_NAME           0x02E69920
#define RVA_OBJECT_INSTANTIATE_PARENT 0x02E6A9C0 // Instantiate(Object, Transform)
#define RVA_OBJECT_DESTROY_IMMEDIATE  0x02E6AF30
#define RVA_GO_GET_COMPONENT          0x02E5D5C0 // GetComponent(Type)
#define RVA_GO_GET_COMPONENT_CHILD    0x02E62F20 // GetComponentInChildren(Type)
#define RVA_GO_GET_COMPONENTS         0x02E5DFD0 // GetComponents(Type)
#define RVA_GO_SET_ACTIVE             0x02E63C60
#define RVA_GO_ACTIVE_SELF            0x02E63CC0
#define RVA_GO_GET_TRANSFORM          0x02E63AB0
#define RVA_COMP_GET_GAMEOBJECT       0x02E5D4E0
#define RVA_COMP_GET_TRANSFORM        0x02E5D490
#define RVA_TRANSFORM_FIND            0x02E79FB0
#define RVA_TRANSFORM_GET_CHILD       0x02E7A550
#define RVA_TRANSFORM_FIRST_SIBLING   0x02E79D80
#define RVA_TRANSFORM_SET_SIBLING     0x02E79E20 // SetSiblingIndex(int)
#define RVA_TRANSFORM_GET_SIBLING     0x02E79EF0 // GetSiblingIndex()
#define RVA_RT_GET_ANCHOR_MIN         0x02E71840
#define RVA_RT_GET_ANCHOR_MAX         0x02E71A10
#define RVA_RT_GET_ANCHORED_POS       0x02E71BE0
#define RVA_RT_SET_ANCHORED_POS       0x02E71CD0
#define RVA_RT_GET_SIZE_DELTA         0x02E71DB0
#define RVA_TMP_SET_COLOR             0x02D361F0  // TMP_Text.color (overrides Graphic.color, which TMP ignores)
#define RVA_TRANSFORM_SET_SCALE       0x02E75D40 // set_localScale

// The panel sits in the gap between the difficulty row and the ActionButtons row (LevelDetail's VerticalLayoutGroup
// doesn't move its children: their positions are the prefab's). The gap is lower than a button, so the row is smaller.
#define PANEL_SCALE  0.7f
#define PANEL_RAISE  8.3f // above the ActionButtons row (layout units)

typedef struct { float x, y; } Vec2;
typedef struct { float r, g, b, a; } Color;

static const Color WHITE = {1, 1, 1, 1}, GREEN = {0.35f, 1, 0.35f, 1}, YELLOW = {1, 0.9f, 0.3f, 1},
                   RED = {1, 0.35f, 0.35f, 1}, GREY = {0.7f, 0.7f, 0.7f, 1};

static char g_err[1024];

static Il2CppObject *call(const char *what, const MethodInfo *m, void *obj, void **params)
{
    g_err[0] = 0;
    if (!m) {
        snprintf(g_err, sizeof(g_err), "method not found");
        return NULL;
    }
    Il2CppObject *r = bridge_invoke(m, obj, params, g_err, sizeof(g_err));
    if (g_err[0])
        LOG("menu: %s threw: %.500s", what, g_err);
    return r;
}

static struct {
    int tried, ok;
    const MethodInfo *get_name, *set_name, *instantiate, *destroy, *alive, *get_component, *get_component_child,
        *get_components, *set_active, *active_self, *go_transform, *comp_gameobject, *comp_transform, *find,
        *get_parent, *get_child, *child_count, *first_sibling, *set_sibling, *get_sibling, *set_scale, *anchor_min, *anchor_max, *anchored_pos,
        *set_anchored_pos, *size_delta, *set_color, *set_text, *set_font_size, *set_font_style, *set_alignment,
        *set_wrapping, *on_click, *add_listener, *set_interactable, *dialog_init, *present, *dismiss;
    Il2CppClass *unity_action, *int_action;
    Il2CppObject *t_text, *t_button, *t_component, *t_localized, *t_hover, *t_localized_hover;
} U;

static const MethodInfo *rva(const char *ns, const char *klass, uint32_t addr)
{
    const MethodInfo *m = bridge_find_method_rva(NULL, ns, klass, addr);
    if (!m)
        LOG("menu: %s.%s @0x%x not found", ns, klass, addr);
    return m;
}

static const MethodInfo *named(const char *ns, const char *klass, const char *method, int argc)
{
    const MethodInfo *m = bridge_find_method(NULL, ns, klass, method, argc);
    if (!m)
        LOG("menu: %s.%s::%s/%d not found", ns, klass, method, argc);
    return m;
}

static Il2CppObject *type_of(const char *ns, const char *klass)
{
    Il2CppClass *k = bridge_find_class(NULL, ns, klass);
    return k ? bridge_type_object(k) : NULL;
}

static int resolve(void)
{
    if (U.tried)
        return U.ok;
    U.tried = 1;
    U.get_name = rva("UnityEngine", "Object", RVA_OBJECT_GET_NAME);
    U.set_name = rva("UnityEngine", "Object", RVA_OBJECT_SET_NAME);
    U.instantiate = rva("UnityEngine", "Object", RVA_OBJECT_INSTANTIATE_PARENT);
    U.destroy = rva("UnityEngine", "Object", RVA_OBJECT_DESTROY_IMMEDIATE);
    U.alive = named("UnityEngine", "Object", "op_Implicit", 1);
    U.get_component = rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENT);
    U.get_component_child = rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENT_CHILD);
    U.get_components = rva("UnityEngine", "GameObject", RVA_GO_GET_COMPONENTS);
    U.set_active = rva("UnityEngine", "GameObject", RVA_GO_SET_ACTIVE);
    U.active_self = rva("UnityEngine", "GameObject", RVA_GO_ACTIVE_SELF);
    U.go_transform = rva("UnityEngine", "GameObject", RVA_GO_GET_TRANSFORM);
    U.comp_gameobject = rva("UnityEngine", "Component", RVA_COMP_GET_GAMEOBJECT);
    U.comp_transform = rva("UnityEngine", "Component", RVA_COMP_GET_TRANSFORM);
    U.find = rva("UnityEngine", "Transform", RVA_TRANSFORM_FIND);
    U.get_parent = named("UnityEngine", "Transform", "get_parent", 0);
    U.get_child = rva("UnityEngine", "Transform", RVA_TRANSFORM_GET_CHILD);
    U.child_count = named("UnityEngine", "Transform", "get_childCount", 0);
    U.first_sibling = rva("UnityEngine", "Transform", RVA_TRANSFORM_FIRST_SIBLING);
    U.set_sibling = rva("UnityEngine", "Transform", RVA_TRANSFORM_SET_SIBLING);
    U.get_sibling = rva("UnityEngine", "Transform", RVA_TRANSFORM_GET_SIBLING);
    U.set_scale = rva("UnityEngine", "Transform", RVA_TRANSFORM_SET_SCALE);
    U.anchor_min = rva("UnityEngine", "RectTransform", RVA_RT_GET_ANCHOR_MIN);
    U.anchor_max = rva("UnityEngine", "RectTransform", RVA_RT_GET_ANCHOR_MAX);
    U.anchored_pos = rva("UnityEngine", "RectTransform", RVA_RT_GET_ANCHORED_POS);
    U.set_anchored_pos = rva("UnityEngine", "RectTransform", RVA_RT_SET_ANCHORED_POS);
    U.size_delta = rva("UnityEngine", "RectTransform", RVA_RT_GET_SIZE_DELTA);
    U.set_color = rva("TMPro", "TMP_Text", RVA_TMP_SET_COLOR);
    U.set_text = named("TMPro", "TMP_Text", "set_text", 1);
    U.set_font_size = named("TMPro", "TMP_Text", "set_fontSize", 1);
    U.set_font_style = named("TMPro", "TMP_Text", "set_fontStyle", 1);
    U.set_alignment = named("TMPro", "TMP_Text", "set_alignment", 1);
    U.set_wrapping = named("TMPro", "TMP_Text", "set_enableWordWrapping", 1);
    U.on_click = named("UnityEngine.UI", "Button", "get_onClick", 0);
    U.add_listener = named("UnityEngine.Events", "UnityEvent", "AddListener", 1);
    U.set_interactable = named("UnityEngine.UI", "Selectable", "set_interactable", 1);
    U.unity_action = bridge_find_class(NULL, "UnityEngine.Events", "UnityAction");
    U.dialog_init = named("", "SimpleDialogPromptViewController", "Init", 5);
    U.present = named("HMUI", "FlowCoordinator", "PresentViewController", 4);
    U.dismiss = named("HMUI", "FlowCoordinator", "DismissViewController", 4);
    Il2CppClass *dialog = bridge_find_class(NULL, "", "SimpleDialogPromptViewController");
    FieldInfo *f = dialog ? il2cpp.class_get_field_from_name(dialog, "_didFinishAction") : NULL;
    U.int_action = f ? il2cpp.class_from_type(il2cpp.field_get_type(f)) : NULL; // Action<int>
    U.t_text = type_of("TMPro", "TMP_Text");
    U.t_button = type_of("UnityEngine.UI", "Button");
    U.t_component = type_of("UnityEngine", "Component");
    U.t_localized = type_of("BGLib.Polyglot", "LocalizedTextMeshProUGUI");
    U.t_hover = type_of("HMUI", "HoverHint");
    U.t_localized_hover = type_of("", "LocalizedHoverHint");
    U.ok = U.get_name && U.set_name && U.instantiate && U.destroy && U.alive && U.get_component &&
           U.get_component_child && U.get_components && U.set_active && U.active_self && U.go_transform &&
           U.comp_gameobject && U.comp_transform && U.find && U.get_parent && U.get_child && U.child_count &&
           U.first_sibling && U.set_sibling && U.get_sibling && U.set_scale && U.anchor_min && U.anchor_max && U.anchored_pos && U.set_anchored_pos && U.size_delta &&
           U.set_color && U.set_text && U.set_font_size && U.set_font_style && U.set_alignment && U.set_wrapping &&
           U.on_click && U.add_listener && U.set_interactable && U.unity_action && U.t_text && U.t_button &&
           U.t_component;
    LOG("menu: game methods %s", U.ok ? "found" : "missing: no level detail panel");
    return U.ok;
}

// --- Helpers ---------------------------------------------------------------------------------------------------

static int alive(void *obj)
{
    if (!obj)
        return 0;
    void *args[1] = {obj};
    Il2CppObject *r = call("Object.op_Implicit", U.alive, NULL, args);
    return r && *(uint8_t *)il2cpp.object_unbox(r);
}

static const char *name_of(void *obj, char *buf, size_t cap)
{
    Il2CppString *n = (Il2CppString *)call("Object.name", U.get_name, obj, NULL);
    buf[0] = 0;
    if (n)
        bridge_string_utf8(n, buf, cap);
    return buf;
}

static void set_name(void *obj, const char *name)
{
    void *args[1] = {il2cpp.string_new(name)};
    call("Object.name", U.set_name, obj, args);
}

static void *gameobject_of(void *component) { return call("Component.gameObject", U.comp_gameobject, component, NULL); }
static void *transform_of(void *component) { return call("Component.transform", U.comp_transform, component, NULL); }
static void *go_transform(void *go) { return call("GameObject.transform", U.go_transform, go, NULL); }
static void *parent_of(void *transform) { return call("Transform.parent", U.get_parent, transform, NULL); }

static void *component(void *go, Il2CppObject *type, int in_children)
{
    void *args[1] = {type};
    return in_children ? call("GameObject.GetComponentInChildren", U.get_component_child, go, args)
                       : call("GameObject.GetComponent", U.get_component, go, args);
}

static void set_active(void *go, int on)
{
    uint8_t v = on ? 1 : 0;
    void *args[1] = {&v};
    call("GameObject.SetActive", U.set_active, go, args);
}

static int active_self(void *go)
{
    Il2CppObject *r = call("GameObject.activeSelf", U.active_self, go, NULL);
    return r && *(uint8_t *)il2cpp.object_unbox(r);
}

static void destroy(void *obj)
{
    void *args[1] = {obj};
    call("Object.DestroyImmediate", U.destroy, NULL, args);
}

static void destroy_components(void *go, Il2CppObject *type)
{
    for (int i = 0; type && i < 8; i++) {
        void *c = component(go, type, 1);
        if (!c)
            return;
        destroy(c);
    }
}

static int child_count(void *transform)
{
    Il2CppObject *r = call("Transform.childCount", U.child_count, transform, NULL);
    return r ? *(int32_t *)il2cpp.object_unbox(r) : 0;
}

static void *child(void *transform, int32_t i)
{
    void *args[1] = {&i};
    return call("Transform.GetChild", U.get_child, transform, args);
}

static void *find_child(void *transform, const char *name)
{
    void *args[1] = {il2cpp.string_new(name)};
    return call("Transform.Find", U.find, transform, args);
}

static Vec2 vec2(const MethodInfo *getter, void *rect_transform)
{
    Vec2 v = {0, 0};
    Il2CppObject *r = call("RectTransform getter", getter, rect_transform, NULL);
    if (r)
        v = *(Vec2 *)il2cpp.object_unbox(r);
    return v;
}

static int is_rect(void *transform)
{
    Il2CppClass *k = transform ? *(Il2CppClass **)transform : NULL;
    return k && strcmp(il2cpp.class_get_name(k), "RectTransform") == 0;
}

static void set_color(void *graphic, Color c)
{
    void *args[1] = {&c};
    call("TMP_Text.color", U.set_color, graphic, args);
}

static void set_text(void *text, const char *s)
{
    void *args[1] = {il2cpp.string_new(s)};
    call("TMP_Text.text", U.set_text, text, args);
}

static void set_i32(const char *what, const MethodInfo *m, void *obj, int32_t v)
{
    void *args[1] = {&v};
    call(what, m, obj, args);
}

static void set_bool(const char *what, const MethodInfo *m, void *obj, int v)
{
    uint8_t b = v ? 1 : 0;
    void *args[1] = {&b};
    call(what, m, obj, args);
}

// --- The layout dump (dev aid) -------------------------------------------------------------------------------

static void dump_tree(void *transform, int depth)
{
    if (depth > 7)
        return;
    char name[96], comps[400] = "";
    void *go = gameobject_of(transform);
    void *args[1] = {U.t_component};
    Il2CppArray *all = go ? (Il2CppArray *)call("GameObject.GetComponents", U.get_components, go, args) : NULL;
    size_t n = 0;
    for (uintptr_t i = 0; all && i < il2cpp.array_length(all); i++) {
        void *c = bridge_array_data(all)[i];
        const char *cn = c ? il2cpp.class_get_name(*(Il2CppClass **)c) : "?";
        if (strcmp(cn, "RectTransform") && strcmp(cn, "Transform") && n + 2 < sizeof(comps))
            n += (size_t)snprintf(comps + n, sizeof(comps) - n, "%s%s", n ? "," : "", cn);
    }
    if (is_rect(transform)) {
        Vec2 a0 = vec2(U.anchor_min, transform), a1 = vec2(U.anchor_max, transform);
        Vec2 p = vec2(U.anchored_pos, transform), s = vec2(U.size_delta, transform);
        LOG("ui %*s%s%s a(%.2f,%.2f)-(%.2f,%.2f) pos(%.1f,%.1f) size(%.1f,%.1f) [%s]", depth * 2, "",
            name_of(transform, name, sizeof(name)), go && active_self(go) ? "" : " (off)", a0.x, a0.y, a1.x, a1.y,
            p.x, p.y, s.x, s.y, comps);
    } else {
        LOG("ui %*s%s%s [%s]", depth * 2, "", name_of(transform, name, sizeof(name)),
            go && active_self(go) ? "" : " (off)", comps);
    }
    int count = child_count(transform);
    for (int i = 0; i < count; i++) {
        void *c = child(transform, i);
        if (c)
            dump_tree(c, depth + 1);
    }
}

// --- The panel -----------------------------------------------------------------------------------------------

typedef enum { ACT_NONE, ACT_DOWNLOAD, ACT_CANCEL } Action;

static struct {
    void *view;            // the StandardLevelDetailView the panel belongs to
    void *panel, *label, *button, *button_text;
    char folder[256];      // the selected map for the downloader (folder name or OST path), "" if no panel
    char video_path[800];
    Action action;
    int server_set;        // cinema.ini names a server (read at each selection)
    int shown;
    uint32_t frames;
    char last_text[256];
} G;

static void on_click(void *context, const MethodInfo *method)
{
    if (!G.folder[0])
        return;
    if (G.action == ACT_DOWNLOAD) {
        LOG("menu: %s: download pressed", G.folder);
        download_request(G.folder);
    } else if (G.action == ACT_CANCEL) {
        LOG("menu: %s: cancel pressed", G.folder);
        download_cancel(G.folder);
    }
    G.frames = 0; // show the new state at once
}

static void *build_panel(void *view)
{
    void *action = AT(view, DETAIL_ACTION_BUTTON, void *);
    void *action_t = action ? transform_of(action) : NULL;
    void *row = action_t ? parent_of(action_t) : NULL;      // ActionButtons
    void *holder = row ? parent_of(row) : NULL;
    if (!row || !holder)
        return NULL;
    void *existing = find_child(holder, PANEL_NAME);
    if (existing)
        return gameobject_of(existing);

    void *args[2] = {gameobject_of(row), holder};
    void *panel = call("Object.Instantiate", U.instantiate, NULL, args);
    if (!panel)
        return NULL;
    set_name(panel, PANEL_NAME);
    void *panel_t = go_transform(panel);
    // Only the copy of the Play button stays (CustomMaps' delete button or others may be in the row too).
    char row_action_name[96], name[96];
    name_of(action_t, row_action_name, sizeof(row_action_name));
    for (int i = child_count(panel_t) - 1; i >= 0; i--) {
        void *c = child(panel_t, i);
        if (c && strcmp(name_of(c, name, sizeof(name)), row_action_name) != 0)
            destroy(gameobject_of(c));
    }
    void *button_t = find_child(panel_t, row_action_name);
    void *button_go = button_t ? gameobject_of(button_t) : NULL;
    if (!button_go)
        return NULL;
    set_name(button_go, BUTTON_NAME);
    destroy_components(button_go, U.t_localized);
    destroy_components(button_go, U.t_localized_hover);
    destroy_components(button_go, U.t_hover);
    void *button = component(button_go, U.t_button, 0);
    Il2CppObject *delegate = bridge_new_delegate(U.unity_action, (void *)on_click, NULL);
    Il2CppObject *event = button ? call("Button.onClick", U.on_click, button, NULL) : NULL;
    if (!delegate || !event)
        return NULL;
    void *largs[1] = {delegate};
    call("UnityEvent.AddListener", U.add_listener, event, largs);

    // The status line: a copy of the button's text, first in the row.
    void *text = component(button_go, U.t_text, 1);
    if (text) {
        void *targs[2] = {gameobject_of(text), panel_t};
        void *label_go = call("Object.Instantiate", U.instantiate, NULL, targs);
        if (label_go) {
            set_name(label_go, LABEL_NAME);
            destroy_components(label_go, U.t_localized);
            call("Transform.SetAsFirstSibling", U.first_sibling, go_transform(label_go), NULL);
        }
    }

    // In LevelDetail's order right before the ActionButtons row, smaller, in the gap above it.
    Il2CppObject *idx = call("Transform.GetSiblingIndex", U.get_sibling, row, NULL);
    if (idx) {
        int32_t i = *(int32_t *)il2cpp.object_unbox(idx);
        void *sargs[1] = {&i};
        call("Transform.SetSiblingIndex", U.set_sibling, panel_t, sargs);
    }
    float sc[3] = {PANEL_SCALE, PANEL_SCALE, 1};
    void *scargs[1] = {sc};
    call("Transform.localScale", U.set_scale, panel_t, scargs);
    Vec2 p = vec2(U.anchored_pos, panel_t);
    Vec2 up = {p.x, p.y + PANEL_RAISE};
    void *pargs[1] = {&up};
    call("RectTransform.anchoredPosition", U.set_anchored_pos, panel_t, pargs);
    LOG("menu: panel built");
    return panel;
}

static void bind_parts(void *panel)
{
    void *panel_t = go_transform(panel);
    void *b = find_child(panel_t, BUTTON_NAME), *l = find_child(panel_t, LABEL_NAME);
    G.panel = panel;
    G.button = b ? component(gameobject_of(b), U.t_button, 0) : NULL;
    G.button_text = b ? component(gameobject_of(b), U.t_text, 1) : NULL;
    G.label = l ? component(gameobject_of(l), U.t_text, 0) : NULL;
    if (G.label) {
        set_i32("TMP_Text.fontStyle", U.set_font_style, G.label, 2); // Italic, as Cinema's
        set_bool("TMP_Text.enableWordWrapping", U.set_wrapping, G.label, 0);
        set_i32("TMP_Text.alignment", U.set_alignment, G.label, 4097); // MidlineLeft
    }
}

static void show(const char *label, Color color, const char *button, Action action)
{
    char key[256];
    snprintf(key, sizeof(key), "%s|%s|%d", label, button ? button : "", (int)action);
    if (G.shown && strcmp(key, G.last_text) == 0)
        return;
    snprintf(G.last_text, sizeof(G.last_text), "%s", key);
    G.action = action;
    if (G.label) {
        set_text(G.label, label);
        set_color(G.label, color);
    }
    if (G.button) {
        void *bgo = gameobject_of(G.button);
        set_active(bgo, button != NULL);
        if (button && G.button_text)
            set_text(G.button_text, button);
    }
    if (!G.shown)
        set_active(G.panel, 1);
    G.shown = 1;
}

static void hide(void)
{
    if (G.panel && G.shown && alive(G.panel))
        set_active(G.panel, 0);
    G.shown = 0;
    G.folder[0] = 0;
    G.last_text[0] = 0;
}

// The panel's text for the selected map, from the video file and the download's state.
static void update(void)
{
    if (!G.folder[0] || !G.panel)
        return;
    if (fs_file_size(G.video_path) > 0) {
        show("Video ready!", GREEN, NULL, ACT_NONE);
        return;
    }
    DownloadStatus st;
    download_status(G.folder, &st);
    char text[240];
    int pct = st.progress >= 0 ? (int)(st.progress * 100 + 0.5f) : -1;
    switch (st.state) {
    case DL_QUEUED:
        show("Preparing download...", YELLOW, "Cancel", ACT_CANCEL);
        break;
    case DL_SERVER:
        if (pct >= 0)
            snprintf(text, sizeof(text), "Preparing download (%d%%)", pct);
        show(pct >= 0 ? text : "Preparing download...", YELLOW, "Cancel", ACT_CANCEL);
        break;
    case DL_DOWNLOADING:
        if (pct >= 0)
            snprintf(text, sizeof(text), "Downloading (%d%%)", pct);
        show(pct >= 0 ? text : "Downloading...", YELLOW, "Cancel", ACT_CANCEL);
        break;
    case DL_ERROR:
        show(st.message[0] ? st.message : "Download failed", RED, "Retry", ACT_DOWNLOAD);
        break;
    case DL_DONE: // the file is gone again (deleted over FTP?)
    case DL_NONE:
    default:
        if (G.server_set)
            show("Video available", WHITE, "Download Video", ACT_DOWNLOAD);
        else
            show("Video available (no server set)", GREY, NULL, ACT_NONE);
        break;
    }
}

typedef void (*refresh_fn)(void *self, const MethodInfo *mi);
static refresh_fn orig_refresh;
static int g_dumped;

static void hook_refresh(void *self, const MethodInfo *mi)
{
    orig_refresh(self, mi);
    if (!resolve())
        return;
    if (!settings_enabled()) { // Cinema is off: no panel, no preview
        preview_select(NULL, NULL);
        hide();
        return;
    }
    if (!g_dumped && fs_file_size(DUMP_FLAG) >= 0) {
        g_dumped = 1;
        LOG("menu: the level detail view:");
        dump_tree(transform_of(self), 0);
    }
    void *panel = build_panel(self);
    if (!panel)
        return;
    if (g_dumped) {
        void *holder = parent_of(go_transform(panel));
        const char *rows[] = {"BeatmapDifficulty", "ModifierSelection", PANEL_NAME, "ActionButtons"};
        for (int i = 0; holder && i < 4; i++) {
            void *t = find_child(holder, rows[i]);
            if (!t)
                continue;
            Vec2 p = vec2(U.anchored_pos, t), sz = vec2(U.size_delta, t);
            LOG("menu: layout %s at %.1f,%.1f size %.1f,%.1f%s", rows[i], p.x, p.y, sz.x, sz.y,
                active_self(gameobject_of(t)) ? "" : " (off)");
        }
    }
    if (panel != G.panel || self != G.view) {
        G.view = self;
        G.shown = active_self(panel);
        G.last_text[0] = 0;
        bind_parts(panel);
    }

    // The selected level: a custom level or official song with a config (its own or bundled), or no panel.
    void *level = AT(self, DETAIL_LEVEL, void *);
    char dir[512], err[128];
    VideoConfig cfg;
    int rc = level && player_level_folder(level, dir, sizeof(dir)) ? videoconfig_load(dir, &cfg, err, sizeof(err)) : -1;
    if (rc == -1) {
        preview_select(NULL, NULL);
        hide();
        return;
    }
    // The downloader's name for it: the folder name under CustomLevels, else (an official song) the full path.
    const char *slash = strrchr(dir, '/');
    int in_levels = strncmp(dir, CN_LEVELS_DIR "/", strlen(CN_LEVELS_DIR) + 1) == 0;
    snprintf(G.folder, sizeof(G.folder), "%s", in_levels && slash ? slash + 1 : dir);
    G.last_text[0] = 0;
    if (rc != 0) {
        preview_select(NULL, NULL);
        show("The map's video config is broken", RED, NULL, ACT_NONE);
        LOG("menu: %s: config: %s", G.folder, err);
        return;
    }
    videoconfig_video_path(dir, &cfg, G.video_path, sizeof(G.video_path));
    Settings settings;
    settings_load(&settings);
    G.server_set = settings.server[0] != 0;
    preview_select(fs_file_size(G.video_path) > 0 ? G.video_path : NULL, &cfg);
    if (fs_file_size(G.video_path) <= 0 && !cfg.video_id[0] && !cfg.video_url[0]) {
        hide(); // nothing to download (as Cinema)
        return;
    }
    update();
}

void menu_tick(void)
{
    if (!G.shown || !G.folder[0])
        return;
    if (++G.frames % 15 != 1) // a few times a second
        return;
    if (!alive(G.panel)) {
        G.panel = NULL;
        G.shown = 0;
        G.folder[0] = 0;
        return;
    }
    update();
}

// --- Settings: the "Cinema" button of the mod menu opens the main menu's dialog -------------------------------

static void *(*g_menu_flow)(void);
static void *g_dialog_flow; // the MainFlowCoordinator showing our dialog
static uint32_t g_dialog_root;

void menu_set_flow_fn(void *fn) { g_menu_flow = (void *(*)(void))fn; }

static void on_settings_answer(void *context, int32_t button, const MethodInfo *method)
{
    void *flow = g_dialog_flow;
    if (!flow)
        return;
    g_dialog_flow = NULL;
    int32_t horizontal = 0;
    uint8_t immediately = 0;
    void *dargs[4] = {AT(flow, MAINFLOW_DIALOG, void *), &horizontal, NULL, &immediately};
    call("FlowCoordinator.DismissViewController", U.dismiss, flow, dargs);
    if (button == 0)
        settings_set_enabled(!settings_enabled());
}

void menu_open_settings(void *context)
{
    void *flow = g_menu_flow ? g_menu_flow() : NULL;
    void *dialog = flow ? AT(flow, MAINFLOW_DIALOG, void *) : NULL;
    if (!resolve() || !dialog || !U.dialog_init || !U.present || !U.dismiss || !U.int_action) {
        LOG("menu: no settings dialog");
        return;
    }
    Settings s;
    settings_load(&s);
    char message[400];
    snprintf(message, sizeof(message),
             "Plays a video behind custom maps that come with one.\n\nCinema is %s.\nVideo server: %s", s.enabled ? "on" : "off",
             s.server[0] ? "set" : "not set (add yours to /data/beatsaber/cinema.ini)");
    Il2CppObject *action = bridge_new_delegate(U.int_action, (void *)on_settings_answer, NULL);
    if (!action)
        return;
    void *args[5] = {il2cpp.string_new("Cinema"), il2cpp.string_new(message),
                     il2cpp.string_new(s.enabled ? "Turn off" : "Turn on"), il2cpp.string_new("Close"), action};
    call("SimpleDialogPromptViewController.Init", U.dialog_init, dialog, args);
    if (g_err[0])
        return;
    if (g_dialog_root)
        il2cpp.gchandle_free(g_dialog_root);
    g_dialog_root = il2cpp.gchandle_new(action, false);
    g_dialog_flow = flow;
    int32_t horizontal = 0;
    uint8_t immediately = 0;
    void *pargs[4] = {dialog, NULL, &horizontal, &immediately};
    call("FlowCoordinator.PresentViewController", U.present, flow, pargs);
    LOG("menu: settings shown (Cinema %s)", s.enabled ? "on" : "off");
}

int menu_install_hooks(void)
{
    uintptr_t addr = bridge_method_addr(NULL, "", "StandardLevelDetailView", "RefreshContent", 0);
    if (!addr || !hook_install("StandardLevelDetailView::RefreshContent", addr, (void *)hook_refresh, (void **)&orig_refresh)) {
        LOG("menu: RefreshContent hook failed: no level detail panel");
        return 1;
    }
    return 0;
}
