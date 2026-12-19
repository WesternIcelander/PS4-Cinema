#pragma once
// Video downloads from the user's YTSucks server, one at a time, on a background thread.
//
// For a map folder (name under /data/beatsaber/CustomLevels, or the absolute path of an official song's folder
// under CN_OST_DIR, step 7): reads its video config, asks the server for the video
// (videoID, else videoUrl) at 720p (always: Siggi, 2026-12-19), waits while the server fetches it, then streams the
// MP4 into <map folder>/<videoFile>.part and renames it when complete. An interrupted download resumes from the
// .part file. Settings (server, token) come from cinema.ini, read again for each download.
//
// For development, folder names written (one per line) to /data/beatsaber/cinema/download-request are queued too.

typedef enum {
    DL_NONE,        // nothing known (never requested)
    DL_QUEUED,      // waiting for the download thread
    DL_SERVER,      // the server is fetching the video (progress: the server's)
    DL_DOWNLOADING, // copying the file to the console (progress: of the file)
    DL_DONE,        // the video file is in the map folder
    DL_ERROR,       // failed: message says why
} DownloadState;

typedef struct DownloadStatus {
    DownloadState state;
    float progress;    // 0..1 within the state, < 0 if unknown
    char message[200]; // DL_ERROR: a sentence for the player
} DownloadStatus;

// Starts the download thread. Once.
void download_start(void);

// Queues a download. Returns 0 if queued (or already queued or running), -1 if the queue is full.
int download_request(const char *folder);

// Cancels a queued or running download (the .part file stays, so a later download resumes); its status becomes
// DL_NONE. Returns 0 if there was one. Any thread.
int download_cancel(const char *folder);

// The latest status of a folder's download (DL_NONE if none this session). Any thread.
void download_status(const char *folder, DownloadStatus *out);
