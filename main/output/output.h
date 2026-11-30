// Output side: how the host computer, phone or console sees the dongle.
//
// One backend runs per boot (USB HID gamepad, USB Xbox 360, Bluetooth LE HID
// gamepad, or a DualSense Edge over USB or Bluetooth LE); switching modes
// saves the setting and reboots, because USB descriptors and Bluetooth
// services cannot change while connected.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "output/pad_state.h"
#include "settings.h"
#include "util/latency.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    bool motion;          // forwards gyro and accelerometer data (DualSense modes)
    bool keyboard;        // can also act as a keyboard (for key.* bindings)
    // Called before the Bluetooth host starts (the BLE backend registers its
    // GATT services here). keyboard: also expose a keyboard.
    esp_err_t (*init)(bool keyboard);
    esp_err_t (*start)(void);
    // Called from the pipeline task with every new state. Must not block.
    void (*send)(const pad_state_t *pad);
    bool (*connected)(void);
    void (*status)(char *buf, size_t len);
    // Optional: the last host connection that ended and why. False if none.
    bool (*history)(char *buf, size_t len);
} output_backend_t;

extern const output_backend_t out_usb_hid;
extern const output_backend_t out_usb_xinput;
extern const output_backend_t out_ble_hid;
extern const output_backend_t out_usb_dualsense;
extern const output_backend_t out_ble_dualsense;

// Selects and initializes the backend. Call before ble_core_start().
esp_err_t output_init(output_mode_t mode, bool keyboard);
esp_err_t output_start(void);
bool output_enabled(void);

// Hands the newest pad state to the backend (drops exact repeats, and the
// motion fields for backends that don't forward motion).
void output_submit(const pad_state_t *pad);

bool output_connected(void);
void output_status(char *buf, size_t len);
// The last host connection that ended (Bluetooth modes). False if none yet.
bool output_history(char *buf, size_t len);
// Bluetooth output modes (the host's timing isn't measured there).
bool output_is_bluetooth(void);
output_mode_t output_mode(void);
bool output_has_motion(void);
// Whether an output mode can also act as a keyboard (USB HID and BLE HID).
bool output_mode_has_keyboard(int mode);

// Time from a report being handed over until the host actually took it
// (USB modes: the next 1 ms poll). Not measured over Bluetooth.
latency_t *output_host_latency(void);

#ifdef __cplusplus
}
#endif
