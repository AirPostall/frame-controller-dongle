// Device settings kept in NVS: which controller link and which output to use,
// and the config hotspot's name and password.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OUTPUT_USB_HID = 0,   // generic USB gamepad (+ keyboard): Linux, Android, macOS, Steam, consoles that take HID
    OUTPUT_USB_XINPUT,    // USB Xbox 360 controller: Windows games without setup
    OUTPUT_BLE_HID,       // Bluetooth LE gamepad (HID over GATT): phones, tablets, PCs
    OUTPUT_USB_DUALSENSE, // USB DualSense Edge, with gyro: Steam, SDL games, Linux, Android
    OUTPUT_BLE_DUALSENSE, // Bluetooth LE DualSense Edge, with gyro: same hosts, no cable
    OUTPUT_MODE_COUNT
} output_mode_t;

typedef enum {
    LINK_PROBE = 0,       // scan and log every Bluetooth device; no gamepad output
    LINK_BLE_GAMEPAD,     // stand-in: any Bluetooth LE gamepad (Xbox, 8BitDo, Steam Controller...)
    LINK_FRAME,           // Steam Frame Controllers over Bluetooth LE (both halves)
    LINK_CORADIO,         // nRF52840 co-radio on UART for proprietary 2.4 GHz links
    LINK_TEST,            // fake controller: test pattern for checking outputs without a controller
    LINK_KIND_COUNT
} link_kind_t;

typedef struct {
    uint8_t output_mode;          // output_mode_t
    uint8_t link;                 // link_kind_t
    uint8_t keyboard;             // also act as a keyboard (for key.* bindings) in the USB HID and BLE HID modes
    uint8_t ap_timeout_min;       // turn the hotspot off after this many idle minutes, 0 = never
    char    ap_ssid[33];
    char    ap_pass[64];
    uint8_t peer_valid;           // remembered stand-in gamepad
    uint8_t peer_addr_type;
    uint8_t peer_addr[6];
} settings_t;

// Loads settings (call after nvs_flash_init). Missing keys get defaults.
esp_err_t settings_init(void);
const settings_t *settings_get(void);
// Replaces the settings and writes them to flash.
esp_err_t settings_save(const settings_t *s);

const char *output_mode_name(int mode);      // "usb_hid", "usb_xinput", "ble_hid"
int output_mode_from_name(const char *name);  // -1 if unknown
const char *link_kind_name(int link);        // "probe", "ble_gamepad", "frame", "coradio"
int link_kind_from_name(const char *name);

// Applies one "key=value" setting (the web page and console use the same keys).
// Returns 0, or -1 with a message in err. Sets *needs_reboot for link/output changes.
int settings_set_kv(settings_t *s, const char *key, const char *value, bool *needs_reboot, char *err, size_t err_len);
// Writes all settings as "key=value" lines (the password is not included).
int settings_to_text(const settings_t *s, char *buf, size_t len);

#ifdef __cplusplus
}
#endif
