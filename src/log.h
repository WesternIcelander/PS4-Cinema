#pragma once

// Log lines go to /data/beatsaber/cinema.log (truncated at plugin load; read over FTP).
// Every line is tagged [CN]. Call log_open() once before logging. Safe from any thread.
void log_open(void);
void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#define LOG(fmt, ...) log_line("[CN] " fmt "\n", ##__VA_ARGS__)

#if CN_DEBUG
#define LOGD(fmt, ...) log_line("[CN][dbg] " fmt "\n", ##__VA_ARGS__)
#else
#define LOGD(fmt, ...) ((void)0)
#endif
