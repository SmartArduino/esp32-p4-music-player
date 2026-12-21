#include "ams_core.h"
#include "text.h"

#include <string.h>

// The iPhone's volume buttons move in 16 steps. A step that is never
// reported back (already at the end of the range) is forgotten after a while.
enum { STEP_X2 = 125, PENDING_MS = 1500 };

void ams_reset(ams_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->volume_milli = -1;
}

// Parses "12.345" into 12345. Text with anything else in it is rejected.
static bool parse_milli(const uint8_t *p, size_t n, int64_t *out)
{
    int64_t value = 0;
    int digits = 0, decimals = -1;
    bool negative = false;
    while (n && (*p == ' ' || *p == '\t')) p++, n--;
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\t' || !p[n - 1])) n--;
    if (n && (*p == '-' || *p == '+')) {
        negative = *p == '-';
        p++, n--;
    }
    for (; n; p++, n--) {
        if (*p == '.' && decimals < 0) {
            decimals = 0;
        } else if (*p >= '0' && *p <= '9') {
            digits++;
            if (decimals >= 3) continue;                    // finer than a millisecond
            if (value < INT64_MAX / 100) value = value * 10 + (*p - '0');
            if (decimals >= 0) decimals++;
        } else {
            return false;
        }
    }
    if (!digits) return false;
    for (int i = decimals < 0 ? 0 : decimals; i < 3; i++) {
        if (value < INT64_MAX / 100) value *= 10;
    }
    *out = negative ? -value : value;
    return true;
}

static uint32_t to_ms(int64_t milli)
{
    return milli < 0 ? 0 : milli > UINT32_MAX ? UINT32_MAX : (uint32_t)milli;
}

// A value cut short by the iPhone may end inside a character. The decoder
// drops the stray bytes, the dots tell the reader something is missing.
static void set_text(char *out, size_t cap, const uint8_t *value, size_t n, bool truncated)
{
    static const char dots[] = "…";
    size_t used = text_from_utf8(value, n, out, truncated ? cap - (sizeof(dots) - 1) : cap);
    if (truncated && used) memcpy(out + used, dots, sizeof(dots));
    text_trim(out);
}

// "state,rate,elapsed", any of them possibly empty: "1,1.0,12.345", "0,,", "".
static void set_playback(ams_state_t *s, const uint8_t *value, size_t n, uint32_t now_ms)
{
    int64_t field[3] = {0, 0, 0};
    bool present[3] = {false, false, false};
    for (int i = 0; i < 3; i++) {
        const uint8_t *comma = memchr(value, ',', n);
        size_t len = comma ? (size_t)(comma - value) : n;
        present[i] = parse_milli(value, len, &field[i]);
        if (!comma) break;
        value = comma + 1;
        n -= len + 1;
    }
    s->playback = present[0] && field[0] >= 1000 && field[0] <= 3000 ? (int)(field[0] / 1000) : AMS_PAUSED;
    if (!present[1]) field[1] = s->playback == AMS_PAUSED ? 0 : 1000;
    s->rate_milli = (int32_t)(field[1] > 100000 ? 100000 : field[1] < -100000 ? -100000 : field[1]);
    s->elapsed_ms = present[2] ? to_ms(field[2]) : 0;
    s->updated_ms = now_ms;
}

bool ams_update(ams_state_t *s, const uint8_t *data, size_t length, uint32_t now_ms)
{
    if (length < 3) return false;
    const uint8_t *value = data + 3;
    size_t n = length - 3;
    bool truncated = data[2] & AMS_FLAG_TRUNCATED;
    int64_t number;

    if (data[0] == AMS_ENTITY_PLAYER) {
        switch (data[1]) {
        case AMS_PLAYER_NAME:
            set_text(s->player, sizeof(s->player), value, n, truncated);
            return true;
        case AMS_PLAYER_PLAYBACK_INFO:
            set_playback(s, value, n, now_ms);
            return true;
        case AMS_PLAYER_VOLUME: {
            int old = s->volume_milli;
            s->volume_milli = parse_milli(value, n, &number) ? (int)(number < 0 ? 0 : number > 1000 ? 1000 : number) : -1;
            // One report per step we sent, in the direction we sent it.
            if (s->pending > 0 && s->volume_milli > old) s->pending--;
            else if (s->pending < 0 && s->volume_milli < old) s->pending++;
            if (s->volume_milli < 0) s->pending = 0;
            return true;
        }
        }
    } else if (data[0] == AMS_ENTITY_TRACK) {
        switch (data[1]) {
        case AMS_TRACK_ARTIST:
            set_text(s->artist, sizeof(s->artist), value, n, truncated);
            return true;
        case AMS_TRACK_ALBUM:
            set_text(s->album, sizeof(s->album), value, n, truncated);
            return true;
        case AMS_TRACK_TITLE:
            set_text(s->title, sizeof(s->title), value, n, truncated);
            return true;
        case AMS_TRACK_DURATION:
            s->duration_ms = parse_milli(value, n, &number) ? to_ms(number) : 0;
            return true;
        }
    }
    return false;
}

void ams_commands(ams_state_t *s, const uint8_t *data, size_t length)
{
    s->commands = 0;
    s->commands_known = true;
    for (size_t i = 0; i < length; i++) {
        if (data[i] < 32) s->commands |= UINT32_C(1) << data[i];
    }
}

bool ams_playing(const ams_state_t *s)
{
    return s->playback != AMS_PAUSED;
}

uint32_t ams_position(const ams_state_t *s, uint32_t now_ms)
{
    int64_t position = s->elapsed_ms;
    // Unsigned subtraction keeps working when the clock wraps.
    if (ams_playing(s)) position += (int64_t)s->rate_milli * (uint32_t)(now_ms - s->updated_ms) / 1000;
    if (s->duration_ms && position > s->duration_ms) position = s->duration_ms;
    return to_ms(position);
}

int ams_volume(const ams_state_t *s)
{
    return s->volume_milli < 0 ? -1 : (s->volume_milli + 5) / 10;
}

void ams_track_key(const ams_state_t *s, char *out, size_t cap)
{
    if (!cap) return;
    out[0] = 0;
    if (!s->title[0] && !s->artist[0]) return;
    size_t used = text_from_utf8((const uint8_t *)s->title, strlen(s->title), out, cap);
    if (used + 1 < cap) {
        out[used++] = '|';
        text_from_utf8((const uint8_t *)s->artist, strlen(s->artist), out + used, cap - used);
    }
}

size_t ams_subscription(int entity, uint8_t *out, size_t cap)
{
    static const uint8_t player[] = {AMS_ENTITY_PLAYER, AMS_PLAYER_NAME, AMS_PLAYER_PLAYBACK_INFO, AMS_PLAYER_VOLUME};
    static const uint8_t track[] = {AMS_ENTITY_TRACK, AMS_TRACK_ARTIST, AMS_TRACK_ALBUM, AMS_TRACK_TITLE,
                                    AMS_TRACK_DURATION};
    const uint8_t *from = entity == AMS_ENTITY_PLAYER ? player : entity == AMS_ENTITY_TRACK ? track : NULL;
    size_t n = from == player ? sizeof(player) : sizeof(track);
    if (!from || n > cap) return 0;
    memcpy(out, from, n);
    return n;
}

static bool accepted(const ams_state_t *s, ams_command_t command)
{
    // Until the iPhone has sent the list, try: it ignores what it cannot do.
    return !s->commands_known || (s->commands >> command & 1);
}

int ams_remote_id(const ams_state_t *s, ams_command_t command)
{
    if ((int)command < AMS_PLAY || (int)command > AMS_VOLUME_DOWN) return -1;
    if (command == AMS_TOGGLE && !accepted(s, AMS_TOGGLE)) command = ams_playing(s) ? AMS_PAUSE : AMS_PLAY;
    return accepted(s, command) ? (int)command : -1;
}

int ams_volume_plan(ams_state_t *s, int target, int max_steps, uint32_t now_ms)
{
    if (s->volume_milli < 0 || max_steps <= 0) return 0;
    if (s->pending && (uint32_t)(now_ms - s->planned_ms) > PENDING_MS) s->pending = 0;
    target = target < 0 ? 0 : target > 100 ? 100 : target;
    int from = s->volume_milli + s->pending * STEP_X2 / 2;     // where the steps on their way will leave it
    from = from < 0 ? 0 : from > 1000 ? 1000 : from;
    int gap_x2 = (target * 10 - from) * 2;
    int steps = (gap_x2 + (gap_x2 < 0 ? -STEP_X2 / 2 : STEP_X2 / 2)) / STEP_X2;
    // The ends of the slider mean silent and full, whatever the rounding says.
    // A quarter step of slack absorbs the rounding of the reported volume.
    if (!steps && target == 0 && from > STEP_X2 / 8) steps = -1;
    if (!steps && target == 100 && from < 1000 - STEP_X2 / 8) steps = 1;
    steps = steps > max_steps ? max_steps : steps < -max_steps ? -max_steps : steps;
    if (steps) {
        s->pending += steps;
        s->planned_ms = now_ms;
    }
    return steps;
}
