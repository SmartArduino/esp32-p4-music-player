// The parts of internet radio that need no network: the station list, play
// lists, the titles a station mixes into its audio, and MP3 decoding from a
// stream of bytes instead of a file.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { STATION_NAME = 64, STATION_URL = 256, STATION_MAX = 64 };

typedef struct {
    char name[STATION_NAME];
    char url[STATION_URL];
} station_t;

// Reads a station file: one station per line, "name,url" or "name|url" or
// just a URL. Lines starting with # and lines without an http(s) address are
// skipped. Text may be UTF-8 or GBK. Returns how many were stored.
int stations_parse(const uint8_t *text, size_t length, station_t *out, int max);

// Finds the first http(s) address in an M3U or PLS play list.
bool playlist_first_url(const char *text, size_t length, char *url, size_t url_len);

// Stations that announce "icy-metaint: N" put a block of text after every N
// bytes of audio. This takes it back out.
typedef struct {
    int interval;           // 0 when the station sends plain audio
    int audio_left;         // audio bytes before the next block
    int meta_left;          // bytes of the current block still to come, -1 before its length byte
    int meta_length;
    char meta[512];
    char title[256];        // the last StreamTitle, UTF-8, may be empty
} icy_t;

void icy_init(icy_t *icy, int interval);

// Takes bytes as they arrive and writes the audio among them to out, which
// must hold length bytes. Returns the audio byte count. *new_title is set
// when icy->title changed.
size_t icy_feed(icy_t *icy, const uint8_t *in, size_t length, uint8_t *out, bool *new_title);

// Splits "Artist - Title". Without a separator everything is the title.
void icy_split(const char *stream_title, char *artist, size_t artist_len, char *title, size_t title_len);

typedef struct mp3stream mp3stream_t;

mp3stream_t *mp3stream_new(void);
void mp3stream_free(mp3stream_t *s);
void mp3stream_reset(mp3stream_t *s);

// Room for more compressed bytes.
size_t mp3stream_space(const mp3stream_t *s);
// Appends compressed bytes, at most mp3stream_space() of them.
void mp3stream_push(mp3stream_t *s, const uint8_t *data, size_t length);

// Decodes the next frame to stereo. pcm must hold 1152 frames. Returns the
// frame count, or 0 when more bytes are needed first.
int mp3stream_decode(mp3stream_t *s, int16_t *pcm, int *rate, int *kbps);
