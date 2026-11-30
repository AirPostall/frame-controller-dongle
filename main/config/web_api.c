// Web page and JSON/text API for the config hotspot.
//
//   GET  /                      keybind editor (web/index.html, app.js, style.css)
//   GET  /api/status            JSON: link, output, profiles, latency
//   GET  /api/live              JSON: current input and output state (keys as names)
//   GET  /api/names             JSON: input, output and target names
//   GET  /api/profile?slot=N    profile text (active profile without slot)
//   PUT  /api/profile?slot=N    replace a profile with text
//   POST /api/line              one profile command on the active profile ("bind a pad.b")
//   POST /api/profile/use|reset|delete?slot=N, /api/profile/copy?from=A&to=B,
//        /api/profile/rename?slot=N (body: name)
//   GET  /api/settings          key=value lines;  POST: change them (may reboot)
//   POST /api/reboot, /api/stats/reset, /api/hotspot/off
//   POST /api/pair              stand-in gamepad link: forget it and pair a new one
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "config/config_mode.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "input/link.h"
#include "output/output.h"
#include "pipeline.h"
#include "remap/profiles.h"
#include "remap/remap.h"
#include "settings.h"

static const char *TAG = "web";

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");
extern const char app_js_start[] asm("_binary_app_js_start");
extern const char app_js_end[] asm("_binary_app_js_end");
extern const char style_css_start[] asm("_binary_style_css_start");
extern const char style_css_end[] asm("_binary_style_css_end");

static httpd_handle_t s_server;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

typedef struct {
    httpd_req_t *req;
    char buf[768];
    size_t len;
} jw_t;

static void jw_flush(jw_t *w)
{
    if (w->len) httpd_resp_send_chunk(w->req, w->buf, (ssize_t)w->len);
    w->len = 0;
}

static void jw_raw(jw_t *w, const char *s, size_t n)
{
    if (w->len + n > sizeof(w->buf)) jw_flush(w);
    if (n > sizeof(w->buf)) {
        httpd_resp_send_chunk(w->req, s, (ssize_t)n);
        return;
    }
    memcpy(w->buf + w->len, s, n);
    w->len += n;
}

static void jw_printf(jw_t *w, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof(tmp)) n = sizeof(tmp) - 1;
    jw_raw(w, tmp, (size_t)n);
}

static void jw_str(jw_t *w, const char *s)
{
    jw_raw(w, "\"", 1);
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            const char esc[2] = {'\\', (char)c};
            jw_raw(w, esc, 2);
        } else if (c < 0x20) {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", c);
            jw_raw(w, esc, 6);
        } else {
            jw_raw(w, (const char *)&c, 1);
        }
    }
    jw_raw(w, "\"", 1);
}

static void jw_begin(jw_t *w, httpd_req_t *req)
{
    w->req = req;
    w->len = 0;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}

static esp_err_t jw_end(jw_t *w)
{
    jw_flush(w);
    return httpd_resp_send_chunk(w->req, NULL, 0);
}

static int query_int(httpd_req_t *req, const char *key, int def)
{
    char q[96], v[16];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return def;
    if (httpd_query_key_value(q, key, v, sizeof(v)) != ESP_OK) return def;
    return atoi(v);
}

// Reads the request body (max_len bytes at most). Caller frees.
static char *read_body(httpd_req_t *req, size_t max_len)
{
    if (req->content_len > max_len) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
        return NULL;
    }
    char *buf = malloc(req->content_len + 1);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
        return NULL;
    }
    size_t got = 0;
    while (got < req->content_len) {
        const int n = httpd_req_recv(req, buf + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) {
            free(buf);
            return NULL;
        }
        got += (size_t)n;
    }
    buf[got] = '\0';
    return buf;
}

static esp_err_t send_text(httpd_req_t *req, const char *status, const char *text)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t ok(httpd_req_t *req)
{
    return send_text(req, "200 OK", "ok");
}

static esp_err_t bad(httpd_req_t *req, const char *msg)
{
    return send_text(req, "400 Bad Request", msg);
}

// ---------------------------------------------------------------------------
// Static files
// ---------------------------------------------------------------------------

static esp_err_t send_file(httpd_req_t *req, const char *type, const char *start, const char *end)
{
    config_mode_touch();
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    // EMBED_TXTFILES adds a terminating NUL that is not part of the file.
    return httpd_resp_send(req, start, end - start - 1);
}

static esp_err_t h_index(httpd_req_t *req)
{
    return send_file(req, "text/html", index_html_start, index_html_end);
}

static esp_err_t h_js(httpd_req_t *req)
{
    return send_file(req, "application/javascript", app_js_start, app_js_end);
}

static esp_err_t h_css(httpd_req_t *req)
{
    return send_file(req, "text/css", style_css_start, style_css_end);
}

// Captive portal: send any unknown page to the editor.
static esp_err_t h_404(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------

static void jw_latency(jw_t *w, const char *key, const latency_t *l)
{
    jw_printf(w, "\"%s\":{\"count\":%lu,\"avg_us\":%lu,\"p50_us\":%lu,\"p99_us\":%lu,\"max_us\":%lu}", key,
              (unsigned long)l->count, (unsigned long)latency_avg(l), (unsigned long)latency_percentile(l, 50),
              (unsigned long)latency_percentile(l, 99), (unsigned long)l->max_us);
}

static esp_err_t h_status(httpd_req_t *req)
{
    config_mode_touch();
    jw_t w;
    jw_begin(&w, req);
    const settings_t *s = settings_get();
    char text[200];
    jw_printf(&w, "{\"fw\":\"%s\",\"uptime_s\":%lld,", DONGLE_FW_VERSION, (long long)(esp_timer_get_time() / 1000000));
    link_status(text, sizeof(text));
    jw_printf(&w, "\"link\":{\"kind\":\"%s\",\"connected\":%s,\"status\":", link_kind_name(s->link),
              link_connected() ? "true" : "false");
    jw_str(&w, text);
    output_status(text, sizeof(text));
    jw_printf(&w, "},\"output\":{\"mode\":\"%s\",\"enabled\":%s,\"connected\":%s,\"status\":",
              output_mode_name(s->output_mode), output_enabled() ? "true" : "false",
              output_connected() ? "true" : "false");
    jw_str(&w, text);
    // keyboard: on and usable in this output mode. motion: the output forwards gyro.
    const bool kbd = s->keyboard && output_mode_has_keyboard(s->output_mode);
    jw_printf(&w, "},\"keyboard\":%u,\"motion\":%s,\"profiles\":{\"active\":%d,\"version\":%lu,\"slots\":[",
              kbd ? 1u : 0u, output_has_motion() ? "true" : "false", profiles_active_index(),
              (unsigned long)profiles_version());
    bool first = true;
    for (int i = 0; i < PROFILE_SLOTS; i++) {
        char name[REMAP_NAME_LEN];
        if (!profiles_slot_name(i, name, sizeof(name))) continue;
        jw_printf(&w, "%s{\"slot\":%d,\"name\":", first ? "" : ",", i);
        jw_str(&w, name);
        jw_raw(&w, "}", 1);
        first = false;
    }
    jw_printf(&w, "]},\"stats\":{\"input_hz\":%lu,\"inputs\":%lu,", (unsigned long)pipeline_input_rate(),
              (unsigned long)pipeline_input_count());
    jw_latency(&w, "pipeline", pipeline_latency());
    jw_raw(&w, ",", 1);
    jw_latency(&w, "host", output_host_latency());
    jw_printf(&w, "},\"hotspot\":{\"ssid\":");
    jw_str(&w, s->ap_ssid);
    jw_printf(&w, ",\"clients\":%d,\"timeout_min\":%u}}", config_mode_clients(), s->ap_timeout_min);
    return jw_end(&w);
}

static esp_err_t h_live(httpd_req_t *req)
{
    config_mode_touch();
    input_state_t in;
    pad_state_t out;
    pipeline_snapshot(&in, &out);
    jw_t w;
    jw_begin(&w, req);
    jw_printf(&w, "{\"seq\":%lu,\"connected\":%u,\"buttons\":%lu,\"touches\":%lu,\"axes\":[", (unsigned long)in.seq,
              in.connected, (unsigned long)in.buttons, (unsigned long)in.touches);
    for (int i = 0; i < IN_AXIS_COUNT; i++) jw_printf(&w, "%s%d", i ? "," : "", in.axis[i]);
    // Motion: which halves send it, their gyro (left x y z, right x y z), and what the host gets.
    jw_printf(&w, "],\"motion\":%u,\"gyro\":[", in.motion);
    for (int i = 0; i < 6; i++) jw_printf(&w, "%s%d", i ? "," : "", in.gyro[i / 3][i % 3]);
    jw_printf(&w, "],\"pad_gyro\":[%d,%d,%d]", out.gyro[0], out.gyro[1], out.gyro[2]);
    jw_printf(&w, ",\"pad_buttons\":%lu,\"pad_axes\":[", (unsigned long)out.buttons);
    for (int i = 0; i < PAD_AXIS_COUNT; i++) jw_printf(&w, "%s%d", i ? "," : "", out.axis[i]);
    // Keys as target names ("key.space"), modifiers first.
    jw_raw(&w, "],\"keys\":[", 10);
    char name[32];
    bool first = true;
    for (int i = 0; i < 8 + PAD_MAX_KEYS; i++) {
        uint8_t usage;
        if (i < 8) {
            if (!(out.modifiers & (1u << i))) continue;
            usage = (uint8_t)(0xE0 + i);
        } else {
            usage = out.keys[i - 8];
            if (!usage) continue;
        }
        remap_target_name((remap_target_t){TGT_KEY, usage}, name, sizeof(name));
        if (!first) jw_raw(&w, ",", 1);
        jw_str(&w, name);
        first = false;
    }
    jw_raw(&w, "]}", 2);
    return jw_end(&w);
}

static esp_err_t h_names(httpd_req_t *req)
{
    config_mode_touch();
    jw_t w;
    jw_begin(&w, req);
    jw_raw(&w, "{\"inputs\":[", 11);
    for (int i = 0; i < IN_BUTTON_COUNT; i++) {
        if (i) jw_raw(&w, ",", 1);
        jw_str(&w, input_button_name(i));
    }
    jw_raw(&w, "],\"axes\":[", 10);
    for (int i = 0; i < IN_AXIS_COUNT; i++) {
        if (i) jw_raw(&w, ",", 1);
        jw_str(&w, input_axis_name(i));
    }
    jw_raw(&w, "],\"pad_buttons\":[", 17);
    for (int i = 0; i < PAD_BUTTON_COUNT; i++) {
        if (i) jw_raw(&w, ",", 1);
        jw_str(&w, pad_button_name(i));
    }
    jw_raw(&w, "],\"pad_axes\":[", 14);
    for (int i = 0; i < PAD_AXIS_COUNT; i++) {
        if (i) jw_raw(&w, ",", 1);
        jw_str(&w, pad_axis_name(i));
    }
    jw_raw(&w, "],\"targets\":[", 13);
    char name[32];
    for (int i = 0; remap_target_name_at(i, name, sizeof(name)); i++) {
        if (i) jw_raw(&w, ",", 1);
        jw_str(&w, name);
    }
    jw_raw(&w, "]}", 2);
    return jw_end(&w);
}

// ---------------------------------------------------------------------------
// Profiles
// ---------------------------------------------------------------------------

static esp_err_t h_profile_get(httpd_req_t *req)
{
    config_mode_touch();
    const int slot = query_int(req, "slot", profiles_active_index());
    char *buf = malloc(PROFILE_TEXT_MAX);
    if (!buf) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "out of memory");
    const int n = profiles_get_text(slot, buf, PROFILE_TEXT_MAX);
    esp_err_t err;
    if (n < 0) {
        err = send_text(req, "404 Not Found", "empty slot");
    } else {
        httpd_resp_set_type(req, "text/plain");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        err = httpd_resp_send(req, buf, n);
    }
    free(buf);
    return err;
}

static esp_err_t h_profile_put(httpd_req_t *req)
{
    config_mode_touch();
    const int slot = query_int(req, "slot", profiles_active_index());
    char *body = read_body(req, PROFILE_TEXT_MAX);
    if (!body) return ESP_OK;
    char err[128];
    const int rc = profiles_set_text(slot, body, err, sizeof(err));
    free(body);
    return rc == 0 ? ok(req) : bad(req, err);
}

static esp_err_t h_line(httpd_req_t *req)
{
    config_mode_touch();
    char *body = read_body(req, 255);
    if (!body) return ESP_OK;
    char err[128];
    const int rc = profiles_apply_line(body, err, sizeof(err));
    free(body);
    return rc == 0 ? ok(req) : bad(req, err);
}

static esp_err_t h_profile_action(httpd_req_t *req)
{
    config_mode_touch();
    const char *uri = req->uri;
    const int slot = query_int(req, "slot", -1);
    int rc = -1;
    if (strstr(uri, "/use")) {
        rc = profiles_use(slot);
    } else if (strstr(uri, "/reset")) {
        rc = profiles_reset(slot);
    } else if (strstr(uri, "/delete")) {
        rc = profiles_delete(slot);
        if (rc != 0) return bad(req, "cannot delete the active or the last profile");
    } else if (strstr(uri, "/copy")) {
        rc = profiles_copy(query_int(req, "from", -1), query_int(req, "to", -1));
    } else if (strstr(uri, "/rename")) {
        char *body = read_body(req, 64);
        if (!body) return ESP_OK;
        rc = profiles_rename(slot, body);
        free(body);
    }
    return rc == 0 ? ok(req) : bad(req, "bad slot");
}

// ---------------------------------------------------------------------------
// Settings and system
// ---------------------------------------------------------------------------

static esp_err_t h_settings_get(httpd_req_t *req)
{
    config_mode_touch();
    char buf[400];
    settings_to_text(settings_get(), buf, sizeof(buf));
    return send_text(req, "200 OK", buf);
}

static esp_err_t h_settings_post(httpd_req_t *req)
{
    config_mode_touch();
    char *body = read_body(req, 512);
    if (!body) return ESP_OK;
    settings_t s = *settings_get();
    bool reboot = false;
    char err[96] = "";
    int rc = 0;
    char *save = NULL;
    for (char *line = strtok_r(body, "\r\n", &save); line && rc == 0; line = strtok_r(NULL, "\r\n", &save)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        rc = settings_set_kv(&s, line, eq + 1, &reboot, err, sizeof(err));
    }
    free(body);
    if (rc != 0) return bad(req, err);
    settings_save(&s);
    if (reboot) {
        send_text(req, "200 OK", "saved, restarting");
        app_request_reboot(800);
        return ESP_OK;
    }
    return send_text(req, "200 OK", "saved");
}

static esp_err_t h_reboot(httpd_req_t *req)
{
    send_text(req, "200 OK", "restarting");
    app_request_reboot(500);
    return ESP_OK;
}

static esp_err_t h_stats_reset(httpd_req_t *req)
{
    config_mode_touch();
    pipeline_reset_stats();
    return ok(req);
}

static esp_err_t h_hotspot_off(httpd_req_t *req)
{
    send_text(req, "200 OK", "hotspot turning off");
    app_post_actions(APP_ACT_HOTSPOT_OFF);
    return ESP_OK;
}

static esp_err_t h_pair(httpd_req_t *req)
{
    config_mode_touch();
    if (link_active() != LINK_BLE_GAMEPAD) {
        return bad(req, "pairing a new pad only works with the ble_gamepad link");
    }
    ble_gamepad_pair_new();
    return send_text(req, "200 OK", "searching: put the gamepad in pairing mode");
}

// ---------------------------------------------------------------------------

esp_err_t web_api_start(void)
{
    if (s_server) return ESP_OK;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 24;
    cfg.stack_size = 6144;
    cfg.lru_purge_enable = true;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.core_id = 0;
    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "web server start failed: %s", esp_err_to_name(err));
        return err;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = h_index},
        {.uri = "/index.html", .method = HTTP_GET, .handler = h_index},
        {.uri = "/app.js", .method = HTTP_GET, .handler = h_js},
        {.uri = "/style.css", .method = HTTP_GET, .handler = h_css},
        {.uri = "/api/status", .method = HTTP_GET, .handler = h_status},
        {.uri = "/api/live", .method = HTTP_GET, .handler = h_live},
        {.uri = "/api/names", .method = HTTP_GET, .handler = h_names},
        {.uri = "/api/profile", .method = HTTP_GET, .handler = h_profile_get},
        {.uri = "/api/profile", .method = HTTP_PUT, .handler = h_profile_put},
        {.uri = "/api/profile/*", .method = HTTP_POST, .handler = h_profile_action},
        {.uri = "/api/line", .method = HTTP_POST, .handler = h_line},
        {.uri = "/api/settings", .method = HTTP_GET, .handler = h_settings_get},
        {.uri = "/api/settings", .method = HTTP_POST, .handler = h_settings_post},
        {.uri = "/api/reboot", .method = HTTP_POST, .handler = h_reboot},
        {.uri = "/api/stats/reset", .method = HTTP_POST, .handler = h_stats_reset},
        {.uri = "/api/hotspot/off", .method = HTTP_POST, .handler = h_hotspot_off},
        {.uri = "/api/pair", .method = HTTP_POST, .handler = h_pair},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_server, &uris[i]);
    }
    httpd_register_err_handler(s_server, HTTPD_404_NOT_FOUND, h_404);
    return ESP_OK;
}

void web_api_stop(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
}
