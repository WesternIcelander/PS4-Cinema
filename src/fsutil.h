#pragma once
// Small file helpers (sceKernel*). Any thread.

#include <stddef.h>
#include <stdint.h>

#define CN_DATA_DIR    "/data/beatsaber"
#define CN_LEVELS_DIR  CN_DATA_DIR "/CustomLevels"
#define CN_PRIVATE_DIR CN_DATA_DIR "/cinema" // the plugin's own files
#define CN_OST_DIR     CN_PRIVATE_DIR "/OST" // videos for official songs (step 7)

#define FS_O_RDONLY 0x0000
#define FS_O_WRONLY 0x0001
#define FS_O_APPEND 0x0008
#define FS_O_CREAT  0x0200
#define FS_O_TRUNC  0x0400

// Reads a whole file (at most max bytes) into a malloc'd, NUL-terminated buffer. Returns 0 on success.
int fs_read_file(const char *path, size_t max, char **data, size_t *len);
// Size of a regular file, or -1 if it doesn't exist.
int64_t fs_file_size(const char *path);
// Creates or replaces a file. Returns 0 on success.
int fs_write_file(const char *path, const void *data, size_t len);
// Creates a directory if it's missing. Returns 0 if it exists afterwards.
int fs_mkdir(const char *path);
