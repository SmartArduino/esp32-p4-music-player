// Platform shims normally provided by squeezelite-esp32: logging, ms clock, NTP time.
#include <stdio.h>
#include <stdarg.h>
#include <sys/time.h>
#include "esp_timer.h"
#include "platform.h"
#include "log_util.h"

log_level raop_loglevel = lINFO;
log_level util_loglevel = lWARN;

u32_t _gettime_ms_(void)
{
    return (u32_t)(esp_timer_get_time() / 1000);
}

const char *logtime(void)
{
    static char buf[16];
    snprintf(buf, sizeof(buf), "[%lu]", (unsigned long)_gettime_ms_());
    return buf;
}

void logprint(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
}
