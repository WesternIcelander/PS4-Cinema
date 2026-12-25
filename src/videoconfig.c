#include "videoconfig.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "fsutil.h"
#include "json.h"
#include "log.h"

// Removes comments and trailing commas (outside strings) in place, keeping everything else.
static size_t clean_json(char *s, size_t len)
{
    size_t out = 0;
    int in_str = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_str) {
            s[out++] = c;
            if (c == '\\' && i + 1 < len)
                s[out++] = s[++i];
            else if (c == '"')
                in_str = 0;
            continue;
        }
        if (c == '"') {
            in_str = 1;
        } else if (c == '/' && i + 1 < len && s[i + 1] == '/') {
            while (i < len && s[i] != '\n')
                i++;
            c = '\n';
        } else if (c == '/' && i + 1 < len && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(s[i] == '*' && s[i + 1] == '/'))
                i++;
            i++;
            continue;
        } else if (c == ',') {
            size_t j = i + 1;
            while (j < len && (s[j] == ' ' || s[j] == '\t' || s[j] == '\r' || s[j] == '\n'))
                j++;
            if (j < len && (s[j] == '}' || s[j] == ']'))
                continue; // trailing comma
        }
        s[out++] = c;
    }
    s[out] = 0;
    return out;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src ? src : "");
}

static double get_num(const JsonNode *o, const char *key, double fallback)
{
    const JsonNode *n = json_get(o, key);
    return n && (n->type == JSON_NUMBER || n->type == JSON_BOOL) ? n->num : fallback;
}

// {"x": …, "y": …, "z": …} (SerializableVector3); missing components are 0.
static int get_vec3(const JsonNode *o, const char *key, float out[3])
{
    const JsonNode *n = json_get(o, key);
    if (!n || n->type != JSON_OBJECT)
        return 0;
    out[0] = (float)get_num(n, "x", 0);
    out[1] = (float)get_num(n, "y", 0);
    out[2] = (float)get_num(n, "z", 0);
    return 1;
}

// Characters Windows forbids in file names (Path.GetInvalidFileNameChars) become '_'.
static void sanitize_file_name(char *s)
{
    for (unsigned char *p = (unsigned char *)s; *p; p++)
        if (*p < 32 || strchr("\"<>|:*?\\/", *p))
            *p = '_';
}

// --- Bundled configs (step 7) ----------------------------------------------------------------------------------

extern const char cn_bundled_configs[]; // src/bundled.c: bundled/configs.json, NUL-terminated

typedef int (*MapHashFn)(const char *folder_path, char out_hex[41]);
static MapHashFn g_map_hash;

void videoconfig_set_hash_fn(void *fn) { g_map_hash = (MapHashFn)fn; }

void videoconfig_ost_folder(const char *song_name, char *out, size_t cap)
{
    while (*song_name == ' ' || *song_name == '\t' || *song_name == '\n' || *song_name == '\r')
        song_name++;
    char name[256];
    snprintf(name, sizeof(name), "%s", song_name);
    size_t n = strlen(name);
    while (n && (name[n - 1] == ' ' || name[n - 1] == '\t' || name[n - 1] == '\n' || name[n - 1] == '\r'))
        name[--n] = 0;
    // As Cinema's Util.ReplaceIllegalFilesystemChars: the characters Windows forbids, and '.', become '_'.
    for (unsigned char *p = (unsigned char *)name; *p; p++)
        if (*p < 32 || strchr("\"<>|:*?\\/.", *p))
            *p = '_';
    snprintf(out, cap, "%s/%s", CN_OST_DIR, name);
}

// The SongCore hashes of the last few map folders (computing one reads the map's files). Any thread.
#define HASH_CACHE 16
static struct {
    char dir[256], hex[41];
} g_hash_cache[HASH_CACHE];
static int g_hash_next;
static volatile int g_hash_lock;

static int map_hash(const char *map_dir, char hex[41])
{
    while (__sync_lock_test_and_set(&g_hash_lock, 1))
        ;
    int found = 0;
    for (int i = 0; i < HASH_CACHE && !found; i++)
        if (g_hash_cache[i].hex[0] && strcmp(g_hash_cache[i].dir, map_dir) == 0) {
            memcpy(hex, g_hash_cache[i].hex, 41);
            found = 1;
        }
    __sync_lock_release(&g_hash_lock);
    if (found)
        return 0;
    if (!g_map_hash || strlen(map_dir) >= sizeof(g_hash_cache[0].dir))
        return -1;
    uint64_t t0 = sceKernelGetProcessTime();
    if (g_map_hash(map_dir, hex) != 0)
        return -1;
    uint64_t us = sceKernelGetProcessTime() - t0;
    if (us > 20000)
        LOG("videoconfig: hashing %s took %.1f ms", map_dir, us / 1000.0);
    while (__sync_lock_test_and_set(&g_hash_lock, 1))
        ;
    snprintf(g_hash_cache[g_hash_next].dir, sizeof(g_hash_cache[0].dir), "%s", map_dir);
    memcpy(g_hash_cache[g_hash_next].hex, hex, 41);
    g_hash_next = (g_hash_next + 1) % HASH_CACHE;
    __sync_lock_release(&g_hash_lock);
    return 0;
}

// The bundled config for map_dir, as Cinema's GetConfigFromBundledConfigs: official songs (folders under CN_OST_DIR)
// by their folder name, custom maps by "custom_level_<hash>". 0 ok (*root is the entry's config), -1 none.
static int open_bundled(const char *map_dir, Json *j, const JsonNode **root, char **text)
{
    char key[300];
    size_t ost = strlen(CN_OST_DIR);
    if (strncmp(map_dir, CN_OST_DIR "/", ost + 1) == 0) {
        snprintf(key, sizeof(key), "%s", map_dir + ost + 1);
    } else {
        char hex[41];
        if (map_hash(map_dir, hex) != 0)
            return -1;
        snprintf(key, sizeof(key), "custom_level_%s", hex);
    }
    char needle[340];
    snprintf(needle, sizeof(needle), "\"levelID\": \"%s\"", key);
    if (!strstr(cn_bundled_configs, needle)) // the file's own formatting: skip parsing for the many maps without one
        return -1;
    size_t len = strlen(cn_bundled_configs);
    *text = malloc(len + 1);
    if (!*text)
        return -1;
    memcpy(*text, cn_bundled_configs, len + 1);
    memset(j, 0, sizeof(*j));
    const JsonNode *list = json_parse(j, *text, len);
    for (const JsonNode *e = list && list->type == JSON_ARRAY ? list->child : NULL; e; e = e->next) {
        const char *id = json_get_str(e, "levelID");
        const JsonNode *config = json_get(e, "config");
        if (id && strcmp(id, key) == 0 && config && config->type == JSON_OBJECT) {
            *root = config;
            return 0;
        }
    }
    LOG("videoconfig: %s: the bundled entry can't be read", key);
    json_free(j);
    free(*text);
    *text = NULL;
    return -1;
}

// Reads and parses the config in map_dir, else the bundled one. 0 ok (free with close_config), -1 none, -2 broken
// (reason in err). *bundled: 1 if the config is the bundled one.
static int open_config(const char *map_dir, Json *j, const JsonNode **root, char **text, char *err, size_t errcap,
                       int *bundled)
{
    *bundled = 0;
    static const char *names[] = {"cinema-video.json", "theater-video.json"};
    if (err && errcap)
        err[0] = 0;
    *text = NULL;
    size_t len = 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !*text; i++) {
        char path[640];
        snprintf(path, sizeof(path), "%s/%s", map_dir, names[i]);
        if (fs_read_file(path, 1024 * 1024, text, &len) != 0)
            *text = NULL;
    }
    if (!*text) {
        *bundled = open_bundled(map_dir, j, root, text) == 0;
        return *bundled ? 0 : -1;
    }
    len = clean_json(*text, len);
    memset(j, 0, sizeof(*j));
    *root = json_parse(j, *text, len);
    if (!*root || (*root)->type != JSON_OBJECT) {
        if (err && errcap)
            snprintf(err, errcap, "%s", *root ? "not a JSON object" : (j->error ? j->error : "parse error"));
        json_free(j);
        free(*text);
        return -2;
    }
    return 0;
}

static void close_config(Json *j, char *text)
{
    json_free(j);
    free(text);
}

int videoconfig_load(const char *map_dir, VideoConfig *out, char *err, size_t errcap)
{
    memset(out, 0, sizeof(*out));
    Json j;
    const JsonNode *root;
    char *text;
    int rc = open_config(map_dir, &j, &root, &text, err, errcap, &out->bundled);
    if (rc != 0)
        return rc;
    copy_str(out->video_id, sizeof(out->video_id), json_get_str(root, "videoID"));
    copy_str(out->video_url, sizeof(out->video_url), json_get_str(root, "videoUrl"));
    copy_str(out->title, sizeof(out->title), json_get_str(root, "title"));
    copy_str(out->author, sizeof(out->author), json_get_str(root, "author"));
    copy_str(out->environment_name, sizeof(out->environment_name), json_get_str(root, "environmentName"));
    out->duration = (int)get_num(root, "duration", 0);
    out->offset_ms = get_num(root, "offset", 0);
    out->playback_speed = get_num(root, "playbackSpeed", 1.0);
    if (out->playback_speed <= 0)
        out->playback_speed = 1.0;
    out->loop = get_num(root, "loop", 0) != 0;
    out->end_video_at = get_num(root, "endVideoAt", -1);
    out->has_position = get_vec3(root, "screenPosition", out->position);
    out->has_rotation = get_vec3(root, "screenRotation", out->rotation);
    out->height = (float)get_num(root, "screenHeight", -1);
    out->curvature = (float)get_num(root, "screenCurvature", -1);
    out->subsurfaces = (int)get_num(root, "screenSubsurfaces", 0);
    out->curve_y_axis = get_num(root, "curveYAxis", 0) != 0;
    const JsonNode *t = json_get(root, "transparency");
    out->transparency = t && t->type == JSON_BOOL ? (t->num != 0) : -1;
    out->bloom = (float)get_num(root, "bloom", -1);
    const JsonNode *vig = json_get(root, "vignette");
    if (vig && vig->type == JSON_OBJECT) {
        const char *type = json_get_str(vig, "type");
        // As Cinema: "oval", "elliptical" or "ellipse", else rectangular.
        out->vignette = type && (!strcmp(type, "oval") || !strcmp(type, "elliptical") || !strcmp(type, "ellipse"))
                            ? VIGNETTE_ELLIPTICAL
                            : VIGNETTE_RECTANGULAR;
        double r = get_num(vig, "radius", 1.0), s = get_num(vig, "softness", 0.005);
        out->vignette_radius = (float)(r < 0 ? 0 : r > 1 ? 1 : r);
        out->vignette_softness = (float)(s < 0 ? 0 : s > 1 ? 1 : s);
    }
    out->disable_default_modifications = get_num(root, "disableDefaultModifications", 0) != 0;
    out->force_environment_modifications = get_num(root, "forceEnvironmentModifications", 0) != 0;
    out->merge_prop_groups = get_num(root, "mergePropGroups", 0) != 0;
    const JsonNode *env = json_get(root, "environment");
    for (const JsonNode *m = env && env->type == JSON_ARRAY ? env->child : NULL; m; m = m->next)
        out->environment_count++;
    const JsonNode *more = json_get(root, "additionalScreens");
    for (const JsonNode *m = more && more->type == JSON_ARRAY ? more->child : NULL; m; m = m->next)
        out->additional_screen_count += m->type == JSON_OBJECT;

    const char *file = json_get_str(root, "videoFile");
    if (file && *file)
        copy_str(out->video_file, sizeof(out->video_file) - 4, file);
    else if (out->title[0])
        copy_str(out->video_file, sizeof(out->video_file) - 4, out->title);
    else if (out->video_id[0])
        copy_str(out->video_file, sizeof(out->video_file) - 4, out->video_id);
    else
        copy_str(out->video_file, sizeof(out->video_file) - 4, "video");
    sanitize_file_name(out->video_file);
    size_t fl = strlen(out->video_file);
    if (fl < 4 || strcmp(out->video_file + fl - 4, ".mp4") != 0)
        strcat(out->video_file, ".mp4");
    close_config(&j, text);
    return 0;
}

void videoconfig_video_path(const char *map_dir, const VideoConfig *cfg, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", map_dir, cfg->video_file);
}

int videoconfig_environment(const char *map_dir, EnvMod *out, int max)
{
    int bundled;
    Json j;
    const JsonNode *root;
    char *text;
    if (open_config(map_dir, &j, &root, &text, NULL, 0, &bundled) != 0)
        return 0;
    const JsonNode *env = json_get(root, "environment");
    int n = 0;
    for (const JsonNode *m = env && env->type == JSON_ARRAY ? env->child : NULL; m && n < max; m = m->next) {
        if (m->type != JSON_OBJECT)
            continue;
        EnvMod *e = &out[n++];
        memset(e, 0, sizeof(*e));
        copy_str(e->name, sizeof(e->name), json_get_str(m, "name"));
        copy_str(e->parent_name, sizeof(e->parent_name), json_get_str(m, "parentName"));
        copy_str(e->clone_from, sizeof(e->clone_from), json_get_str(m, "cloneFrom"));
        const JsonNode *a = json_get(m, "active");
        e->active = a && a->type == JSON_BOOL ? (a->num != 0) : -1;
        e->has_position = get_vec3(m, "position", e->position);
        e->has_rotation = get_vec3(m, "rotation", e->rotation);
        e->has_scale = get_vec3(m, "scale", e->scale);
    }
    close_config(&j, text);
    return n;
}

int videoconfig_additional_screens(const char *map_dir, ScreenCopy *out, int max)
{
    int bundled;
    Json j;
    const JsonNode *root;
    char *text;
    if (open_config(map_dir, &j, &root, &text, NULL, 0, &bundled) != 0)
        return 0;
    const JsonNode *list = json_get(root, "additionalScreens");
    int n = 0;
    for (const JsonNode *m = list && list->type == JSON_ARRAY ? list->child : NULL; m && n < max; m = m->next) {
        if (m->type != JSON_OBJECT)
            continue;
        ScreenCopy *c = &out[n++];
        memset(c, 0, sizeof(*c));
        c->has_position = get_vec3(m, "position", c->position);
        c->has_rotation = get_vec3(m, "rotation", c->rotation);
        c->has_scale = get_vec3(m, "scale", c->scale);
    }
    close_config(&j, text);
    return n;
}
