#include "settings.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fsutil.h"
#include "log.h"

static const char k_template[] =
    "# Cinema settings, read before each download.\n"
    "# server: your YTSucks server (github.com/WesternIcelander/YTSucks), e.g. https://yts.example.com\n"
    "# token: its access token (API_TOKEN or a token in its access.txt)\n"
    "server = \n"
    "token = \n"
    "# enabled: on or off (also in the game: the Cinema button in the mod menu)\n"
    "enabled = on\n";

static volatile int g_enabled = 1;

int settings_enabled(void) { return g_enabled; }

static void copy_value(char *dst, size_t cap, const char *s, size_t n)
{
    while (n && isspace((unsigned char)*s)) {
        s++;
        n--;
    }
    while (n && isspace((unsigned char)s[n - 1]))
        n--;
    if (n >= cap)
        n = cap - 1;
    memcpy(dst, s, n);
    dst[n] = 0;
}

void settings_load(Settings *out)
{
    memset(out, 0, sizeof(*out));
    out->enabled = 1;
    char *text = NULL;
    size_t len = 0;
    if (fs_read_file(CN_SETTINGS_PATH, 64 * 1024, &text, &len) != 0) {
        if (fs_write_file(CN_SETTINGS_PATH, k_template, sizeof(k_template) - 1) == 0)
            LOG("settings: created %s", CN_SETTINGS_PATH);
        g_enabled = 1;
        return;
    }
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        char *hash = memchr(line, '#', n);
        if (hash)
            n = (size_t)(hash - line);
        char *eq = memchr(line, '=', n);
        if (eq) {
            char key[32];
            copy_value(key, sizeof(key), line, (size_t)(eq - line));
            const char *v = eq + 1;
            size_t vn = n - (size_t)(v - line);
            if (strcmp(key, "server") == 0)
                copy_value(out->server, sizeof(out->server), v, vn);
            else if (strcmp(key, "token") == 0)
                copy_value(out->token, sizeof(out->token), v, vn);
            else if (strcmp(key, "enabled") == 0) {
                char val[16];
                copy_value(val, sizeof(val), v, vn);
                out->enabled = !(strcmp(val, "off") == 0 || strcmp(val, "0") == 0 || strcmp(val, "false") == 0);
            }
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    g_enabled = out->enabled;
    size_t sl = strlen(out->server);
    while (sl && out->server[sl - 1] == '/')
        out->server[--sl] = 0;
}

int settings_set_enabled(int on)
{
    Settings cur;
    settings_load(&cur); // creates the file if missing
    char *text = NULL;
    size_t len = 0;
    if (fs_read_file(CN_SETTINGS_PATH, 64 * 1024, &text, &len) != 0)
        return -1;
    size_t cap = len + 128;
    char *out = malloc(cap);
    if (!out) {
        free(text);
        return -1;
    }
    size_t n = 0;
    int replaced = 0;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        size_t ln = end ? (size_t)(end - line + 1) : strlen(line);
        char key[32];
        char *eq = memchr(line, '=', ln);
        char *hash = memchr(line, '#', ln);
        key[0] = 0;
        if (eq && (!hash || hash > eq))
            copy_value(key, sizeof(key), line, (size_t)(eq - line));
        if (strcmp(key, "enabled") == 0 && !replaced) {
            n += (size_t)snprintf(out + n, cap - n, "enabled = %s\n", on ? "on" : "off");
            replaced = 1;
        } else if (strcmp(key, "enabled") != 0) {
            memcpy(out + n, line, ln);
            n += ln;
        }
        line = end ? end + 1 : NULL;
    }
    if (!replaced) {
        if (n && out[n - 1] != '\n')
            out[n++] = '\n';
        n += (size_t)snprintf(out + n, cap - n, "enabled = %s\n", on ? "on" : "off");
    }
    int rc = fs_write_file(CN_SETTINGS_PATH, out, n);
    free(out);
    free(text);
    if (rc == 0)
        g_enabled = on ? 1 : 0;
    LOG("settings: enabled = %s%s", on ? "on" : "off", rc == 0 ? "" : " (saving failed)");
    return rc;
}
