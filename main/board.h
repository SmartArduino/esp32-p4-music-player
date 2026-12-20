// ESPP4-A DevKit glue: screen, touch, ES8311 speaker output and the TF card.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define BOARD_SD_ROOT "/sdcard"

// Call once at boot, before creating the UI. Starts the screen, touch and DAC.
esp_err_t board_init(void);

// Hold this lock for LVGL calls outside LVGL callbacks. Zero waits indefinitely.
bool board_lock(uint32_t timeout_ms);
void board_unlock(void);

// Speaker output takes 16-bit stereo frames at the rate given to board_audio_open.
esp_err_t board_audio_open(int rate);
esp_err_t board_audio_write(const int16_t *frames, int count);
void board_audio_volume(int percent);
void board_audio_close(void);

// Mounts the card at BOARD_SD_ROOT. Never formats it.
esp_err_t board_sd_mount(void);
void board_sd_unmount(void);
