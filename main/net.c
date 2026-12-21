// Wi-Fi station. The network is chosen on the touch screen and kept in NVS.
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "net.h"

static const char *TAG = "net";

static volatile bool s_connected;
static volatile bool s_scanning;
static bool s_ready;
static char s_ip[16];
static char s_ssid[33];
static char s_password[65];

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        s_ip[0] = '\0';
        if (s_ssid[0] && !s_scanning) {
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        esp_ip4addr_ntoa(&e->ip_info.ip, s_ip, sizeof(s_ip));
        s_connected = true;
        ESP_LOGI(TAG, "connected to %s, address %s", s_ssid, s_ip);
    }
}

bool net_ready(void) { return s_ready; }
bool net_connected(void) { return s_connected; }
const char *net_ip(void) { return s_ip; }
const char *net_ssid(void) { return s_ssid; }

static void apply_and_connect(void)
{
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, s_ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, s_password, sizeof(cfg.sta.password));
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    esp_wifi_connect();
}

bool net_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL, NULL));

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init);
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wireless module did not start: %s", esp_err_to_name(err));
        return false;
    }
    esp_wifi_set_ps(WIFI_PS_NONE);
    s_ready = true;

    nvs_handle_t nvs;
    if (nvs_open("net", NVS_READONLY, &nvs) == ESP_OK) {
        size_t n = sizeof(s_ssid);
        if (nvs_get_str(nvs, "ssid", s_ssid, &n) != ESP_OK) {
            s_ssid[0] = '\0';
        }
        n = sizeof(s_password);
        if (nvs_get_str(nvs, "pass", s_password, &n) != ESP_OK) {
            s_password[0] = '\0';
        }
        nvs_close(nvs);
    }
    if (s_ssid[0]) {
        apply_and_connect();
    } else {
        ESP_LOGI(TAG, "no network chosen yet");
    }
    return true;
}

static int scan(net_ap_t *out, int max)
{
    static wifi_ap_record_t records[32];
    if (!s_ready) {
        return 0;
    }
    /* A scan cannot run while the driver is busy retrying a connection. */
    s_scanning = true;
    if (!s_connected) {
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    uint16_t num = sizeof(records) / sizeof(records[0]);
    esp_err_t err = esp_wifi_scan_start(NULL, true);
    if (err == ESP_OK) {
        err = esp_wifi_scan_get_ap_records(&num, records);
    }
    s_scanning = false;
    if (!s_connected && s_ssid[0]) {
        esp_wifi_connect();
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
        return 0;
    }
    int count = 0;
    for (int i = 0; i < num && count < max; i++) {
        if (records[i].ssid[0] == '\0') {
            continue;       /* hidden */
        }
        bool seen = false;  /* one row per network name, strongest first */
        for (int j = 0; j < count; j++) {
            seen |= strcmp(out[j].ssid, (const char *)records[i].ssid) == 0;
        }
        if (seen) {
            continue;
        }
        strlcpy(out[count].ssid, (const char *)records[i].ssid, sizeof(out[count].ssid));
        out[count].rssi = records[i].rssi;
        out[count].channel = records[i].primary;
        out[count].secure = records[i].authmode != WIFI_AUTH_OPEN;
        count++;
    }
    return count;
}

void net_join(const char *ssid, const char *password)
{
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    strlcpy(s_password, password ? password : "", sizeof(s_password));
    nvs_handle_t nvs;
    if (nvs_open("net", NVS_READWRITE, &nvs) == ESP_OK) {
        nvs_set_str(nvs, "ssid", s_ssid);
        nvs_set_str(nvs, "pass", s_password);
        nvs_commit(nvs);
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "joining %s", s_ssid);
    if (s_ready) {
        s_connected = false;
        esp_wifi_disconnect();
        apply_and_connect();
    }
}

enum { SCAN_MAX = 24 };
static net_ap_t found[SCAN_MAX];
static volatile int found_count = -1;       // -1 while searching
static volatile bool search_running;

static void scan_task(void *arg)
{
    (void)arg;
    int count = scan(found, SCAN_MAX);
    found_count = count;
    search_running = false;
    vTaskDelete(NULL);
}

bool net_scan_begin(void)
{
    if (!s_ready) return false;
    if (search_running) return true;
    search_running = true;
    found_count = -1;
    if (xTaskCreate(scan_task, "scan", 4096, NULL, 4, NULL) != pdPASS) search_running = false;
    return search_running;
}

int net_scan_result(net_ap_t *out, int max)
{
    int count = found_count;
    if (search_running || count < 0) return search_running ? -1 : 0;
    if (count > max) count = max;
    memcpy(out, found, (size_t)count * sizeof(net_ap_t));
    return count;
}
