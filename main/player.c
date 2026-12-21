// The playback task: owns the card, the decoder and the speaker, and
// publishes what it is doing to the UI.
#include "player.h"
#include "airplay.h"
#include "ams.h"
#include "board.h"
#include "cover.h"
#include "decoder.h"
#include "net.h"
#include "radio.h"
#include "remote.h"
#include "spotify.h"
#include "tags.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CHUNK = 1024, LYRICS_LIMIT = 256 * 1024, COVER_LIMIT = 4 * 1024 * 1024, MAX_FAILURES = 5 };

typedef struct { command_t cmd; int value; } message_t;

static const char *TAG = "player";
static view_t *view;
static QueueHandle_t queue;
static decoder_t *decoder;
static audio_info_t info;
static int16_t pcm[1152 * 2];           // a whole MP3 frame, more than CHUNK
static uint16_t *thumbnail;             // decoded here, copied to the view under the lock
static uint32_t base_ms;                // position at the last open or seek
static uint64_t frames;                 // frames sent to the speaker since then
static uint32_t published_ms;
static int failures;
static bool volume_dirty;
static TickType_t volume_changed;
static int local_volume = 50;           // the speaker's own level, remote sources have theirs
static int audio_rate;                  // what the speaker is open at for radio and AirPlay, 0 when closed
static station_t stations[STATION_MAX];
static char remote_key[96];             // track shown for a remote source, under the LVGL lock
static uint32_t remote_base;            // its position when last reported, and when that was
static TickType_t remote_at;

static bool on_speaker(source_t source)
{
    return source == SRC_LOCAL || source == SRC_RADIO || source == SRC_AIRPLAY;
}

static const char *route_of(source_t source)
{
    static const char *const routes[SRC_COUNT] = {
        "TF 卡  →  板载喇叭", "网络电台  →  板载喇叭", "隔空播放  →  板载喇叭", "Spotify  →  其他设备", "iPhone  →  手机或耳机",
    };
    return routes[source];
}

void app_submit(command_t cmd, int value)
{
    message_t m = {cmd, value};
    if (queue) xQueueSend(queue, &m, 0);
}

static void lock(void)
{
    board_lock(0);
}

static void set_message(const char *text)
{
    lock();
    snprintf(view->message, sizeof(view->message), "%s", text);
    view->revision++;
    board_unlock();
}

// Reads a whole file of at most limit bytes. The caller frees the result.
static uint8_t *slurp(const char *path, long offset, size_t size, size_t limit, size_t *length)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *data = NULL;
    if (!size && !fseek(f, 0, SEEK_END)) size = (size_t)ftell(f);
    if (size && size <= limit && !fseek(f, offset, SEEK_SET)) {
        data = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
        if (data && fread(data, 1, size, f) != size) {
            free(data);
            data = NULL;
        }
    }
    fclose(f);
    *length = size;
    return data;
}

static bool load_cover(const track_t *track, const tags_t *tags)
{
    static const char *const names[] = {NULL, "cover.jpg", "folder.jpg"};
    char path[LIBRARY_PATH];
    size_t length;
    bool ok = false;
    for (int i = 0; i < 3 && !ok; i++) {
        if (!(i ? library_in_folder(track->path, names[i], path, sizeof(path))
                : library_sibling(track->path, ".jpg", path, sizeof(path)))) continue;
        uint8_t *jpeg = slurp(path, 0, 0, COVER_LIMIT, &length);
        ok = jpeg && cover_decode(jpeg, length, thumbnail, COVER_SIZE);
        free(jpeg);
    }
    if (!ok && tags->cover_size) {
        uint8_t *jpeg = slurp(track->path, tags->cover_offset, tags->cover_size, COVER_LIMIT, &length);
        ok = jpeg && cover_decode(jpeg, length, thumbnail, COVER_SIZE);
        free(jpeg);
    }
    return ok;
}

static void close_track(void)
{
    decoder_close(decoder);
    decoder = NULL;
}

// Empties the now-playing display. Call with the LVGL lock held.
static void clear_track(void)
{
    view->state = STOPPED;
    view->track = -1;
    view->position_ms = view->duration_ms = 0;
    view->title[0] = view->artist[0] = view->detail[0] = 0;
    view->has_cover = false;
    view->seekable = false;
    lrc_free(&view->lrc);
    view->session++;
}

static void close_audio(void)
{
    board_audio_close();
    audio_rate = 0;
}

static void stop(void)
{
    close_track();
    radio_close();
    close_audio();
    lock();
    clear_track();
    board_unlock();
}

// Opens a track and starts it. Only one file is open at any time, the board
// definition mounts the card with room for two.
static bool load(int index)
{
    const track_t *track = &view->lib.tracks[index];
    tags_t tags = {0};
    lrc_t lyrics = {0};
    char path[LIBRARY_PATH], error[64] = "";
    size_t length;

    close_track();
    FILE *f = fopen(track->path, "rb");
    if (f) {
        tags_read(f, &tags);
        fclose(f);
    }
    if (library_sibling(track->path, ".lrc", path, sizeof(path))) {
        uint8_t *raw = slurp(path, 0, 0, LYRICS_LIMIT, &length);
        if (raw) lrc_parse(raw, length, &lyrics);
        free(raw);
    }
    bool has_cover = load_cover(track, &tags);
    decoder = decoder_open(track->path, tags.audio_offset, &info, error, sizeof(error));
    if (decoder && board_audio_open(info.rate) != ESP_OK) {
        snprintf(error, sizeof(error), "喇叭不支持 %d Hz", info.rate);
        close_track();
    }
    if (!decoder) {
        ESP_LOGW(TAG, "%s: %s", track->path, error);
        lrc_free(&lyrics);
        lock();
        snprintf(view->message, sizeof(view->message), "无法播放 %.40s：%s", track->name, error);
        board_unlock();
        return false;
    }
    base_ms = published_ms = 0;
    frames = 0;
    lock();
    lrc_free(&view->lrc);
    view->lrc = lyrics;
    view->track = index;
    view->state = PLAYING;
    view->position_ms = 0;
    view->duration_ms = info.duration_ms;
    view->seekable = info.duration_ms > 0;
    snprintf(view->title, sizeof(view->title), "%s", tags.title[0] ? tags.title : track->name);
    snprintf(view->artist, sizeof(view->artist), "%s", tags.artist[0] ? tags.artist : "未知歌手");
    if (info.kbps) {
        snprintf(view->detail, sizeof(view->detail), "%s  %.1f kHz  %d kbps", info.format, info.rate / 1000.0, info.kbps);
    } else {
        snprintf(view->detail, sizeof(view->detail), "%s  %.1f kHz", info.format, info.rate / 1000.0);
    }
    view->has_cover = has_cover;
    if (has_cover) memcpy(view->cover, thumbnail, sizeof(view->cover));
    view->message[0] = 0;
    view->session++;
    board_unlock();
    ESP_LOGI(TAG, "Playing %s (%s, %d Hz, %d ch, %u ms), free heap %u", track->path, info.format, info.rate,
             info.channels, (unsigned)info.duration_ms, (unsigned)heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
    return true;
}

// Starts a track, moving on in the given direction past files that fail.
static void play(int index, int step)
{
    int count = view->lib.count;
    for (int tries = 0; count && tries < MAX_FAILURES && tries < count; tries++) {
        if (load(index)) return;
        index = (index + step + count) % count;
    }
    stop();
}

static int neighbour(int step, bool automatic)
{
    int count = view->lib.count, track = view->track < 0 ? 0 : view->track;
    if (view->mode == MODE_REPEAT_ONE && automatic) return track;
    if (view->mode == MODE_SHUFFLE && count > 1) {
        int other = (int)(esp_random() % (uint32_t)(count - 1));
        return other >= track ? other + 1 : other;
    }
    return (track + step + count) % count;
}

static void card_lost(const char *why)
{
    ESP_LOGE(TAG, "%s", why);
    stop();
    board_sd_unmount();
    library_t empty = {0};
    lock();
    library_t old = view->lib;
    view->lib = empty;
    view->card = false;
    snprintf(view->message, sizeof(view->message), "%s", why);
    view->revision++;
    board_unlock();
    library_free(&old);
}

static void rescan(void)
{
    library_t found = {0};
    stop();
    lock();
    view->busy = true;
    view->revision++;
    board_unlock();
    board_sd_unmount();
    const char *problem = "";
    if (board_sd_mount() != ESP_OK) {
        board_sd_unmount();
        problem = "没有检测到 TF 卡\n插入 FAT32 格式的卡后重新扫描";
    } else if (!library_scan(&found, BOARD_SD_ROOT "/Music") && !library_scan(&found, BOARD_SD_ROOT)) {
        problem = "无法读取 TF 卡";
    } else if (!found.count) {
        library_scan(&found, BOARD_SD_ROOT);      // an empty Music folder, look at the whole card
    }
    ESP_LOGI(TAG, "Library: %d tracks%s", found.count, found.truncated ? " (truncated)" : "");
    int station_count = radio_stations(problem[0] ? NULL : BOARD_SD_ROOT "/radio.txt", stations, STATION_MAX);
    lock();
    view->stations = stations;
    view->station_count = station_count;
    library_t old = view->lib;
    view->lib = found;
    view->card = !problem[0];
    view->busy = false;
    snprintf(view->message, sizeof(view->message), "%s", problem);
    view->revision++;
    board_unlock();
    library_free(&old);
}

static void save_volume(void)
{
    nvs_handle_t nvs;
    volume_dirty = false;
    if (nvs_open("music", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_u8(nvs, "volume", (uint8_t)local_volume);
    nvs_set_u8(nvs, "mode", (uint8_t)view->mode);
    nvs_commit(nvs);
    nvs_close(nvs);
}

// ---- internet radio

static void tune(int index)
{
    if (index < 0 || index >= view->station_count) return;
    close_audio();
    frames = 0;
    lock();
    clear_track();
    view->track = index;
    view->state = PLAYING;
    snprintf(view->title, sizeof(view->title), "%s", stations[index].name);
    snprintf(view->detail, sizeof(view->detail), "正在连接…");
    view->hint[0] = 0;
    board_unlock();
    radio_open(stations[index].url);
}

// Pausing a live stream means leaving it: resuming joins what is on air then.
static void radio_toggle(void)
{
    if (view->track < 0) {
        tune(0);
    } else if (view->state == PLAYING) {
        radio_close();
        close_audio();
        lock();
        view->state = PAUSED;
        snprintf(view->detail, sizeof(view->detail), "已暂停");
        board_unlock();
    } else {
        tune(view->track);
    }
}

static void radio_step(void)
{
    char text[256], artist[sizeof(view->artist)], title[sizeof(view->title)];
    int rate = 0, kbps = 0;
    int n = radio_read(pcm, &rate, &kbps);
    radio_state_t st = radio_state();
    if (st == RADIO_FAILED) {
        close_audio();
        lock();
        view->state = STOPPED;
        snprintf(view->detail, sizeof(view->detail), "%s", radio_error());
        snprintf(view->artist, sizeof(view->artist), "%s", radio_error());
        view->session++;
        board_unlock();
        radio_close();
        return;
    }
    if (radio_title(text, sizeof(text))) {
        icy_split(text, artist, sizeof(artist), title, sizeof(title));
        lock();
        snprintf(view->title, sizeof(view->title), "%s", title[0] ? title : stations[view->track].name);
        snprintf(view->artist, sizeof(view->artist), "%s", title[0] && artist[0] ? artist : title[0] ? stations[view->track].name : "");
        view->session++;
        board_unlock();
    }
    if (n <= 0) {
        const char *waiting = st == RADIO_BUFFERING ? "缓冲中…" : "正在连接…";
        if (st != RADIO_PLAYING && strcmp(view->detail, waiting)) {
            lock();
            snprintf(view->detail, sizeof(view->detail), "%s", waiting);
            view->session++;
            board_unlock();
        }
        // Keep the speaker fed while waiting so it does not repeat old sound.
        if (audio_rate) {
            memset(pcm, 0, CHUNK * 4);
            board_audio_write(pcm, CHUNK);
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        return;
    }
    if (rate != audio_rate) {
        close_audio();
        if (board_audio_open(rate) != ESP_OK) {
            radio_close();
            lock();
            view->state = STOPPED;
            snprintf(view->artist, sizeof(view->artist), "喇叭不支持 %d Hz", rate);
            view->session++;
            board_unlock();
            return;
        }
        audio_rate = rate;
    }
    char detail[sizeof(view->detail)];
    snprintf(detail, sizeof(detail), "MP3  %.1f kHz  %d kbps", rate / 1000.0, kbps);
    pcm_to_mono(pcm, n);
    board_audio_write(pcm, n);
    frames += (uint64_t)n;
    uint32_t now = (uint32_t)(frames * 1000 / (uint64_t)rate);
    if (now - view->position_ms >= 500 || strcmp(detail, view->detail)) {
        lock();
        view->position_ms = now;                // how long this station has been on
        if (strcmp(detail, view->detail)) {
            snprintf(view->detail, sizeof(view->detail), "%s", detail);
            view->session++;
        }
        board_unlock();
    }
}

// The station list is only usable with a network: say so, and stop saying
// so when Wi-Fi comes up.
static void radio_hint(void)
{
    const char *want = !net_ready() ? "无线模块没有启动" : net_connected() ? "" : "没有连接 Wi-Fi\n点右上角的设置选择网络";
    if (!strcmp(view->hint, want)) return;
    lock();
    snprintf(view->hint, sizeof(view->hint), "%s", want);
    view->revision++;
    board_unlock();
}

// ---- AirPlay

static void airplay_step(void)
{
    static int applied = -1;
    if (!audio_rate && board_audio_open(AIRPLAY_RATE) == ESP_OK) audio_rate = AIRPLAY_RATE;
    if (view->volume != applied) {
        applied = view->volume;                 // the sender moved its volume slider
        board_audio_volume(applied);
    }
    int n = airplay_read(pcm, CHUNK, 40);
    if (n > 0) pcm_to_mono(pcm, n);
    else memset(pcm, 0, (size_t)(n = 256) * 4);
    if (audio_rate) board_audio_write(pcm, n);
}

// ---- sources that play somewhere else

bool remote_selected(source_t source)
{
    return view && view->source == source;
}

void remote_publish(source_t source, const remote_info_t *in)
{
    lock();
    if (view->source != source) {
        board_unlock();
        return;
    }
    bool loaded = in->track_key[0] != 0;
    if (strcmp(remote_key, in->track_key) || loaded != (view->track >= 0)) {
        snprintf(remote_key, sizeof(remote_key), "%s", in->track_key);
        view->has_cover = false;
        lrc_free(&view->lrc);
        view->session++;
    }
    if (strcmp(view->title, in->title) || strcmp(view->artist, in->artist) || strcmp(view->hint, in->status)
        || view->duration_ms != in->duration_ms) view->session++;
    view->track = loaded ? 0 : -1;
    view->state = loaded ? in->state : STOPPED;
    snprintf(view->title, sizeof(view->title), "%s", in->title);
    snprintf(view->artist, sizeof(view->artist), "%s", in->artist);
    snprintf(view->hint, sizeof(view->hint), "%s", in->status);
    view->detail[0] = 0;
    view->duration_ms = in->duration_ms;
    view->position_ms = remote_base = in->position_ms;
    remote_at = xTaskGetTickCount();
    view->seekable = in->seekable && in->duration_ms;
    if (in->volume >= 0) view->volume = in->volume > 100 ? 100 : in->volume;
    if (source != SRC_AIRPLAY && in->device[0]) {
        snprintf(view->route, sizeof(view->route), "%s  →  %.40s", source == SRC_SPOTIFY ? "Spotify" : "iPhone", in->device);
    }
    board_unlock();
}

void remote_publish_cover(source_t source, const char *track_key, const uint8_t *jpeg, size_t length)
{
    uint16_t *picture = heap_caps_malloc(sizeof(view->cover), MALLOC_CAP_SPIRAM);
    if (picture && cover_decode(jpeg, length, picture, COVER_SIZE)) {
        lock();
        if (view->source == source && !strcmp(remote_key, track_key)) {
            memcpy(view->cover, picture, sizeof(view->cover));
            view->has_cover = true;
            view->session++;
        }
        board_unlock();
    }
    free(picture);
}

void remote_publish_lyrics(source_t source, const char *track_key, const char *text, size_t length)
{
    lrc_t lyrics = {0};
    if (!lrc_parse((const uint8_t *)text, length, &lyrics)) return;
    lock();
    if (view->source == source && !strcmp(remote_key, track_key)) {
        lrc_t old = view->lrc;
        view->lrc = lyrics;
        lyrics = old;
        view->session++;
    }
    board_unlock();
    lrc_free(&lyrics);
}

// Between reports the position runs on by the clock.
static void remote_tick(void)
{
    if (view->track < 0 || view->state != PLAYING) return;
    lock();
    uint32_t now = remote_base + (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount() - remote_at);
    if (view->duration_ms && now > view->duration_ms) now = view->duration_ms;
    view->position_ms = now;
    board_unlock();
}

static void remote_command(command_t cmd, int value)
{
    switch (view->source) {
    case SRC_AIRPLAY: airplay_command(cmd); break;
    case SRC_SPOTIFY: spotify_command(cmd, value); break;
    case SRC_IPHONE: ams_command(cmd, value); break;
    default: break;
    }
}

static void select_source(source_t next)
{
    source_t old = view->source;
    if (next >= SRC_COUNT) return;
    stop();
    if (old == SRC_SPOTIFY && next != old) spotify_select(false);
    if (old == SRC_IPHONE && next != old) ams_select(false);
    lock();
    view->source = next;
    remote_key[0] = 0;
    view->hint[0] = 0;
    snprintf(view->route, sizeof(view->route), "%s", route_of(next));
    if (on_speaker(next)) view->volume = local_volume;
    if (next != SRC_LOCAL && !net_ready()) snprintf(view->hint, sizeof(view->hint), "无线模块没有启动");
    view->revision++;
    board_unlock();
    if (on_speaker(next)) board_audio_volume(local_volume);
    if (!net_ready()) return;
    if (next == SRC_AIRPLAY) airplay_refresh();
    if (next == SRC_SPOTIFY) spotify_select(true);
    if (next == SRC_IPHONE) ams_select(true);
}

static void set_volume(int value)
{
    value = value < 0 ? 0 : value > 100 ? 100 : value;
    lock();
    view->volume = value;
    board_unlock();
    if (!on_speaker(view->source)) {
        remote_command(CMD_VOLUME, value);
        return;
    }
    board_audio_volume(value);
    local_volume = value;
    volume_dirty = true;
    volume_changed = xTaskGetTickCount();
}

static void handle(const message_t *m)
{
    int count = view->lib.count;
    source_t source = view->source;
    if (m->cmd == CMD_SOURCE) {
        select_source((source_t)m->value);
        return;
    }
    if (m->cmd == CMD_VOLUME) {
        set_volume(m->value);
        return;
    }
    if (source == SRC_RADIO) {
        int stations_n = view->station_count, at = view->track < 0 ? 0 : view->track;
        if (!net_connected()) return;
        if (m->cmd == CMD_PLAY) tune(m->value);
        else if (m->cmd == CMD_TOGGLE) radio_toggle();
        else if (m->cmd == CMD_NEXT && stations_n) tune((at + 1) % stations_n);
        else if (m->cmd == CMD_PREV && stations_n) tune((at + stations_n - 1) % stations_n);
        return;
    }
    if (source != SRC_LOCAL) {
        if (m->cmd == CMD_TOGGLE || m->cmd == CMD_NEXT || m->cmd == CMD_PREV || m->cmd == CMD_SEEK) remote_command(m->cmd, m->value);
        return;
    }
    switch (m->cmd) {
    case CMD_PLAY:
        if (m->value >= 0 && m->value < count) play(m->value, 1);
        break;
    case CMD_TOGGLE:
        if (view->track < 0) {
            if (count) play(0, 1);
            break;
        }
        lock();
        view->state = view->state == PLAYING ? PAUSED : PLAYING;
        board_unlock();
        break;
    case CMD_NEXT:
        if (count) play(neighbour(1, false), 1);
        break;
    case CMD_PREV:
        // Like most players: go back to the start first, then to the previous track.
        if (decoder && view->position_ms > 3000 && decoder_seek(decoder, 0) >= 0) {
            base_ms = 0;
            frames = 0;
        } else if (count) {
            play(neighbour(-1, false), -1);
        }
        break;
    case CMD_SEEK:
        if (decoder) {
            int32_t at = decoder_seek(decoder, (uint32_t)(m->value < 0 ? 0 : m->value));
            if (at >= 0) {
                base_ms = (uint32_t)at;
                frames = 0;
            }
        }
        break;
    case CMD_MODE:
        lock();
        view->mode = (view->mode + 1) % MODE_COUNT;
        board_unlock();
        volume_dirty = true;
        volume_changed = xTaskGetTickCount();
        break;
    case CMD_RESCAN:
        rescan();
        break;
    default:
        break;
    }
}

static void publish_position(bool force)
{
    uint32_t now = base_ms + (uint32_t)(frames * 1000 / (uint64_t)info.rate);
    if (view->duration_ms && now > view->duration_ms) now = view->duration_ms;
    if (!force && now >= published_ms && now - published_ms < 200) return;
    published_ms = now;
    lock();
    view->position_ms = now;
    board_unlock();
}

static void task(void *arg)
{
    message_t m;
    (void)arg;
    rescan();
    for (;;) {
        // Idle until a command arrives. While something plays through the
        // speaker keep it fed, with silence when paused, so the I2S buffer
        // never loops. Remote sources only need their clock moved along.
        source_t source = view->source;
        bool streaming = source == SRC_AIRPLAY || (source == SRC_RADIO && view->state == PLAYING && view->track >= 0);
        TickType_t wait = decoder || streaming ? 0 : source != SRC_LOCAL ? pdMS_TO_TICKS(250)
                          : volume_dirty ? pdMS_TO_TICKS(500) : portMAX_DELAY;
        while (xQueueReceive(queue, &m, wait) == pdTRUE) {
            handle(&m);
            wait = 0;
        }
        if (volume_dirty && xTaskGetTickCount() - volume_changed > pdMS_TO_TICKS(2000)) save_volume();
        source = view->source;
        if (source == SRC_RADIO) {
            radio_hint();
            if (view->state == PLAYING && view->track >= 0) radio_step();
            continue;
        }
        if (source == SRC_AIRPLAY) {
            airplay_step();
            remote_tick();
            continue;
        }
        if (source != SRC_LOCAL) {
            remote_tick();
            continue;
        }
        if (!decoder) continue;

        int n = CHUNK;
        if (view->state == PLAYING) {
            n = decoder_read(decoder, pcm, CHUNK);
            if (n < 0) {
                card_lost("读取 TF 卡失败\n检查卡是否插好，然后重新扫描");
                continue;
            }
            if (n == 0) {
                publish_position(true);
                // A file that ends without a single frame counts as a failure.
                if (!frames && ++failures >= MAX_FAILURES) stop();
                else play(neighbour(1, true), 1);
                continue;
            }
            pcm_to_mono(pcm, n);
        } else {
            memset(pcm, 0, sizeof(pcm));
        }
        if (board_audio_write(pcm, n) != ESP_OK) {
            ESP_LOGE(TAG, "Speaker write failed");
            stop();
            set_message("声音输出失败");
            continue;
        }
        if (view->state == PLAYING) {
            frames += (uint64_t)n;
            failures = 0;
            publish_position(false);
        }
    }
}

void player_start(view_t *v)
{
    nvs_handle_t nvs;
    uint8_t volume = 50, mode = MODE_ORDER;
    view = v;
    if (nvs_open("music", NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u8(nvs, "volume", &volume);
        nvs_get_u8(nvs, "mode", &mode);
        nvs_close(nvs);
    }
    thumbnail = heap_caps_malloc(sizeof(v->cover), MALLOC_CAP_SPIRAM);
    queue = xQueueCreate(16, sizeof(message_t));
    configASSERT(thumbnail && queue);
    lock();
    view->volume = local_volume = volume > 100 ? 50 : volume;
    view->source = SRC_LOCAL;
    snprintf(view->route, sizeof(view->route), "%s", route_of(SRC_LOCAL));
    view->mode = mode < MODE_COUNT ? mode : MODE_ORDER;
    view->track = -1;
    view->busy = true;
    board_unlock();
    board_audio_volume(view->volume);
    // minimp3 keeps about 16 KB of scratch data on the stack while decoding.
    xTaskCreate(task, "player", 40960, NULL, 6, NULL);
}
