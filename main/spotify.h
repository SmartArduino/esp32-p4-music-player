// Spotify as a remote: the board plays nothing itself. It shows what the
// account is playing on a phone, a computer or a speaker, and controls it
// through the Spotify Web API. Lyrics come from LRCLIB.
#pragma once
#include "app.h"

#include <stdbool.h>
#include <stddef.h>

// Creates the task. Call once, after NVS and Wi-Fi are initialised.
void spotify_start(void);

// The source is shown on screen or hidden. Spotify is only asked while shown.
void spotify_select(bool on);

// CMD_TOGGLE, CMD_NEXT, CMD_PREV, CMD_SEEK (ms), CMD_VOLUME (0..100).
// Queued, never blocks. The screen changes when Spotify confirms the result.
void spotify_command(command_t cmd, int value);

// Sign-in, driven from the setup web page. Safe to call from the web server.
bool spotify_signed_in(void);
const char *spotify_client_id(void);

// Remembers the client id and writes the address the user has to open.
// The redirect address is fixed: http://127.0.0.1:8888/callback
// A different client id than before signs the old account out.
bool spotify_begin_login(const char *client_id, char *url, size_t url_len);

// pasted: the address the browser ended up at (the page fails to load, that
// is expected) or the bare code. Waits for Spotify's answer, up to half a
// minute. Returns NULL on success or a short message for the user.
const char *spotify_finish_login(const char *pasted);

void spotify_sign_out(void);
