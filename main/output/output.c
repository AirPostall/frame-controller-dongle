#include "output/output.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "output";

static const output_backend_t *s_backend;
static output_mode_t s_mode;
static pad_state_t s_last;
static bool s_have_last;
static latency_t s_host_lat;

esp_err_t output_init(output_mode_t mode, bool keyboard)
{
    switch (mode) {
    case OUTPUT_USB_HID:
        s_backend = &out_usb_hid;
        break;
    case OUTPUT_USB_XINPUT:
        s_backend = &out_usb_xinput;
        break;
    case OUTPUT_BLE_HID:
        s_backend = &out_ble_hid;
        break;
    case OUTPUT_USB_DUALSENSE:
        s_backend = &out_usb_dualsense;
        break;
    case OUTPUT_BLE_DUALSENSE:
        s_backend = &out_ble_dualsense;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }
    s_mode = mode;
    if (keyboard && !s_backend->keyboard) {
        ESP_LOGW(TAG, "%s has no keyboard: key.* bindings do nothing in this mode", s_backend->name);
        keyboard = false;
    }
    ESP_LOGI(TAG, "output: %s%s", s_backend->name, keyboard ? " + keyboard" : "");
    const esp_err_t err = s_backend->init(keyboard);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "init failed: %s", esp_err_to_name(err));
        s_backend = NULL;
    }
    return err;
}

esp_err_t output_start(void)
{
    if (!s_backend) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = s_backend->start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "start failed: %s", esp_err_to_name(err));
    }
    return err;
}

bool output_enabled(void)
{
    return s_backend != NULL;
}

void output_submit(const pad_state_t *pad)
{
    if (!s_backend) {
        return;
    }
    pad_state_t p = *pad;
    if (!s_backend->motion) {
        // Motion alone must not cause a report the host can't see.
        memset(p.gyro, 0, sizeof(p.gyro));
        memset(p.accel, 0, sizeof(p.accel));
    }
    if (s_have_last && memcmp(&p, &s_last, sizeof(p)) == 0) {
        return;
    }
    s_last = p;
    s_have_last = true;
    s_backend->send(&p);
}

bool output_connected(void)
{
    return s_backend && s_backend->connected();
}

void output_status(char *buf, size_t len)
{
    if (!s_backend) {
        snprintf(buf, len, "off (probe mode)");
        return;
    }
    s_backend->status(buf, len);
}

bool output_history(char *buf, size_t len)
{
    buf[0] = '\0';
    return s_backend && s_backend->history && s_backend->history(buf, len);
}

bool output_is_bluetooth(void)
{
    return s_backend == &out_ble_hid || s_backend == &out_ble_dualsense;
}

output_mode_t output_mode(void)
{
    return s_mode;
}

bool output_has_motion(void)
{
    return s_backend && s_backend->motion;
}

bool output_mode_has_keyboard(int mode)
{
    return mode == OUTPUT_USB_HID || mode == OUTPUT_BLE_HID;
}

latency_t *output_host_latency(void)
{
    return &s_host_lat;
}
