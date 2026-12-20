// Time-stamped lyrics in the LRC format.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t ms;
    const char *text;       // UTF-8, may be empty
} lrc_line_t;

typedef struct {
    lrc_line_t *lines;
    int count;
    char *text;             // owns the strings the lines point to
} lrc_t;

// Parses raw file bytes in UTF-8, UTF-16 with a byte order mark, or GBK.
// Returns false when no timed line is found or memory runs out.
bool lrc_parse(const uint8_t *data, size_t size, lrc_t *out);

// Index of the line being sung at the given time, or -1 before the first one.
int lrc_find(const lrc_t *lrc, uint32_t ms);

void lrc_free(lrc_t *lrc);
