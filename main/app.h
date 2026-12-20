// State shared between the player task and the LVGL user interface.
#pragma once
#include "library.h"
#include "lrc.h"

#include <stdbool.h>
#include <stdint.h>

enum { COVER_SIZE = 280, SCREEN_WIDTH = 480, SCREEN_HEIGHT = 854 };

typedef enum { STOPPED, PLAYING, PAUSED } play_state_t;
typedef enum { MODE_ORDER, MODE_REPEAT_ONE, MODE_SHUFFLE, MODE_COUNT } play_mode_t;
typedef enum { CMD_PLAY, CMD_TOGGLE, CMD_NEXT, CMD_PREV, CMD_SEEK, CMD_VOLUME, CMD_MODE, CMD_RESCAN } command_t;

// The LVGL task owns this state. The player publishes changes while holding
// the LVGL lock, so UI callbacks can read it without further locking.
typedef struct {
    library_t lib;
    bool card;                  // card mounted and scanned
    bool busy;                  // scanning
    char message[96];           // what went wrong, empty when fine
    uint32_t revision;          // bumped when the library changes

    int track;                  // index into lib, -1 when nothing is loaded
    play_state_t state;
    play_mode_t mode;
    int volume;                 // 0..100
    uint32_t position_ms, duration_ms;
    char title[128], artist[96], detail[48];
    lrc_t lrc;
    bool has_cover;
    uint16_t cover[COVER_SIZE * COVER_SIZE];    // RGB565
    uint32_t session;           // bumped when the loaded track changes
} view_t;

void ui_start(view_t *view);

// Queues a command for the player. Safe to call from LVGL callbacks.
// value: track index for CMD_PLAY, ms for CMD_SEEK, 0..100 for CMD_VOLUME.
void app_submit(command_t cmd, int value);
