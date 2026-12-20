#include "lrc.h"
#include "text.h"

#include <stdlib.h>
#include <string.h>

enum { MAX_LINES = 2000 };

// Parses "[mm:ss]", "[mm:ss.x]", "[mm:ss.xx]" or "[mm:ss.xxx]" (also with a
// colon before the fraction). Returns the tag length, or 0 if it is not a time.
static size_t time_tag(const char *s, int32_t *ms)
{
    const char *p = s + 1;
    uint32_t min = 0, sec = 0, frac = 0, scale = 100;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9' && min < 10000) min = min * 10 + (uint32_t)(*p++ - '0');
    if (*p++ != ':' || *p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9' && sec < 1000) sec = sec * 10 + (uint32_t)(*p++ - '0');
    if (*p == '.' || *p == ':') {
        for (p++; *p >= '0' && *p <= '9'; p++, scale /= 10) frac += (uint32_t)(*p - '0') * scale;
    }
    if (*p != ']') return 0;
    *ms = (int32_t)(min * 60000 + sec * 1000 + frac);
    return (size_t)(p - s) + 1;
}

static int by_time(const void *a, const void *b)
{
    const lrc_line_t *x = a, *y = b;
    // Equal times keep file order, the text pointers grow through the file.
    return x->ms != y->ms ? (x->ms > y->ms) - (x->ms < y->ms) : (x->text > y->text) - (x->text < y->text);
}

bool lrc_parse(const uint8_t *data, size_t size, lrc_t *out)
{
    memset(out, 0, sizeof(*out));
    size_t cap = size * 2 + 4;                    // GBK and UTF-16 grow by at most 3/2
    char *text = malloc(cap);
    lrc_line_t *lines = malloc(sizeof(*lines) * MAX_LINES);
    if (!text || !lines) goto fail;
    if (size >= 2 && data[0] == 0xFF && data[1] == 0xFE) text_from_utf16(data + 2, size - 2, false, text, cap);
    else if (size >= 2 && data[0] == 0xFE && data[1] == 0xFF) text_from_utf16(data + 2, size - 2, true, text, cap);
    else if (size >= 3 && !memcmp(data, "\xEF\xBB\xBF", 3)) text_from_utf8(data + 3, size - 3, text, cap);
    else text_from_legacy(data, size, text, cap);

    int count = 0;
    int32_t offset = 0;
    for (char *line = text, *next; line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        int32_t times[16];
        int n = 0;
        char *p = line;
        while (*p == ' ') p++;
        while (*p == '[') {
            int32_t t;
            size_t len = time_tag(p, &t);
            if (len) {
                if (n < 16) times[n++] = t;
                p += len;
                continue;
            }
            if (n) break;                         // a bracket inside the lyric itself
            // "[offset:+500]" shifts every line, positive means earlier.
            if (!strncmp(p, "[offset:", 8)) offset = (int32_t)strtol(p + 8, NULL, 10);
            char *end = strchr(p, ']');
            if (!end) break;
            p = end + 1;
        }
        if (!n) continue;
        text_trim(p);
        for (int i = 0; i < n && count < MAX_LINES; i++) {
            lines[count].ms = (uint32_t)times[i];
            lines[count++].text = p;
        }
    }
    if (!count) goto fail;
    for (int i = 0; i < count; i++) {
        int64_t t = (int64_t)lines[i].ms - offset;
        lines[i].ms = t < 0 ? 0 : (uint32_t)t;
    }
    qsort(lines, (size_t)count, sizeof(*lines), by_time);
    out->lines = lines;
    out->count = count;
    out->text = text;
    return true;
fail:
    free(text);
    free(lines);
    return false;
}

int lrc_find(const lrc_t *lrc, uint32_t ms)
{
    int lo = 0, hi = lrc->count;                  // first line with time > ms
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (lrc->lines[mid].ms <= ms) lo = mid + 1;
        else hi = mid;
    }
    return lo - 1;
}

void lrc_free(lrc_t *lrc)
{
    free(lrc->lines);
    free(lrc->text);
    memset(lrc, 0, sizeof(*lrc));
}
