#include "fsutil.h"

#include <stdlib.h>
#include <string.h>

#include <orbis/libkernel.h>

int fs_read_file(const char *path, size_t max, char **data, size_t *len)
{
    int fd = sceKernelOpen(path, FS_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    OrbisKernelStat st;
    memset(&st, 0, sizeof(st));
    if (sceKernelFstat(fd, &st) != 0 || st.st_size < 0 || (uint64_t)st.st_size > max) {
        sceKernelClose(fd);
        return -1;
    }
    size_t size = (size_t)st.st_size;
    char *buf = malloc(size + 1);
    size_t got = 0;
    while (buf && got < size) {
        int64_t n = sceKernelRead(fd, buf + got, size - got);
        if (n <= 0)
            break;
        got += (size_t)n;
    }
    sceKernelClose(fd);
    if (!buf || got != size) {
        free(buf);
        return -1;
    }
    buf[size] = 0;
    *data = buf;
    if (len)
        *len = size;
    return 0;
}

int64_t fs_file_size(const char *path)
{
    OrbisKernelStat st;
    memset(&st, 0, sizeof(st));
    if (sceKernelStat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return -1;
    return st.st_size;
}

int fs_write_file(const char *path, const void *data, size_t len)
{
    int fd = sceKernelOpen(path, FS_O_WRONLY | FS_O_CREAT | FS_O_TRUNC, 0666);
    if (fd < 0)
        return -1;
    size_t done = 0;
    while (done < len) {
        int64_t n = sceKernelWrite(fd, (const char *)data + done, len - done);
        if (n <= 0)
            break;
        done += (size_t)n;
    }
    sceKernelClose(fd);
    return done == len ? 0 : -1;
}

int fs_mkdir(const char *path)
{
    OrbisKernelStat st;
    memset(&st, 0, sizeof(st));
    if (sceKernelStat(path, &st) == 0)
        return S_ISDIR(st.st_mode) ? 0 : -1;
    return sceKernelMkdir(path, 0777) == 0 ? 0 : -1;
}
