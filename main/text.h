// Text decoding for tags, lyrics and file names. Everything ends up as UTF-8.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// All converters write at most cap bytes including the terminating NUL, cut
// on a character boundary, and return the number of bytes written before NUL.
bool text_is_utf8(const uint8_t *s, size_t n);
size_t text_from_utf8(const uint8_t *s, size_t n, char *out, size_t cap);
size_t text_from_gbk(const uint8_t *s, size_t n, char *out, size_t cap);
size_t text_from_utf16(const uint8_t *s, size_t n, bool big_endian, char *out, size_t cap);

// For bytes of unknown encoding: UTF-8 when valid, otherwise GBK.
size_t text_from_legacy(const uint8_t *s, size_t n, char *out, size_t cap);

// Remove leading and trailing white space in place.
void text_trim(char *s);
