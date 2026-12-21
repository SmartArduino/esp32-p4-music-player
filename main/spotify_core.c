// Spotify Web API plumbing without the network: PKCE, request building and
// response parsing. No ESP-IDF headers here so the host tests can build it.
#include "spotify_core.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- SHA-256 and base64url, only for the PKCE challenge --------------------

static uint32_t rotr(uint32_t x, int n)
{
    return x >> n | x << (32 - n);
}

static void sha256_block(uint32_t h[8], const uint8_t *p)
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ w[i - 15] >> 3;
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ w[i - 2] >> 10;
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(v, h, sizeof(v));
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
        uint32_t t1 = v[7] + s1 + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        uint32_t s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
        uint32_t t2 = s0 + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof(v[0]));
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) h[i] += v[i];
}

void spotify_sha256(const uint8_t *data, size_t size, uint8_t digest[32])
{
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t tail[128] = {0};
    size_t whole = size / 64 * 64, rest = size - whole;
    for (size_t i = 0; i < whole; i += 64) sha256_block(h, data + i);
    if (rest) memcpy(tail, data + whole, rest);
    tail[rest] = 0x80;
    size_t padded = rest < 56 ? 64 : 128;
    uint64_t bits = (uint64_t)size * 8;
    for (int i = 0; i < 8; i++) tail[padded - 1 - i] = (uint8_t)(bits >> (8 * i));
    for (size_t i = 0; i < padded; i += 64) sha256_block(h, tail + i);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 4; j++) digest[i * 4 + j] = (uint8_t)(h[i] >> (24 - 8 * j));
}

size_t spotify_base64url(const uint8_t *data, size_t size, char *out, size_t cap)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t length = (size * 4 + 2) / 3, n = 0;
    if (!cap) return 0;
    out[0] = 0;
    if (length + 1 > cap) return 0;
    for (size_t i = 0; i < size; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < size) v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < size) v |= data[i + 2];
        out[n++] = alphabet[v >> 18];
        out[n++] = alphabet[v >> 12 & 63];
        if (i + 1 < size) out[n++] = alphabet[v >> 6 & 63];
        if (i + 2 < size) out[n++] = alphabet[v & 63];
    }
    out[n] = 0;
    return n;
}

// ---- building URLs and form bodies -----------------------------------------

typedef struct {
    char *out;
    size_t cap, length;
    bool ok;
} builder_t;

static builder_t begin(char *out, size_t cap)
{
    if (cap) out[0] = 0;
    return (builder_t){out, cap, 0, cap > 0};
}

static void put(builder_t *b, char c)
{
    if (b->ok && b->length + 1 < b->cap) b->out[b->length++] = c;
    else b->ok = false;
}

static void add(builder_t *b, const char *s)
{
    while (*s) put(b, *s++);
}

static void add_encoded(builder_t *b, const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                     c == '-' || c == '.' || c == '_' || c == '~';
        if (plain) {
            put(b, (char)c);
        } else {
            put(b, '%');
            put(b, hex[c >> 4]);
            put(b, hex[c & 15]);
        }
    }
}

// A half-written URL is worse than none, so failure leaves an empty string.
static bool finish(builder_t *b)
{
    if (b->cap) b->out[b->ok ? b->length : 0] = 0;
    return b->ok;
}

bool spotify_urlencode(const char *in, char *out, size_t cap)
{
    builder_t b = begin(out, cap);
    add_encoded(&b, in);
    return finish(&b);
}

bool spotify_pkce_verifier(const uint8_t *random, size_t size, char *out, size_t cap)
{
    // RFC 7636 wants 43..128 characters, which is 32..96 bytes before encoding.
    if (cap) out[0] = 0;
    if (size < 32 || size > 96) return false;
    return spotify_base64url(random, size, out, cap) > 0;
}

bool spotify_pkce_challenge(const char *verifier, char *out, size_t cap)
{
    uint8_t digest[32];
    spotify_sha256((const uint8_t *)verifier, strlen(verifier), digest);
    return spotify_base64url(digest, sizeof(digest), out, cap) > 0;
}

bool spotify_authorize_url(const char *client_id, const char *redirect, const char *challenge,
                           char *out, size_t cap)
{
    builder_t b = begin(out, cap);
    add(&b, "https://accounts.spotify.com/authorize?response_type=code&client_id=");
    add_encoded(&b, client_id);
    add(&b, "&redirect_uri=");
    add_encoded(&b, redirect);
    add(&b, "&code_challenge_method=S256&code_challenge=");
    add_encoded(&b, challenge);
    add(&b, "&scope=");
    add_encoded(&b, "user-read-playback-state user-modify-playback-state user-read-currently-playing");
    return finish(&b);
}

bool spotify_token_body_code(const char *client_id, const char *code, const char *redirect,
                             const char *verifier, char *out, size_t cap)
{
    builder_t b = begin(out, cap);
    add(&b, "grant_type=authorization_code&code=");
    add_encoded(&b, code);
    add(&b, "&redirect_uri=");
    add_encoded(&b, redirect);
    add(&b, "&client_id=");
    add_encoded(&b, client_id);
    add(&b, "&code_verifier=");
    add_encoded(&b, verifier);
    return finish(&b);
}

bool spotify_token_body_refresh(const char *client_id, const char *refresh, char *out, size_t cap)
{
    builder_t b = begin(out, cap);
    add(&b, "grant_type=refresh_token&refresh_token=");
    add_encoded(&b, refresh);
    add(&b, "&client_id=");
    add_encoded(&b, client_id);
    return finish(&b);
}

bool spotify_lrclib_url(const char *title, const char *artist, uint32_t duration_ms, char *out, size_t cap)
{
    builder_t b = begin(out, cap);
    add(&b, "https://lrclib.net/api/get?track_name=");
    add_encoded(&b, title);
    add(&b, "&artist_name=");
    add_encoded(&b, artist);
    if (duration_ms) {
        char seconds[16];
        snprintf(seconds, sizeof(seconds), "%u", (unsigned)((duration_ms + 500) / 1000));
        add(&b, "&duration=");
        add(&b, seconds);
    }
    return finish(&b);
}

// ---- what the user pasted --------------------------------------------------

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Decodes one value of a query string. 1 found, 0 absent, -1 does not fit.
static int query_value(const char *q, size_t n, const char *key, char *out, size_t cap)
{
    size_t key_length = strlen(key);
    for (size_t i = 0; i < n;) {
        size_t end = i;
        while (end < n && q[end] != '&') end++;
        if (end - i > key_length && !memcmp(q + i, key, key_length) && q[i + key_length] == '=') {
            size_t w = 0;
            for (size_t j = i + key_length + 1; j < end; j++) {
                char c = q[j];
                // A broken escape is copied as it is.
                if (c == '%' && j + 2 < end && hex_digit(q[j + 1]) >= 0 && hex_digit(q[j + 2]) >= 0) {
                    c = (char)(hex_digit(q[j + 1]) << 4 | hex_digit(q[j + 2]));
                    j += 2;
                }
                if (!c) continue;                   // %00 would cut the string short
                if (w + 1 >= cap) return -1;
                out[w++] = c;
            }
            out[w] = 0;
            return 1;
        }
        i = end + 1;
    }
    return 0;
}

spotify_paste_t spotify_extract_code(const char *pasted, char *out, size_t cap)
{
    if (!cap) return SPOTIFY_PASTE_NOTHING;
    out[0] = 0;
    const char *s = pasted;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strcspn(s, " \t\r\n#");              // ends at white space or the fragment
    const char *question = memchr(s, '?', n);
    if (question) {
        n -= (size_t)(question + 1 - s);
        s = question + 1;
    } else if (!memchr(s, '=', n)) {
        // The bare code. An address without a query is not one.
        if (!n || n + 1 > cap || memchr(s, '/', n) || memchr(s, ':', n) || memchr(s, '&', n))
            return SPOTIFY_PASTE_NOTHING;
        memcpy(out, s, n);
        out[n] = 0;
        return SPOTIFY_PASTE_CODE;
    }
    if (query_value(s, n, "error", out, cap)) {
        if (!out[0]) snprintf(out, cap, "%s", "error");
        return SPOTIFY_PASTE_ERROR;
    }
    if (query_value(s, n, "code", out, cap) == 1 && out[0]) return SPOTIFY_PASTE_CODE;
    out[0] = 0;
    return SPOTIFY_PASTE_NOTHING;
}

// ---- reading answers -------------------------------------------------------

static const cJSON *get(const cJSON *object, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(object, key);
}

static const char *string(const cJSON *object, const char *key)
{
    const cJSON *item = get(object, key);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : NULL;
}

static uint32_t milliseconds(const cJSON *object, const char *key)
{
    const cJSON *item = get(object, key);
    if (!cJSON_IsNumber(item) || !(item->valuedouble > 0)) return 0;
    return item->valuedouble < 4294967295.0 ? (uint32_t)item->valuedouble : UINT32_MAX;
}

// Appends as much of src as fits, cut on a UTF-8 character boundary.
static void append(char *dst, size_t cap, const char *src)
{
    size_t used = strlen(dst), n = src ? strlen(src) : 0;
    if (n > cap - 1 - used) {
        n = cap - 1 - used;
        while (n && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    }
    if (n) memcpy(dst + used, src, n);
    dst[used + n] = 0;
}

static cJSON *parse_object(const char *json, size_t size)
{
    cJSON *root = json ? cJSON_ParseWithLength(json, size) : NULL;
    if (root && !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        root = NULL;
    }
    return root;
}

bool spotify_parse_token(const char *json, size_t size, spotify_token_t *token)
{
    memset(token, 0, sizeof(*token));
    cJSON *root = parse_object(json, size);
    const char *access = string(root, "access_token"), *refresh = string(root, "refresh_token");
    const cJSON *expires = get(root, "expires_in");
    // A token that does not fit is useless cut short, so that is a failure.
    bool ok = access && access[0] && strlen(access) < sizeof(token->access) &&
              (!refresh || strlen(refresh) < sizeof(token->refresh));
    if (ok) {
        strcpy(token->access, access);
        if (refresh) strcpy(token->refresh, refresh);
        double seconds = cJSON_IsNumber(expires) ? expires->valuedouble : 3600;
        token->expires_in = seconds < 0 ? 0 : seconds > 86400 ? 86400 : (int)seconds;
    }
    cJSON_Delete(root);
    return ok;
}

// The smallest picture that still fills the screen's cover, or else the
// largest there is. Spotify lists them widest first and may leave width null.
static void pick_image(const cJSON *images, char *out, size_t cap)
{
    const char *best = NULL;
    double best_width = 0;
    const cJSON *image;
    cJSON_ArrayForEach(image, images) {
        const char *url = string(image, "url");
        const cJSON *w = get(image, "width");
        double width = cJSON_IsNumber(w) ? w->valuedouble : 0;
        if (!url || !url[0] || strlen(url) >= cap) continue;
        bool better = !best || (width >= SPOTIFY_COVER_WIDTH
                                    ? best_width < SPOTIFY_COVER_WIDTH || width < best_width
                                    : best_width < SPOTIFY_COVER_WIDTH && width > best_width);
        if (better) {
            best = url;
            best_width = width;
        }
    }
    if (best) strcpy(out, best);
}

bool spotify_parse_player(const char *json, size_t size, spotify_state_t *state)
{
    memset(state, 0, sizeof(*state));
    state->volume = -1;
    while (json && size && (*json == ' ' || *json == '\t' || *json == '\r' || *json == '\n')) json++, size--;
    if (!json || !size) return true;                // HTTP 204: nothing is active

    cJSON *root = parse_object(json, size);
    if (!root) return false;

    const cJSON *device = get(root, "device");
    if (cJSON_IsObject(device)) {
        state->active = true;
        append(state->device, sizeof(state->device), string(device, "name"));
        const cJSON *volume = get(device, "volume_percent"), *supports = get(device, "supports_volume");
        // Older answers have no supports_volume: then a volume means yes.
        state->supports_volume = cJSON_IsNumber(volume) && !cJSON_IsFalse(supports);
        if (state->supports_volume) {
            double v = volume->valuedouble;
            state->volume = v < 0 ? 0 : v > 100 ? 100 : (int)(v + 0.5);
        }
    }
    state->is_playing = cJSON_IsTrue(get(root, "is_playing"));
    state->progress_ms = milliseconds(root, "progress_ms");

    const char *kind = string(root, "currently_playing_type");
    const cJSON *item = get(root, "item");
    state->is_ad = kind && !strcmp(kind, "ad");
    if (cJSON_IsObject(item)) {
        const char *type = string(item, "type"), *id = string(item, "id");
        state->has_track = true;
        state->is_episode = (kind && !strcmp(kind, "episode")) || (type && !strcmp(type, "episode"));
        append(state->title, sizeof(state->title), string(item, "name"));
        state->duration_ms = milliseconds(item, "duration_ms");
        // Local files have no id. Anything that changes with the track will do.
        if (!id || !id[0]) id = string(item, "uri");
        if (!id || !id[0]) id = state->title;
        append(state->track_id, sizeof(state->track_id), id);
        if (state->is_episode) {
            const cJSON *show = get(item, "show");
            append(state->artist, sizeof(state->artist), string(show, "name"));
            append(state->first_artist, sizeof(state->first_artist), string(show, "name"));
            pick_image(get(item, "images"), state->image, sizeof(state->image));
            if (!state->image[0]) pick_image(get(show, "images"), state->image, sizeof(state->image));
        } else {
            const cJSON *artist;
            cJSON_ArrayForEach(artist, get(item, "artists")) {
                const char *name = string(artist, "name");
                if (!name || !name[0]) continue;
                if (state->artist[0]) append(state->artist, sizeof(state->artist), "、");
                else append(state->first_artist, sizeof(state->first_artist), name);
                append(state->artist, sizeof(state->artist), name);
            }
            pick_image(get(get(item, "album"), "images"), state->image, sizeof(state->image));
        }
    }
    cJSON_Delete(root);
    return true;
}

void spotify_parse_error_reason(const char *json, size_t size, char *out, size_t cap)
{
    if (!cap) return;
    out[0] = 0;
    cJSON *root = parse_object(json, size);
    append(out, cap, string(get(root, "error"), "reason"));
    cJSON_Delete(root);
}

char *spotify_parse_lyrics(const char *json, size_t size)
{
    cJSON *root = parse_object(json, size);
    const char *synced = string(root, "syncedLyrics");
    char *text = NULL;
    if (synced && synced[strspn(synced, " \t\r\n")]) {
        size_t n = strlen(synced) + 1;
        text = malloc(n);
        if (text) memcpy(text, synced, n);
    }
    cJSON_Delete(root);
    return text;
}
