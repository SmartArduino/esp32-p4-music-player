#include "board.h"
#include "app.h"

#include "driver/gpio.h"
#include "esp_board_manager_includes.h"
#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_lvgl_port.h"

static const char *TAG = "board";
static esp_codec_dev_handle_t dac;
static int open_rate, volume = 50;
static bool mounted;

bool board_lock(uint32_t timeout_ms)
{
    return lvgl_port_lock(timeout_ms);
}

void board_unlock(void)
{
    lvgl_port_unlock();
}

static esp_err_t start_device(const char *name, void **handle)
{
    ESP_RETURN_ON_ERROR(esp_board_device_init(name), TAG, "Init %s", name);
    ESP_RETURN_ON_ERROR(esp_board_device_get_handle(name, handle), TAG, "Get %s", name);
    ESP_RETURN_ON_FALSE(*handle, ESP_ERR_INVALID_STATE, TAG, "Missing %s handle", name);
    return ESP_OK;
}

static esp_err_t attach_display(dev_display_lcd_handles_t *lcd, dev_lcd_touch_handles_t *touch)
{
    // The ST7102 panel is portrait, the UI is drawn in its native orientation.
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = lcd->io_handle,
        .panel_handle = lcd->panel_handle,
        .hres = SCREEN_WIDTH,
        .vres = SCREEN_HEIGHT,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .buffer_size = SCREEN_WIDTH * 100,
        .double_buffer = true,
    };
    const lvgl_port_display_dsi_cfg_t dsi_cfg = {0};
    lv_display_t *display = lvgl_port_add_disp_dsi(&display_cfg, &dsi_cfg);
    ESP_RETURN_ON_FALSE(display, ESP_FAIL, TAG, "DSI display registration failed");
    const lvgl_port_touch_cfg_t touch_cfg = {
        .disp = display,
        .handle = touch->touch_handle,
    };
    ESP_RETURN_ON_FALSE(lvgl_port_add_touch(&touch_cfg), ESP_FAIL, TAG, "Touch registration failed");
    return ESP_OK;
}

esp_err_t board_init(void)
{
    // The ESPP4-A board definition owns panel reset, MIPI LDO and touch I2C.
    periph_gpio_handle_t *backlight;
    dev_display_lcd_handles_t *lcd;
    dev_lcd_touch_handles_t *touch;
    ESP_RETURN_ON_ERROR(start_device(ESP_BOARD_DEVICE_NAME_LCD_BRIGHTNESS, (void **)&backlight), TAG, "Backlight");
    ESP_RETURN_ON_ERROR(start_device(ESP_BOARD_DEVICE_NAME_DISPLAY_LCD, (void **)&lcd), TAG, "ST7102");
    ESP_RETURN_ON_ERROR(start_device(ESP_BOARD_DEVICE_NAME_LCD_TOUCH, (void **)&touch), TAG, "ST7123");

    lvgl_port_cfg_t cfg = ESP_LVGL_PORT_INIT_CONFIG();
    cfg.task_stack = 16384;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&cfg), TAG, "LVGL init failed");
    ESP_RETURN_ON_FALSE(board_lock(0), ESP_ERR_TIMEOUT, TAG, "LVGL lock failed");
    esp_err_t err = attach_display(lcd, touch);
    board_unlock();
    ESP_RETURN_ON_ERROR(err, TAG, "LVGL setup failed");
    ESP_RETURN_ON_ERROR(gpio_set_level(backlight->gpio_num, 1), TAG, "Backlight enable failed");

    // The screen stays usable without sound, playback then reports the error.
    dev_audio_codec_handles_t *codec = NULL;
    if (start_device(ESP_BOARD_DEVICE_NAME_AUDIO_DAC, (void **)&codec) == ESP_OK) dac = codec->codec_dev;
    else ESP_LOGE(TAG, "ES8311 not available");
    ESP_LOGI(TAG, "ESPP4-A ready (%dx%d)", SCREEN_WIDTH, SCREEN_HEIGHT);
    return ESP_OK;
}

esp_err_t board_audio_open(int rate)
{
    if (!dac) return ESP_ERR_INVALID_STATE;
    if (open_rate == rate) return ESP_OK;
    board_audio_close();
    // Same frame layout as the ESPP4-A audio example: two 16-bit channels.
    esp_codec_dev_sample_info_t format = {
        .bits_per_sample = 16,
        .channel = 2,
        .channel_mask = 0x03,
        .sample_rate = (uint32_t)rate,
    };
    if (esp_codec_dev_open(dac, &format) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "ES8311 rejected %d Hz", rate);
        return ESP_FAIL;
    }
    open_rate = rate;
    esp_codec_dev_set_out_vol(dac, volume);
    return ESP_OK;
}

esp_err_t board_audio_write(const int16_t *frames, int count)
{
    if (!open_rate) return ESP_ERR_INVALID_STATE;
    return esp_codec_dev_write(dac, (void *)frames, count * 4) == ESP_CODEC_DEV_OK ? ESP_OK : ESP_FAIL;
}

void board_audio_volume(int percent)
{
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    if (open_rate) esp_codec_dev_set_out_vol(dac, volume);
}

void board_audio_close(void)
{
    if (open_rate) esp_codec_dev_close(dac);
    open_rate = 0;
}

esp_err_t board_sd_mount(void)
{
    if (mounted) return ESP_OK;
    esp_err_t err = esp_board_device_init(ESP_BOARD_DEVICE_NAME_FS_SDCARD);
    mounted = err == ESP_OK;
    return err;
}

void board_sd_unmount(void)
{
    // Also after a failed mount, so the next attempt starts from power-up.
    esp_board_device_deinit(ESP_BOARD_DEVICE_NAME_FS_SDCARD);
    mounted = false;
}
