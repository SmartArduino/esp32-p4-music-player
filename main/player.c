// The playback task: owns the card, the decoder and the speaker, and
// publishes what it is doing to the UI.
#include "player.h"
#include "board.h"
#include "cover.h"
#include "decoder.h"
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
static int16_t pcm[CHUNK * 2];
static uint16_t *thumbnail;             // decoded here, copied to the view under the lock
static uint32_t base_ms;                // position at the last open or seek
static uint64_t frames;                 // frames sent to the speaker since then
static uint32_t published_ms;
static int failures;
static bool volume_dirty;
static TickType_t volume_changed;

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

static void stop(void)
{
    close_track();
    board_audio_close();
    lock();
    view->state = STOPPED;
    view->track = -1;
    view->position_ms = view->duration_ms = 0;
    view->has_cover = false;
    lrc_free(&view->lrc);
    view->session++;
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
    lock();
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
    nvs_set_u8(nvs, "volume", (uint8_t)view->volume);
    nvs_set_u8(nvs, "mode", (uint8_t)view->mode);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void handle(const message_t *m)
{
    int count = view->lib.count;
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
    case CMD_VOLUME:
        board_audio_volume(m->value);
        lock();
        view->volume = m->value < 0 ? 0 : m->value > 100 ? 100 : m->value;
        board_unlock();
        volume_dirty = true;
        volume_changed = xTaskGetTickCount();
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
        // Idle until a command arrives. While a track is loaded keep the
        // speaker fed, with silence when paused, so the I2S buffer never loops.
        TickType_t wait = decoder ? 0 : (volume_dirty ? pdMS_TO_TICKS(500) : portMAX_DELAY);
        while (xQueueReceive(queue, &m, wait) == pdTRUE) {
            handle(&m);
            wait = 0;
        }
        if (volume_dirty && xTaskGetTickCount() - volume_changed > pdMS_TO_TICKS(2000)) save_volume();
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
    view->volume = volume > 100 ? 50 : volume;
    view->mode = mode < MODE_COUNT ? mode : MODE_ORDER;
    view->track = -1;
    view->busy = true;
    board_unlock();
    board_audio_volume(view->volume);
    // minimp3 keeps about 16 KB of scratch data on the stack while decoding.
    xTaskCreate(task, "player", 40960, NULL, 6, NULL);
}
