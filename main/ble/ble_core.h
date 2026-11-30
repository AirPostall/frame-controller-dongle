// Shared NimBLE setup. The controller links use the central role (they connect
// to controllers) and the BLE gamepad output uses the peripheral role (a host
// connects to it); both run on one host stack pinned to core 0.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "host/ble_hs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ble_core_sync_fn)(void);

// nimble_port_init and host configuration. Register GATT services after this
// and before ble_core_start().
esp_err_t ble_core_init(void);
// fn runs on the host task once the stack is ready (and again after a reset).
void ble_core_on_sync(ble_core_sync_fn fn);
esp_err_t ble_core_start(const char *device_name);
bool ble_core_ready(void);
bool ble_core_initialized(void);
uint8_t ble_core_own_addr_type(void);

// Handles BLE_GAP_EVENT_REPEAT_PAIRING: forget the old bond and pair again.
int ble_core_repeat_pairing(const struct ble_gap_event *event);

// "aa:bb:cc:dd:ee:ff" (most significant byte first, as phones show it).
char *ble_addr_to_str(const ble_addr_t *addr, char *buf);   // buf >= 18 bytes
// Parses "aa:bb:cc:dd:ee:ff", optionally followed by "/r" (random) or "/p" (public).
int ble_addr_from_str(const char *s, ble_addr_t *out);

#ifdef __cplusplus
}
#endif
