// Glue between the RAOP receiver in components/raop and the player: decoded
// sound goes into a small buffer the player task drains, and what the sender
// says about the track goes to the screen like any other remote source.
#include "airplay.h"
#include "net.h"
#include "remote.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "mdns.h"
#include "raop.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum {
    PIPE = 64 * 1024,               // a third of a second, the receiver keeps the rest
    RTP_BUFFER = 1800 * 1024,       // about 10 s of packets for the receiver to reorder
    ART_LIMIT = 512 * 1024,
};

static const char *TAG = "airplay";
static struct raop_ctx_s *raop;
static char speaker[40];
static StreamBufferHandle_t pipe_;
static SemaphoreHandle_t guard;
static remote_info_t info;
static bool session;
static uint8_t *rtp_buffer, *art;
static size_t art_length;
static TickType_t art_time;

static void publish(void)
{
    remote_info_t copy;
    xSemaphoreTake(guard, portMAX_DELAY);
    if (!session) {
        memset(&info, 0, sizeof(info));
        info.volume = -1;
        if (!net_ready()) snprintf(info.status, sizeof(info.status), "无线模块没有启动");
        else if (!net_connected()) snprintf(info.status, sizeof(info.status), "没有连接 Wi-Fi\n点右上角的设置选择网络");
        else if (!raop) snprintf(info.status, sizeof(info.status), "隔空播放没有启动");
        else snprintf(info.status, sizeof(info.status), "在 iPhone、iPad 或 Mac 的隔空播放列表里\n选择“%s”", speaker);
    }
    copy = info;
    xSemaphoreGive(guard);
    remote_publish(SRC_AIRPLAY, &copy);
}

void airplay_refresh(void)
{
    if (guard) publish();
}

static void set_key(void)
{
    if (info.title[0]) snprintf(info.track_key, sizeof(info.track_key), "%.60s|%.30s", info.title, info.artist);
    else snprintf(info.track_key, sizeof(info.track_key), "airplay");
}

static bool on_command(raop_event_t event, ...)
{
    va_list args;
    bool show = true, show_art = false;
    va_start(args, event);
    xSemaphoreTake(guard, portMAX_DELAY);
    switch (event) {
    case RAOP_SETUP: {
        uint8_t **buffer = va_arg(args, uint8_t **);
        size_t *size = va_arg(args, size_t *);
        if (!rtp_buffer) rtp_buffer = heap_caps_malloc(RTP_BUFFER, MALLOC_CAP_SPIRAM);
        *buffer = rtp_buffer;
        *size = rtp_buffer ? RTP_BUFFER : 0;
        xStreamBufferReset(pipe_);
        memset(&info, 0, sizeof(info));
        info.volume = -1;
        info.state = PAUSED;
        snprintf(info.device, sizeof(info.device), "隔空播放");
        set_key();
        session = true;
        ESP_LOGI(TAG, "Session started");
        break;
    }
    case RAOP_STREAM:
    case RAOP_PLAY:
    case RAOP_RESUME:
        info.state = PLAYING;
        break;
    case RAOP_FLUSH:
    case RAOP_PAUSE:
        xStreamBufferReset(pipe_);
        info.state = PAUSED;
        break;
    case RAOP_STALLED:
    case RAOP_STOP:
        ESP_LOGI(TAG, "Session ended%s", event == RAOP_STALLED ? " (stalled)" : "");
        xStreamBufferReset(pipe_);
        session = false;
        break;
    case RAOP_VOLUME: {
        float v = (float)va_arg(args, double);          // 0..1
        info.volume = v <= 0 ? 0 : v >= 1 ? 100 : (int)(v * 100 + 0.5f);
        break;
    }
    case RAOP_METADATA: {
        const char *artist = va_arg(args, char *), *album = va_arg(args, char *), *title = va_arg(args, char *);
        (void)album;
        snprintf(info.title, sizeof(info.title), "%s", title ? title : "");
        snprintf(info.artist, sizeof(info.artist), "%s", artist ? artist : "");
        set_key();
        // The picture often arrives just before the names it belongs to.
        show_art = art && xTaskGetTickCount() - art_time < pdMS_TO_TICKS(3000);
        break;
    }
    case RAOP_ARTWORK: {
        const uint8_t *body = va_arg(args, uint8_t *);
        int length = va_arg(args, int);
        if (!art) art = heap_caps_malloc(ART_LIMIT, MALLOC_CAP_SPIRAM);
        if (art && length > 0 && length <= ART_LIMIT) {
            memcpy(art, body, (size_t)length);
            art_length = (size_t)length;
            art_time = xTaskGetTickCount();
            show_art = true;
        }
        show = false;
        break;
    }
    case RAOP_PROGRESS: {
        int elapsed = va_arg(args, int), duration = va_arg(args, int);
        info.position_ms = elapsed > 0 ? (uint32_t)elapsed : 0;
        info.duration_ms = duration > 0 ? (uint32_t)duration : 0;
        break;
    }
    default:
        show = false;
        break;
    }
    bool stalled = event == RAOP_STALLED, started = event == RAOP_SETUP;
    char key[sizeof(info.track_key)];
    memcpy(key, info.track_key, sizeof(key));
    xSemaphoreGive(guard);
    va_end(args);

    if (stalled) raop_abort(raop);
    // Like any speaker: whoever starts sending takes over.
    if (started && !remote_selected(SRC_AIRPLAY)) app_submit(CMD_SOURCE, SRC_AIRPLAY);
    if (show) publish();
    if (show_art) remote_publish_cover(SRC_AIRPLAY, key, art, art_length);
    return true;
}

static void on_data(const u8_t *data, size_t length, u32_t playtime)
{
    (void)playtime;
    // Blocking here is what paces the receiver to the speaker. When nobody
    // listens (another source is on screen) the sound is dropped.
    xStreamBufferSend(pipe_, data, length, pdMS_TO_TICKS(200));
}

int airplay_read(int16_t *pcm, int max_frames, uint32_t wait_ms)
{
    if (!pipe_) {
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
        return 0;
    }
    size_t n = xStreamBufferReceive(pipe_, pcm, (size_t)max_frames * 4, pdMS_TO_TICKS(wait_ms));
    // Frames are four bytes. A torn one can only follow a reset: finish it.
    while (n % 4) {
        size_t more = xStreamBufferReceive(pipe_, (uint8_t *)pcm + n, 4 - n % 4, pdMS_TO_TICKS(20));
        if (!more) return 0;
        n += more;
    }
    return (int)(n / 4);
}

void airplay_command(command_t cmd)
{
    if (!raop || !session) return;
    raop_event_t event = cmd == CMD_NEXT ? RAOP_NEXT : cmd == CMD_PREV ? RAOP_PREV : RAOP_TOGGLE;
    if (cmd == CMD_NEXT || cmd == CMD_PREV || cmd == CMD_TOGGLE) raop_cmd(raop, event, NULL);
}

// Starts the receiver when an address arrives and again when it changes.
static void task(void *arg)
{
    uint32_t bound = 0;
    bool mdns_up = false;
    (void)arg;
    for (;;) {
        esp_netif_ip_info_t ip = {0};
        esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (net_connected() && netif) esp_netif_get_ip_info(netif, &ip);
        if (ip.ip.addr && ip.ip.addr != bound) {
            if (raop) {
                raop_delete(raop);
                raop = NULL;
            }
            if (!mdns_up) {
                mdns_up = mdns_init() == ESP_OK;
                mdns_hostname_set("p4-music");
                mdns_instance_name_set(speaker);
            }
            uint8_t mac[6] = {0};
            esp_wifi_get_mac(WIFI_IF_STA, mac);
            raop = raop_create(ip.ip.addr, speaker, mac, 0, on_command, on_data);
            bound = raop ? ip.ip.addr : 0;
            ESP_LOGI(TAG, "\"%s\" %s", speaker, raop ? "is on the network" : "could not start");
            xSemaphoreTake(guard, portMAX_DELAY);
            session = false;
            xSemaphoreGive(guard);
            publish();
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void airplay_start(const char *name)
{
    static StaticStreamBuffer_t control;
    uint8_t *storage = heap_caps_malloc(PIPE + 1, MALLOC_CAP_SPIRAM);
    guard = xSemaphoreCreateMutex();
    configASSERT(storage && guard);
    pipe_ = xStreamBufferCreateStatic(PIPE, 4, storage, &control);
    snprintf(speaker, sizeof(speaker), "%s", name);
    info.volume = -1;
    xTaskCreate(task, "airplay", 4096, NULL, 4, NULL);
}
