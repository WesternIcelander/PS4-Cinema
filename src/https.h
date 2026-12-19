#pragma once
// HTTP(S) requests through the console's own libSceHttp / libSceSsl (based on BeatSaverDownloader's https.c).
// Blocking: call from a plugin thread, never the game's main thread. Certificates are always validated, against the
// console's store plus the roots in roots.h and any *.pem in /data/beatsaber/cinema/certs.

#include <stddef.h>
#include <stdint.h>

#define HTTPS_ERR_TIMEOUT 0x80431068u // no answer within the timeouts

typedef struct HttpsResult {
    int rc;              // 0 = transfer complete; else the first failing sce* result (negative)
    const char *failed;  // name of the call that failed, or NULL
    int status;          // HTTP status code, 0 if none
    int has_length;      // the response had a Content-Length
    uint64_t length;     // Content-Length
    uint64_t received;   // body bytes handed to the sink
    int ssl_err;         // sceHttpsGetSslError after a failure
    uint32_t ssl_detail; // which check failed: 0x04 host name, 0x08 expired, 0x10 not yet valid, 0x20 unknown CA
    uint64_t ms;         // wall time
} HttpsResult;

// Receives body bytes in order. Return 0 to continue, non-zero to abort the transfer. Called only for 2xx answers
// when `sink_errors` is 0 in https_request.
typedef int (*https_sink)(void *ctx, const void *data, size_t size);

// Once per process. Returns 0 on success.
int https_init(const char *user_agent);

typedef struct HttpsHeader {
    const char *name, *value;
} HttpsHeader;

// GET (body == NULL) or POST `body` to url, with extra headers (NULL-terminated by name, may be NULL). The response
// body goes to sink (NULL discards it). Fills *res and returns res->rc. status, has_length and length are set before
// the first sink call. A response that isn't 2xx is still read to the sink if sink_errors, else discarded.
int https_request(const char *url, const HttpsHeader *headers, const char *body, size_t body_len, https_sink sink,
                  void *ctx, int sink_errors, HttpsResult *res);

// A short sentence about a failed connection (no HTTP status).
void https_describe(const HttpsResult *res, char *out, size_t cap);

// Sink that collects a small response (JSON) into a buffer, NUL-terminated; aborts past the capacity.
typedef struct HttpsBuffer {
    char *data;
    size_t len, cap;
} HttpsBuffer;
int https_buffer_sink(void *ctx, const void *data, size_t size);
