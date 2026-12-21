// Host tests for the network-free half of the Spotify remote.
#include "spotify_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
#define CHECK(cond) do { checks++; if (!(cond)) { \
    fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

#define REDIRECT "http://127.0.0.1:8888/callback"

// Parses from a heap copy without a terminating NUL, so the sanitizer catches
// any read past the length that was given.
static bool player(const char *json, spotify_state_t *state)
{
    size_t n = strlen(json);
    char *copy = malloc(n ? n : 1);
    CHECK(copy);
    memcpy(copy, json, n);
    bool ok = spotify_parse_player(copy, n, state);
    free(copy);
    return ok;
}

static void test_pkce(void)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t digest[32];
    char text[65] = "", out[64];

    spotify_sha256((const uint8_t *)"abc", 3, digest);
    for (int i = 0; i < 32; i++) text[i * 2] = hex[digest[i] >> 4], text[i * 2 + 1] = hex[digest[i] & 15];
    CHECK(!strcmp(text, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    // 56 bytes: the padding spills into a second block.
    spotify_sha256((const uint8_t *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, digest);
    for (int i = 0; i < 32; i++) text[i * 2] = hex[digest[i] >> 4], text[i * 2 + 1] = hex[digest[i] & 15];
    CHECK(!strcmp(text, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    spotify_sha256((const uint8_t *)"", 0, digest);
    CHECK(digest[0] == 0xe3 && digest[31] == 0x55);

    CHECK(spotify_base64url((const uint8_t *)"\xfb\xff", 2, out, sizeof(out)) == 3 && !strcmp(out, "-_8"));
    CHECK(spotify_base64url((const uint8_t *)"f", 1, out, sizeof(out)) == 2 && !strcmp(out, "Zg"));
    CHECK(spotify_base64url((const uint8_t *)"foobar", 6, out, sizeof(out)) == 8 && !strcmp(out, "Zm9vYmFy"));
    CHECK(spotify_base64url((const uint8_t *)"foobar", 6, out, 8) == 0 && !out[0]);

    // RFC 7636 appendix B.
    static const uint8_t random[32] = {116, 24, 223, 180, 151, 153, 224, 37, 79, 250, 96, 125, 216, 173, 187, 186,
                                       22, 212, 37, 77, 105, 214, 191, 240, 91, 88, 5, 88, 83, 132, 141, 121};
    char verifier[SPOTIFY_VERIFIER_SIZE], challenge[SPOTIFY_CHALLENGE_SIZE];
    CHECK(spotify_pkce_verifier(random, sizeof(random), verifier, sizeof(verifier)));
    CHECK(!strcmp(verifier, "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"));
    CHECK(spotify_pkce_challenge(verifier, challenge, sizeof(challenge)));
    CHECK(!strcmp(challenge, "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"));
    CHECK(!spotify_pkce_verifier(random, 16, verifier, sizeof(verifier)) && !verifier[0]);  // too weak
    CHECK(!spotify_pkce_verifier(random, sizeof(random), verifier, 43) && !verifier[0]);
    CHECK(!spotify_pkce_challenge("x", challenge, 10));
}

static void test_urls(void)
{
    char out[1024], tiny[16];

    CHECK(spotify_urlencode("Az09-._~", out, sizeof(out)) && !strcmp(out, "Az09-._~"));
    CHECK(spotify_urlencode("a b&c=d/e?f+g", out, sizeof(out)) && !strcmp(out, "a%20b%26c%3Dd%2Fe%3Ff%2Bg"));
    CHECK(spotify_urlencode("晴天", out, sizeof(out)) && !strcmp(out, "%E6%99%B4%E5%A4%A9"));
    CHECK(spotify_urlencode("", out, sizeof(out)) && !out[0]);
    CHECK(!spotify_urlencode("晴天", tiny, sizeof(tiny)) && !tiny[0]);     // never half a URL
    CHECK(spotify_urlencode("abc", tiny, 4) && !spotify_urlencode("abcd", tiny, 4));

    CHECK(spotify_authorize_url("client 1", REDIRECT, "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM", out, sizeof(out)));
    CHECK(!strcmp(out, "https://accounts.spotify.com/authorize?response_type=code&client_id=client%201"
                       "&redirect_uri=http%3A%2F%2F127.0.0.1%3A8888%2Fcallback"
                       "&code_challenge_method=S256&code_challenge=E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"
                       "&scope=user-read-playback-state%20user-modify-playback-state%20user-read-currently-playing"));
    CHECK(!spotify_authorize_url("id", REDIRECT, "challenge", out, 100) && !out[0]);

    CHECK(spotify_token_body_code("id", "c/o+de", REDIRECT, "verifier~1", out, sizeof(out)));
    CHECK(!strcmp(out, "grant_type=authorization_code&code=c%2Fo%2Bde"
                       "&redirect_uri=http%3A%2F%2F127.0.0.1%3A8888%2Fcallback&client_id=id&code_verifier=verifier~1"));
    CHECK(!strstr(out, "secret"));
    CHECK(spotify_token_body_refresh("id", "re fresh", out, sizeof(out)));
    CHECK(!strcmp(out, "grant_type=refresh_token&refresh_token=re%20fresh&client_id=id"));
    CHECK(!spotify_token_body_refresh("id", "refresh", out, 20) && !out[0]);

    CHECK(spotify_lrclib_url("晴天", "周杰伦", 269400, out, sizeof(out)));
    CHECK(!strcmp(out, "https://lrclib.net/api/get?track_name=%E6%99%B4%E5%A4%A9"
                       "&artist_name=%E5%91%A8%E6%9D%B0%E4%BC%A6&duration=269"));
    CHECK(spotify_lrclib_url("Don't Stop & Go", "AC/DC", 1500, out, sizeof(out)));
    CHECK(!strcmp(out, "https://lrclib.net/api/get?track_name=Don%27t%20Stop%20%26%20Go&artist_name=AC%2FDC&duration=2"));
    CHECK(spotify_lrclib_url("a", "b", 0, out, sizeof(out)) && !strstr(out, "duration"));
}

static void test_paste(void)
{
    char code[SPOTIFY_CODE_SIZE], tiny[8];

    CHECK(spotify_extract_code(REDIRECT "?code=AQD_x-y.z~1&state=abc", code, sizeof(code)) == SPOTIFY_PASTE_CODE);
    CHECK(!strcmp(code, "AQD_x-y.z~1"));
    CHECK(spotify_extract_code("  " REDIRECT "?state=abc&code=AQD%2Fx%2by#frag\r\n", code, sizeof(code)) == SPOTIFY_PASTE_CODE);
    CHECK(!strcmp(code, "AQD/x+y"));
    CHECK(spotify_extract_code("code=AQD123&state=abc", code, sizeof(code)) == SPOTIFY_PASTE_CODE && !strcmp(code, "AQD123"));
    CHECK(spotify_extract_code("?code=AQD123", code, sizeof(code)) == SPOTIFY_PASTE_CODE && !strcmp(code, "AQD123"));
    CHECK(spotify_extract_code("\tAQD_bare-code\n", code, sizeof(code)) == SPOTIFY_PASTE_CODE && !strcmp(code, "AQD_bare-code"));
    // "xcode" and "codex" are other parameters.
    CHECK(spotify_extract_code("?xcode=1&codex=2&code=3", code, sizeof(code)) == SPOTIFY_PASTE_CODE && !strcmp(code, "3"));
    CHECK(spotify_extract_code("?code=a%zzb%4", code, sizeof(code)) == SPOTIFY_PASTE_CODE && !strcmp(code, "a%zzb%4"));
    CHECK(spotify_extract_code("?code=a%00b", code, sizeof(code)) == SPOTIFY_PASTE_CODE && !strcmp(code, "ab"));

    CHECK(spotify_extract_code(REDIRECT "?error=access_denied&state=abc", code, sizeof(code)) == SPOTIFY_PASTE_ERROR);
    CHECK(!strcmp(code, "access_denied"));
    CHECK(spotify_extract_code("code=x&error=invalid_scope", code, sizeof(code)) == SPOTIFY_PASTE_ERROR);
    CHECK(spotify_extract_code("error=", code, sizeof(code)) == SPOTIFY_PASTE_ERROR && code[0]);

    CHECK(spotify_extract_code("", code, sizeof(code)) == SPOTIFY_PASTE_NOTHING && !code[0]);
    CHECK(spotify_extract_code("   \n", code, sizeof(code)) == SPOTIFY_PASTE_NOTHING);
    CHECK(spotify_extract_code(REDIRECT, code, sizeof(code)) == SPOTIFY_PASTE_NOTHING && !code[0]);
    CHECK(spotify_extract_code(REDIRECT "?state=abc", code, sizeof(code)) == SPOTIFY_PASTE_NOTHING);
    CHECK(spotify_extract_code(REDIRECT "?code=", code, sizeof(code)) == SPOTIFY_PASTE_NOTHING);
    CHECK(spotify_extract_code("?code=123456789", tiny, sizeof(tiny)) == SPOTIFY_PASTE_NOTHING && !tiny[0]);
    CHECK(spotify_extract_code("123456789", tiny, sizeof(tiny)) == SPOTIFY_PASTE_NOTHING && !tiny[0]);
    CHECK(spotify_extract_code("1234567", tiny, sizeof(tiny)) == SPOTIFY_PASTE_CODE);
}

static void test_token(void)
{
    spotify_token_t token;
    const char *full = "{\"access_token\":\"access-1\",\"token_type\":\"Bearer\",\"scope\":\"a b\","
                       "\"expires_in\":3600,\"refresh_token\":\"refresh-1\"}";
    CHECK(spotify_parse_token(full, strlen(full), &token));
    CHECK(!strcmp(token.access, "access-1") && !strcmp(token.refresh, "refresh-1") && token.expires_in == 3600);

    const char *kept = "{\"access_token\":\"access-2\",\"expires_in\":1800}";    // refresh token not rotated
    CHECK(spotify_parse_token(kept, strlen(kept), &token));
    CHECK(!strcmp(token.access, "access-2") && !token.refresh[0] && token.expires_in == 1800);

    const char *denied = "{\"error\":\"invalid_grant\",\"error_description\":\"Refresh token revoked\"}";
    CHECK(!spotify_parse_token(denied, strlen(denied), &token) && !token.access[0]);
    CHECK(!spotify_parse_token("{\"access_token\":17}", 19, &token));
    CHECK(!spotify_parse_token("{\"access_token\":\"\"}", 19, &token));
    CHECK(!spotify_parse_token("{\"access_tok", 12, &token));
    CHECK(!spotify_parse_token("[1,2]", 5, &token));
    CHECK(!spotify_parse_token("", 0, &token));
    CHECK(!spotify_parse_token(NULL, 0, &token));

    // A token too long to store must not be cut short.
    static char big[SPOTIFY_ACCESS_SIZE + 64];
    char *p = big + sprintf(big, "{\"access_token\":\"");
    memset(p, 'a', SPOTIFY_ACCESS_SIZE);
    strcpy(p + SPOTIFY_ACCESS_SIZE, "\"}");
    CHECK(!spotify_parse_token(big, strlen(big), &token) && !token.access[0]);
    strcpy(p + SPOTIFY_ACCESS_SIZE - 1, "\"}");
    CHECK(spotify_parse_token(big, strlen(big), &token) && strlen(token.access) == SPOTIFY_ACCESS_SIZE - 1);
}

static const char track_json[] =
    "{\"device\":{\"id\":\"d1\",\"is_active\":true,\"name\":\"客厅音箱\",\"type\":\"Speaker\","
    "\"volume_percent\":47,\"supports_volume\":true},"
    "\"repeat_state\":\"off\",\"shuffle_state\":false,\"timestamp\":1700000000000,"
    "\"progress_ms\":61500,\"is_playing\":true,\"currently_playing_type\":\"track\","
    "\"item\":{\"album\":{\"name\":\"叶惠美\",\"images\":["
    "{\"url\":\"https://i.scdn.co/image/large\",\"height\":640,\"width\":640},"
    "{\"url\":\"https://i.scdn.co/image/medium\",\"height\":300,\"width\":300},"
    "{\"url\":\"https://i.scdn.co/image/small\",\"height\":64,\"width\":64}]},"
    "\"artists\":[{\"name\":\"周杰伦\"},{\"name\":\"Lara 梁心颐\"},{\"name\":\"\"},{\"name\":\"Gary\"}],"
    "\"duration_ms\":269400,\"id\":\"track123\",\"name\":\"晴天\",\"type\":\"track\",\"uri\":\"spotify:track:track123\"}}";

static void test_player(void)
{
    spotify_state_t s;

    CHECK(player(track_json, &s));
    CHECK(s.active && s.has_track && s.is_playing && !s.is_episode && !s.is_ad && s.supports_volume);
    CHECK(!strcmp(s.title, "晴天") && !strcmp(s.artist, "周杰伦、Lara 梁心颐、Gary"));
    CHECK(!strcmp(s.first_artist, "周杰伦") && !strcmp(s.device, "客厅音箱"));
    CHECK(s.volume == 47 && s.progress_ms == 61500 && s.duration_ms == 269400);
    CHECK(!strcmp(s.track_id, "track123") && !strcmp(s.image, "https://i.scdn.co/image/medium"));

    // Only pictures smaller than the screen's cover: the largest. Width unknown: the first.
    CHECK(player("{\"device\":{\"name\":\"d\"},\"item\":{\"id\":\"t\",\"name\":\"n\",\"album\":{\"images\":["
                 "{\"url\":\"u64\",\"width\":64},{\"url\":\"u200\",\"width\":200},{\"url\":\"u100\",\"width\":100}]}}}", &s));
    CHECK(!strcmp(s.image, "u200"));
    CHECK(player("{\"device\":{\"name\":\"d\"},\"item\":{\"id\":\"t\",\"name\":\"n\",\"album\":{\"images\":["
                 "{\"url\":\"first\",\"width\":null},{\"url\":\"second\",\"width\":null}]}}}", &s));
    CHECK(!strcmp(s.image, "first"));
    CHECK(player("{\"device\":{\"name\":\"d\"},\"item\":{\"id\":\"t\",\"name\":\"n\",\"album\":{\"images\":["
                 "{\"url\":\"u64\",\"width\":64},{\"url\":\"u280\",\"width\":280},{\"url\":\"u640\",\"width\":640}]}}}", &s));
    CHECK(!strcmp(s.image, "u280"));
    CHECK(player("{\"device\":{\"name\":\"d\"},\"item\":{\"id\":\"t\",\"name\":\"n\",\"album\":{\"images\":[]}}}", &s));
    CHECK(!s.image[0] && s.has_track && !s.artist[0]);

    // A podcast: the show stands in for the artist.
    CHECK(player("{\"device\":{\"name\":\"iPhone\",\"volume_percent\":100,\"supports_volume\":true},"
                 "\"progress_ms\":1000,\"is_playing\":false,\"currently_playing_type\":\"episode\","
                 "\"item\":{\"id\":\"ep9\",\"name\":\"第 12 期\",\"duration_ms\":3600000,\"type\":\"episode\","
                 "\"images\":[{\"url\":\"e640\",\"width\":640},{\"url\":\"e300\",\"width\":300}],"
                 "\"show\":{\"name\":\"故事 FM\",\"publisher\":\"p\",\"images\":[{\"url\":\"show\",\"width\":640}]}}}", &s));
    CHECK(s.active && s.has_track && s.is_episode && !s.is_playing && s.volume == 100);
    CHECK(!strcmp(s.title, "第 12 期") && !strcmp(s.artist, "故事 FM") && !strcmp(s.track_id, "ep9"));
    CHECK(!strcmp(s.image, "e300") && s.duration_ms == 3600000);

    // Between tracks, and an advertisement.
    CHECK(player("{\"device\":{\"name\":\"PC\",\"volume_percent\":30,\"supports_volume\":true},"
                 "\"progress_ms\":null,\"is_playing\":false,\"currently_playing_type\":\"unknown\",\"item\":null}", &s));
    CHECK(s.active && !s.has_track && !s.is_playing && !s.is_ad && !s.title[0] && !s.track_id[0]);
    CHECK(!strcmp(s.device, "PC") && s.volume == 30 && s.progress_ms == 0);
    CHECK(player("{\"device\":{\"name\":\"PC\"},\"is_playing\":true,\"currently_playing_type\":\"ad\",\"item\":null}", &s));
    CHECK(s.is_ad && !s.has_track && s.is_playing);

    // HTTP 204.
    CHECK(player("", &s) && !s.active && !s.has_track && s.volume == -1);
    CHECK(player(" \r\n", &s) && !s.active);
    CHECK(spotify_parse_player(NULL, 0, &s) && !s.active);

    // Damaged answers are refused, whatever they are cut at.
    CHECK(!player("{\"device\":{\"name\":\"PC\"", &s) && !s.active);
    CHECK(!player("<html>502 Bad Gateway</html>", &s));
    CHECK(!player("[]", &s) && !player("null", &s) && !player("\"text\"", &s) && !player("{\"a\":\"\\u12", &s));
    for (size_t n = 1; n < sizeof(track_json) - 1; n++) {
        char *cut = malloc(n);
        CHECK(cut);
        memcpy(cut, track_json, n);
        bool ok = spotify_parse_player(cut, n, &s);
        free(cut);
        checks++;
        if (ok) {
            fprintf(stderr, "accepted the answer cut at %zu bytes\n", n);
            exit(1);
        }
    }

    // Right syntax, wrong types.
    CHECK(player("{\"device\":17,\"item\":\"x\",\"is_playing\":\"yes\",\"progress_ms\":\"1\"}", &s));
    CHECK(!s.active && !s.has_track && !s.is_playing && s.progress_ms == 0);
    CHECK(player("{\"device\":{\"name\":5,\"volume_percent\":\"loud\"},\"progress_ms\":-5,"
                 "\"item\":{\"id\":7,\"name\":null,\"artists\":{\"name\":\"x\"},\"album\":[1],\"duration_ms\":1e30}}", &s));
    CHECK(s.active && s.has_track && !s.device[0] && s.volume == -1 && s.progress_ms == 0);
    CHECK(s.duration_ms == UINT32_MAX && !s.title[0] && !s.track_id[0]);

    // A device that cannot change volume.
    CHECK(player("{\"device\":{\"name\":\"电视\",\"volume_percent\":null,\"supports_volume\":false},"
                 "\"is_playing\":true,\"item\":{\"id\":\"t\",\"name\":\"n\"}}", &s));
    CHECK(s.active && !s.supports_volume && s.volume == -1);
    CHECK(player("{\"device\":{\"name\":\"电视\",\"volume_percent\":100,\"supports_volume\":false}}", &s));
    CHECK(!s.supports_volume && s.volume == -1);
    CHECK(player("{\"device\":{\"name\":\"旧\",\"volume_percent\":250}}", &s) && s.supports_volume && s.volume == 100);

    // A local file has no id. Long names are cut between characters.
    CHECK(player("{\"device\":{\"name\":\"d\"},\"item\":{\"id\":null,\"uri\":\"spotify:local:a:b:c:200\",\"name\":\"n\"}}", &s));
    CHECK(!strcmp(s.track_id, "spotify:local:a:b:c:200"));
    char json[1200], *p = json + sprintf(json, "{\"device\":{\"name\":\"d\"},\"item\":{\"id\":\"t\",\"artists\":[{\"name\":\"a\"}],\"name\":\"");
    for (int i = 0; i < 100; i++) p += sprintf(p, "晴");
    strcpy(p, "\"}}");
    CHECK(player(json, &s));
    CHECK(strlen(s.title) == 126 && !strncmp(s.title + 123, "晴", 4));
}

static void test_other(void)
{
    char reason[32];
    const char *premium = "{\"error\":{\"status\":403,\"message\":\"Player command failed: Premium required\","
                          "\"reason\":\"PREMIUM_REQUIRED\"}}";
    spotify_parse_error_reason(premium, strlen(premium), reason, sizeof(reason));
    CHECK(!strcmp(reason, "PREMIUM_REQUIRED"));
    spotify_parse_error_reason("{\"error\":{\"status\":403}}", 24, reason, sizeof(reason));
    CHECK(!reason[0]);
    spotify_parse_error_reason("{\"error\":\"invalid_grant\"}", 25, reason, sizeof(reason));
    CHECK(!reason[0]);
    spotify_parse_error_reason("", 0, reason, sizeof(reason));
    CHECK(!reason[0]);
    spotify_parse_error_reason("{\"err", 5, reason, sizeof(reason));
    CHECK(!reason[0]);

    const char *found = "{\"id\":1,\"trackName\":\"晴天\",\"instrumental\":false,\"plainLyrics\":\"故事的小黄花\","
                        "\"syncedLyrics\":\"[00:29.26] 故事的小黄花\\n[00:32.70] 从出生那年就飘着\"}";
    char *lrc = spotify_parse_lyrics(found, strlen(found));
    CHECK(lrc && !strcmp(lrc, "[00:29.26] 故事的小黄花\n[00:32.70] 从出生那年就飘着"));
    free(lrc);
    CHECK(!spotify_parse_lyrics("{\"plainLyrics\":\"x\",\"syncedLyrics\":null}", 39));
    CHECK(!spotify_parse_lyrics("{\"syncedLyrics\":\"\"}", 19));
    CHECK(!spotify_parse_lyrics("{\"syncedLyrics\":\" \\n\"}", 22));
    CHECK(!spotify_parse_lyrics("{\"code\":404,\"name\":\"TrackNotFound\"}", 35));
    CHECK(!spotify_parse_lyrics("{\"syncedLyrics\":\"[00:0", 23));
    CHECK(!spotify_parse_lyrics("", 0));
}

int main(void)
{
    test_pkce();
    test_urls();
    test_paste();
    test_token();
    test_player();
    test_other();
    printf("spotify: %d checks passed\n", checks);
    return 0;
}
