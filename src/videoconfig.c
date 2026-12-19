#include "videoconfig.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fsutil.h"
#include "json.h"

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

// Characters Windows forbids in file names (Path.GetInvalidFileNameChars) become '_'.
static void sanitize_file_name(char *s)
{
    for (unsigned char *p = (unsigned char *)s; *p; p++)
        if (*p < 32 || strchr("\"<>|:*?\\/", *p))
            *p = '_';
}

int videoconfig_load(const char *map_dir, VideoConfig *out, char *err, size_t errcap)
{
    static const char *names[] = {"cinema-video.json", "theater-video.json"};
    memset(out, 0, sizeof(*out));
    if (err && errcap)
        err[0] = 0;
    char *text = NULL;
    size_t len = 0;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !text; i++) {
        char path[640];
        snprintf(path, sizeof(path), "%s/%s", map_dir, names[i]);
        if (fs_read_file(path, 1024 * 1024, &text, &len) != 0)
            text = NULL;
    }
    if (!text)
        return -1;
    len = clean_json(text, len);
    Json j;
    memset(&j, 0, sizeof(j));
    const JsonNode *root = json_parse(&j, text, len);
    if (!root || root->type != JSON_OBJECT) {
        if (err && errcap)
            snprintf(err, errcap, "%s", root ? "not a JSON object" : (j.error ? j.error : "parse error"));
        json_free(&j);
        free(text);
        return -2;
    }
    copy_str(out->video_id, sizeof(out->video_id), json_get_str(root, "videoID"));
    copy_str(out->video_url, sizeof(out->video_url), json_get_str(root, "videoUrl"));
    copy_str(out->title, sizeof(out->title), json_get_str(root, "title"));
    copy_str(out->author, sizeof(out->author), json_get_str(root, "author"));
    out->duration = (int)get_num(root, "duration", 0);
    out->offset_ms = get_num(root, "offset", 0);
    out->playback_speed = get_num(root, "playbackSpeed", 1.0);
    if (out->playback_speed <= 0)
        out->playback_speed = 1.0;
    out->loop = get_num(root, "loop", 0) != 0;
    out->end_video_at = get_num(root, "endVideoAt", -1);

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
    json_free(&j);
    free(text);
    return 0;
}

void videoconfig_video_path(const char *map_dir, const VideoConfig *cfg, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", map_dir, cfg->video_file);
}
