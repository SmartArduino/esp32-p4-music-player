#include "tags.h"
#include "text.h"

#include <stdlib.h>
#include <string.h>

enum { TEXT_LIMIT = 1024 };

static uint32_t synchsafe(const uint8_t *b)
{
    return (uint32_t)(b[0] & 0x7F) << 21 | (b[1] & 0x7F) << 14 | (b[2] & 0x7F) << 7 | (b[3] & 0x7F);
}

static uint32_t be32(const uint8_t *b)
{
    return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
}

static void decode(int encoding, const uint8_t *s, size_t n, char *out, size_t cap)
{
    if (encoding == 1 && n >= 2 && s[0] == 0xFE && s[1] == 0xFF) text_from_utf16(s + 2, n - 2, true, out, cap);
    else if (encoding == 1) text_from_utf16(s, n, false, out, cap);
    else if (encoding == 2) text_from_utf16(s, n, true, out, cap);
    else text_from_legacy(s, n, out, cap);   // "Latin-1" tags written in China are usually GBK
    text_trim(out);
}

static void text_frame(FILE *f, uint32_t size, char *out, size_t cap)
{
    uint8_t buf[TEXT_LIMIT];
    if (size < 2 || out[0]) return;
    if (size > sizeof(buf)) size = sizeof(buf);
    if (fread(buf, 1, size, f) != size) return;
    decode(buf[0], buf + 1, size - 1, out, cap);
}

// Finds the JPEG inside an APIC (or v2.2 PIC) frame without loading it.
static void picture_frame(FILE *f, long start, uint32_t size, bool v22, tags_t *out)
{
    uint8_t head[256];
    size_t n = size < sizeof(head) ? size : sizeof(head), i = 1;
    if (n < 8 || fread(head, 1, n, f) != n) return;
    int encoding = head[0];
    if (v22) {
        i += 3;                                  // three-letter image format
    } else {
        while (i < n && head[i]) i++;            // MIME type
        i++;
    }
    if (i >= n) return;
    int type = head[i++];
    if (encoding == 1 || encoding == 2) {
        while (i + 1 < n && (head[i] || head[i + 1])) i += 2;
        i += 2;
    } else {
        while (i < n && head[i]) i++;
        i++;
    }
    if (i + 2 >= n || head[i] != 0xFF || head[i + 1] != 0xD8) return;   // JPEG only
    // Prefer the front cover (type 3) over other pictures.
    if (out->cover_size && type != 3) return;
    out->cover_offset = start + (long)i;
    out->cover_size = size - (uint32_t)i;
}

static bool id3v2(FILE *f, tags_t *out)
{
    uint8_t h[10];
    if (fseek(f, 0, SEEK_SET) || fread(h, 1, 10, f) != 10) return !ferror(f);
    if (memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return true;
    int version = h[3];
    bool unsync = h[5] & 0x80;
    long end = 10 + (long)synchsafe(h + 6);
    out->audio_offset = end + ((version == 4 && (h[5] & 0x10)) ? 10 : 0);
    long pos = 10;
    if (version >= 3 && (h[5] & 0x40)) {         // extended header
        if (fread(h, 1, 4, f) != 4) return true;
        pos += version == 4 ? (long)synchsafe(h) : 4 + (long)be32(h);
    }
    int head = version == 2 ? 6 : 10;
    while (pos + head <= end) {
        if (fseek(f, pos, SEEK_SET) || fread(h, 1, head, f) != (size_t)head || !h[0]) break;
        uint32_t size = version == 2 ? (uint32_t)h[3] << 16 | h[4] << 8 | h[5]
                      : version == 4 ? synchsafe(h + 4) : be32(h + 4);
        long body = pos + head;
        if (!size || size > (uint32_t)(end - body)) break;
        pos = body + (long)size;
        // Skip compressed, encrypted or per-frame unsynchronised content.
        if (version == 3 && (h[9] & 0xC0)) continue;
        if (version == 4 && (h[9] & 0x0F)) continue;
        if (!memcmp(h, version == 2 ? "TT2" : "TIT2", head == 6 ? 3 : 4)) text_frame(f, size, out->title, sizeof(out->title));
        else if (!memcmp(h, version == 2 ? "TP1" : "TPE1", head == 6 ? 3 : 4)) text_frame(f, size, out->artist, sizeof(out->artist));
        else if (!memcmp(h, version == 2 ? "TAL" : "TALB", head == 6 ? 3 : 4)) text_frame(f, size, out->album, sizeof(out->album));
        else if (!unsync && !memcmp(h, version == 2 ? "PIC" : "APIC", head == 6 ? 3 : 4)) picture_frame(f, body, size, version == 2, out);
    }
    return true;
}

static void id3v1(FILE *f, tags_t *out)
{
    uint8_t t[128];
    if (fseek(f, -128, SEEK_END) || fread(t, 1, 128, f) != 128 || memcmp(t, "TAG", 3)) return;
    struct { char *dst; size_t cap; int at; } fields[] = {
        {out->title, sizeof(out->title), 3}, {out->artist, sizeof(out->artist), 33},
        {out->album, sizeof(out->album), 63},
    };
    for (int i = 0; i < 3; i++) {
        if (fields[i].dst[0]) continue;
        text_from_legacy(t + fields[i].at, 30, fields[i].dst, fields[i].cap);
        text_trim(fields[i].dst);
    }
}

bool tags_read(FILE *f, tags_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!id3v2(f, out)) return false;
    clearerr(f);
    id3v1(f, out);
    clearerr(f);
    return true;
}
