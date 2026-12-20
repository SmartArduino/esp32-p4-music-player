// Track metadata from ID3v2.2, 2.3, 2.4 and ID3v1 tags.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    char title[128];
    char artist[96];
    char album[96];
    long cover_offset;      // embedded JPEG, valid when cover_size > 0
    uint32_t cover_size;
    long audio_offset;      // first byte after the ID3v2 tag
} tags_t;

// Reads tags from an open file and leaves the file position undefined.
// Missing fields stay empty. Returns false only on a read error.
bool tags_read(FILE *f, tags_t *out);
