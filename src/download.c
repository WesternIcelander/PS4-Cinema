#include "download.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

#include "fsutil.h"
#include "https.h"
#include "json.h"
#include "log.h"
#include "settings.h"
#include "videoconfig.h"

#define QUALITY          "720" // always (Siggi, 2026-12-19): no option for more
#define USER_AGENT       "Cinema-PS4/0.1"
#define REQUEST_FILE     CN_PRIVATE_DIR "/download-request"
#define POLL_US          (1000 * 1000)
#define SERVER_STALL_US  (10ull * 60 * 1000000) // give up if the server's job doesn't move for this long
#define MAX_QUEUE        16
#define MAX_STATUS       64
#define FOLDER_MAX       256

// --- Status table and queue (shared with the game thread) -------------------------------------------------------

typedef struct Entry {
    char folder[FOLDER_MAX];
    DownloadStatus status;
} Entry;

static OrbisPthreadMutex g_lock;
static Entry g_status[MAX_STATUS];
static int g_status_next; // round robin when full
static char g_queue[MAX_QUEUE][FOLDER_MAX];
static int g_queue_len;
static char g_running[FOLDER_MAX];
static volatile int g_cancel; // the running download is cancelled (download_cancel)

static Entry *find_entry(const char *folder, int create)
{
    for (int i = 0; i < MAX_STATUS; i++)
        if (g_status[i].folder[0] && strcmp(g_status[i].folder, folder) == 0)
            return &g_status[i];
    if (!create)
        return NULL;
    for (int i = 0; i < MAX_STATUS; i++)
        if (!g_status[i].folder[0]) {
            snprintf(g_status[i].folder, FOLDER_MAX, "%s", folder);
            return &g_status[i];
        }
    Entry *e = &g_status[g_status_next];
    g_status_next = (g_status_next + 1) % MAX_STATUS;
    memset(e, 0, sizeof(*e));
    snprintf(e->folder, FOLDER_MAX, "%s", folder);
    return e;
}

static void set_status(const char *folder, DownloadState state, float progress, const char *message)
{
    scePthreadMutexLock(&g_lock);
    if (g_cancel && strcmp(g_running, folder) == 0) { // cancelled: the status stays DL_NONE
        scePthreadMutexUnlock(&g_lock);
        return;
    }
    Entry *e = find_entry(folder, 1);
    e->status.state = state;
    e->status.progress = progress;
    snprintf(e->status.message, sizeof(e->status.message), "%s", message ? message : "");
    scePthreadMutexUnlock(&g_lock);
}

// A folder name under CustomLevels, or an official song's folder right under CN_OST_DIR: nothing that leaves them.
static int valid_folder(const char *folder)
{
    if (!folder || !*folder || strlen(folder) >= FOLDER_MAX || strstr(folder, ".."))
        return 0;
    size_t ost = strlen(CN_OST_DIR);
    if (strncmp(folder, CN_OST_DIR "/", ost + 1) == 0)
        folder += ost + 1;
    return *folder && !strchr(folder, '/');
}

int download_request(const char *folder)
{
    if (!valid_folder(folder))
        return -1;
    int rc = 0;
    scePthreadMutexLock(&g_lock);
    int present = strcmp(g_running, folder) == 0;
    for (int i = 0; i < g_queue_len && !present; i++)
        present = strcmp(g_queue[i], folder) == 0;
    if (!present) {
        if (g_queue_len < MAX_QUEUE) {
            snprintf(g_queue[g_queue_len++], FOLDER_MAX, "%s", folder);
            Entry *e = find_entry(folder, 1);
            e->status.state = DL_QUEUED;
            e->status.progress = -1;
            e->status.message[0] = 0;
        } else {
            rc = -1;
        }
    }
    scePthreadMutexUnlock(&g_lock);
    if (rc == 0 && !present)
        LOG("download: queued %s", folder);
    return rc;
}

int download_cancel(const char *folder)
{
    int found = 0;
    scePthreadMutexLock(&g_lock);
    if (g_running[0] && strcmp(g_running, folder) == 0) {
        g_cancel = 1;
        found = 1;
    }
    for (int i = 0; i < g_queue_len && !found; i++)
        if (strcmp(g_queue[i], folder) == 0) {
            memmove(g_queue[i], g_queue[i + 1], (size_t)(g_queue_len - i - 1) * FOLDER_MAX);
            g_queue_len--;
            found = 1;
        }
    if (found) {
        Entry *e = find_entry(folder, 1);
        e->status.state = DL_NONE;
        e->status.progress = -1;
        e->status.message[0] = 0;
    }
    scePthreadMutexUnlock(&g_lock);
    if (found)
        LOG("download: %s: cancelled", folder);
    return found ? 0 : -1;
}

void download_status(const char *folder, DownloadStatus *out)
{
    memset(out, 0, sizeof(*out));
    scePthreadMutexLock(&g_lock);
    Entry *e = find_entry(folder, 0);
    if (e)
        *out = e->status;
    scePthreadMutexUnlock(&g_lock);
}

static int take_next(char *folder)
{
    scePthreadMutexLock(&g_lock);
    int have = g_queue_len > 0;
    if (have) {
        snprintf(folder, FOLDER_MAX, "%s", g_queue[0]);
        memmove(g_queue[0], g_queue[1], (size_t)(g_queue_len - 1) * FOLDER_MAX);
        g_queue_len--;
        snprintf(g_running, FOLDER_MAX, "%s", folder);
        g_cancel = 0;
    }
    scePthreadMutexUnlock(&g_lock);
    return have;
}

static void clear_running(void)
{
    scePthreadMutexLock(&g_lock);
    g_running[0] = 0;
    scePthreadMutexUnlock(&g_lock);
}

// Folder names written to REQUEST_FILE (one per line) are queued; the file is then deleted.
static void check_request_file(void)
{
    char *text = NULL;
    if (fs_read_file(REQUEST_FILE, 64 * 1024, &text, NULL) != 0)
        return;
    sceKernelUnlink(REQUEST_FILE);
    for (char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n"))
        if (*line && download_request(line) != 0)
            LOG("download: can't queue %s", line);
    free(text);
}

// --- One download ----------------------------------------------------------------------------------------------

typedef struct Job {
    const char *folder;
    Settings settings;
    HttpsHeader headers[3];
    char auth[300];
    char message[200];
} Job;

// Appends `s` to out as a JSON string body (quotes included).
static void json_quote(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    if (n + 1 < cap)
        out[n++] = '"';
    for (const unsigned char *p = (const unsigned char *)s; *p && n + 8 < cap; p++) {
        if (*p == '"' || *p == '\\') {
            out[n++] = '\\';
            out[n++] = (char)*p;
        } else if (*p < 0x20) {
            n += (size_t)snprintf(out + n, cap - n, "\\u%04x", *p);
        } else {
            out[n++] = (char)*p;
        }
    }
    if (n + 1 < cap)
        out[n++] = '"';
    out[n] = 0;
}

// A sentence for an error answer from the server: its error_type, else its status.
static void describe_server_error(Job *job, int status, const char *error_type, const char *detail)
{
    const char *what = NULL;
    if (error_type) {
        if (strcmp(error_type, "unavailable") == 0 || strcmp(error_type, "private") == 0)
            what = "The video is unavailable or private";
        else if (strcmp(error_type, "age_restricted") == 0)
            what = "The video is age-restricted: the server can't fetch it";
        else if (strcmp(error_type, "sign_in_required") == 0)
            what = "The video server needs to sign in to YouTube for this video";
        else if (strcmp(error_type, "unsupported") == 0)
            what = "The video server doesn't support this link";
        else if (strcmp(error_type, "network") == 0)
            what = "The video server couldn't reach the video site";
    }
    if (what)
        snprintf(job->message, sizeof(job->message), "%s", what);
    else if (status == 401 || status == 403)
        snprintf(job->message, sizeof(job->message), "The video server refused the token in cinema.ini (HTTP %d)",
                 status);
    else
        snprintf(job->message, sizeof(job->message), "The video server reported an error (HTTP %d)", status);
    LOG("download: %s: %s (status %d, error_type %s): %.300s", job->folder, job->message, status,
        error_type ? error_type : "-", detail ? detail : "");
}

static int connection_failed(Job *job, const char *what, const HttpsResult *res)
{
    https_describe(res, job->message, sizeof(job->message));
    LOG("download: %s: %s failed: %s, rc 0x%x (%s), ssl %d/0x%x", job->folder, what, job->message,
        (unsigned)res->rc, res->failed ? res->failed : "-", res->ssl_err, (unsigned)res->ssl_detail);
    return -1;
}

// Sends a JSON request, parses the JSON answer into *j. Returns the root object, or NULL with job->message set.
static const JsonNode *api_call(Job *job, const char *url, const char *body, Json *j, char *buf, size_t cap,
                                int *status)
{
    HttpsBuffer b = {buf, 0, cap};
    buf[0] = 0;
    HttpsResult res;
    if (https_request(url, job->headers, body, body ? strlen(body) : 0, https_buffer_sink, &b, 1, &res) != 0) {
        connection_failed(job, body ? "POST" : "GET", &res);
        return NULL;
    }
    *status = res.status;
    memset(j, 0, sizeof(*j));
    const JsonNode *root = json_parse(j, buf, b.len);
    if (res.status != 200 || !root || root->type != JSON_OBJECT) {
        const char *detail = root ? json_get_str(root, "detail") : NULL;
        describe_server_error(job, res.status, root ? json_get_str(root, "error_type") : NULL, detail ? detail : buf);
        return NULL;
    }
    return root;
}

// Asks the server for the video and waits until it has it. Writes the file's URL path into file_url.
static int server_fetch(Job *job, const VideoConfig *cfg, char *file_url, size_t cap)
{
    char body[700], quoted[600], url[512];
    if (cfg->video_id[0]) {
        json_quote(quoted, sizeof(quoted), cfg->video_id);
        snprintf(body, sizeof(body), "{\"vid\":%s,\"quality\":\"" QUALITY "\"}", quoted);
    } else {
        json_quote(quoted, sizeof(quoted), cfg->video_url);
        snprintf(body, sizeof(body), "{\"url\":%s,\"quality\":\"" QUALITY "\"}", quoted);
    }
    snprintf(url, sizeof(url), "%s/api/jobs", job->settings.server);
    static char buf[16 * 1024];
    Json j;
    int status = 0;
    const JsonNode *root = api_call(job, url, body, &j, buf, sizeof(buf), &status);
    if (!root) {
        json_free(&j);
        return -1;
    }
    char id[64];
    snprintf(id, sizeof(id), "%s", json_get_str(root, "id") ? json_get_str(root, "id") : "");
    json_free(&j);
    if (!id[0] || strchr(id, '/')) {
        snprintf(job->message, sizeof(job->message), "The video server gave an unexpected answer");
        LOG("download: %s: no job id in %.300s", job->folder, buf);
        return -1;
    }
    LOG("download: %s: server job %s", job->folder, id);

    snprintf(url, sizeof(url), "%s/api/jobs/%s", job->settings.server, id);
    float last_progress = -2;
    uint64_t last_change = sceKernelGetProcessTime();
    for (;;) {
        root = api_call(job, url, NULL, &j, buf, sizeof(buf), &status);
        if (!root) {
            json_free(&j);
            return -1;
        }
        const char *st = json_get_str(root, "status");
        const JsonNode *p = json_get(root, "progress");
        float progress = p && p->type == JSON_NUMBER ? (float)(p->num / 100.0) : -1;
        if (st && strcmp(st, "done") == 0) {
            const char *f = json_get_str(root, "file_url");
            snprintf(file_url, cap, "%s", f ? f : "");
            json_free(&j);
            if (!file_url[0]) {
                snprintf(job->message, sizeof(job->message), "The video server gave no file");
                return -1;
            }
            return 0;
        }
        if (!st || strcmp(st, "error") == 0) {
            describe_server_error(job, status, json_get_str(root, "error_type"), json_get_str(root, "error"));
            json_free(&j);
            return -1;
        }
        json_free(&j);
        if (g_cancel) {
            snprintf(job->message, sizeof(job->message), "Cancelled");
            return -1;
        }
        set_status(job->folder, DL_SERVER, progress, NULL);
        uint64_t now = sceKernelGetProcessTime();
        if (progress != last_progress) {
            last_progress = progress;
            last_change = now;
            LOG("download: %s: server %s %.0f%%", job->folder, st, progress * 100);
        } else if (now - last_change > SERVER_STALL_US) {
            snprintf(job->message, sizeof(job->message), "The video server stopped making progress");
            LOG("download: %s: server job stalled", job->folder);
            return -1;
        }
        sceKernelUsleep(POLL_US);
    }
}

typedef struct FileSink {
    Job *job;
    const char *part;
    int fd;
    uint64_t offset, total, written; // offset: bytes already in the .part file
    uint64_t last_report;
    HttpsResult *res;
    int failed, first;
} FileSink;

static int file_sink(void *ctx, const void *data, size_t size)
{
    FileSink *s = ctx;
    if (g_cancel)
        return 1; // stops the transfer; the .part file stays for a later resume
    if (s->first) {
        s->first = 0;
        if (s->offset && s->res->status == 200) {
            LOG("download: %s: the server ignored the range: starting over", s->job->folder);
            sceKernelClose(s->fd);
            s->fd = sceKernelOpen(s->part, FS_O_WRONLY | FS_O_CREAT | FS_O_TRUNC, 0666);
            s->offset = 0;
            if (s->fd < 0) {
                s->failed = 1;
                return 1;
            }
        }
    }
    if (!s->total && s->res->has_length)
        s->total = s->offset + s->res->length;
    size_t done = 0;
    while (done < size) {
        int64_t n = sceKernelWrite(s->fd, (const char *)data + done, size - done);
        if (n <= 0) {
            s->failed = 1;
            return 1;
        }
        done += (size_t)n;
    }
    s->written += size;
    uint64_t now = sceKernelGetProcessTime();
    if (now - s->last_report > 500 * 1000) {
        s->last_report = now;
        float progress = s->total ? (float)(s->offset + s->written) / (float)s->total : -1;
        set_status(s->job->folder, DL_DOWNLOADING, progress, NULL);
    }
    return 0;
}

// Streams file_url into path.part (resuming it), then renames it to path.
static int fetch_file(Job *job, const char *file_url, const char *path)
{
    char part[700], url[1024], range[64];
    snprintf(part, sizeof(part), "%s.part", path);
    snprintf(url, sizeof(url), "%s%s", job->settings.server, file_url);
    int64_t have = fs_file_size(part);
    HttpsHeader headers[4];
    int nh = 0;
    if (job->auth[0])
        headers[nh++] = (HttpsHeader){"Authorization", job->auth};
    if (have > 0) {
        snprintf(range, sizeof(range), "bytes=%lld-", (long long)have);
        headers[nh++] = (HttpsHeader){"Range", range};
    }
    headers[nh] = (HttpsHeader){NULL, NULL};

    // Open for append: a 206 answer continues the .part file. A 200 (the server ignored the range) restarts it: the
    // sink truncates the file before the first write.
    int fd = sceKernelOpen(part, FS_O_WRONLY | FS_O_CREAT | FS_O_APPEND, 0666);
    if (fd < 0) {
        snprintf(job->message, sizeof(job->message), "Can't write the video file (0x%x)", (unsigned)fd);
        LOG("download: %s: open %s: 0x%x", job->folder, part, (unsigned)fd);
        return -1;
    }
    HttpsResult res;
    FileSink sink = {job, part, fd, have > 0 ? (uint64_t)have : 0, 0, 0, 0, &res, 0, 1};
    set_status(job->folder, DL_DOWNLOADING, -1, NULL);
    LOG("download: %s: fetching %s%s", job->folder, file_url, have > 0 ? " (resuming)" : "");
    int rc = https_request(url, headers, NULL, 0, file_sink, &sink, 0, &res);
    fd = sink.fd;
    sceKernelClose(fd);
    if (sink.failed) {
        snprintf(job->message, sizeof(job->message), "Can't write the video file: is the console's storage full?");
        LOG("download: %s: write failed after %llu bytes", job->folder, (unsigned long long)sink.written);
        return -1;
    }
    if (rc != 0)
        return connection_failed(job, "file download", &res);
    if (res.status == 416 && have > 0) {
        LOG("download: %s: range not satisfiable: the .part file is complete", job->folder);
    } else if (res.status != 200 && res.status != 206) {
        describe_server_error(job, res.status, NULL, NULL);
        return -1;
    } else if (res.has_length && sink.written != res.length) {
        snprintf(job->message, sizeof(job->message), "The download was cut short");
        LOG("download: %s: got %llu of %llu bytes", job->folder, (unsigned long long)sink.written,
            (unsigned long long)res.length);
        return -1;
    }
    sceKernelUnlink(path); // a leftover from an earlier, different video
    int mv = sceKernelRename(part, path);
    if (mv != 0) {
        snprintf(job->message, sizeof(job->message), "Can't save the video file (0x%x)", (unsigned)mv);
        LOG("download: %s: rename failed: 0x%x", job->folder, (unsigned)mv);
        return -1;
    }
    LOG("download: %s: saved %s (%lld bytes, %llu ms)", job->folder, path, (long long)fs_file_size(path),
        (unsigned long long)res.ms);
    return 0;
}

static void run_job(const char *folder)
{
    Job job;
    memset(&job, 0, sizeof(job));
    job.folder = folder;
    settings_load(&job.settings);
    if (!job.settings.server[0]) {
        set_status(folder, DL_ERROR, -1, "No video server set: add one to /data/beatsaber/cinema.ini");
        LOG("download: %s: no server in %s", folder, CN_SETTINGS_PATH);
        return;
    }
    int nh = 0;
    if (job.settings.token[0]) {
        snprintf(job.auth, sizeof(job.auth), "Bearer %s", job.settings.token);
        job.headers[nh++] = (HttpsHeader){"Authorization", job.auth};
    }
    job.headers[nh++] = (HttpsHeader){"Content-Type", "application/json"};
    job.headers[nh] = (HttpsHeader){NULL, NULL};

    char map_dir[512], err[128], path[800];
    if (folder[0] == '/')
        snprintf(map_dir, sizeof(map_dir), "%s", folder); // an official song's folder (step 7)
    else
        snprintf(map_dir, sizeof(map_dir), "%s/%s", CN_LEVELS_DIR, folder);
    VideoConfig cfg;
    int rc = videoconfig_load(map_dir, &cfg, err, sizeof(err));
    if (rc != 0) {
        set_status(folder, DL_ERROR, -1, rc == -1 ? "This map has no video config" : "The map's video config is broken");
        LOG("download: %s: config: %s", folder, rc == -1 ? "none" : err);
        return;
    }
    if (!cfg.video_id[0] && !cfg.video_url[0]) {
        set_status(folder, DL_ERROR, -1, "The video config names no video to download");
        LOG("download: %s: no videoID or videoUrl", folder);
        return;
    }
    videoconfig_video_path(map_dir, &cfg, path, sizeof(path));
    if (fs_file_size(path) > 0) {
        set_status(folder, DL_DONE, 1, NULL);
        LOG("download: %s: %s is already there", folder, cfg.video_file);
        return;
    }
    LOG("download: %s: %s %s -> %s", folder, cfg.video_id[0] ? "videoID" : "videoUrl",
        cfg.video_id[0] ? cfg.video_id : cfg.video_url, cfg.video_file);
    set_status(folder, DL_SERVER, -1, NULL);
    if (folder[0] == '/') {
        fs_mkdir(CN_OST_DIR);
        fs_mkdir(map_dir);
    }
    char file_url[256];
    if (server_fetch(&job, &cfg, file_url, sizeof(file_url)) != 0 || g_cancel || fetch_file(&job, file_url, path) != 0) {
        set_status(folder, DL_ERROR, -1, job.message);
        return;
    }
    set_status(folder, DL_DONE, 1, NULL);
}

// --- Thread ----------------------------------------------------------------------------------------------------

static void *download_thread(void *arg)
{
    int ready = https_init(USER_AGENT) == 0;
    if (!ready)
        LOG("download: HTTPS setup failed: downloads are off");
    fs_mkdir(CN_PRIVATE_DIR);
    Settings s;
    settings_load(&s); // creates cinema.ini if missing
    LOG("download: thread ready, server %s", s.server[0] ? "set" : "not set");
    char folder[FOLDER_MAX];
    for (;;) {
        check_request_file();
        while (take_next(folder)) {
            if (ready)
                run_job(folder);
            else
                set_status(folder, DL_ERROR, -1, "Downloads aren't available (HTTPS setup failed)");
            clear_running();
        }
        sceKernelUsleep(POLL_US);
    }
    return NULL;
}

void download_start(void)
{
    static int started;
    if (started)
        return;
    started = 1;
    scePthreadMutexInit(&g_lock, NULL, "cinema_download");
    OrbisPthread thread;
    int rc = scePthreadCreate(&thread, NULL, download_thread, NULL, "cinema_download");
    if (rc != 0)
        LOG("download: scePthreadCreate failed: 0x%x", rc);
}
