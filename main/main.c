#include "airplay.h"
#include "ams.h"
#include "app.h"
#include "board.h"
#include "net.h"
#include "player.h"
#include "spotify.h"
#include "web.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"

static const char *TAG = "music";

// What phones list for AirPlay and Bluetooth.
#define DEVICE_NAME "P4 Music"

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(board_init());

    view_t *view = heap_caps_calloc(1, sizeof(*view), MALLOC_CAP_SPIRAM);
    ESP_ERROR_CHECK(view ? ESP_OK : ESP_ERR_NO_MEM);
    view->track = -1;
    view->volume = 50;
    view->busy = true;
    board_lock(0);
    ui_start(view);
    board_unlock();
    player_start(view);

    // Everything below needs the radio. Without it the board is still a
    // TF card player, and the other sources say why they are unavailable.
    if (net_start()) {
        airplay_start(DEVICE_NAME);
        spotify_start();
        ams_start(DEVICE_NAME);
        web_start();
    }
    ESP_LOGI(TAG, "Started, free heap %u, PSRAM %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
