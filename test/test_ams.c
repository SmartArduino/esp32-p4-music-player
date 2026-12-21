// Host tests for the Apple Media Service messages.
#include "ams_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
#define CHECK(cond) do { checks++; if (!(cond)) { \
    fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

// Sends one Entity Update. The packet is copied to the heap at its exact
// size so the sanitizer catches any read past the end.
static bool update(ams_state_t *s, int entity, int attribute, int flags, const char *value, size_t n, uint32_t now)
{
    uint8_t *packet = malloc(3 + n);
    CHECK(packet);
    packet[0] = (uint8_t)entity;
    packet[1] = (uint8_t)attribute;
    packet[2] = (uint8_t)flags;
    memcpy(packet + 3, value, n);
    bool ok = ams_update(s, packet, 3 + n, now);
    free(packet);
    return ok;
}

static bool text(ams_state_t *s, int entity, int attribute, const char *value)
{
    return update(s, entity, attribute, 0, value, strlen(value), 0);
}

static void test_attributes(void)
{
    ams_state_t s;
    char key[96];
    ams_reset(&s);
    CHECK(ams_volume(&s) == -1 && !ams_playing(&s) && ams_position(&s, 5000) == 0);
    ams_track_key(&s, key, sizeof(key));
    CHECK(!key[0]);

    CHECK(text(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_NAME, "音乐") && !strcmp(s.player, "音乐"));
    CHECK(update(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_PLAYBACK_INFO, 0, "1,1.0,12.345", 12, 1000));
    CHECK(s.playback == AMS_PLAYING && s.rate_milli == 1000 && s.elapsed_ms == 12345 && s.updated_ms == 1000);
    CHECK(text(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_VOLUME, "0.5625") && s.volume_milli == 562 && ams_volume(&s) == 56);
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_ARTIST, "周杰伦") && !strcmp(s.artist, "周杰伦"));
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_ALBUM, "叶惠美") && !strcmp(s.album, "叶惠美"));
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, "晴天") && !strcmp(s.title, "晴天"));
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, "269.573") && s.duration_ms == 269573);
    ams_track_key(&s, key, sizeof(key));
    CHECK(!strcmp(key, "晴天|周杰伦"));
    ams_track_key(&s, key, 9);                   // room for two characters and the bar, cut on a boundary
    CHECK(!strcmp(key, "晴天|"));
    ams_track_key(&s, key, 6);
    CHECK(!strcmp(key, "晴|"));

    // Values are not NUL-terminated, and a new value replaces a longer one.
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, 0, "Hey Jude", 3, 0) && !strcmp(s.title, "Hey"));
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, "") && !s.title[0]);
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, "  a\tb\x01 ") && !strcmp(s.title, "a b"));
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, "180") && s.duration_ms == 180000);
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, "0.0019") && s.duration_ms == 1);
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, "") && s.duration_ms == 0);
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, "abc") && s.duration_ms == 0);
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, "99999999999999999999999999") && s.duration_ms == UINT32_MAX);
    CHECK(text(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_VOLUME, "1") && ams_volume(&s) == 100);
    CHECK(text(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_VOLUME, "0.0") && ams_volume(&s) == 0);
    CHECK(text(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_VOLUME, "7") && ams_volume(&s) == 100);
    CHECK(text(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_VOLUME, "") && ams_volume(&s) == -1);

    // Things we did not subscribe to, and packets that are too short.
    ams_state_t before = s;
    CHECK(!text(&s, AMS_ENTITY_QUEUE, 0, "3"));
    CHECK(!text(&s, AMS_ENTITY_PLAYER, 3, "x") && !text(&s, AMS_ENTITY_TRACK, 4, "x") && !text(&s, 9, 0, "x"));
    for (size_t n = 0; n < 3; n++) {
        uint8_t *packet = malloc(n ? n : 1);
        CHECK(packet);
        memset(packet, AMS_ENTITY_TRACK, n);
        CHECK(!ams_update(&s, packet, n, 0));
        free(packet);
    }
    CHECK(!memcmp(&before, &s, sizeof(s)));
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_ARTIST, 0, "", 0, 0) && !s.artist[0]);    // header only
}

static void test_truncated(void)
{
    ams_state_t s;
    ams_reset(&s);
    // "晴天" with the last byte missing, as the iPhone cuts at the packet size.
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, AMS_FLAG_TRUNCATED, "\xE6\x99\xB4\xE5\xA4", 5, 0));
    CHECK(!strcmp(s.title, "晴…"));
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, 0, "\xE6\x99\xB4\xE5\xA4", 5, 0) && !strcmp(s.title, "晴"));
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, 0, "\xF0\x9F\x98", 3, 0) && !s.title[0]);
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, AMS_FLAG_TRUNCATED, "\xF0\x9F\x98", 3, 0) && !s.title[0]);
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_ARTIST, 0, "a\xFF\xC0\x80" "b", 5, 0) && !strcmp(s.artist, "ab"));

    // Longer than our buffers: cut on a character boundary, with room for the dots.
    char longer[400];
    for (int i = 0; i < 399; i += 3) memcpy(longer + i, "中", 3);
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, 0, longer, 399, 0));
    CHECK(strlen(s.title) == 126 && !memcmp(s.title + 123, "中", 4));
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_TITLE, AMS_FLAG_TRUNCATED, longer, 399, 0));
    CHECK(strlen(s.title) == 126 && !memcmp(s.title + 120, "中…", 7));
    CHECK(update(&s, AMS_ENTITY_PLAYER, AMS_PLAYER_NAME, AMS_FLAG_TRUNCATED, longer, 398, 0));
    CHECK(strlen(s.player) == 63 && !memcmp(s.player + 57, "中…", 7));
    CHECK(update(&s, AMS_ENTITY_TRACK, AMS_TRACK_ALBUM, 0, longer, 399, 0) && strlen(s.album) == 93);
}

static bool playback(ams_state_t *s, const char *value, uint32_t now)
{
    return update(s, AMS_ENTITY_PLAYER, AMS_PLAYER_PLAYBACK_INFO, 0, value, strlen(value), now);
}

static void test_playback(void)
{
    ams_state_t s;
    ams_reset(&s);
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, "200"));

    CHECK(playback(&s, "1,1.0,10.5", 1000) && ams_playing(&s));
    CHECK(ams_position(&s, 1000) == 10500 && ams_position(&s, 3500) == 13000);
    CHECK(ams_position(&s, 1000 + 189500) == 200000 && ams_position(&s, 999000) == 200000);    // stops at the end

    CHECK(playback(&s, "0,0.0,42.0", 5000) && !ams_playing(&s));
    CHECK(ams_position(&s, 5000) == 42000 && ams_position(&s, 90000) == 42000);
    CHECK(playback(&s, "0,1.0,42.0", 5000) && ams_position(&s, 90000) == 42000);       // paused wins over the rate
    CHECK(playback(&s, "1,0.0,42.0", 5000) && ams_playing(&s) && ams_position(&s, 90000) == 42000);    // buffering
    CHECK(playback(&s, "1,1.5,10", 0) && ams_position(&s, 2000) == 13000);
    CHECK(playback(&s, "1,0.5,10", 0) && ams_position(&s, 2000) == 11000);
    CHECK(playback(&s, "2,-2.0,10", 0) && s.playback == AMS_REWINDING && ams_playing(&s));
    CHECK(ams_position(&s, 2000) == 6000 && ams_position(&s, 60000) == 0);             // not below the start
    CHECK(playback(&s, "3,8.0,10", 0) && s.playback == AMS_FAST_FORWARDING && ams_position(&s, 1000) == 18000);
    CHECK(playback(&s, "1,1.0,250", 0) && ams_position(&s, 0) == 200000);              // elapsed past the duration

    // Empty fields: no player, or a player that knows only part of it.
    CHECK(playback(&s, "", 7) && !ams_playing(&s) && s.rate_milli == 0 && ams_position(&s, 9000) == 0);
    CHECK(playback(&s, ",,", 7) && !ams_playing(&s) && s.elapsed_ms == 0 && s.updated_ms == 7);
    CHECK(playback(&s, "1,,", 100) && ams_playing(&s) && s.rate_milli == 1000 && ams_position(&s, 600) == 500);
    CHECK(playback(&s, "1,1.0,", 100) && ams_position(&s, 600) == 500);
    CHECK(playback(&s, ",1.0,30", 100) && !ams_playing(&s) && ams_position(&s, 600) == 30000);
    CHECK(playback(&s, "0,,30.25", 100) && s.rate_milli == 0 && ams_position(&s, 600) == 30250);
    CHECK(playback(&s, "1", 100) && ams_playing(&s) && s.elapsed_ms == 0);
    CHECK(playback(&s, "1,1.0,5,9,9", 100) && ams_position(&s, 100) == 5000);          // extra fields are ignored
    CHECK(playback(&s, "x,y,z", 100) && !ams_playing(&s) && s.elapsed_ms == 0);
    CHECK(playback(&s, "7,1.0,5", 100) && !ams_playing(&s));                            // unknown state
    CHECK(playback(&s, " 1 , 1.0 , 5 ", 100) && ams_playing(&s) && ams_position(&s, 1100) == 6000);
    CHECK(playback(&s, "1,99999999,-3", 100) && s.rate_milli == 100000 && s.elapsed_ms == 0);

    // Without a duration nothing clamps, and the millisecond clock may wrap.
    CHECK(text(&s, AMS_ENTITY_TRACK, AMS_TRACK_DURATION, ""));
    CHECK(playback(&s, "1,1.0,5", UINT32_MAX - 499) && ams_position(&s, 500) == 6000);
    CHECK(playback(&s, "1,1.0,4294967", 0) && ams_position(&s, 5000) == UINT32_MAX);
}

static void test_commands(void)
{
    ams_state_t s;
    uint8_t out[8];
    ams_reset(&s);
    CHECK(ams_subscription(AMS_ENTITY_PLAYER, out, sizeof(out)) == 4 && !memcmp(out, "\x00\x00\x01\x02", 4));
    CHECK(ams_subscription(AMS_ENTITY_TRACK, out, sizeof(out)) == 5 && !memcmp(out, "\x02\x00\x01\x02\x03", 5));
    CHECK(ams_subscription(AMS_ENTITY_QUEUE, out, sizeof(out)) == 0 && ams_subscription(7, out, sizeof(out)) == 0);
    CHECK(ams_subscription(AMS_ENTITY_TRACK, out, 4) == 0);

    // Before the iPhone has listed what the player accepts, everything is sent.
    CHECK(ams_remote_id(&s, AMS_PLAY) == 0 && ams_remote_id(&s, AMS_PAUSE) == 1 && ams_remote_id(&s, AMS_TOGGLE) == 2);
    CHECK(ams_remote_id(&s, AMS_NEXT) == 3 && ams_remote_id(&s, AMS_PREVIOUS) == 4);
    CHECK(ams_remote_id(&s, AMS_VOLUME_UP) == 5 && ams_remote_id(&s, AMS_VOLUME_DOWN) == 6);
    CHECK(ams_remote_id(&s, (ams_command_t)7) == -1 && ams_remote_id(&s, (ams_command_t)-1) == -1);

    ams_commands(&s, (const uint8_t *)"\x00\x01\x03\x05\x06\x0D\xFF", 7);
    CHECK(s.commands_known && s.commands == (1u << 0 | 1u << 1 | 1u << 3 | 1u << 5 | 1u << 6 | 1u << 13));
    CHECK(ams_remote_id(&s, AMS_NEXT) == 3 && ams_remote_id(&s, AMS_PREVIOUS) == -1);
    CHECK(ams_remote_id(&s, AMS_TOGGLE) == AMS_PLAY);          // no toggle: play when paused
    CHECK(playback(&s, "1,1.0,0", 0) && ams_remote_id(&s, AMS_TOGGLE) == AMS_PAUSE);
    ams_commands(&s, (const uint8_t *)"\x02", 1);
    CHECK(ams_remote_id(&s, AMS_TOGGLE) == 2 && ams_remote_id(&s, AMS_NEXT) == -1);
    ams_commands(&s, NULL, 0);                                  // nothing is playing anywhere
    CHECK(s.commands_known && ams_remote_id(&s, AMS_TOGGLE) == -1 && ams_remote_id(&s, AMS_VOLUME_UP) == -1);
}

static bool volume(ams_state_t *s, const char *value)
{
    return text(s, AMS_ENTITY_PLAYER, AMS_PLAYER_VOLUME, value);
}

static void test_volume_plan(void)
{
    ams_state_t s;
    ams_reset(&s);
    CHECK(ams_volume_plan(&s, 80, 3, 0) == 0);                  // volume not reported yet
    CHECK(volume(&s, "0.5"));
    CHECK(ams_volume_plan(&s, 50, 3, 0) == 0 && ams_volume_plan(&s, 52, 3, 0) == 0 && ams_volume_plan(&s, 47, 3, 0) == 0);
    CHECK(ams_volume_plan(&s, 50, 0, 0) == 0 && s.pending == 0);
    CHECK(ams_volume_plan(&s, 56, 3, 0) == 1 && s.pending == 1);
    CHECK(ams_volume_plan(&s, 56, 3, 100) == 0);                // already on its way
    CHECK(volume(&s, "0.5625") && s.pending == 0);
    CHECK(ams_volume_plan(&s, 56, 3, 200) == 0);

    // A long way: a few steps per call, and the rest once those are counted.
    CHECK(ams_volume_plan(&s, 100, 3, 1000) == 3 && s.pending == 3);
    CHECK(ams_volume_plan(&s, 100, 3, 1100) == 3 && s.pending == 6);
    CHECK(ams_volume_plan(&s, 100, 3, 1200) == 1 && s.pending == 7);
    CHECK(ams_volume_plan(&s, 100, 3, 1300) == 0);
    CHECK(volume(&s, "0.625") && volume(&s, "0.6875") && s.pending == 5);
    CHECK(ams_volume_plan(&s, 100, 3, 1400) == 0);
    CHECK(ams_volume_plan(&s, 50, 3, 1500) == -3 && s.pending == 2);    // the user turned back

    // Reports that never come (the phone was already at the end) are forgotten.
    CHECK(volume(&s, "1.0") && s.pending == 1);
    CHECK(ams_volume_plan(&s, 100, 3, 2000) == 0 && s.pending == 1);
    CHECK(ams_volume_plan(&s, 100, 3, 9000) == 0 && s.pending == 0);
    CHECK(ams_volume_plan(&s, 0, 4, 9000) == -4 && ams_volume_plan(&s, -20, 4, 9001) == -4);
    CHECK(volume(&s, "0.9375") && s.pending == -7);
    CHECK(volume(&s, "1.0") && s.pending == -7);                // a move the other way is not ours

    // The ends of the slider always move, the middle rounds to the nearest step.
    ams_reset(&s);
    CHECK(volume(&s, "0.02") && ams_volume_plan(&s, 0, 3, 0) == -1);
    CHECK(volume(&s, "0.0") && ams_volume_plan(&s, 0, 3, 5000) == 0);
    CHECK(volume(&s, "0.98") && ams_volume_plan(&s, 100, 3, 10000) == 1 && ams_volume_plan(&s, 300, 3, 10001) == 0);
    ams_reset(&s);
    CHECK(volume(&s, "0.5") && ams_volume_plan(&s, 54, 3, 0) == 1);
    CHECK(volume(&s, "0.5") && ams_volume_plan(&s, 46, 3, 5000) == -1);
    CHECK(volume(&s, "") && s.pending == 0 && ams_volume_plan(&s, 46, 3, 5000) == 0);
}

int main(void)
{
    test_attributes();
    test_truncated();
    test_playback();
    test_commands();
    test_volume_plan();
    printf("ams tests passed (%d checks)\n", checks);
    return 0;
}
