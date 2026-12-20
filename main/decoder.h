// Audio file decoding to 16-bit interleaved stereo. WAV (PCM, float) and MP3.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct decoder decoder_t;

typedef struct {
    int rate;               // output frames per second
    int channels;           // channels in the file, output is always stereo
    uint32_t duration_ms;   // 0 when unknown
    int kbps;               // 0 for uncompressed audio
    const char *format;     // "WAV" or "MP3"
} audio_info_t;

// True when the file name has an extension this decoder plays.
bool decoder_supports(const char *name);

// Opens a file. audio_offset is the first byte after an ID3v2 tag, or 0.
// On failure returns NULL and writes a short reason to err.
decoder_t *decoder_open(const char *path, long audio_offset, audio_info_t *info, char *err, size_t err_len);

// Decodes up to max_frames stereo frames. Returns 0 at the end of the file
// and a negative value on a read error (for example a removed card).
int decoder_read(decoder_t *d, int16_t *pcm, int max_frames);

// Jumps to a position. Returns the position reached in ms, or -1 on failure.
int32_t decoder_seek(decoder_t *d, uint32_t ms);

void decoder_close(decoder_t *d);

// Averages left and right into both channels for the single speaker.
void pcm_to_mono(int16_t *pcm, int frames);
