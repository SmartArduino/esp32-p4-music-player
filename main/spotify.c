// The Spotify remote task: polls what the account is playing elsewhere,
// publishes it to the screen and sends the controls. All network traffic
// happens in this one task, callers from other tasks only queue work.
#include "spotify.h"
#include "net.h"
#include "remote.h"
#include "spotify_core.h"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum {
    JSON_LIMIT = 64 * 1024, COVER_LIMIT = 512 * 1024, TIMEOUT_MS = 8000,
    POLL_PLAYING_MS = 2000, POLL_IDLE_MS = 5000, CONFIRM_MS = 400, NOTICE_MS = 3000,
    LOGIN_WAIT_MS = 30000, REFRESH_EARLY_MS = 60000, MAX_FAILURES = 3,
    NO_ANSWER = -1, SIGNED_OUT = -2,        // next to HTTP status codes
};

#define REDIRECT "http://127.0.0.1:8888/callback"
#define TOKEN_URL "https://accounts.spotify.com/api/token"
#define PLAYER "https://api.spotify.com/v1/me/player"

typedef enum { MSG_COMMAND, MSG_LOGIN, MSG_WAKE } kind_t;
typedef struct { kind_t kind; command_t cmd; int value; } message_t;

static const char *TAG = "spotify";
static QueueHandle_t queue;
static volatile bool selected;

// Shared with the web server's task, guarded by the mutex. The task works on
// its own copies and notices changes through the generation counter.
static SemaphoreHandle_t guard, login_lock, login_done;
static char client_id[64], refresh[SPOTIFY_REFRESH_SIZE], verifier[SPOTIFY_VERIFIER_SIZE];
static char pending_code[SPOTIFY_CODE_SIZE];
static uint32_t generation;
static const char *login_result;

// Everything below belongs to the task. The large ones are static to keep
// them off its stack.
static uint32_t seen_generation;
static char my_client[sizeof(client_id)], my_refresh[SPOTIFY_REFRESH_SIZE];
static char access_token[SPOTIFY_ACCESS_SIZE], bearer[SPOTIFY_ACCESS_SIZE + 8];
static char form[2048], url[1024];
static spotify_token_t token;
static spotify_state_t state, parsed;       // the last good answer, and a scratch
static remote_info_t info;
static bool have_state, expired;
static char key[sizeof(state.track_id)];    // the track the cover and lyrics belong to
static bool need_cover, need_lyrics;
static int64_t expires_at, poll_at, blocked_until, notice_until;    // ms since boot
static const char *notice;
static int failures, retry_after;
static esp_http_client_handle_t api_client; // kept open between polls

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void store(const char *name, const char *value)
{
    nvs_handle_t nvs;
    if (nvs_open("spotify", NVS_READWRITE, &nvs) != ESP_OK) return;
    if (value[0]) nvs_set_str(nvs, name, value);
    else nvs_erase_key(nvs, name);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void wake(void)
{
    message_t m = {MSG_WAKE, 0, 0};
    if (queue) xQueueSend(queue, &m, 0);
}

// ---- HTTP ------------------------------------------------------------------

// Response headers only arrive through events. Bodies are read directly.
static esp_err_t on_event(esp_http_client_event_t *event)
{
    if (event->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(event->header_key, "Retry-After"))
        retry_after = atoi(event->header_value);
    return ESP_OK;
}

static void drop(esp_http_client_handle_t *client)
{
    if (*client) esp_http_client_cleanup(*client);
    *client = NULL;
}

// One request. Returns the HTTP status or NO_ANSWER. keep: a connection to
// reuse, NULL for a single request. body: NULL to throw the answer away,
// otherwise the caller frees it. A body over the limit counts as no body.
static int request(esp_http_client_handle_t *keep, esp_http_client_method_t method, const char *address,
                   bool authorised, const char *post, size_t limit, char **body, size_t *length)
{
    int post_length = post ? (int)strlen(post) : 0, status = NO_ANSWER;
    if (body) *body = NULL, *length = 0;
    retry_after = 0;
    for (int attempt = 0; attempt < 2 && status == NO_ANSWER; attempt++) {
        bool reused = keep && *keep;
        esp_http_client_handle_t client = reused ? *keep : NULL;
        if (!client) {
            esp_http_client_config_t config = {
                .url = address, .timeout_ms = TIMEOUT_MS, .crt_bundle_attach = esp_crt_bundle_attach,
                .event_handler = on_event, .keep_alive_enable = true, .user_agent = "esp32-p4-music-player",
                .buffer_size = 2048, .buffer_size_tx = 2048,    // the bearer token is one long header
            };
            client = esp_http_client_init(&config);
            if (!client) return NO_ANSWER;
            if (keep) *keep = client;
        } else {
            esp_http_client_set_url(client, address);
        }
        esp_http_client_set_method(client, method);
        if (authorised) esp_http_client_set_header(client, "Authorization", bearer);
        if (post) esp_http_client_set_header(client, "Content-Type", "application/x-www-form-urlencoded");

        bool whole = false;
        if (esp_http_client_open(client, post_length) == ESP_OK &&
            (!post_length || esp_http_client_write(client, post, post_length) == post_length) &&
            esp_http_client_fetch_headers(client) >= 0) {
            status = esp_http_client_get_status_code(client);
            char *data = body ? heap_caps_malloc(limit + 1, MALLOC_CAP_SPIRAM) : NULL;
            if (data) {
                int n = esp_http_client_read_response(client, data, (int)limit);
                whole = n >= 0 && esp_http_client_is_complete_data_received(client);
                if (whole) {
                    data[n] = 0;
                    *body = data;
                    *length = (size_t)n;
                } else {
                    free(data);
                }
            } else if (!body) {
                whole = esp_http_client_flush_response(client, NULL) == ESP_OK;
            }
        }
        // A connection with an unread rest cannot carry the next request.
        if (!whole || !keep) esp_http_client_close(client);
        if (!keep) esp_http_client_cleanup(client);
        // An idle connection may have been closed by the server: once more on
        // a new one. Not for POST, which would skip two tracks if the first
        // attempt did arrive.
        if (!reused || method == HTTP_METHOD_POST) break;
    }
    return status;
}

// ---- tokens ----------------------------------------------------------------

// Takes over what the web server's task changed.
static void adopt(void)
{
    xSemaphoreTake(guard, portMAX_DELAY);
    bool changed = seen_generation != generation;
    seen_generation = generation;
    strcpy(my_client, client_id);
    strcpy(my_refresh, refresh);
    xSemaphoreGive(guard);
    if (changed) {
        access_token[0] = 0;
        have_state = false;
        key[0] = 0;
        need_cover = need_lyrics = false;
        if (my_refresh[0]) expired = false;
    }
}

static void block(void)
{
    blocked_until = now_ms() + (retry_after > 0 ? retry_after : 5) * 1000LL;
    ESP_LOGW(TAG, "rate limited for %d s", retry_after);
}

static void accept_token(void)
{
    strcpy(access_token, token.access);
    snprintf(bearer, sizeof(bearer), "Bearer %s", access_token);
    expires_at = now_ms() + token.expires_in * 1000LL;
    memset(&token, 0, sizeof(token));
}

// 200 when there is a usable access token, SIGNED_OUT, or NO_ANSWER for try later.
static int ensure_token(void)
{
    if (access_token[0] && now_ms() < expires_at - REFRESH_EARLY_MS) return 200;
    if (!my_refresh[0]) return SIGNED_OUT;
    if (now_ms() < blocked_until) return NO_ANSWER;
    char *body = NULL;
    size_t length = 0;
    access_token[0] = 0;
    spotify_token_body_refresh(my_client, my_refresh, form, sizeof(form));
    int status = request(NULL, HTTP_METHOD_POST, TOKEN_URL, false, form, JSON_LIMIT, &body, &length);
    memset(form, 0, sizeof(form));
    bool ok = status == 200 && body && spotify_parse_token(body, length, &token);
    if (body) memset(body, 0, length);
    free(body);
    ESP_LOGI(TAG, "token refresh: %d", status);
    if (ok) {
        // PKCE refresh tokens are replaced on use: keep the new one.
        if (token.refresh[0] && strcmp(token.refresh, my_refresh)) {
            strcpy(my_refresh, token.refresh);
            xSemaphoreTake(guard, portMAX_DELAY);
            bool mine = seen_generation == generation;
            if (mine) strcpy(refresh, my_refresh);
            xSemaphoreGive(guard);
            if (mine) store("refresh", my_refresh);
        }
        accept_token();
        return 200;
    }
    if (status == 400 || status == 401) {       // revoked, or the app was removed
        xSemaphoreTake(guard, portMAX_DELAY);
        bool mine = seen_generation == generation;
        if (mine) refresh[0] = 0;
        xSemaphoreGive(guard);
        if (mine) store("refresh", "");
        my_refresh[0] = 0;
        expired = true;
        return SIGNED_OUT;
    }
    if (status == 429) block();
    return NO_ANSWER;
}

// A Web API request with the access token, refreshed once when it is refused.
static int api(esp_http_client_method_t method, const char *address, char **body, size_t *length)
{
    int status = NO_ANSWER;
    if (body) *body = NULL, *length = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        int ready = ensure_token();
        if (ready != 200) return ready;
        status = request(&api_client, method, address, true, NULL, JSON_LIMIT, body, length);
        if (status != 401) break;
        if (body) {
            free(*body);
            *body = NULL;
        }
        access_token[0] = 0;
    }
    if (status == 429) block();
    if (status == 401) status = NO_ANSWER;      // refused with a new token too: try later
    return status;
}

// The exchange of the pasted code, for spotify_finish_login() waiting outside.
static void exchange_code(void)
{
    char *body = NULL;
    size_t length = 0;
    static char code_verifier[SPOTIFY_VERIFIER_SIZE];
    const char *result = NULL;

    xSemaphoreTake(guard, portMAX_DELAY);
    strcpy(my_client, client_id);
    strcpy(code_verifier, verifier);
    bool built = spotify_token_body_code(my_client, pending_code, REDIRECT, code_verifier, form, sizeof(form));
    memset(pending_code, 0, sizeof(pending_code));
    xSemaphoreGive(guard);

    int status = built ? request(NULL, HTTP_METHOD_POST, TOKEN_URL, false, form, JSON_LIMIT, &body, &length) : 0;
    memset(form, 0, sizeof(form));
    ESP_LOGI(TAG, "login: %d", status);
    if (!built) {
        result = "授权码太长";
    } else if (status == 200 && body && spotify_parse_token(body, length, &token) && token.refresh[0]) {
        strcpy(my_refresh, token.refresh);
        xSemaphoreTake(guard, portMAX_DELAY);
        strcpy(refresh, my_refresh);
        verifier[0] = 0;
        seen_generation = ++generation;
        xSemaphoreGive(guard);
        store("client", my_client);
        store("refresh", my_refresh);
        accept_token();
        expired = false;
        have_state = false;
        key[0] = 0;
        blocked_until = 0;
    } else if (status == NO_ANSWER) {
        result = "连不上 Spotify，检查网络后重试";
    } else if (status == 400) {
        // Codes work once and for a short time only.
        result = "授权码无效或已过期，请重新打开登录链接";
    } else {
        result = "Spotify 拒绝了登录请求，请重试";
    }
    if (built && body) {
        memset(body, 0, length);
        free(body);
    }
    memset(&token, 0, sizeof(token));
    login_result = result;
    xSemaphoreGive(login_done);
}

// ---- the screen ------------------------------------------------------------

// Nothing to show, and why.
static void blank(const char *status)
{
    memset(&info, 0, sizeof(info));
    info.volume = -1;
    snprintf(info.status, sizeof(info.status), "%s", status);
    have_state = false;
    key[0] = 0;
    need_cover = need_lyrics = false;
    remote_publish(SRC_SPOTIFY, &info);
}

static void blank_signed_out(void)
{
    char text[sizeof(info.status)];
    snprintf(text, sizeof(text), expired ? "Spotify 授权已失效\n在浏览器打开 http://%s/ 重新登录"
                                         : "未登录 Spotify\n在浏览器打开 http://%s/ 完成登录", net_ip());
    blank(text);
}

// Publishes the last answer. A short notice may ride along in status while
// the track stays where it is.
static void show(void)
{
    memset(&info, 0, sizeof(info));
    info.volume = state.volume;
    info.seekable = true;
    snprintf(info.device, sizeof(info.device), "%s", state.device);
    if (!state.active) {
        snprintf(info.status, sizeof(info.status), "没有正在播放的设备\n先在手机或电脑上的 Spotify 开始播放");
    } else if (state.has_track) {
        info.state = state.is_playing ? PLAYING : PAUSED;
        snprintf(info.title, sizeof(info.title), "%s", state.title);
        snprintf(info.artist, sizeof(info.artist), "%s", state.artist);
        snprintf(info.track_key, sizeof(info.track_key), "%s", state.track_id);
        info.position_ms = state.progress_ms;
        info.duration_ms = state.duration_ms;
    } else if (state.is_ad) {
        info.state = state.is_playing ? PLAYING : PAUSED;
        info.seekable = false;
        snprintf(info.title, sizeof(info.title), "广告");
        snprintf(info.track_key, sizeof(info.track_key), "ad");
    } else {
        snprintf(info.status, sizeof(info.status), "没有正在播放的内容\n在 Spotify 里选一首歌");
    }
    if (!info.status[0] && notice && now_ms() < notice_until)
        snprintf(info.status, sizeof(info.status), "%s", notice);
    remote_publish(SRC_SPOTIFY, &info);     // a new key clears the old cover and lyrics

    const char *current = state.active && state.has_track ? state.track_id : "";
    if (strcmp(key, current)) {
        snprintf(key, sizeof(key), "%s", current);
        need_cover = current[0] && state.image[0];
        need_lyrics = current[0] && !state.is_episode && state.title[0] && state.first_artist[0];
    }
}

static void set_notice(const char *text)
{
    notice = text;
    notice_until = now_ms() + NOTICE_MS;
}

// Asks Spotify what is playing. True when the answer is new and good.
static bool poll_player(void)
{
    static const char rate_limited[] = "请求过于频繁，稍后自动重试";
    char *body = NULL;
    size_t length = 0;
    bool fresh = false;

    poll_at = now_ms() + POLL_IDLE_MS;
    if (!selected) return false;
    if (!net_connected()) {
        blank("没有网络\n请先连接 Wi-Fi");
        return false;
    }
    if (!my_refresh[0]) {
        blank_signed_out();
        return false;
    }
    if (now_ms() < blocked_until) {
        poll_at = blocked_until;
        if (have_state) {
            set_notice(rate_limited);
            notice_until = blocked_until;
            show();
        } else {
            blank(rate_limited);
        }
        return false;
    }

    int status = api(HTTP_METHOD_GET, PLAYER "?additional_types=episode", &body, &length);
    if (status == 200 && body && spotify_parse_player(body, length, &parsed)) {
        state = parsed;
        fresh = true;
    } else if (status == 204) {
        spotify_parse_player(NULL, 0, &state);
        fresh = true;
    }
    free(body);
    if (fresh) {
        failures = 0;
        have_state = true;
        show();
        if (state.active && state.is_playing) poll_at = now_ms() + POLL_PLAYING_MS;
    } else if (status == SIGNED_OUT) {
        blank_signed_out();
    } else if (status == 429) {
        poll_at = now_ms();                 // comes back through the branch above
    } else {
        ESP_LOGW(TAG, "player: %d", status);
        // One lost answer should not wipe the screen.
        if (++failures >= MAX_FAILURES) blank("连不上 Spotify，稍后自动重试");
    }
    return fresh;
}

static void control(command_t cmd, int value)
{
    esp_http_client_method_t method = HTTP_METHOD_PUT;
    char *body = NULL;
    size_t length = 0;
    message_t next;

    if (!selected || !my_refresh[0] || !net_connected()) return;
    // Dragging a slider queues many values. Only the last one matters, and
    // Spotify limits the request rate.
    while ((cmd == CMD_SEEK || cmd == CMD_VOLUME) && xQueuePeek(queue, &next, 0) &&
           next.kind == MSG_COMMAND && next.cmd == cmd) {
        xQueueReceive(queue, &next, 0);
        value = next.value;
    }
    if (now_ms() < blocked_until) return;   // the screen already says why

    switch (cmd) {
    case CMD_TOGGLE:
        snprintf(url, sizeof(url), PLAYER "/%s", have_state && state.is_playing ? "pause" : "play");
        break;
    case CMD_NEXT:
    case CMD_PREV:
        method = HTTP_METHOD_POST;
        snprintf(url, sizeof(url), PLAYER "/%s", cmd == CMD_NEXT ? "next" : "previous");
        break;
    case CMD_SEEK:
        snprintf(url, sizeof(url), PLAYER "/seek?position_ms=%d", value < 0 ? 0 : value);
        break;
    case CMD_VOLUME:
        if (have_state && !state.supports_volume) return;
        snprintf(url, sizeof(url), PLAYER "/volume?volume_percent=%d", value < 0 ? 0 : value > 100 ? 100 : value);
        break;
    default:
        return;
    }
    int status = api(method, url, &body, &length);
    ESP_LOGI(TAG, "control %d: %d", (int)cmd, status);
    if (status == 403) {
        char reason[32];
        spotify_parse_error_reason(body, length, reason, sizeof(reason));
        // Free accounts cannot be controlled. Other refusals are about this
        // one command, skipping during an advertisement for example.
        set_notice(!reason[0] || !strcmp(reason, "PREMIUM_REQUIRED") ? "播放控制需要 Spotify Premium"
                                                                    : "Spotify 现在不允许这个操作");
    }
    free(body);
    // The screen follows what Spotify reports, not what was asked for.
    poll_at = now_ms() + CONFIRM_MS;
}

// ---- cover and lyrics ------------------------------------------------------

static void fetch_cover(void)
{
    char *jpeg;
    size_t length = 0;
    if (strncmp(state.image, "https://", 8)) return;
    int status = request(NULL, HTTP_METHOD_GET, state.image, false, NULL, COVER_LIMIT, &jpeg, &length);
    if (status == 200 && jpeg && length) remote_publish_cover(SRC_SPOTIFY, key, (const uint8_t *)jpeg, length);
    else ESP_LOGW(TAG, "cover: %d", status);
    free(jpeg);
}

static void fetch_lyrics(void)
{
    char *body = NULL;
    size_t length = 0;
    if (!spotify_lrclib_url(state.title, state.first_artist, state.duration_ms, url, sizeof(url))) return;
    int status = request(NULL, HTTP_METHOD_GET, url, false, NULL, JSON_LIMIT, &body, &length);
    char *lrc = status == 200 && body ? spotify_parse_lyrics(body, length) : NULL;
    if (lrc) remote_publish_lyrics(SRC_SPOTIFY, key, lrc, strlen(lrc));
    ESP_LOGI(TAG, "lyrics: %d%s", status, lrc ? "" : ", none");
    free(lrc);
    free(body);
}

static void task(void *arg)
{
    (void)arg;
    for (;;) {
        message_t m;
        int64_t wait = poll_at - now_ms();
        TickType_t ticks = !selected ? portMAX_DELAY : wait > 0 ? pdMS_TO_TICKS(wait) : 0;
        if (xQueueReceive(queue, &m, ticks)) {
            adopt();
            if (m.kind == MSG_LOGIN) exchange_code();
            if (m.kind == MSG_COMMAND) control(m.cmd, m.value);
            if (m.kind != MSG_COMMAND) poll_at = now_ms();
            if (!selected) {
                // Nothing is asked while hidden. Forget the track so that the
                // cover and lyrics are fetched again when the source returns.
                drop(&api_client);
                have_state = false;
                key[0] = 0;
                need_cover = need_lyrics = false;
            }
            continue;
        }
        adopt();
        if (!poll_player() || !state.has_track || strcmp(state.track_id, key)) continue;
        // One slow step per round, each right after a poll that confirmed the
        // track is still the same. Whatever goes wrong there, the track stays.
        if (need_cover) {
            need_cover = false;
            fetch_cover();
            if (need_lyrics) poll_at = now_ms();
        } else if (need_lyrics) {
            need_lyrics = false;
            fetch_lyrics();
        }
    }
}

// ---- called from other tasks -----------------------------------------------

void spotify_start(void)
{
    if (queue) return;
    nvs_handle_t nvs;
    if (nvs_open("spotify", NVS_READONLY, &nvs) == ESP_OK) {
        size_t size = sizeof(client_id);
        if (nvs_get_str(nvs, "client", client_id, &size) != ESP_OK) client_id[0] = 0;
        size = sizeof(refresh);
        if (nvs_get_str(nvs, "refresh", refresh, &size) != ESP_OK) refresh[0] = 0;
        nvs_close(nvs);
    }
    if (!client_id[0]) refresh[0] = 0;
    guard = xSemaphoreCreateMutex();
    login_lock = xSemaphoreCreateMutex();
    login_done = xSemaphoreCreateBinary();
    QueueHandle_t q = xQueueCreate(8, sizeof(message_t));
    if (!guard || !login_lock || !login_done || !q) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }
    generation = 1;                         // makes the task read the credentials
    queue = q;
    if (xTaskCreate(task, "spotify", 8192, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "no task");
        queue = NULL;
    }
}

void spotify_select(bool on)
{
    selected = on;
    wake();
}

void spotify_command(command_t cmd, int value)
{
    message_t m = {MSG_COMMAND, cmd, value};
    if (queue) xQueueSend(queue, &m, 0);
}

bool spotify_signed_in(void)
{
    return refresh[0] != 0;
}

const char *spotify_client_id(void)
{
    return client_id;
}

bool spotify_begin_login(const char *id, char *out, size_t out_length)
{
    uint8_t random[SPOTIFY_VERIFIER_BYTES];
    char fresh[SPOTIFY_VERIFIER_SIZE], challenge[SPOTIFY_CHALLENGE_SIZE];
    size_t n = id ? strlen(id) : 0;

    if (out_length) out[0] = 0;
    if (!queue || !n || n >= sizeof(client_id)) return false;
    for (size_t i = 0; i < n; i++) {        // Spotify's ids are 32 hex digits
        char c = id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return false;
    }
    esp_fill_random(random, sizeof(random));
    if (!spotify_pkce_verifier(random, sizeof(random), fresh, sizeof(fresh)) ||
        !spotify_pkce_challenge(fresh, challenge, sizeof(challenge))) return false;

    xSemaphoreTake(guard, portMAX_DELAY);
    bool changed = strcmp(client_id, id) != 0;
    if (changed) {
        // The old refresh token belongs to the old client id.
        strcpy(client_id, id);
        refresh[0] = 0;
        generation++;
    }
    strcpy(verifier, fresh);
    xSemaphoreGive(guard);
    if (changed) {
        store("client", id);
        store("refresh", "");
        wake();
    }
    return spotify_authorize_url(id, REDIRECT, challenge, out, out_length);
}

const char *spotify_finish_login(const char *pasted)
{
    if (!queue) return "Spotify 还没有启动";
    if (!pasted) pasted = "";
    if (!net_connected()) return "没有网络，请先连接 Wi-Fi";
    if (!xSemaphoreTake(login_lock, 0)) return "正在登录，请稍候";

    const char *result = NULL;
    xSemaphoreTake(guard, portMAX_DELAY);
    spotify_paste_t found = spotify_extract_code(pasted, pending_code, sizeof(pending_code));
    if (found == SPOTIFY_PASTE_ERROR) {
        result = strcmp(pending_code, "access_denied") ? "Spotify 返回了错误，请重新打开登录链接"
                                                       : "你在 Spotify 页面上拒绝了授权";
    } else if (found == SPOTIFY_PASTE_NOTHING) {
        result = "没有找到授权码\n请粘贴浏览器地址栏里的完整地址";
    } else if (!verifier[0] || !client_id[0]) {
        // The verifier lives in memory only: a restart means starting over.
        result = "请先重新获取登录链接";
    }
    if (result) memset(pending_code, 0, sizeof(pending_code));
    xSemaphoreGive(guard);

    if (!result) {
        message_t m = {MSG_LOGIN, 0, 0};
        xSemaphoreTake(login_done, 0);      // left over from an attempt that timed out
        if (xQueueSend(queue, &m, pdMS_TO_TICKS(1000)) != pdTRUE) result = "设备正忙，请重试";
        else if (!xSemaphoreTake(login_done, pdMS_TO_TICKS(LOGIN_WAIT_MS))) result = "登录超时，请重试";
        else result = login_result;
    }
    xSemaphoreGive(login_lock);
    return result;
}

void spotify_sign_out(void)
{
    if (!queue) return;
    xSemaphoreTake(guard, portMAX_DELAY);
    refresh[0] = 0;
    verifier[0] = 0;
    generation++;
    xSemaphoreGive(guard);
    store("refresh", "");
    wake();
}
