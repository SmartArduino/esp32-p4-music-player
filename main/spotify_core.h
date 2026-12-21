// The parts of the Spotify remote that need neither a network nor ESP-IDF:
// PKCE, building requests and reading answers. Tested on the host.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    SPOTIFY_VERIFIER_BYTES = 32,    // random bytes behind a 43 character verifier
    SPOTIFY_VERIFIER_SIZE = 44,
    SPOTIFY_CHALLENGE_SIZE = 44,
    SPOTIFY_CODE_SIZE = 1024,
    SPOTIFY_ACCESS_SIZE = 1024,
    SPOTIFY_REFRESH_SIZE = 512,
    SPOTIFY_COVER_WIDTH = 280,      // the size the screen draws covers at
};

// What GET /v1/me/player says, reduced to what the screen needs.
typedef struct {
    bool active;                // false when no device is playing or paused
    bool has_track;             // false between tracks, in private sessions, during ads
    bool is_playing;
    bool is_episode;            // a podcast: artist holds the show, there are no lyrics
    bool is_ad;
    bool supports_volume;
    char title[128];
    char artist[96];            // all artists joined with "、"
    char first_artist[96];      // what lyric databases index by
    char device[64];
    int volume;                 // 0..100, -1 when the device does not report it
    uint32_t progress_ms, duration_ms;
    char track_id[96];
    char image[256];            // cover URL, empty when there is none
} spotify_state_t;

typedef struct {
    char access[SPOTIFY_ACCESS_SIZE];
    char refresh[SPOTIFY_REFRESH_SIZE];     // empty when the server keeps the old one
    int expires_in;                         // seconds
} spotify_token_t;

typedef enum { SPOTIFY_PASTE_CODE, SPOTIFY_PASTE_ERROR, SPOTIFY_PASTE_NOTHING } spotify_paste_t;

void spotify_sha256(const uint8_t *data, size_t size, uint8_t digest[32]);

// Base64 with the URL alphabet and no padding. Returns the length written
// before the NUL, 0 when cap is too small.
size_t spotify_base64url(const uint8_t *data, size_t size, char *out, size_t cap);

// Percent-encodes everything outside the RFC 3986 unreserved set.
// All builders below return false, and an empty string, when cap is too small.
bool spotify_urlencode(const char *in, char *out, size_t cap);

// random: SPOTIFY_VERIFIER_BYTES bytes from a real random source.
bool spotify_pkce_verifier(const uint8_t *random, size_t size, char *out, size_t cap);
bool spotify_pkce_challenge(const char *verifier, char *out, size_t cap);

bool spotify_authorize_url(const char *client_id, const char *redirect, const char *challenge,
                           char *out, size_t cap);

// Finds the authorisation code in what the user pasted: the address the
// browser ended at, just its query string, or the code alone. With
// SPOTIFY_PASTE_ERROR out holds Spotify's error word, "access_denied".
spotify_paste_t spotify_extract_code(const char *pasted, char *out, size_t cap);

// Bodies for POST https://accounts.spotify.com/api/token. PKCE: no client secret.
bool spotify_token_body_code(const char *client_id, const char *code, const char *redirect,
                             const char *verifier, char *out, size_t cap);
bool spotify_token_body_refresh(const char *client_id, const char *refresh, char *out, size_t cap);

bool spotify_parse_token(const char *json, size_t size, spotify_token_t *token);

// An empty body (HTTP 204) is a valid answer: nothing is active. Returns
// false only when the body is not the JSON object it should be.
bool spotify_parse_player(const char *json, size_t size, spotify_state_t *state);

// The "reason" of a Web API error body, "PREMIUM_REQUIRED". Empty when absent.
void spotify_parse_error_reason(const char *json, size_t size, char *out, size_t cap);

bool spotify_lrclib_url(const char *title, const char *artist, uint32_t duration_ms,
                        char *out, size_t cap);

// The synced lyrics of an LRCLIB answer as LRC text, NULL when it has none.
// The caller frees the result.
char *spotify_parse_lyrics(const char *json, size_t size);
