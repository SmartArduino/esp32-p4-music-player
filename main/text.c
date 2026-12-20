#include "text.h"

#include <string.h>

// 126 lead bytes (0x81..0xFE) by 190 trail bytes (0x40..0xFE without 0x7F).
extern const uint16_t gbk_table[126 * 190];

static int utf8_length(const uint8_t *s, size_t n)
{
    if (s[0] < 0x80) return 1;
    int len = s[0] >= 0xF0 ? 4 : s[0] >= 0xE0 ? 3 : s[0] >= 0xC2 ? 2 : 0;
    if (!len || s[0] > 0xF4 || (size_t)len > n) return 0;
    for (int i = 1; i < len; i++) {
        if ((s[i] & 0xC0) != 0x80) return 0;
    }
    // Reject overlong forms, surrogates and values above U+10FFFF.
    if ((s[0] == 0xE0 && s[1] < 0xA0) || (s[0] == 0xED && s[1] > 0x9F) ||
        (s[0] == 0xF0 && s[1] < 0x90) || (s[0] == 0xF4 && s[1] > 0x8F)) return 0;
    return len;
}

bool text_is_utf8(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        int len = utf8_length(s + i, n - i);
        if (!len) return false;
        i += len;
    }
    return true;
}

// Appends one code point. Returns false when it does not fit.
static bool put(uint32_t cp, char *out, size_t cap, size_t *used)
{
    if (cp < 0x20 && cp != '\n') cp = ' ';
    int len = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (*used + len >= cap) return false;
    char *p = out + *used;
    if (len == 1) {
        p[0] = (char)cp;
    } else if (len == 2) {
        p[0] = (char)(0xC0 | cp >> 6);
        p[1] = (char)(0x80 | (cp & 0x3F));
    } else if (len == 3) {
        p[0] = (char)(0xE0 | cp >> 12);
        p[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        p[2] = (char)(0x80 | (cp & 0x3F));
    } else {
        p[0] = (char)(0xF0 | cp >> 18);
        p[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        p[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        p[3] = (char)(0x80 | (cp & 0x3F));
    }
    *used += len;
    return true;
}

size_t text_from_utf8(const uint8_t *s, size_t n, char *out, size_t cap)
{
    size_t used = 0;
    if (!cap) return 0;
    for (size_t i = 0; i < n && s[i];) {
        int len = utf8_length(s + i, n - i);
        if (!len) {            // skip a stray byte
            i++;
            continue;
        }
        if (used + len >= cap) break;
        if (len == 1 && s[i] < 0x20 && s[i] != '\n') out[used++] = ' ';
        else { memcpy(out + used, s + i, len); used += len; }
        i += len;
    }
    out[used] = 0;
    return used;
}

size_t text_from_gbk(const uint8_t *s, size_t n, char *out, size_t cap)
{
    size_t used = 0;
    if (!cap) return 0;
    for (size_t i = 0; i < n && s[i];) {
        uint32_t cp = s[i];
        if (cp < 0x80) {
            i++;
        } else {
            uint8_t lo = i + 1 < n ? s[i + 1] : 0;
            cp = 0;
            if (s[i] >= 0x81 && s[i] <= 0xFE && lo >= 0x40 && lo <= 0xFE && lo != 0x7F) {
                cp = gbk_table[(s[i] - 0x81) * 190 + lo - 0x40 - (lo > 0x7F)];
            }
            i += cp ? 2 : 1;
            if (!cp) cp = '?';
        }
        if (!put(cp, out, cap, &used)) break;
    }
    out[used] = 0;
    return used;
}

size_t text_from_utf16(const uint8_t *s, size_t n, bool big_endian, char *out, size_t cap)
{
    size_t used = 0;
    if (!cap) return 0;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t cp = big_endian ? s[i] << 8 | s[i + 1] : s[i + 1] << 8 | s[i];
        if (!cp) break;
        if (cp >= 0xD800 && cp < 0xDC00 && i + 3 < n) {
            uint32_t low = big_endian ? s[i + 2] << 8 | s[i + 3] : s[i + 3] << 8 | s[i + 2];
            if (low >= 0xDC00 && low < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        if (cp >= 0xD800 && cp < 0xE000) cp = '?';
        if (cp == 0xFEFF) continue;
        if (!put(cp, out, cap, &used)) break;
    }
    out[used] = 0;
    return used;
}

size_t text_from_legacy(const uint8_t *s, size_t n, char *out, size_t cap)
{
    return text_is_utf8(s, strnlen((const char *)s, n)) ? text_from_utf8(s, n, out, cap)
                                                         : text_from_gbk(s, n, out, cap);
}

void text_trim(char *s)
{
    size_t n = strlen(s), start = 0;
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    while (start < n && (s[start] == ' ' || s[start] == '\t')) start++;
    memmove(s, s + start, n - start);
    s[n - start] = 0;
}
