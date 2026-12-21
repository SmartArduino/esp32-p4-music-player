// Apple Media Service (AMS) messages: what an iPhone says about the music it
// is playing, and the bytes that ask it to play, pause or skip. No Bluetooth
// in here, so the host tests cover it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { AMS_ENTITY_PLAYER, AMS_ENTITY_QUEUE, AMS_ENTITY_TRACK };
enum { AMS_PLAYER_NAME, AMS_PLAYER_PLAYBACK_INFO, AMS_PLAYER_VOLUME };
enum { AMS_TRACK_ARTIST, AMS_TRACK_ALBUM, AMS_TRACK_TITLE, AMS_TRACK_DURATION };
enum { AMS_PAUSED, AMS_PLAYING, AMS_REWINDING, AMS_FAST_FORWARDING };
enum { AMS_FLAG_TRUNCATED = 1 };

// RemoteCommandID values, written to the Remote Command characteristic.
typedef enum { AMS_PLAY, AMS_PAUSE, AMS_TOGGLE, AMS_NEXT, AMS_PREVIOUS, AMS_VOLUME_UP, AMS_VOLUME_DOWN } ams_command_t;

typedef struct {
    char player[64];            // "音乐", "Spotify", empty when no app is active
    int playback;               // AMS_PAUSED and friends
    int32_t rate_milli;         // playback rate × 1000, negative while rewinding
    uint32_t elapsed_ms;        // position when the iPhone last reported it
    uint32_t updated_ms;        // our clock at that moment
    int volume_milli;           // 0..1000, -1 until reported
    char artist[96], album[96], title[128];
    uint32_t duration_ms;       // 0 when unknown
    bool commands_known;        // the iPhone has told us what the player accepts
    uint32_t commands;          // bit n set: RemoteCommandID n is accepted
    int pending;                // volume steps sent but not yet seen in a report
    uint32_t planned_ms;
} ams_state_t;

void ams_reset(ams_state_t *s);

// Applies one Entity Update notification. now_ms is any monotonic clock.
// Returns false when the packet is too short or about something we ignore.
bool ams_update(ams_state_t *s, const uint8_t *data, size_t length, uint32_t now_ms);

// Applies one Remote Command notification, the list of accepted commands.
void ams_commands(ams_state_t *s, const uint8_t *data, size_t length);

bool ams_playing(const ams_state_t *s);
// Position now: the iPhone only reports it when something changes.
uint32_t ams_position(const ams_state_t *s, uint32_t now_ms);
// 0..100, -1 when unknown.
int ams_volume(const ams_state_t *s);
// "title|artist", empty when no track is loaded. AMS has no track ids.
void ams_track_key(const ams_state_t *s, char *out, size_t cap);

// The write to the Entity Update characteristic that subscribes to what we
// show about an entity. Returns the length, 0 for an entity we do not use.
size_t ams_subscription(int entity, uint8_t *out, size_t cap);

// The byte to write for a command, -1 when the player does not accept it now.
// AMS_TOGGLE falls back to Play or Pause for players without a toggle.
int ams_remote_id(const ams_state_t *s, ams_command_t command);

// AMS only has volume up and down. Returns how many steps to send to get from
// the last reported volume to target (0..100): positive up, negative down, at
// most max_steps. Steps already sent count until the iPhone reports them.
int ams_volume_plan(ams_state_t *s, int target, int max_steps, uint32_t now_ms);
