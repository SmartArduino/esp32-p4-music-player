// Host tests for the modules that do not touch hardware.
#include "decoder.h"
#include "library.h"
#include "lrc.h"
#include "stream.h"
#include "tags.h"
#include "text.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks;
#define CHECK(cond) do { checks++; if (!(cond)) { \
    fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

static char tmp[200];

static const char *in_tmp(const char *name)
{
    static char path[4][300];
    static int turn;
    char *p = path[turn++ & 3];
    snprintf(p, 300, "%s/%s", tmp, name);
    return p;
}

static void write_file(const char *path, const void *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(data, 1, size, f) == size);
    fclose(f);
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    CHECK(f);
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    rewind(f);
    uint8_t *buf = malloc(*size + 1);
    CHECK(buf && fread(buf, 1, *size, f) == *size);
    fclose(f);
    return buf;
}

// Signal power at one frequency, relative to the total power.
static double share(const int16_t *pcm, int frames, int channel, double hz, int rate)
{
    double re = 0, im = 0, total = 1;
    for (int i = 0; i < frames; i++) {
        double v = pcm[i * 2 + channel];
        re += v * cos(2 * M_PI * hz * i / rate);
        im += v * sin(2 * M_PI * hz * i / rate);
        total += v * v;
    }
    return 2 * (re * re + im * im) / frames / total;
}

static void test_text(void)
{
    char out[32];
    CHECK(text_is_utf8((const uint8_t *)"abc \xE4\xB8\xAD", 7));
    CHECK(!text_is_utf8((const uint8_t *)"\xD6\xD0\xCE\xC4", 4));
    CHECK(!text_is_utf8((const uint8_t *)"\xC0\x80", 2));              // overlong
    CHECK(!text_is_utf8((const uint8_t *)"\xED\xA0\x80", 3));          // surrogate
    CHECK(text_from_gbk((const uint8_t *)"\xD6\xD0\xCE\xC4 ok", 7, out, sizeof(out)) == 9);
    CHECK(!strcmp(out, "中文 ok"));
    CHECK(text_from_gbk((const uint8_t *)"\x80\xFFz", 3, out, sizeof(out)) == 3 && !strcmp(out, "??z"));
    CHECK(text_from_legacy((const uint8_t *)"\xE4\xB8\xAD", 3, out, sizeof(out)) == 3);
    CHECK(text_from_legacy((const uint8_t *)"\xD6\xD0", 2, out, sizeof(out)) == 3 && !strcmp(out, "中"));
    // Truncation never splits a character.
    CHECK(text_from_utf8((const uint8_t *)"\xE4\xB8\xAD\xE6\x96\x87", 6, out, 6) == 3 && !strcmp(out, "中"));
    CHECK(text_from_utf8((const uint8_t *)"a\tb\x01", 4, out, sizeof(out)) == 4 && !strcmp(out, "a b "));
    const uint8_t le[] = {0x2D, 0x4E, 0x3D, 0xD8, 0x00, 0xDE, 'A', 0};  // 中 U+1F600 A
    CHECK(text_from_utf16(le, sizeof(le), false, out, sizeof(out)) == 8);
    CHECK(!strcmp(out, "中\xF0\x9F\x98\x80" "A"));
    const uint8_t be[] = {0x4E, 0x2D, 0, 0, 0, 'x'};
    CHECK(text_from_utf16(be, sizeof(be), true, out, sizeof(out)) == 3);
    strcpy(out, "  \t hi there \r\n");
    text_trim(out);
    CHECK(!strcmp(out, "hi there"));
    CHECK(text_from_utf8((const uint8_t *)"abc", 3, out, 0) == 0);
}

static void test_lrc(void)
{
    lrc_t lrc;
    const char *src = "\xEF\xBB\xBF[ti:歌名]\r\n[ar:歌手]\r\n[offset:+500]\r\n"
                      "[00:12.50]第一句\r\n[00:20.5][01:00.123]副歌 [live]\r\n"
                      "[00:15]  second  \r\nno tag here\r\n[00:17:25]colon\r\n[00:30.00]\r\n[bad\r\n";
    CHECK(lrc_parse((const uint8_t *)src, strlen(src), &lrc));
    CHECK(lrc.count == 6);
    CHECK(lrc.lines[0].ms == 12000 && !strcmp(lrc.lines[0].text, "第一句"));
    CHECK(lrc.lines[1].ms == 14500 && !strcmp(lrc.lines[1].text, "second"));
    CHECK(lrc.lines[2].ms == 16750 && !strcmp(lrc.lines[2].text, "colon"));
    CHECK(lrc.lines[3].ms == 20000 && !strcmp(lrc.lines[3].text, "副歌 [live]"));
    CHECK(lrc.lines[4].ms == 29500 && !lrc.lines[4].text[0]);
    CHECK(lrc.lines[5].ms == 59623 && lrc.lines[5].text == lrc.lines[3].text);
    CHECK(lrc_find(&lrc, 0) == -1 && lrc_find(&lrc, 11999) == -1);
    CHECK(lrc_find(&lrc, 12000) == 0 && lrc_find(&lrc, 14499) == 0);
    CHECK(lrc_find(&lrc, 20000) == 3 && lrc_find(&lrc, 9999999) == 5);
    lrc_free(&lrc);
    CHECK(!lrc.lines && !lrc.count);

    const char gbk[] = "[00:01.00]\xC4\xE3\xBA\xC3\n[00:02.00]world";       // 你好
    CHECK(lrc_parse((const uint8_t *)gbk, sizeof(gbk) - 1, &lrc));
    CHECK(lrc.count == 2 && !strcmp(lrc.lines[0].text, "你好") && !strcmp(lrc.lines[1].text, "world"));
    lrc_free(&lrc);

    const uint8_t utf16[] = {0xFF, 0xFE, '[', 0, '0', 0, '0', 0, ':', 0, '0', 0, '3', 0, ']', 0, 0x2D, 0x4E};
    CHECK(lrc_parse(utf16, sizeof(utf16), &lrc));
    CHECK(lrc.count == 1 && lrc.lines[0].ms == 3000 && !strcmp(lrc.lines[0].text, "中"));
    lrc_free(&lrc);

    CHECK(!lrc_parse((const uint8_t *)"just text\n[ar:x]\n", 17, &lrc));
    CHECK(!lrc_parse((const uint8_t *)"", 0, &lrc));
    // A negative offset must not wrap around zero.
    CHECK(lrc_parse((const uint8_t *)"[offset:5000]\n[00:01.00]a", 25, &lrc) && lrc.lines[0].ms == 0);
    lrc_free(&lrc);
}

static size_t put_frame(uint8_t *p, const char *id, const void *body, size_t n, int version)
{
    memcpy(p, id, 4);
    if (version == 4) { p[4] = (uint8_t)(n >> 21 & 0x7F); p[5] = (uint8_t)(n >> 14 & 0x7F); p[6] = (uint8_t)(n >> 7 & 0x7F); p[7] = (uint8_t)(n & 0x7F); }
    else { p[4] = (uint8_t)(n >> 24); p[5] = (uint8_t)(n >> 16); p[6] = (uint8_t)(n >> 8); p[7] = (uint8_t)n; }
    p[8] = p[9] = 0;
    memcpy(p + 10, body, n);
    return 10 + n;
}

static void test_tags(void)
{
    tags_t t;
    FILE *f = fopen("test/fixtures/stereo_cbr.mp3", "rb");
    CHECK(f && tags_read(f, &t));
    fclose(f);
    CHECK(!strcmp(t.title, "测试歌曲") && !strcmp(t.artist, "四博 Band") && !strcmp(t.album, "Test Album"));
    CHECK(t.audio_offset > 10 && !t.cover_size);

    f = fopen("test/fixtures/mono_vbr.mp3", "rb");                        // ID3v2.4
    CHECK(f && tags_read(f, &t) && !strcmp(t.title, "VBR mono") && !t.artist[0]);
    fclose(f);

    // A hand-built v2.3 tag: GBK title, UTF-16 artist, a PNG then a JPEG picture, then ID3v1.
    for (int version = 3; version <= 4; version++) {
        uint8_t tag[2048] = "ID3", jpeg[300] = {0xFF, 0xD8, 0xFF, 0xE0};
        uint8_t apic[400] = "\0image/jpeg\0\3desc\0";
        uint8_t png[40] = "\0image/png\0\3\0\x89PNG";
        size_t n = 10;
        tag[3] = (uint8_t)version;
        n += put_frame(tag + n, "TIT2", "\0\xD6\xD0\xCE\xC4\xB8\xE8", 7, version);          // 中文歌
        n += put_frame(tag + n, "TPE1", "\1\xFF\xFE\x4B\x6B\x4B\x6D", 7, version);          // 歋测 as UTF-16
        n += put_frame(tag + n, "APIC", png, sizeof(png), version);
        memcpy(apic + 18, jpeg, sizeof(jpeg));
        n += put_frame(tag + n, "APIC", apic, 18 + sizeof(jpeg), version);
        size_t body = n - 10 + 64;                                         // with padding
        tag[6] = (uint8_t)(body >> 21 & 0x7F); tag[7] = (uint8_t)(body >> 14 & 0x7F);
        tag[8] = (uint8_t)(body >> 7 & 0x7F); tag[9] = (uint8_t)(body & 0x7F);
        uint8_t v1[128] = "TAGold title";
        memcpy(v1 + 63, "\xD7\xA8\xBC\xAD", 4);                            // 专辑
        const char *path = in_tmp("tagged.mp3");
        f = fopen(path, "wb");
        CHECK(f && fwrite(tag, 1, 10 + body, f) == 10 + body && fwrite("audio", 1, 5, f) == 5 &&
              fwrite(v1, 1, 128, f) == 128);
        fclose(f);
        f = fopen(path, "rb");
        CHECK(f && tags_read(f, &t));
        CHECK(!strcmp(t.title, "中文歌") && !strcmp(t.artist, "歋测") && !strcmp(t.album, "专辑"));
        CHECK(t.audio_offset == (long)(10 + body) && t.cover_size == sizeof(jpeg));
        uint8_t head[4];
        CHECK(!fseek(f, t.cover_offset, SEEK_SET) && fread(head, 1, 4, f) == 4 && !memcmp(head, jpeg, 4));
        fclose(f);
    }

    // Truncated and hostile tags must not read out of bounds or loop.
    const uint8_t bad[] = {'I', 'D', '3', 3, 0, 0, 0x7F, 0x7F, 0x7F, 0x7F, 'T', 'I', 'T', '2', 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 1};
    write_file(in_tmp("bad.mp3"), bad, sizeof(bad));
    f = fopen(in_tmp("bad.mp3"), "rb");
    CHECK(f && tags_read(f, &t) && !t.title[0] && !t.cover_size);
    fclose(f);
    write_file(in_tmp("empty.mp3"), "", 0);
    f = fopen(in_tmp("empty.mp3"), "rb");
    CHECK(f && tags_read(f, &t) && !t.title[0]);
    fclose(f);
}

static void make_wav(const char *path, int rate, int channels, int bits, int tag, int frames, double left_hz, double right_hz)
{
    int block = bits / 8 * channels, size = frames * block;
    uint8_t *buf = calloc(1, (size_t)size + 60), *p = buf;
    CHECK(buf);
    memcpy(p, "RIFF", 4); memcpy(p + 8, "WAVELIST", 8); p[16] = 3; memcpy(p + 20, "odd", 3);   // odd chunk, padded
    p += 24;
    memcpy(p, "fmt ", 4); p[4] = 16; p[8] = (uint8_t)tag; p[10] = (uint8_t)channels;
    p[12] = (uint8_t)rate; p[13] = (uint8_t)(rate >> 8); p[14] = (uint8_t)(rate >> 16);
    p[20] = (uint8_t)block; p[22] = (uint8_t)bits;
    p += 24;
    memcpy(p, "data", 4); p[4] = (uint8_t)size; p[5] = (uint8_t)(size >> 8); p[6] = (uint8_t)(size >> 16); p[7] = (uint8_t)(size >> 24);
    p += 8;
    for (int i = 0; i < frames; i++) {
        for (int c = 0; c < channels; c++, p += bits / 8) {
            double v = 0.5 * sin(2 * M_PI * (c ? right_hz : left_hz) * i / rate);
            if (tag == 3) { float fv = (float)v; memcpy(p, &fv, 4); }
            else if (bits == 8) p[0] = (uint8_t)(128 + v * 127);
            else { int32_t s = (int32_t)(v * 2147483647.0); for (int b = 0; b < bits / 8; b++) p[b] = (uint8_t)(s >> (32 - bits + 8 * b)); }
        }
    }
    write_file(path, buf, (size_t)(p - buf));
    free(buf);
}

static int decode_all(decoder_t *d, int16_t *pcm, int cap)
{
    int total = 0, n;
    while ((n = decoder_read(d, pcm + total * 2, cap - total > 700 ? 700 : cap - total)) > 0) total += n;
    CHECK(n == 0);
    return total;
}

static void test_decoder(void)
{
    static int16_t pcm[200000 * 2];
    audio_info_t info;
    char err[64] = "";
    CHECK(decoder_supports("a.MP3") && decoder_supports("b.wav") && !decoder_supports("c.flac") && !decoder_supports("mp3"));

    struct { int rate, channels, bits, tag; } wavs[] = {
        {48000, 2, 24, 1}, {16000, 1, 8, 1}, {44100, 2, 32, 3}, {44100, 2, 16, 1}, {22050, 1, 32, 1},
    };
    for (size_t i = 0; i < sizeof(wavs) / sizeof(*wavs); i++) {
        const char *path = in_tmp("t.wav");
        make_wav(path, wavs[i].rate, wavs[i].channels, wavs[i].bits, wavs[i].tag, wavs[i].rate, 440, 1320);
        decoder_t *d = decoder_open(path, 0, &info, err, sizeof(err));
        CHECK(d && info.rate == wavs[i].rate && info.channels == wavs[i].channels);
        CHECK(info.duration_ms == 1000 && !strcmp(info.format, "WAV"));
        int n = decode_all(d, pcm, 200000);
        CHECK(n == wavs[i].rate);
        CHECK(share(pcm, n, 0, 440, info.rate) > 0.98);
        CHECK(share(pcm, n, 1, wavs[i].channels == 2 ? 1320 : 440, info.rate) > 0.98);
        CHECK(abs(pcm[info.rate / 440 / 4 * 2]) > 12000);                  // about half scale, not clipped
        CHECK(decoder_seek(d, 500) == 500 && decode_all(d, pcm, 200000) == wavs[i].rate / 2);
        CHECK(decoder_seek(d, 99999) == 1000 && decode_all(d, pcm, 200000) == 0);
        decoder_close(d);
    }

    // Left and right carry different tones, mixing must keep both.
    decoder_t *d = decoder_open("test/fixtures/stereo_cbr.mp3", 0, &info, err, sizeof(err));
    CHECK(d && info.rate == 44100 && info.channels == 2 && info.kbps == 128 && !strcmp(info.format, "MP3"));
    CHECK(info.duration_ms > 1950 && info.duration_ms < 2100);
    int n = decode_all(d, pcm, 200000);
    CHECK(n > 88200 - 1152 && n < 88200 + 3 * 1152);
    CHECK(share(pcm + 4000, n - 8000, 0, 440, 44100) > 0.95 && share(pcm + 4000, n - 8000, 1, 1320, 44100) > 0.95);
    CHECK(share(pcm + 4000, n - 8000, 0, 1320, 44100) < 0.01);
    pcm_to_mono(pcm, n);
    CHECK(share(pcm + 4000, n - 8000, 0, 440, 44100) > 0.4 && share(pcm + 4000, n - 8000, 1, 1320, 44100) > 0.4);
    CHECK(pcm[9000] == pcm[9001]);
    CHECK(decoder_seek(d, 1000) == 1000);
    int rest = decode_all(d, pcm, 200000);
    CHECK(rest > 44100 - 3000 && rest < 44100 + 4000);
    CHECK(share(pcm + 4000, rest - 8000, 0, 440, 44100) > 0.95);
    decoder_close(d);

    // The same audio opened through its tag offset.
    tags_t t;
    FILE *f = fopen("test/fixtures/stereo_cbr.mp3", "rb");
    CHECK(f && tags_read(f, &t));
    fclose(f);
    d = decoder_open("test/fixtures/stereo_cbr.mp3", t.audio_offset, &info, err, sizeof(err));
    CHECK(d && decode_all(d, pcm, 200000) == n);
    decoder_close(d);

    d = decoder_open("test/fixtures/mono_vbr.mp3", 0, &info, err, sizeof(err));
    CHECK(d && info.rate == 22050 && info.channels == 1);
    CHECK(info.duration_ms > 2950 && info.duration_ms < 3100);            // from the Xing header
    n = decode_all(d, pcm, 200000);
    CHECK(n > 66150 - 576 && n < 66150 + 4 * 576);
    CHECK(share(pcm + 2000, n - 4000, 0, 660, 22050) > 0.95 && pcm[5000] == pcm[5001]);
    CHECK(decoder_seek(d, 1500) == 1500);
    rest = decode_all(d, pcm, 200000);
    // These 36-byte frames lean on up to 511 bytes of earlier data, so the
    // decoder stays silent for a few tenths of a second after a jump.
    CHECK(rest > 33075 - 12000 && rest < 33075 + 4000);
    decoder_close(d);

    // Broken input reports a reason instead of crashing or spinning.
    size_t size;
    uint8_t *mp3 = read_file("test/fixtures/stereo_cbr.mp3", &size);
    write_file(in_tmp("cut.mp3"), mp3, size / 2 + 77);
    d = decoder_open(in_tmp("cut.mp3"), 0, &info, err, sizeof(err));
    CHECK(d);
    n = decode_all(d, pcm, 200000);
    CHECK(n > 30000 && n < 60000);
    decoder_close(d);
    for (size_t i = 0; i < size; i += 7) mp3[i] ^= 0x5A;
    write_file(in_tmp("noise.mp3"), mp3, size);
    d = decoder_open(in_tmp("noise.mp3"), 0, &info, err, sizeof(err));
    if (d) { while (decoder_read(d, pcm, 1000) > 0) {} decoder_close(d); }
    free(mp3);
    static uint8_t zeros[400000];
    write_file(in_tmp("zeros.mp3"), zeros, sizeof(zeros));
    CHECK(!decoder_open(in_tmp("zeros.mp3"), 0, &info, err, sizeof(err)) && err[0]);
    write_file(in_tmp("text.wav"), "RIFF____WAVEdata", 16);
    CHECK(!decoder_open(in_tmp("text.wav"), 0, &info, err, sizeof(err)) && err[0]);
    write_file(in_tmp("empty.wav"), "", 0);
    CHECK(!decoder_open(in_tmp("empty.wav"), 0, &info, err, sizeof(err)));
    CHECK(!decoder_open(in_tmp("missing.mp3"), 0, &info, err, sizeof(err)));
    make_wav(in_tmp("adpcm.wav"), 8000, 1, 16, 2, 100, 440, 440);
    CHECK(!decoder_open(in_tmp("adpcm.wav"), 0, &info, err, sizeof(err)));
}

static void test_library(void)
{
    library_t lib = {0};
    char path[300];
    const char *files[] = {"Music/10 ten.mp3", "Music/2 two.MP3", "Music/b/deep/x/y/too deep.mp3",
                           "Music/a/1.wav", "Music/._hidden.mp3", "Music/notes.txt", "Music/中文 歌.mp3",
                           "Music/b/deep/x/ok.wav"};
    const char *dirs[] = {"Music", "Music/a", "Music/b", "Music/b/deep", "Music/b/deep/x", "Music/b/deep/x/y"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(*dirs); i++) CHECK(!mkdir(in_tmp(dirs[i]), 0700));
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); i++) write_file(in_tmp(files[i]), "x", 1);
    CHECK(library_scan(&lib, in_tmp("Music")));
    CHECK(lib.count == 5 && !lib.truncated);
    CHECK(!strcmp(lib.tracks[0].name, "2 two") && !strcmp(lib.tracks[1].name, "10 ten"));
    CHECK(!strcmp(lib.tracks[2].name, "1") && !strcmp(lib.tracks[3].name, "ok"));
    CHECK(!strcmp(lib.tracks[4].name, "中文 歌") && strstr(lib.tracks[4].path, "/Music/中文 歌.mp3"));
    CHECK(library_scan(&lib, in_tmp("Music/a")) && lib.count == 1);        // rescan replaces the list
    CHECK(!library_scan(&lib, in_tmp("nowhere")) && !lib.count && !lib.tracks);
    CHECK(library_sibling("/sdcard/Music/a.b/song.mp3", ".lrc", path, sizeof(path)) && !strcmp(path, "/sdcard/Music/a.b/song.lrc"));
    CHECK(library_sibling("/sdcard/a.b/song", ".lrc", path, sizeof(path)) && !strcmp(path, "/sdcard/a.b/song.lrc"));
    CHECK(!library_sibling("/sdcard/song.mp3", ".lrc", path, 10));
    CHECK(library_in_folder("/sdcard/Music/song.mp3", "cover.jpg", path, sizeof(path)) && !strcmp(path, "/sdcard/Music/cover.jpg"));
    library_free(&lib);
}

static void test_stations(void)
{
    static const char file[] =
        "\xEF\xBB\xBF# my stations\r\n"
        "Groove Salad,https://ice1.somafm.com/groovesalad-128-mp3\r\n"
        "\xE5\x8F\xA4\xE5\x85\xB8\xE9\x9F\xB3\xE4\xB9\x90 | http://example.com:8000/classic.mp3  \n"
        "\n"
        "not a station\n"
        "http://radio.example.org/live\n"
        "#Hidden,http://example.com/x.mp3\n";
    station_t list[8];
    CHECK(stations_parse((const uint8_t *)file, sizeof(file) - 1, list, 8) == 3);
    CHECK(!strcmp(list[0].name, "Groove Salad") && !strcmp(list[0].url, "https://ice1.somafm.com/groovesalad-128-mp3"));
    CHECK(!strcmp(list[1].name, "\xE5\x8F\xA4\xE5\x85\xB8\xE9\x9F\xB3\xE4\xB9\x90"));
    CHECK(!strcmp(list[1].url, "http://example.com:8000/classic.mp3"));
    CHECK(!strcmp(list[2].name, "radio.example.org") && !strcmp(list[2].url, "http://radio.example.org/live"));
    CHECK(stations_parse((const uint8_t *)file, sizeof(file) - 1, list, 2) == 2);
    // A GBK file: "电台" in GBK is B5 E7 CC A8.
    static const char gbk[] = "\xB5\xE7\xCC\xA8,http://example.com/a.mp3";
    CHECK(stations_parse((const uint8_t *)gbk, sizeof(gbk) - 1, list, 8) == 1);
    CHECK(!strcmp(list[0].name, "\xE7\x94\xB5\xE5\x8F\xB0"));

    char url[64];
    static const char m3u[] = "#EXTM3U\r\n#EXTINF:-1,Some station\r\n  http://a.example/stream\r\nhttp://b.example/x\r\n";
    CHECK(playlist_first_url(m3u, sizeof(m3u) - 1, url, sizeof(url)) && !strcmp(url, "http://a.example/stream"));
    static const char pls[] = "[playlist]\nNumberOfEntries=1\nFile1=https://c.example/live.mp3\nTitle1=C\n";
    CHECK(playlist_first_url(pls, sizeof(pls) - 1, url, sizeof(url)) && !strcmp(url, "https://c.example/live.mp3"));
    CHECK(!playlist_first_url("<html>no</html>", 15, url, sizeof(url)));
    CHECK(!playlist_first_url(m3u, sizeof(m3u) - 1, url, 8));      // does not fit
}

// Wraps audio the way a station does: a text block after every interval bytes.
static size_t icy_wrap(const uint8_t *audio, size_t size, int interval, const char *const *titles, int count, uint8_t *out)
{
    size_t n = 0;
    int block = 0;
    for (size_t at = 0; at < size; at += (size_t)interval) {
        size_t part = size - at < (size_t)interval ? size - at : (size_t)interval;
        memcpy(out + n, audio + at, part);
        n += part;
        if (part < (size_t)interval) break;
        const char *title = block < count ? titles[block] : NULL;
        block++;
        if (!title) {
            out[n++] = 0;
            continue;
        }
        char meta[256] = {0};
        int len = snprintf(meta, sizeof(meta), "StreamTitle='%s';StreamUrl='';", title);
        int units = (len + 15) / 16;
        out[n++] = (uint8_t)units;
        memcpy(out + n, meta, (size_t)units * 16);
        n += (size_t)units * 16;
    }
    return n;
}

static void test_stream(void)
{
    size_t size;
    uint8_t *audio = read_file("test/fixtures/stereo_cbr.mp3", &size);
    uint8_t *wire = malloc(size * 2), *clean = malloc(size * 2);
    CHECK(wire && clean);
    static const char *const titles[] = {"Daft Punk - Around the World", NULL, "It's a 'quoted' song",
                                         "\xE5\x91\xA8\xE6\x9D\xB0\xE4\xBC\xA6 - \xE6\x99\xB4\xE5\xA4\xA9"};
    size_t wire_size = icy_wrap(audio, size, 1000, titles, 4, wire);
    CHECK(wire_size > size);

    // Feed it in awkward pieces: the audio must come out untouched.
    for (size_t piece = 1; piece <= 600; piece = piece * 7 + 3) {    // at most one title per call
        icy_t icy;
        icy_init(&icy, 1000);
        size_t got = 0;
        int changes = 0;
        char seen[4][sizeof(((icy_t *)0)->title)] = {{0}};
        for (size_t at = 0; at < wire_size; at += piece) {
            bool fresh;
            got += icy_feed(&icy, wire + at, wire_size - at < piece ? wire_size - at : piece, clean + got, &fresh);
            if (fresh && changes < 4) strcpy(seen[changes++], icy.title);
        }
        CHECK(got == size && !memcmp(clean, audio, size));
        CHECK(changes == 3);
        CHECK(!strcmp(seen[0], "Daft Punk - Around the World") && !strcmp(seen[1], "It's a 'quoted' song"));
    }
    icy_t plain;
    bool fresh;
    icy_init(&plain, 0);
    CHECK(icy_feed(&plain, audio, 100, clean, &fresh) == 100 && !fresh && !memcmp(clean, audio, 100));

    char artist[32], title[32];
    icy_split("\xE5\x91\xA8\xE6\x9D\xB0\xE4\xBC\xA6 - \xE6\x99\xB4\xE5\xA4\xA9", artist, sizeof(artist), title, sizeof(title));
    CHECK(!strcmp(artist, "\xE5\x91\xA8\xE6\x9D\xB0\xE4\xBC\xA6") && !strcmp(title, "\xE6\x99\xB4\xE5\xA4\xA9"));
    icy_split("Morning news", artist, sizeof(artist), title, sizeof(title));
    CHECK(!artist[0] && !strcmp(title, "Morning news"));
    icy_split("A - B - C", artist, sizeof(artist), title, sizeof(title));
    CHECK(!strcmp(artist, "A") && !strcmp(title, "B - C"));

    // The stream decoder must find the same audio as the file decoder,
    // also when the stream starts in the middle of a frame after some junk.
    audio_info_t info;
    char err[64];
    static int16_t pcm[1152 * 2], ref[1152 * 2];
    decoder_t *d = decoder_open("test/fixtures/stereo_cbr.mp3", 0, &info, err, sizeof(err));
    CHECK(d);
    long expect = 0;
    for (int n; (n = decoder_read(d, ref, 1152)) > 0; ) expect += n;
    decoder_close(d);

    for (int skip = 0; skip <= 777; skip += 777) {
        mp3stream_t *s = mp3stream_new();
        CHECK(s);
        long frames = 0;
        int rate = 0, kbps = 0;
        size_t at = (size_t)skip;
        for (;;) {
            size_t room = mp3stream_space(s), n = size - at < room ? size - at : room;
            if (n > 1500) n = 1500;                 // network sized pieces
            mp3stream_push(s, audio + at, n);
            at += n;
            int got = mp3stream_decode(s, pcm, &rate, &kbps);
            if (got) frames += got;
            else if (at == size) break;
        }
        CHECK(rate == info.rate && kbps > 0);
        // The end of a stream is never played: the decoder waits for more.
        // (4 KB is about ten frames here, and a cut-in loses the frames it lands in.)
        CHECK(frames > expect - 1152 * (skip ? 14 : 11) && frames <= expect);
        // Bytes that are not MP3 are skipped without getting stuck.
        mp3stream_reset(s);
        memset(clean, 0x55, 12000);
        mp3stream_push(s, clean, 12000);
        CHECK(mp3stream_decode(s, pcm, &rate, &kbps) == 0 && mp3stream_space(s) > 8000);
        mp3stream_free(s);
    }
    free(audio);
    free(wire);
    free(clean);
}

int main(void)
{
    snprintf(tmp, sizeof(tmp), "%s/music-test.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    CHECK(mkdtemp(tmp));
    test_text();
    test_lrc();
    test_tags();
    test_decoder();
    test_library();
    test_stations();
    test_stream();
    char cmd[300];
    snprintf(cmd, sizeof(cmd), "rm -rf -- '%s'", tmp);
    CHECK(!system(cmd));
    printf("core tests passed (%d checks)\n", checks);
    return 0;
}
