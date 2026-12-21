// Bluetooth LE peripheral that uses the Apple Media Service of the iPhone it
// is paired with. The roles are crossed: the iPhone connects to us, then we
// are the GATT client of a service the iPhone offers to paired accessories.
#include "ams.h"
#include "ams_core.h"
#include "remote.h"
#include "text.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "ams";

#if CONFIG_BT_NIMBLE_ENABLED
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

// Part of the NimBLE store but declared in no header.
void ble_store_config_init(void);

enum {
    MAX_VOLUME_STEPS = 3,       // per CMD_VOLUME: NimBLE runs four GATT procedures at a time
    MAX_RETRIES = 3,            // looking for the service after pairing
    RETRY_MS = 2000,
    START_TIMEOUT_MS = 10000,
    PUBLISH_MS = 500,           // keeps the progress bar moving
    SETTLE_MS = 50,             // a track change arrives as several notifications
};

enum { EV_WAKE, EV_COMMAND, EV_FORGET };
typedef struct { uint8_t type; command_t cmd; int value; } event_t;

typedef enum { STAGE_NONE, STAGE_SECURING, STAGE_DISCOVERING, STAGE_READY, STAGE_NO_SERVICE } stage_t;

// 89D3502B-0F36-433A-8EF4-C502AD55F8DC and its characteristics, low byte first.
static const ble_uuid128_t UUID_SERVICE = BLE_UUID128_INIT(
    0xDC, 0xF8, 0x55, 0xAD, 0x02, 0xC5, 0xF4, 0x8E, 0x3A, 0x43, 0x36, 0x0F, 0x2B, 0x50, 0xD3, 0x89);
static const ble_uuid128_t UUID_REMOTE_COMMAND = BLE_UUID128_INIT(      // 9B3C81D8-57B1-4A8A-B8DF-0E56F7CA51C2
    0xC2, 0x51, 0xCA, 0xF7, 0x56, 0x0E, 0xDF, 0xB8, 0x8A, 0x4A, 0xB1, 0x57, 0xD8, 0x81, 0x3C, 0x9B);
static const ble_uuid128_t UUID_ENTITY_UPDATE = BLE_UUID128_INIT(       // 2F7CABCE-808D-411F-9A0C-BB92BA96C102
    0x02, 0xC1, 0x96, 0xBA, 0x92, 0xBB, 0x0C, 0x9A, 0x1F, 0x41, 0x8D, 0x80, 0xCE, 0xAB, 0x7C, 0x2F);
static const ble_uuid128_t UUID_ENTITY_ATTRIBUTE = BLE_UUID128_INIT(    // C6B2F38C-23AB-46D8-A6AB-A3A870BBD5D7
    0xD7, 0xD5, 0xBB, 0x70, 0xA8, 0xA3, 0xAB, 0xA6, 0xD8, 0x46, 0xAB, 0x23, 0x8C, 0xF3, 0xB2, 0xC6);

static char name[32];
static QueueHandle_t queue;
static volatile bool selected, synced, failed;
static uint32_t started_ms;
static uint8_t own_addr_type;

// Shared between the NimBLE host task and ours.
static SemaphoreHandle_t mutex;
static ams_state_t media;
static stage_t stage;
static uint16_t conn = BLE_HS_CONN_HANDLE_NONE;
static bool rejected;                   // the last pairing attempt failed

// Only touched by the NimBLE host task.
static struct {
    uint16_t start, end;                // the service
    uint16_t remote, remote_cccd, entity, entity_cccd, attribute;
    uint16_t changed;                   // Service Changed of the iPhone's GATT service
} handle;
static uint32_t generation;             // bumped to make callbacks of an older discovery stop
static int step, retries;
static bool watching;                   // asked for Service Changed on this connection
static struct ble_npl_callout retry;
static uint8_t packet[3 + 512];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void lock(void)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(mutex);
}

static void wake(void)
{
    event_t e = {EV_WAKE, 0, 0};
    xQueueSend(queue, &e, 0);           // when full, the task is about to look anyway
}

static void set_stage(stage_t to)
{
    lock();
    stage = to;
    unlock();
    wake();
}

static void *ticket(void)
{
    return (void *)(uintptr_t)generation;
}

static bool stale(void *arg)
{
    return (uintptr_t)arg != generation;
}

// ---- Finding the service and subscribing. All of it runs on the host task.

static int on_changed_characteristic(uint16_t c, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr,
                                     void *arg)
{
    static const uint8_t indicate[2] = {2, 0};
    (void)arg;
    if (!error->status) {
        handle.changed = chr->val_handle;
    } else if (error->status == BLE_HS_EDONE && handle.changed) {
        // Its only descriptor is the client configuration, right after the value.
        ble_gattc_write_flat(c, handle.changed + 1, indicate, sizeof(indicate), NULL, NULL);
    }
    return 0;
}

// The iPhone shows AMS only to paired devices and says so with a Service
// Changed indication, which it only sends to those who asked for it.
static void watch_changes(uint16_t c)
{
    if (watching) return;
    watching = !ble_gattc_disc_chrs_by_uuid(c, 1, 0xFFFF, BLE_UUID16_DECLARE(BLE_SVC_GATT_CHR_SERVICE_CHANGED_UUID16),
                                            on_changed_characteristic, NULL);
}

static void rediscover_in(uint32_t ms)
{
    ble_npl_callout_reset(&retry, ble_npl_time_ms_to_ticks32(ms));
}

static void give_up(uint16_t c, const char *why, int rc)
{
    ESP_LOGW(TAG, "%s (%d)", why, rc);
    watch_changes(c);
    if (retries < MAX_RETRIES) {
        retries++;
        rediscover_in(RETRY_MS);
    } else {
        set_stage(STAGE_NO_SERVICE);
    }
}

static void subscribe(uint16_t c);

static int on_written(uint16_t c, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    (void)attr;
    if (stale(arg)) return 0;
    if (error->status) {
        give_up(c, "Subscribing failed", error->status);
    } else {
        step++;
        subscribe(c);
    }
    return 0;
}

// Notifications on, then the list of attributes we want for each entity.
static void subscribe(uint16_t c)
{
    static const uint8_t notify[2] = {1, 0};
    uint8_t list[8];
    int rc;
    switch (step) {
    case 0:
        rc = ble_gattc_write_flat(c, handle.entity_cccd, notify, sizeof(notify), on_written, ticket());
        break;
    case 1:
        rc = ble_gattc_write_flat(c, handle.remote_cccd, notify, sizeof(notify), on_written, ticket());
        break;
    case 2:
    case 3:
        rc = ble_gattc_write_flat(c, handle.entity, list,
                                  (uint16_t)ams_subscription(step == 2 ? AMS_ENTITY_PLAYER : AMS_ENTITY_TRACK, list,
                                                             sizeof(list)),
                                  on_written, ticket());
        break;
    default:
        ESP_LOGI(TAG, "Subscribed to the iPhone's media service");
        retries = 0;
        watch_changes(c);
        set_stage(STAGE_READY);
        return;
    }
    if (rc) give_up(c, "Write did not start", rc);
}

static int on_descriptor(uint16_t c, const struct ble_gatt_error *error, uint16_t chr_val_handle,
                         const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)chr_val_handle;
    if (stale(arg)) return BLE_HS_EDONE;
    if (!error->status) {
        // The whole service is listed in one go. A client configuration
        // descriptor belongs to the nearest characteristic before it.
        if (ble_uuid_u16(&dsc->uuid.u) != BLE_GATT_DSC_CLT_CFG_UUID16) return 0;
        const uint16_t values[] = {handle.remote, handle.entity, handle.attribute};
        uint16_t owner = 0;
        for (int i = 0; i < 3; i++) {
            if (values[i] < dsc->handle && values[i] > owner) owner = values[i];
        }
        if (owner == handle.remote) handle.remote_cccd = dsc->handle;
        else if (owner == handle.entity) handle.entity_cccd = dsc->handle;
        return 0;
    }
    if (error->status != BLE_HS_EDONE || !handle.remote_cccd || !handle.entity_cccd) {
        give_up(c, "Media service descriptors not found", error->status);
    } else {
        step = 0;
        subscribe(c);
    }
    return 0;
}

static int on_characteristic(uint16_t c, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr, void *arg)
{
    if (stale(arg)) return BLE_HS_EDONE;
    if (!error->status) {
        if (!ble_uuid_cmp(&chr->uuid.u, &UUID_REMOTE_COMMAND.u)) handle.remote = chr->val_handle;
        else if (!ble_uuid_cmp(&chr->uuid.u, &UUID_ENTITY_UPDATE.u)) handle.entity = chr->val_handle;
        else if (!ble_uuid_cmp(&chr->uuid.u, &UUID_ENTITY_ATTRIBUTE.u)) handle.attribute = chr->val_handle;
        return 0;
    }
    int rc = error->status;
    if (rc == BLE_HS_EDONE && handle.remote && handle.entity) {
        rc = ble_gattc_disc_all_dscs(c, handle.start, handle.end, on_descriptor, ticket());
        if (!rc) return 0;
    }
    give_up(c, "Media service characteristics not found", rc);
    return 0;
}

static int on_service(uint16_t c, const struct ble_gatt_error *error, const struct ble_gatt_svc *service, void *arg)
{
    if (stale(arg)) return BLE_HS_EDONE;
    if (!error->status) {
        handle.start = service->start_handle;
        handle.end = service->end_handle;
        return 0;
    }
    int rc = error->status;
    if (rc == BLE_HS_EDONE && handle.start) {
        rc = ble_gattc_disc_all_chrs(c, handle.start, handle.end, on_characteristic, ticket());
        if (!rc) return 0;
    }
    // Normal for a moment right after pairing, and for anything that is not an iPhone or iPad.
    give_up(c, "No media service on this device", rc);
    return 0;
}

static void discover(uint16_t c)
{
    uint16_t changed = handle.changed;
    generation++;
    memset(&handle, 0, sizeof(handle));
    handle.changed = changed;
    set_stage(STAGE_DISCOVERING);
    int rc = ble_gattc_disc_svc_by_uuid(c, &UUID_SERVICE.u, on_service, ticket());
    if (rc) give_up(c, "Discovery did not start", rc);
}

static void on_retry(struct ble_npl_event *ev)
{
    (void)ev;
    lock();
    uint16_t c = conn;
    bool wanted = stage == STAGE_DISCOVERING || stage == STAGE_READY || stage == STAGE_NO_SERVICE;
    unlock();
    if (c != BLE_HS_CONN_HANDLE_NONE && wanted) discover(c);
}

// ---- Connection events, on the host task.

static void forget_link(void)
{
    generation++;
    memset(&handle, 0, sizeof(handle));
    retries = 0;
    watching = false;
    ble_npl_callout_stop(&retry);
    lock();
    conn = BLE_HS_CONN_HANDLE_NONE;
    stage = STAGE_NONE;
    ams_reset(&media);
    unlock();
    wake();
}

static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    struct ble_gap_conn_desc desc;
    uint16_t length = 0;
    int rc;
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status) {
            wake();                     // advertise again
            return 0;
        }
        forget_link();
        lock();
        conn = event->connect.conn_handle;
        stage = STAGE_SECURING;
        unlock();
        // AMS needs an encrypted link. This asks a new iPhone to pair and a
        // known one to turn encryption back on with the stored key.
        rc = ble_gap_security_initiate(event->connect.conn_handle);
        if (rc && rc != BLE_HS_EALREADY) {
            ESP_LOGW(TAG, "Security did not start (%d)", rc);
            ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "Disconnected (%d)", event->disconnect.reason);
        forget_link();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        wake();
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        if (!event->enc_change.status) {
            lock();
            rejected = false;
            unlock();
            retries = 0;
            ble_gattc_exchange_mtu(event->enc_change.conn_handle, NULL, NULL);     // short packets cut the titles
            discover(event->enc_change.conn_handle);
            return 0;
        }
        ESP_LOGW(TAG, "Pairing or encryption failed (%d)", event->enc_change.status);
        // The user declined, or one side lost its key. Start from nothing next
        // time, unless the link merely dropped in the middle.
        if (event->enc_change.status != BLE_HS_ENOTCONN && event->enc_change.status != BLE_HS_ETIMEOUT &&
            !ble_gap_conn_find(event->enc_change.conn_handle, &desc)) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        lock();
        rejected = true;
        unlock();
        ble_gap_terminate(event->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        wake();
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // The iPhone has forgotten us and pairs again: drop our old key too.
        if (!ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc)) ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_NOTIFY_RX:
        if (handle.changed && event->notify_rx.attr_handle == handle.changed) {
            ESP_LOGI(TAG, "The iPhone's services changed");
            retries = 0;
            rediscover_in(300);
            return 0;
        }
        if (!handle.entity || (event->notify_rx.attr_handle != handle.entity &&
                               event->notify_rx.attr_handle != handle.remote)) return 0;
        if (ble_hs_mbuf_to_flat(event->notify_rx.om, packet, sizeof(packet), &length)) return 0;
        lock();
        if (event->notify_rx.attr_handle == handle.entity) ams_update(&media, packet, length, now_ms());
        else ams_commands(&media, packet, length);
        unlock();
        wake();
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %d", event->mtu.value);
        return 0;
    }
    return 0;
}

static void on_reset(int reason)
{
    ESP_LOGE(TAG, "Bluetooth host reset (%d)", reason);
    synced = false;
    forget_link();
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (!rc) rc = ble_hs_id_infer_auto(0, &own_addr_type);
    if (rc) {
        ESP_LOGE(TAG, "No Bluetooth address (%d)", rc);
        failed = true;
    } else {
        synced = true;
    }
    wake();
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// ---- Our task: advertising, commands and what the screen shows.

// Flags and the service we are looking for fill 21 of the 31 bytes. iOS lists
// accessories that solicit AMS under Settings → Bluetooth. The full name goes
// into the scan response, and into the advertisement as far as it fits.
static void advertise(void)
{
    uint8_t adv[31] = {2, 0x01, 0x06, 17, 0x15}, rsp[31];
    size_t used = 5, length = strlen(name), part = length > 8 ? 8 : length;
    while (part && part < length && ((uint8_t)name[part] & 0xC0) == 0x80) part--;      // not inside a character
    memcpy(adv + used, UUID_SERVICE.value, 16);
    used += 16;
    if (part) {
        adv[used++] = (uint8_t)(part + 1);
        adv[used++] = part == length ? 0x09 : 0x08;         // complete or shortened name
        memcpy(adv + used, name, part);
        used += part;
    }
    length = length > sizeof(rsp) - 2 ? sizeof(rsp) - 2 : length;
    while (length && ((uint8_t)name[length] & 0xC0) == 0x80) length--;
    rsp[0] = (uint8_t)(length + 1);
    rsp[1] = 0x09;
    memcpy(rsp + 2, name, length);

    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN};
    int rc = ble_gap_adv_set_data(adv, (int)used);
    if (!rc) rc = ble_gap_adv_rsp_set_data(rsp, (int)length + 2);
    if (!rc) rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &params, on_gap_event, NULL);
    if (rc && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "Advertising did not start (%d)", rc);
}

// Makes the radio match what is selected. Safe to repeat.
static void apply(void)
{
    if (!synced) return;
    lock();
    uint16_t c = conn;
    unlock();
    if (!selected) {
        if (ble_gap_adv_active()) ble_gap_adv_stop();
        if (c != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    } else if (c == BLE_HS_CONN_HANDLE_NONE && !ble_gap_adv_active()) {
        advertise();
    }
}

static void remote_send(ams_command_t command, int times)
{
    lock();
    int id = ams_remote_id(&media, command);
    uint16_t c = conn, to = stage == STAGE_READY ? handle.remote : 0;
    unlock();
    if (id < 0 || !to) return;
    uint8_t byte = (uint8_t)id;
    for (int i = 0; i < times; i++) {
        int rc = ble_gattc_write_flat(c, to, &byte, 1, NULL, NULL);
        if (rc) {
            ESP_LOGW(TAG, "Command %d not sent (%d)", id, rc);
            break;
        }
    }
}

static void command(command_t cmd, int value)
{
    int steps;
    switch (cmd) {
    case CMD_TOGGLE:
        remote_send(AMS_TOGGLE, 1);
        break;
    case CMD_NEXT:
        remote_send(AMS_NEXT, 1);
        break;
    case CMD_PREV:
        remote_send(AMS_PREVIOUS, 1);
        break;
    case CMD_VOLUME:
        lock();
        steps = stage == STAGE_READY ? ams_volume_plan(&media, value, MAX_VOLUME_STEPS, now_ms()) : 0;
        unlock();
        if (steps) remote_send(steps > 0 ? AMS_VOLUME_UP : AMS_VOLUME_DOWN, steps > 0 ? steps : -steps);
        break;
    default:
        break;
    }
}

static void describe(remote_info_t *info)
{
    _Static_assert(sizeof(info->device) == sizeof(media.player) && sizeof(info->title) == sizeof(media.title) &&
                   sizeof(info->artist) == sizeof(media.artist), "copied with memcpy below");
    memset(info, 0, sizeof(*info));         // seekable stays false: AMS cannot seek
    info->volume = -1;
    snprintf(info->device, sizeof(info->device), "iPhone");
    if (failed || (!synced && now_ms() - started_ms > START_TIMEOUT_MS)) {
        snprintf(info->status, sizeof(info->status), "蓝牙启动失败");
        return;
    }
    lock();
    if (stage == STAGE_READY) {
        if (media.player[0]) memcpy(info->device, media.player, sizeof(info->device));
        info->volume = ams_volume(&media);
        if (!media.title[0] && !ams_playing(&media)) {
            snprintf(info->status, sizeof(info->status), "在 iPhone 上开始播放音乐");
        } else {
            info->state = ams_playing(&media) ? PLAYING : PAUSED;
            memcpy(info->title, media.title, sizeof(info->title));
            memcpy(info->artist, media.artist, sizeof(info->artist));
            info->position_ms = ams_position(&media, now_ms());
            info->duration_ms = media.duration_ms;
            ams_track_key(&media, info->track_key, sizeof(info->track_key));
        }
    } else if (stage == STAGE_NO_SERVICE) {
        snprintf(info->status, sizeof(info->status), "这台设备没有媒体控制服务\n请用 iPhone 或 iPad 连接");
    } else if (stage != STAGE_NONE) {
        snprintf(info->status, sizeof(info->status), "正在连接 iPhone…\n如果 iPhone 询问，请点“配对”");
    } else if (rejected) {
        snprintf(info->status, sizeof(info->status),
                 "配对没有完成\n在 iPhone 的 设置 → 蓝牙 里忽略“%.31s”后重新连接", name);
    } else {
        snprintf(info->status, sizeof(info->status), "在 iPhone 的 设置 → 蓝牙 里连接“%.31s”", name);
    }
    unlock();
}

static bool start_bluetooth(void)
{
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init: %s", esp_err_to_name(err));
        return false;
    }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    // "Just works" pairing: the board has nothing to type or compare a code on.
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    // The identity key lets us recognise the iPhone behind its changing address.
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set(name);
    ble_store_config_init();
    ble_npl_callout_init(&retry, nimble_port_get_dflt_eventq(), on_retry, NULL);
    nimble_port_freertos_init(host_task);
    return true;
}

static void task(void *arg)
{
    static remote_info_t info, shown;
    bool was_selected = false;
    event_t e;
    (void)arg;
    started_ms = now_ms();
    if (!start_bluetooth()) failed = true;
    for (;;) {
        // Without the source on screen there is nothing to do until an event.
        TickType_t wait = selected ? pdMS_TO_TICKS(PUBLISH_MS) : portMAX_DELAY;
        for (int burst = 0; burst < 20 && xQueueReceive(queue, &e, wait) == pdTRUE; burst++) {
            if (e.type == EV_COMMAND) {
                command(e.cmd, e.value);
            } else if (e.type == EV_FORGET && synced) {
                ESP_LOGI(TAG, "Forgetting all paired phones");
                ble_store_clear();
                lock();
                uint16_t c = conn;
                unlock();
                if (c != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
            }
            wait = pdMS_TO_TICKS(SETTLE_MS);
        }
        apply();
        bool on = selected;
        if (on) {
            describe(&info);
            // Position moves while playing, so this is every PUBLISH_MS then
            // and only on a change otherwise.
            if (!was_selected || memcmp(&info, &shown, sizeof(info))) {
                memcpy(&shown, &info, sizeof(shown));
                remote_publish(SRC_IPHONE, &info);
            }
        }
        was_selected = on;
    }
}

void ams_start(const char *device_name)
{
    if (queue) return;
    text_from_utf8((const uint8_t *)device_name, strlen(device_name), name, sizeof(name));
    mutex = xSemaphoreCreateMutex();
    QueueHandle_t q = xQueueCreate(16, sizeof(event_t));
    configASSERT(mutex && q);
    ams_reset(&media);
    queue = q;
    xTaskCreate(task, "ams", 4096, NULL, 4, NULL);
}

static void post(uint8_t type, command_t cmd, int value)
{
    event_t e = {type, cmd, value};
    if (queue) xQueueSend(queue, &e, 0);
}

void ams_select(bool on)
{
    selected = on;
    post(EV_WAKE, 0, 0);
}

void ams_command(command_t cmd, int value)
{
    post(EV_COMMAND, cmd, value);
}

void ams_forget(void)
{
    post(EV_FORGET, 0, 0);
}

#else   // Built without Bluetooth: the source stays empty.

void ams_start(const char *device_name)
{
    (void)device_name;
    ESP_LOGW(TAG, "CONFIG_BT_NIMBLE_ENABLED is off");
}

void ams_select(bool on)
{
    (void)on;
}

void ams_command(command_t cmd, int value)
{
    (void)cmd;
    (void)value;
}

void ams_forget(void)
{
}

#endif
