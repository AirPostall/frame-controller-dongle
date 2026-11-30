// Blocking wrappers around NimBLE's GATT client calls, for setup sequences
// (service discovery, reading the HID report map, subscribing). Call them
// from an ordinary task, never from the NimBLE host task: they wait for the
// host task's callbacks. Notifications are still handled in the GAP callback.
#pragma once

#include <stdint.h>

#include "host/ble_hs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t start;
    uint16_t end;
    ble_uuid_any_t uuid;
} gs_svc_t;

typedef struct {
    uint16_t def_handle;
    uint16_t val_handle;
    uint8_t properties;   // BLE_GATT_CHR_PROP_*
    ble_uuid_any_t uuid;
} gs_chr_t;

typedef struct {
    uint16_t handle;
    ble_uuid_any_t uuid;
} gs_dsc_t;

void gs_init(void);

// All return 0 or a BLE_HS_* / BLE_ATT error code. *n is the number found.
int gs_disc_svcs(uint16_t conn, gs_svc_t *out, int max, int *n);
int gs_disc_chrs(uint16_t conn, uint16_t start, uint16_t end, gs_chr_t *out, int max, int *n);
int gs_disc_dscs(uint16_t conn, uint16_t start, uint16_t end, gs_dsc_t *out, int max, int *n);
int gs_read(uint16_t conn, uint16_t handle, uint8_t *buf, uint16_t max, uint16_t *len);   // long reads too
int gs_write(uint16_t conn, uint16_t handle, const void *data, uint16_t len);
int gs_exchange_mtu(uint16_t conn);

// 16-bit UUID of a discovered attribute, or 0 for 128-bit UUIDs.
uint16_t gs_uuid16(const ble_uuid_any_t *u);

#ifdef __cplusplus
}
#endif
