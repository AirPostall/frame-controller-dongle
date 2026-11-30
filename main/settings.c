#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"
#include "sdkconfig.h"

static const char *TAG = "settings";
static const char *NS = "settings";

static settings_t s_settings;

static const char *const OUTPUT_NAMES[OUTPUT_MODE_COUNT] = {"usb_hid", "usb_xinput", "ble_hid", "usb_dualsense",
                                                             "ble_dualsense"};
static const char *const LINK_NAMES[LINK_KIND_COUNT] = {"probe", "ble_gamepad", "frame", "coradio", "test"};

const char *output_mode_name(int mode)
{
    return (mode >= 0 && mode < OUTPUT_MODE_COUNT) ? OUTPUT_NAMES[mode] : "?";
}

int output_mode_from_name(const char *name)
{
    for (int i = 0; i < OUTPUT_MODE_COUNT; i++) {
        if (!strcasecmp(name, OUTPUT_NAMES[i])) return i;
    }
    if (!strcasecmp(name, "usb")) return OUTPUT_USB_HID;
    if (!strcasecmp(name, "xinput") || !strcasecmp(name, "xbox")) return OUTPUT_USB_XINPUT;
    // Bluetooth means the DualSense Edge: it carries the gyro, and Steam reads it.
    if (!strcasecmp(name, "ble") || !strcasecmp(name, "bluetooth")) return OUTPUT_BLE_DUALSENSE;
    return -1;
}

const char *link_kind_name(int link)
{
    return (link >= 0 && link < LINK_KIND_COUNT) ? LINK_NAMES[link] : "?";
}

int link_kind_from_name(const char *name)
{
    for (int i = 0; i < LINK_KIND_COUNT; i++) {
        if (!strcasecmp(name, LINK_NAMES[i])) return i;
    }
    return -1;
}

static void set_defaults(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    s->output_mode = OUTPUT_USB_HID;
    s->link = LINK_FRAME;          // the Steam Frame Controllers
    s->keyboard = 0;              // off: phones hide their on-screen keyboard when one is connected
    s->ap_timeout_min = 10;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s->ap_ssid, sizeof(s->ap_ssid), "FrameDongle-%02X%02X", mac[4], mac[5]);
    snprintf(s->ap_pass, sizeof(s->ap_pass), "%s", CONFIG_DONGLE_AP_PASSWORD);
}

esp_err_t settings_init(void)
{
    set_defaults(&s_settings);
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "no saved settings, using defaults");
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    uint8_t v;
    if (nvs_get_u8(h, "out", &v) == ESP_OK && v < OUTPUT_MODE_COUNT) s_settings.output_mode = v;
    if (nvs_get_u8(h, "link", &v) == ESP_OK && v < LINK_KIND_COUNT) s_settings.link = v;
    if (nvs_get_u8(h, "kbd", &v) == ESP_OK) s_settings.keyboard = v ? 1 : 0;
    if (nvs_get_u8(h, "aptmo", &v) == ESP_OK) s_settings.ap_timeout_min = v;
    size_t len = sizeof(s_settings.ap_ssid);
    char tmp[sizeof(s_settings.ap_pass)];
    if (nvs_get_str(h, "ssid", tmp, &len) == ESP_OK && len > 1) {
        strlcpy(s_settings.ap_ssid, tmp, sizeof(s_settings.ap_ssid));
    }
    len = sizeof(tmp);
    if (nvs_get_str(h, "pass", tmp, &len) == ESP_OK) {
        strlcpy(s_settings.ap_pass, tmp, sizeof(s_settings.ap_pass));
    }
    uint8_t peer[7];
    len = sizeof(peer);
    if (nvs_get_blob(h, "peer", peer, &len) == ESP_OK && len == sizeof(peer)) {
        s_settings.peer_valid = 1;
        s_settings.peer_addr_type = peer[0];
        memcpy(s_settings.peer_addr, peer + 1, 6);
    }
    nvs_close(h);
    ESP_LOGI(TAG, "link=%s output=%s", link_kind_name(s_settings.link), output_mode_name(s_settings.output_mode));
    return ESP_OK;
}

const settings_t *settings_get(void)
{
    return &s_settings;
}

esp_err_t settings_save(const settings_t *s)
{
    if (s != &s_settings) {
        s_settings = *s;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_u8(h, "out", s_settings.output_mode);
    nvs_set_u8(h, "link", s_settings.link);
    nvs_set_u8(h, "kbd", s_settings.keyboard);
    nvs_set_u8(h, "aptmo", s_settings.ap_timeout_min);
    nvs_set_str(h, "ssid", s_settings.ap_ssid);
    nvs_set_str(h, "pass", s_settings.ap_pass);
    if (s_settings.peer_valid) {
        uint8_t peer[7] = {s_settings.peer_addr_type};
        memcpy(peer + 1, s_settings.peer_addr, 6);
        nvs_set_blob(h, "peer", peer, sizeof(peer));
    } else {
        nvs_erase_key(h, "peer");
    }
    err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
    }
    return err;
}

static int parse_bool(const char *v)
{
    if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "true") || !strcasecmp(v, "yes")) return 1;
    if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "false") || !strcasecmp(v, "no")) return 0;
    return -1;
}

int settings_set_kv(settings_t *s, const char *key, const char *value, bool *needs_reboot, char *err, size_t err_len)
{
    if (!strcasecmp(key, "output")) {
        const int m = output_mode_from_name(value);
        if (m < 0) {
            snprintf(err, err_len, "output must be usb_hid, usb_xinput, ble_hid, usb_dualsense or ble_dualsense");
            return -1;
        }
        if (m != s->output_mode && needs_reboot) *needs_reboot = true;
        s->output_mode = (uint8_t)m;
        return 0;
    }
    if (!strcasecmp(key, "link")) {
        const int l = link_kind_from_name(value);
        if (l < 0) {
            snprintf(err, err_len, "link must be probe, ble_gamepad, frame, coradio or test");
            return -1;
        }
        if (l != s->link && needs_reboot) *needs_reboot = true;
        s->link = (uint8_t)l;
        return 0;
    }
    if (!strcasecmp(key, "keyboard")) {
        const int b = parse_bool(value);
        if (b < 0) {
            snprintf(err, err_len, "keyboard must be 0 or 1");
            return -1;
        }
        if (b != s->keyboard && needs_reboot) *needs_reboot = true;
        s->keyboard = (uint8_t)b;
        return 0;
    }
    if (!strcasecmp(key, "ap_timeout_min")) {
        char *end;
        const long n = strtol(value, &end, 10);
        if (*end || n < 0 || n > 240) {
            snprintf(err, err_len, "ap_timeout_min must be 0 (never) to 240");
            return -1;
        }
        s->ap_timeout_min = (uint8_t)n;
        return 0;
    }
    if (!strcasecmp(key, "ap_ssid")) {
        const size_t n = strlen(value);
        if (n < 1 || n > 32) {
            snprintf(err, err_len, "ap_ssid must be 1 to 32 characters");
            return -1;
        }
        snprintf(s->ap_ssid, sizeof(s->ap_ssid), "%s", value);
        return 0;
    }
    if (!strcasecmp(key, "ap_pass")) {
        const size_t n = strlen(value);
        if (n != 0 && (n < 8 || n > 63)) {
            snprintf(err, err_len, "ap_pass must be 8 to 63 characters (empty = open network)");
            return -1;
        }
        snprintf(s->ap_pass, sizeof(s->ap_pass), "%s", value);
        return 0;
    }
    snprintf(err, err_len, "unknown setting '%s'", key);
    return -1;
}

int settings_to_text(const settings_t *s, char *buf, size_t len)
{
    char peer[24] = "none";
    if (s->peer_valid) {
        snprintf(peer, sizeof(peer), "%02x:%02x:%02x:%02x:%02x:%02x", s->peer_addr[5], s->peer_addr[4],
                 s->peer_addr[3], s->peer_addr[2], s->peer_addr[1], s->peer_addr[0]);
    }
    return snprintf(buf, len,
                    "output=%s\nlink=%s\nkeyboard=%u\nap_ssid=%s\nap_timeout_min=%u\nap_open=%u\npeer=%s\n",
                    output_mode_name(s->output_mode), link_kind_name(s->link), s->keyboard, s->ap_ssid,
                    s->ap_timeout_min, s->ap_pass[0] == '\0', peer);
}
