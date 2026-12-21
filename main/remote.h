// How a remote source (Spotify, an iPhone over Bluetooth) shows what is playing
// elsewhere. The functions are implemented in player.c and may be called from
// any task. Nothing is shown unless the source is the one on screen.
#pragma once
#include "app.h"

#include <stddef.h>

typedef struct {
    play_state_t state;
    char title[128], artist[96];
    char device[64];            // where the sound comes out, "客厅音箱" or "iPhone"
    uint32_t position_ms, duration_ms;  // duration 0 when unknown
    int volume;                 // 0..100, -1 when the source does not report it
    bool seekable;
    char track_key[96];         // changes when the track changes, empty when nothing plays
    char status[160];           // why there is nothing to show (not signed in, no
                                // active device, offline). Empty when fine.
} remote_info_t;

// True while this source is the one selected on screen.
bool remote_selected(source_t source);

// Replaces what the screen shows for this source. A new track_key clears the
// cover and the lyrics of the previous track.
void remote_publish(source_t source, const remote_info_t *info);

// Cover and lyrics arrive later. They are dropped unless track_key still
// matches the last published track. jpeg is a whole JPEG file. lrc is LRC text.
void remote_publish_cover(source_t source, const char *track_key, const uint8_t *jpeg, size_t length);
void remote_publish_lyrics(source_t source, const char *track_key, const char *lrc, size_t length);
