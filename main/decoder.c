#include "decoder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"

enum { MP3_BUFFER = 16 * 1024, FILE_BUFFER = 16 * 1024 };

struct decoder {
    FILE *f;
    audio_info_t info;
    long data_start, data_size;       // audio bytes in the file
    bool mp3;
    // WAV
    int bytes_per_sample, block;
    bool is_float;
    long frames_left;
    // MP3
    mp3dec_t dec;
    uint8_t *in;
    int in_len;
    bool eof;
    int16_t *out;                     // one decoded frame, interleaved
    int out_pos, out_len;             // in frames
    uint32_t total_frames;            // from the Xing header, 0 if absent
    uint8_t toc[100];
    bool has_toc;
};

void pcm_to_mono(int16_t *pcm, int frames)
{
    for (int i = 0; i < frames; i++) {
        int32_t mix = ((int32_t)pcm[i * 2] + pcm[i * 2 + 1]) / 2;
        pcm[i * 2] = pcm[i * 2 + 1] = (int16_t)mix;
    }
}

bool decoder_supports(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && (!strcasecmp(ext, ".mp3") || !strcasecmp(ext, ".wav"));
}

static uint32_t le32(const uint8_t *b)
{
    return (uint32_t)b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24;
}

static const char *wav_open(decoder_t *d)
{
    uint8_t h[40];
    if (fread(h, 1, 12, d->f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) return "不是 WAV 文件";
    bool have_format = false;
    for (;;) {
        if (fread(h, 1, 8, d->f) != 8) return "WAV 文件不完整";
        uint32_t size = le32(h + 4);
        if (!memcmp(h, "fmt ", 4)) {
            uint8_t fmt[40] = {0};
            size_t n = size < sizeof(fmt) ? size : sizeof(fmt);
            if (size < 16 || fread(fmt, 1, n, d->f) != n) return "WAV 文件不完整";
            int tag = fmt[0] | fmt[1] << 8;
            if (tag == 0xFFFE && size >= 26) tag = fmt[24] | fmt[25] << 8;   // WAVE_FORMAT_EXTENSIBLE
            int bits = fmt[14] | fmt[15] << 8;
            d->info.channels = fmt[2] | fmt[3] << 8;
            d->info.rate = (int)le32(fmt + 4);
            d->block = fmt[12] | fmt[13] << 8;
            d->is_float = tag == 3;
            d->bytes_per_sample = bits / 8;
            if (tag != 1 && tag != 3) return "不支持压缩的 WAV";
            if (bits % 8 || bits < 8 || bits > 32 || (d->is_float && bits != 32)) return "不支持的采样位数";
            if (d->info.channels < 1 || d->info.channels > 8 ||
                d->block != d->bytes_per_sample * d->info.channels) return "不支持的声道布局";
            if (d->info.rate < 8000 || d->info.rate > 96000) return "不支持的采样率";
            have_format = true;
            if (fseek(d->f, (long)(size - n + (size & 1)), SEEK_CUR)) return "WAV 文件不完整";
        } else if (!memcmp(h, "data", 4)) {
            if (!have_format) return "WAV 缺少格式信息";
            d->data_start = ftell(d->f);
            if (fseek(d->f, 0, SEEK_END)) return "WAV 文件不完整";
            long rest = ftell(d->f) - d->data_start;
            // Streamed files leave the size as 0 or 0xFFFFFFFF.
            d->data_size = (size && size <= (uint32_t)rest) ? (long)size : rest;
            d->frames_left = d->data_size / d->block;
            d->info.duration_ms = (uint32_t)((int64_t)d->frames_left * 1000 / d->info.rate);
            d->info.format = "WAV";
            return fseek(d->f, d->data_start, SEEK_SET) ? "WAV 文件不完整" : NULL;
        } else if (fseek(d->f, (long)(size + (size & 1)), SEEK_CUR)) {
            return "WAV 文件不完整";
        }
    }
}

static int16_t wav_sample(const uint8_t *p, int bytes, bool is_float)
{
    if (is_float) {
        float v;
        memcpy(&v, p, 4);
        if (!(v > -1.0f)) return -32768;        // also catches NaN
        return v >= 1.0f ? 32767 : (int16_t)(v * 32767.0f);
    }
    if (bytes == 1) return (int16_t)((p[0] - 128) * 256);
    return (int16_t)(p[bytes - 2] | p[bytes - 1] << 8);   // the top 16 bits, little endian
}

static int wav_read(decoder_t *d, int16_t *pcm, int max_frames)
{
    uint8_t raw[512];
    int done = 0;
    while (done < max_frames && d->frames_left > 0) {
        int want = (int)sizeof(raw) / d->block;
        if (want > max_frames - done) want = max_frames - done;
        if (want > d->frames_left) want = (int)d->frames_left;
        int got = (int)fread(raw, (size_t)d->block, (size_t)want, d->f);
        if (got <= 0) return ferror(d->f) ? -1 : done;
        for (int i = 0; i < got; i++) {
            const uint8_t *p = raw + i * d->block;
            int16_t left = wav_sample(p, d->bytes_per_sample, d->is_float);
            pcm[done * 2] = left;
            pcm[done * 2 + 1] = d->info.channels > 1
                ? wav_sample(p + d->bytes_per_sample, d->bytes_per_sample, d->is_float) : left;
            done++;
        }
        d->frames_left -= got;
    }
    return done;
}

// Tops the input buffer up from the file. Returns false on a read error.
static bool mp3_fill(decoder_t *d)
{
    if (d->eof || d->in_len >= MP3_BUFFER) return true;
    long left = d->data_start + d->data_size - ftell(d->f);
    size_t want = (size_t)(MP3_BUFFER - d->in_len);
    if (left < (long)want) want = left > 0 ? (size_t)left : 0;
    size_t got = want ? fread(d->in + d->in_len, 1, want, d->f) : 0;
    d->in_len += (int)got;
    if (got < want || !want) {
        if (ferror(d->f)) return false;
        d->eof = true;
    }
    return true;
}

// Decodes the next frame into d->out. Returns 1, 0 at the end, -1 on error.
static int mp3_frame(decoder_t *d, mp3dec_frame_info_t *fi)
{
    for (;;) {
        if (!mp3_fill(d)) return -1;
        int samples = mp3dec_decode_frame(&d->dec, d->in, d->in_len, d->out, fi);
        int used = fi->frame_bytes;
        if (!samples && !used) {                 // not enough data for a frame
            if (d->eof) return 0;
            d->in_len = 0;                       // 16 KB without a sync word, drop it
            continue;
        }
        memmove(d->in, d->in + used, (size_t)(d->in_len - used));
        d->in_len -= used;
        if (!samples) continue;                  // skipped junk or a frame needing earlier data
        if (d->info.rate && fi->hz != d->info.rate) continue;
        d->out_len = samples;
        d->out_pos = 0;
        if (fi->channels == 1) {
            for (int i = samples - 1; i >= 0; i--) d->out[i * 2] = d->out[i * 2 + 1] = d->out[i];
        }
        return 1;
    }
}

// Reads the Xing or Info header that VBR encoders put in the first frame.
static void mp3_xing(decoder_t *d, const uint8_t *frame, int size)
{
    bool mpeg1 = (frame[1] & 0x08) != 0, mono = (frame[3] & 0xC0) == 0xC0;
    int at = 4 + (mpeg1 ? (mono ? 17 : 32) : (mono ? 9 : 17));
    if (at + 120 > size || (memcmp(frame + at, "Xing", 4) && memcmp(frame + at, "Info", 4))) return;
    uint32_t flags = (uint32_t)frame[at + 7];
    const uint8_t *p = frame + at + 8;
    if (flags & 1) {
        d->total_frames = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
        p += 4;
    }
    if (flags & 2) p += 4;
    if (flags & 4) {
        memcpy(d->toc, p, 100);
        d->has_toc = true;
    }
}

static const char *mp3_open(decoder_t *d, long audio_offset)
{
    d->in = malloc(MP3_BUFFER);
    d->out = malloc(sizeof(int16_t) * MINIMP3_MAX_SAMPLES_PER_FRAME);
    if (!d->in || !d->out) return "内存不足";
    if (fseek(d->f, 0, SEEK_END)) return "无法读取文件";
    long size = ftell(d->f);
    if (audio_offset < 0 || audio_offset >= size) audio_offset = 0;
    d->data_start = audio_offset;
    d->data_size = size - audio_offset;
    if (fseek(d->f, audio_offset, SEEK_SET)) return "无法读取文件";
    mp3dec_init(&d->dec);

    // Find the first frame, giving up after 256 KB of anything else.
    mp3dec_frame_info_t fi = {0};
    long scanned = 0;
    for (;;) {
        if (!mp3_fill(d)) return "无法读取文件";
        int samples = mp3dec_decode_frame(&d->dec, d->in, d->in_len, d->out, &fi);
        if (samples || (fi.frame_bytes && fi.hz)) break;
        if (d->eof && !fi.frame_bytes) return "没有找到 MP3 音频";
        int used = fi.frame_bytes ? fi.frame_bytes : d->in_len;
        scanned += used;
        if (scanned > 256 * 1024) return "没有找到 MP3 音频";
        memmove(d->in, d->in + used, (size_t)(d->in_len - used));
        d->in_len -= used;
    }
    d->info.rate = fi.hz;
    d->info.channels = fi.channels;
    d->info.kbps = fi.bitrate_kbps;
    d->info.format = "MP3";
    d->data_start += scanned + fi.frame_offset;
    d->data_size -= scanned + fi.frame_offset;
    const uint8_t *frame = d->in + fi.frame_offset;
    mp3_xing(d, frame, fi.frame_bytes - fi.frame_offset);
    int per_frame = fi.hz >= 32000 ? 1152 : 576;   // Layer III, MPEG-1 against MPEG-2 and 2.5
    if (d->total_frames) {
        d->info.duration_ms = (uint32_t)((uint64_t)d->total_frames * per_frame * 1000 / fi.hz);
        d->info.kbps = d->info.duration_ms ? (int)((int64_t)d->data_size * 8 / d->info.duration_ms) : fi.bitrate_kbps;
    } else if (fi.bitrate_kbps) {
        d->info.duration_ms = (uint32_t)((int64_t)d->data_size * 8 / fi.bitrate_kbps);
    }
    // Start again from the first frame so nothing is lost or played twice.
    if (fseek(d->f, d->data_start, SEEK_SET)) return "无法读取文件";
    d->in_len = 0;
    d->eof = false;
    mp3dec_init(&d->dec);
    return NULL;
}

static int mp3_read(decoder_t *d, int16_t *pcm, int max_frames)
{
    int done = 0;
    while (done < max_frames) {
        if (d->out_pos >= d->out_len) {
            mp3dec_frame_info_t fi;
            int r = mp3_frame(d, &fi);
            if (r < 0) return -1;
            if (!r) break;
        }
        int n = d->out_len - d->out_pos;
        if (n > max_frames - done) n = max_frames - done;
        memcpy(pcm + done * 2, d->out + d->out_pos * 2, sizeof(int16_t) * 2 * (size_t)n);
        d->out_pos += n;
        done += n;
    }
    return done;
}

decoder_t *decoder_open(const char *path, long audio_offset, audio_info_t *info, char *err, size_t err_len)
{
    const char *why = "内存不足";
    const char *ext = strrchr(path, '.');
    decoder_t *d = calloc(1, sizeof(*d));
    if (d) {
        d->mp3 = ext && !strcasecmp(ext, ".mp3");
        d->f = fopen(path, "rb");
        why = "无法打开文件";
    }
    if (d && d->f) {
        setvbuf(d->f, NULL, _IOFBF, FILE_BUFFER);
        why = d->mp3 ? mp3_open(d, audio_offset) : wav_open(d);
        if (!why) {
            *info = d->info;
            return d;
        }
    }
    snprintf(err, err_len, "%s", why);
    decoder_close(d);
    return NULL;
}

int decoder_read(decoder_t *d, int16_t *pcm, int max_frames)
{
    return d->mp3 ? mp3_read(d, pcm, max_frames) : wav_read(d, pcm, max_frames);
}

int32_t decoder_seek(decoder_t *d, uint32_t ms)
{
    uint32_t total = d->info.duration_ms;
    if (!total) return -1;
    if (ms > total) ms = total;
    if (!d->mp3) {
        long frame = (long)((int64_t)ms * d->info.rate / 1000);
        long frames = d->data_size / d->block;
        if (frame > frames) frame = frames;
        if (fseek(d->f, d->data_start + frame * d->block, SEEK_SET)) return -1;
        d->frames_left = frames - frame;
        return (int32_t)((int64_t)frame * 1000 / d->info.rate);
    }
    long offset;
    if (d->has_toc) {
        // The table maps each percent of the duration to 1/256 of the bytes.
        double percent = ms * 100.0 / total;
        int i = percent >= 99.0 ? 99 : (int)percent;
        double a = d->toc[i], b = i < 99 ? d->toc[i + 1] : 256.0;
        offset = (long)((a + (b - a) * (percent - i)) / 256.0 * (double)d->data_size);
    } else {
        offset = (long)((int64_t)d->data_size * ms / total);
    }
    if (offset >= d->data_size) offset = d->data_size;
    if (fseek(d->f, d->data_start + offset, SEEK_SET)) return -1;
    d->in_len = d->out_len = d->out_pos = 0;
    d->eof = false;
    mp3dec_init(&d->dec);
    return (int32_t)ms;
}

void decoder_close(decoder_t *d)
{
    if (!d) return;
    if (d->f) fclose(d->f);
    free(d->in);
    free(d->out);
    free(d);
}
