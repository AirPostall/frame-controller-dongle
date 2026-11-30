// Config hotspot: a Wi-Fi access point with the keybind web page.
//
// Off by default so the radio is all Bluetooth's. Turned on by the BOOT button,
// the shift-layer chord (hold left Steam + Menu by default) or `wifi on`, and
// off again after ap_timeout_min minutes without any page activity.
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*config_button_fn)(void);

// Starts watching the config button; on_press runs on each press.
void config_mode_init(config_button_fn on_press);

esp_err_t config_mode_start(void);
void config_mode_stop(void);
void config_mode_toggle(void);
bool config_mode_active(void);
int config_mode_clients(void);

// Any page activity: postpones the automatic switch-off.
void config_mode_touch(void);

// Implemented in web_api.c and dns_hijack.c.
esp_err_t web_api_start(void);
void web_api_stop(void);
esp_err_t dns_hijack_start(void);
void dns_hijack_stop(void);

#ifdef __cplusplus
}
#endif
