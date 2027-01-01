// Log macros used by the RAOP sources, on top of raop_port.c.
#pragma once
#include "platform.h"

typedef enum { lERROR, lWARN, lINFO, lDEBUG, lSDEBUG } log_level;

const char *logtime(void);
void logprint(const char *fmt, ...);

#define LOG_LINE(fmt, ...) logprint("%s %s:%d " fmt "\n", logtime(), __func__, __LINE__, ##__VA_ARGS__)
#define LOG_AT(level, fmt, ...) do { if (*loglevel >= (level)) LOG_LINE(fmt, ##__VA_ARGS__); } while (0)
#define LOG_ERROR(fmt, ...) LOG_LINE(fmt, ##__VA_ARGS__)
#define LOG_WARN(fmt, ...) LOG_AT(lWARN, fmt, ##__VA_ARGS__)
#define LOG_INFO(fmt, ...) LOG_AT(lINFO, fmt, ##__VA_ARGS__)
#define LOG_DEBUG(fmt, ...) LOG_AT(lDEBUG, fmt, ##__VA_ARGS__)
#define LOG_SDEBUG(fmt, ...) LOG_AT(lSDEBUG, fmt, ##__VA_ARGS__)
