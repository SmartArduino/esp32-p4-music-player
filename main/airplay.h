// AirPlay 1 receiver: an iPhone, iPad or Mac sends its sound to the board.
#pragma once
#include "app.h"

#include <stddef.h>

enum { AIRPLAY_RATE = 44100 };

// Announces the speaker on the network once Wi-Fi is up. Call once.
void airplay_start(const char *name);

// Takes up to max_frames stereo frames the sender has delivered, waiting at
// most wait_ms for the first one. Called by the player task only.
int airplay_read(int16_t *pcm, int max_frames, uint32_t wait_ms);

// Play, pause, next and previous are passed back to the sending device.
void airplay_command(command_t cmd);

// Says what the screen should show. Call when the source is selected.
void airplay_refresh(void);
