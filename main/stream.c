#include "stream.h"
#include "text.h"

#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"            // the implementation is compiled in decoder.c

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool is_http(const char *s)
{
    return !strncasecmp(s, "http://", 7) || !strncasecmp(s, "https://", 8);
}

static const char *find_http(const char *s)
{
    for (; *s; s++) {
        if ((*s == 'h' || *s == 'H') && is_http(s)) return s;
    }
    return NULL;
}

// Copies an address up to the first character that cannot be part of one.
static bool copy_url(const char *from, char *url, size_t url_len)
{
    size_t n = 0;
    while (from[n] && (unsigned char)from[n] > ' ' && from[n] != '"' && from[n] != '<' && from[n] != '>') n++;
    if (n < 12 || n >= url_len) return false;
    memcpy(url, from, n);
    url[n] = 0;
    return true;
}

int stations_parse(const uint8_t *text, size_t length, station_t *out, int max)
{
    int count = 0;
    size_t at = 0;
    if (length >= 3 && text[0] == 0xEF && text[1] == 0xBB && text[2] == 0xBF) at = 3;
    while (at < length && count < max) {
        size_t end = at;
        while (end < length && text[end] != '\n' && text[end] != '\r') end++;
        char line[STATION_NAME + STATION_URL + 16];
        text_from_legacy(text + at, end - at, line, sizeof(line));
        at = end + 1;
        text_trim(line);
        const char *address = find_http(line);
        station_t *s = &out[count];
        if (line[0] == '#' || !address || !copy_url(address, s->url, sizeof(s->url))) continue;

        // What comes before the address is the name, minus the separator.
        size_t n = (size_t)(address - line);
        while (n && strchr(",|;\t ", line[n - 1])) n--;
        if (n >= sizeof(s->name)) {
            n = text_from_utf8((const uint8_t *)line, n, s->name, sizeof(s->name));
        } else {
            memcpy(s->name, line, n);
        }
        s->name[n] = 0;
        text_trim(s->name);
        if (!s->name[0]) {
            // No name given: use the host.
            const char *host = strstr(s->url, "://") + 3;
            size_t h = strcspn(host, "/:?");
            snprintf(s->name, sizeof(s->name), "%.*s", (int)(h < 60 ? h : 60), host);
        }
        count++;
    }
    return count;
}

bool playlist_first_url(const char *text, size_t length, char *url, size_t url_len)
{
    size_t at = 0;
    while (at < length) {
        size_t end = at;
        while (end < length && text[end] != '\n' && text[end] != '\r') end++;
        char line[STATION_URL + 16];
        size_t n = end - at < sizeof(line) - 1 ? end - at : sizeof(line) - 1;
        memcpy(line, text + at, n);
        line[n] = 0;
        at = end + 1;
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#') continue;
        // PLS writes File1=http://..., M3U just the address.
        if (!strncasecmp(p, "File", 4)) {
            const char *eq = strchr(p, '=');
            if (eq) p = eq + 1;
        }
        if (is_http(p) && copy_url(p, url, url_len)) return true;
    }
    return false;
}

void icy_init(icy_t *icy, int interval)
{
    memset(icy, 0, sizeof(*icy));
    icy->interval = interval > 0 ? interval : 0;
    icy->audio_left = icy->interval;
    icy->meta_left = -1;
}

// Pulls StreamTitle='...'; out of a finished block.
static bool take_title(icy_t *icy)
{
    char title[sizeof(icy->title)] = "";
    icy->meta[icy->meta_length] = 0;
    const char *p = strstr(icy->meta, "StreamTitle='");
    if (!p) return false;
    p += 13;
    // Titles may contain quotes, so the end is the last "';" of the block.
    const char *end = strstr(p, "';StreamUrl");
    for (const char *q = p; !end && (q = strstr(q, "';")) != NULL; q++) {
        if (!strstr(q + 1, "';")) end = q;
    }
    if (!end) end = strrchr(p, '\'');
    if (!end || end < p) return false;
    text_from_legacy((const uint8_t *)p, (size_t)(end - p), title, sizeof(title));
    text_trim(title);
    if (!strcmp(title, icy->title)) return false;
    memcpy(icy->title, title, sizeof(title));
    return true;
}

size_t icy_feed(icy_t *icy, const uint8_t *in, size_t length, uint8_t *out, bool *new_title)
{
    size_t written = 0;
    *new_title = false;
    if (!icy->interval) {
        memcpy(out, in, length);
        return length;
    }
    while (length) {
        if (icy->audio_left) {
            size_t n = length < (size_t)icy->audio_left ? length : (size_t)icy->audio_left;
            memcpy(out + written, in, n);
            written += n;
            in += n;
            length -= n;
            icy->audio_left -= (int)n;
        } else if (icy->meta_left < 0) {
            icy->meta_left = *in++ * 16;
            icy->meta_length = 0;
            length--;
            if (!icy->meta_left) {
                icy->meta_left = -1;
                icy->audio_left = icy->interval;
            }
        } else {
            size_t n = length < (size_t)icy->meta_left ? length : (size_t)icy->meta_left;
            size_t room = sizeof(icy->meta) - 1 - (size_t)icy->meta_length;
            size_t keep = n < room ? n : room;
            memcpy(icy->meta + icy->meta_length, in, keep);
            icy->meta_length += (int)keep;
            in += n;
            length -= n;
            icy->meta_left -= (int)n;
            if (!icy->meta_left) {
                if (take_title(icy)) *new_title = true;
                icy->meta_left = -1;
                icy->audio_left = icy->interval;
            }
        }
    }
    return written;
}

void icy_split(const char *stream_title, char *artist, size_t artist_len, char *title, size_t title_len)
{
    const char *dash = strstr(stream_title, " - ");
    artist[0] = 0;
    if (dash && dash > stream_title && dash[3]) {
        text_from_utf8((const uint8_t *)stream_title, (size_t)(dash - stream_title), artist, artist_len);
        stream_title = dash + 3;
    }
    text_from_utf8((const uint8_t *)stream_title, strlen(stream_title), title, title_len);
}

// Enough for a dozen of the largest frames. minimp3 wants to see the start
// of the following frame before it trusts one.
enum { STREAM_BUFFER = 16 * 1024, STREAM_NEED = 4 * 1024 };

struct mp3stream {
    mp3dec_t dec;
    size_t length;
    uint8_t data[STREAM_BUFFER];
    int16_t frame[MINIMP3_MAX_SAMPLES_PER_FRAME];
};

mp3stream_t *mp3stream_new(void)
{
    mp3stream_t *s = malloc(sizeof(*s));
    if (s) mp3stream_reset(s);
    return s;
}

void mp3stream_free(mp3stream_t *s)
{
    free(s);
}

void mp3stream_reset(mp3stream_t *s)
{
    mp3dec_init(&s->dec);
    s->length = 0;
}

size_t mp3stream_space(const mp3stream_t *s)
{
    return STREAM_BUFFER - s->length;
}

void mp3stream_push(mp3stream_t *s, const uint8_t *data, size_t length)
{
    if (length > mp3stream_space(s)) length = mp3stream_space(s);
    memcpy(s->data + s->length, data, length);
    s->length += length;
}

int mp3stream_decode(mp3stream_t *s, int16_t *pcm, int *rate, int *kbps)
{
    while (s->length >= STREAM_NEED) {
        mp3dec_frame_info_t info;
        int samples = mp3dec_decode_frame(&s->dec, s->data, (int)s->length, s->frame, &info);
        size_t used = (size_t)info.frame_bytes;
        if (!used) {
            // Nothing that looks like MP3 in the whole buffer: drop it, but
            // keep the tail in case a frame header straddles the end.
            used = s->length - 4;
        }
        memmove(s->data, s->data + used, s->length - used);
        s->length -= used;
        if (samples <= 0) continue;
        if (info.channels == 1) {
            for (int i = 0; i < samples; i++) pcm[2 * i] = pcm[2 * i + 1] = s->frame[i];
        } else {
            memcpy(pcm, s->frame, (size_t)samples * 2 * sizeof(int16_t));
        }
        *rate = info.hz;
        *kbps = info.bitrate_kbps;
        return samples;
    }
    return 0;
}
