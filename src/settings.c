#include "settings.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "fsutil.h"
#include "log.h"

static const char k_template[] =
    "# Cinema settings, read before each download.\n"
    "# server: your YTSucks server (github.com/WesternIcelander/YTSucks), e.g. https://yts.example.com\n"
    "# token: its access token (API_TOKEN or a token in its access.txt)\n"
    "server = \n"
    "token = \n";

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
    char *text = NULL;
    size_t len = 0;
    if (fs_read_file(CN_SETTINGS_PATH, 64 * 1024, &text, &len) != 0) {
        if (fs_write_file(CN_SETTINGS_PATH, k_template, sizeof(k_template) - 1) == 0)
            LOG("settings: created %s", CN_SETTINGS_PATH);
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
        }
        line = end ? end + 1 : NULL;
    }
    free(text);
    size_t sl = strlen(out->server);
    while (sl && out->server[sl - 1] == '/')
        out->server[--sl] = 0;
}
