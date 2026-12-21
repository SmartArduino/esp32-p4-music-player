#include "web.h"
#include "spotify.h"

#include "esp_http_server.h"
#include "esp_log.h"

#include <stdio.h>
#include <string.h>

extern const char index_start[] asm("_binary_index_html_start");
extern const char index_end[] asm("_binary_index_html_end");

// Reads a small request body as text. False when it is missing or too long.
static bool body(httpd_req_t *req, char *out, size_t cap)
{
    size_t length = req->content_len, got = 0;
    if (length >= cap) return false;
    while (got < length) {
        int n = httpd_req_recv(req, out + got, length - got);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    out[got] = 0;
    return true;
}

static esp_err_t reply(httpd_req_t *req, const char *status, const char *text)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t on_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, index_start, index_end - index_start - 1);   // embedded with a trailing NUL
}

static esp_err_t on_status(httpd_req_t *req)
{
    char json[160];
    // The client id is letters and digits only, so it needs no escaping.
    snprintf(json, sizeof(json), "{\"signed_in\":%s,\"client_id\":\"%s\"}", spotify_signed_in() ? "true" : "false",
             spotify_client_id());
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static esp_err_t on_begin(httpd_req_t *req)
{
    char id[80], url[640];
    if (!body(req, id, sizeof(id)) || !spotify_begin_login(id, url, sizeof(url))) {
        return reply(req, "400 Bad Request", "Client ID 不正确");
    }
    return reply(req, "200 OK", url);
}

static esp_err_t on_finish(httpd_req_t *req)
{
    char pasted[1024];
    if (!body(req, pasted, sizeof(pasted))) return reply(req, "400 Bad Request", "粘贴的内容太长或为空");
    const char *problem = spotify_finish_login(pasted);
    return problem ? reply(req, "400 Bad Request", problem) : reply(req, "200 OK", "ok");
}

static esp_err_t on_signout(httpd_req_t *req)
{
    spotify_sign_out();
    return reply(req, "200 OK", "ok");
}

void web_start(void)
{
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 8192;
    config.lru_purge_enable = true;
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE("web", "The setup page did not start");
        return;
    }
    static const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = on_index},
        {.uri = "/status", .method = HTTP_GET, .handler = on_status},
        {.uri = "/spotify/begin", .method = HTTP_POST, .handler = on_begin},
        {.uri = "/spotify/finish", .method = HTTP_POST, .handler = on_finish},
        {.uri = "/spotify/signout", .method = HTTP_POST, .handler = on_signout},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) httpd_register_uri_handler(server, &routes[i]);
}
