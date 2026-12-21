// Internet radio: MP3 stations over HTTP or HTTPS.
#pragma once
#include "stream.h"

typedef enum { RADIO_IDLE, RADIO_CONNECTING, RADIO_BUFFERING, RADIO_PLAYING, RADIO_FAILED } radio_state_t;

// The built-in stations followed by those in a station file on the card.
// Pass NULL when there is no card. Returns the count.
int radio_stations(const char *file, station_t *out, int max);

// Starts fetching a station in the background. Any earlier one is dropped.
void radio_open(const char *url);
void radio_close(void);

radio_state_t radio_state(void);
// Why the station failed, in words for the screen.
const char *radio_error(void);

// Decodes what has arrived. Returns stereo frames (pcm must hold 1152), or 0
// when there is nothing to play right now. Never blocks for long.
int radio_read(int16_t *pcm, int *rate, int *kbps);

// Copies the station's current "now playing" text. True when it changed
// since the last call.
bool radio_title(char *text, size_t length);
