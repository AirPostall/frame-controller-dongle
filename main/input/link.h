// Controller links: where the button and stick data comes from.
//
// Each link turns its own packets into an input_state_t and calls
// input_publish(). Only one link runs per boot (chosen in settings).
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "settings.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    bool needs_ble;
    esp_err_t (*init)(void);   // before the Bluetooth host starts
    bool (*connected)(void);
    bool (*settled)(void);     // optional: every expected controller is connected (default: connected)
    void (*stop)(void);        // optional: before a restart, hang up on the controllers cleanly
    void (*status)(char *buf, size_t len);
} link_driver_t;

extern const link_driver_t link_probe;
extern const link_driver_t link_ble_gamepad;
extern const link_driver_t link_frame;
extern const link_driver_t link_coradio;
extern const link_driver_t link_test;

esp_err_t link_init(link_kind_t kind);
bool link_needs_ble(link_kind_t kind);
link_kind_t link_active(void);
bool link_connected(void);
bool link_settled(void);
void link_stop(void);   // call right before esp_restart()
void link_status(char *buf, size_t len);

// Probe mode (serial console): list everything seen, connect to one device and
// dump its GATT services and notifications, or walk the user through every
// control of one controller and list the bytes each one changes. `pair` asks
// the device to pair right after connecting.
void probe_print_devices(int max);
int probe_explore(const char *addr, int listen_s, bool pair);
int probe_capture(bool right, const char *addr, bool pair);

// Stand-in gamepad: forget the remembered pad and pair with the next one found.
void ble_gamepad_pair_new(void);

// Steam Frame Controllers (serial console `frame`): print both controllers'
// state; print decoded reports for a few seconds; set or forget the address
// of one side (0 left, 1 right; "none" forgets, and the next controller of
// that hand found is used); swap left and right.
void frame_print_status(void);
void frame_print_live(int seconds);
int frame_set_addr(int side, const char *addr);
void frame_swap(void);

// Co-radio: print raw radio packets forwarded by the nRF52840.
void coradio_set_raw(bool on);

#ifdef __cplusplus
}
#endif
