// A reader task pulls the station into a buffer in PSRAM. The player task
// decodes from that buffer, so a slow network never blocks the touch screen
// commands, and a few seconds of audio are always in hand.
#include "radio.h"
#include "net.h"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum {
    BUFFER = 256 * 1024,        // 16 s at 128 kbit/s
    START_AT = 48 * 1024,       // play once 3 s have arrived
    PIECE = 2048,
    PLAYLIST_LIMIT = 8192,
    RETRIES = 4,
};

static const char *TAG = "radio";

// Public MP3 streams, checked on 2026-12-21. Stations can move or close: the
// card's radio.txt is the place for your own.
static const station_t builtin[] = {
    {"Radio Paradise", "http://stream.radioparadise.com/mp3-128"},
    {"Radio Paradise Mellow", "http://stream.radioparadise.com/mellow-192"},
    {"Radio Paradise Rock", "http://stream.radioparadise.com/rock-192"},
    {"Radio Paradise Global", "http://stream.radioparadise.com/global-192"},
    {"Radio Swiss Classic", "http://stream.srg-ssr.ch/m/rsc_de/mp3_128"},
    {"Radio Swiss Jazz", "http://stream.srg-ssr.ch/m/rsj/mp3_128"},
    {"Radio Swiss Pop", "http://stream.srg-ssr.ch/m/rsp/mp3_128"},
};

static StreamBufferHandle_t bytes;
static SemaphoreHandle_t guard;         // protects url, generation, title, error
static TaskHandle_t reader;
static mp3stream_t *decoder;
static char url[STATION_URL];
static uint32_t generation;             // bumped by open and close, the reader gives up when it changes
static volatile radio_state_t state;
static char error[96];
static char title[256];
static bool title_fresh;
static volatile bool flush;             // the player must drop what it buffered

int radio_stations(const char *file, station_t *out, int max)
{
    int count = 0;
    for (; count < (int)(sizeof(builtin) / sizeof(builtin[0])) && count < max; count++) out[count] = builtin[count];
    FILE *f = file ? fopen(file, "rb") : NULL;
    if (f) {
        uint8_t *text = heap_caps_malloc(32 * 1024, MALLOC_CAP_SPIRAM);
        size_t n = text ? fread(text, 1, 32 * 1024, f) : 0;
        fclose(f);
        if (n) count += stations_parse(text, n, out + count, max - count);
        free(text);
    }
    return count;
}

static bool current(uint32_t mine)
{
    return mine == generation;
}

static void fail(uint32_t mine, const char *why)
{
    xSemaphoreTake(guard, portMAX_DELAY);
    if (current(mine)) {
        snprintf(error, sizeof(error), "%s", why);
        state = RADIO_FAILED;
    }
    xSemaphoreGive(guard);
}

// Opens the address and reads the answer's headers. Play lists are followed
// once. Returns NULL with *why set when there is nothing to play.
static esp_http_client_handle_t connect_station(const char *address, int *interval, const char **why, int depth)
{
    esp_http_client_config_t config = {
        .url = address,
        .timeout_ms = 8000,
        .buffer_size = 4096,                // some stations send very long headers
        .buffer_size_tx = 1024,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .max_redirection_count = 5,
        .user_agent = "esp32-p4-music-player",
    };
    esp_http_client_handle_t http = esp_http_client_init(&config);
    *why = "无法连接电台";
    if (!http) return NULL;
    esp_http_client_set_header(http, "Icy-MetaData", "1");
    esp_http_client_set_header(http, "Accept", "audio/mpeg, */*");

    int status = 0;
    for (int hop = 0; hop < 6; hop++) {
        if (esp_http_client_open(http, 0) != ESP_OK) goto fail;
        esp_http_client_fetch_headers(http);    // no length is normal for a live stream
        status = esp_http_client_get_status_code(http);
        if (status < 300 || status >= 400) break;
        esp_http_client_set_redirection(http);
        esp_http_client_close(http);
    }
    if (status != 200) {
        ESP_LOGW(TAG, "%s answered %d", address, status);
        *why = status == 404 ? "电台地址不存在" : "电台拒绝了连接";
        goto fail;
    }

    char *type = NULL, *metaint = NULL;
    esp_http_client_get_header(http, "Content-Type", &type);
    esp_http_client_get_header(http, "icy-metaint", &metaint);
    *interval = metaint ? atoi(metaint) : 0;
    if (!type) type = "";
    if (strcasestr(type, "mpegurl") || strcasestr(type, "scpls") || strcasestr(type, "audio/x-pls")) {
        char *list = depth ? NULL : malloc(PLAYLIST_LIMIT);
        char next[STATION_URL];
        int n = list ? esp_http_client_read_response(http, list, PLAYLIST_LIMIT - 1) : 0;
        bool found = n > 0 && playlist_first_url(list, (size_t)n, next, sizeof(next));
        free(list);
        esp_http_client_cleanup(http);
        *why = "播放列表里没有可用的地址";
        // HLS play lists point at short files, not at one endless stream.
        if (found && strcasestr(next, ".m3u8")) found = false;
        return found ? connect_station(next, interval, why, depth + 1) : NULL;
    }
    if (strcasestr(type, "aac") || strcasestr(type, "ogg") || strcasestr(type, "opus") || strcasestr(type, "flac")
        || strcasestr(type, "mp4") || strcasestr(type, "text/")) {
        ESP_LOGW(TAG, "%s sends %s", address, type);
        *why = "这个电台不是 MP3 格式";
        goto fail;
    }
    return http;

fail:
    esp_http_client_cleanup(http);
    return NULL;
}

static void reader_task(void *arg)
{
    static uint8_t in[PIECE], audio[PIECE];
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        char address[STATION_URL];
        xSemaphoreTake(guard, portMAX_DELAY);
        uint32_t mine = generation;
        snprintf(address, sizeof(address), "%s", url);
        xSemaphoreGive(guard);

        for (int attempt = 0; address[0] && current(mine); attempt++) {
            const char *why = "没有连接 Wi-Fi";
            int interval = 0;
            esp_http_client_handle_t http = net_connected() ? connect_station(address, &interval, &why, 0) : NULL;
            bool got_audio = false;
            if (http) {
                icy_t icy;
                icy_init(&icy, interval);
                ESP_LOGI(TAG, "Connected to %s, titles every %d bytes", address, interval);
                while (current(mine)) {
                    int n = esp_http_client_read(http, (char *)in, PIECE);
                    if (n <= 0) break;                  // closed, or nothing for 8 s
                    bool fresh;
                    size_t count = icy_feed(&icy, in, (size_t)n, audio, &fresh);
                    if (fresh) {
                        xSemaphoreTake(guard, portMAX_DELAY);
                        if (current(mine)) {
                            snprintf(title, sizeof(title), "%s", icy.title);
                            title_fresh = true;
                        }
                        xSemaphoreGive(guard);
                    }
                    // A full buffer means the player is paused: wait, the
                    // station will drop us after a while and we reconnect.
                    for (size_t sent = 0; sent < count && current(mine); ) {
                        sent += xStreamBufferSend(bytes, audio + sent, count - sent, pdMS_TO_TICKS(200));
                    }
                    got_audio = true;
                }
                esp_http_client_cleanup(http);
                why = "电台中断了";
            }
            if (!current(mine)) break;
            if (got_audio) attempt = 0;                 // it worked for a while: keep trying
            if (attempt + 1 >= RETRIES || strstr(why, "MP3") || strstr(why, "不存在") || strstr(why, "播放列表")) {
                fail(mine, why);
                break;
            }
            ESP_LOGW(TAG, "%s, trying again", why);
            for (int i = 0; i < 20 && current(mine); i++) vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

static void prepare(void)
{
    if (guard) return;
    guard = xSemaphoreCreateMutex();
    uint8_t *storage = heap_caps_malloc(BUFFER + 1, MALLOC_CAP_SPIRAM);
    static StaticStreamBuffer_t control;
    configASSERT(guard && storage);
    bytes = xStreamBufferCreateStatic(BUFFER, 1, storage, &control);
    decoder = mp3stream_new();
    configASSERT(bytes && decoder);
    // TLS needs a deep stack.
    xTaskCreate(reader_task, "radio", 8192, NULL, 5, &reader);
}

void radio_open(const char *address)
{
    prepare();
    xSemaphoreTake(guard, portMAX_DELAY);
    generation++;
    snprintf(url, sizeof(url), "%s", address);
    title[0] = error[0] = 0;
    title_fresh = true;
    state = RADIO_CONNECTING;
    flush = true;
    xSemaphoreGive(guard);
    xTaskNotifyGive(reader);
}

void radio_close(void)
{
    if (!guard) return;
    xSemaphoreTake(guard, portMAX_DELAY);
    generation++;
    url[0] = 0;
    state = RADIO_IDLE;
    flush = true;
    xSemaphoreGive(guard);
}

radio_state_t radio_state(void)
{
    return state;
}

const char *radio_error(void)
{
    return error;
}

int radio_read(int16_t *pcm, int *rate, int *kbps)
{
    static uint8_t piece[PIECE];
    if (!guard || state == RADIO_IDLE || state == RADIO_FAILED) return 0;
    if (flush) {
        // Only this task reads the buffer, so it is the one to empty it.
        flush = false;
        while (xStreamBufferReceive(bytes, piece, PIECE, 0) > 0) {}
        mp3stream_reset(decoder);
    }
    size_t waiting = xStreamBufferBytesAvailable(bytes);
    if (state != RADIO_PLAYING) {
        if (waiting < START_AT) {
            if (waiting && state == RADIO_CONNECTING) state = RADIO_BUFFERING;
            return 0;
        }
        state = RADIO_PLAYING;
    }
    for (;;) {
        int frames = mp3stream_decode(decoder, pcm, rate, kbps);
        if (frames) return frames;
        size_t room = mp3stream_space(decoder);
        size_t n = xStreamBufferReceive(bytes, piece, room < PIECE ? room : PIECE, 0);
        if (!n) {
            // Ran dry: collect a few seconds again instead of stuttering.
            if (state == RADIO_PLAYING) state = RADIO_BUFFERING;
            return 0;
        }
        mp3stream_push(decoder, piece, n);
    }
}

bool radio_title(char *text, size_t length)
{
    if (!guard) return false;
    xSemaphoreTake(guard, portMAX_DELAY);
    bool fresh = title_fresh;
    title_fresh = false;
    if (fresh) snprintf(text, length, "%s", title);
    xSemaphoreGive(guard);
    return fresh;
}
