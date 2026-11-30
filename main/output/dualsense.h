// DualSense Edge report formats, for the two DualSense output modes.
//
// Pure C with no ESP-IDF dependencies, so it is unit-tested on a computer.
// The layouts follow the Linux hid-playstation driver and SDL's HIDAPI PS5
// driver, which are what hosts use to read a DualSense: Steam and SDL games
// on every OS, and the kernel driver on Linux and Android.
//
// Bluetooth: the controller starts with a short "simple" report (ID 0x01, 9
// bytes) that any gamepad driver understands. Once the host reads a feature
// report or writes an output report, it switches to the full report (ID 0x31,
// 77 bytes) with motion data and a CRC-32 at the end.
// USB: always the full report (ID 0x01, 63 bytes), no CRC.
//
// Pad buttons that have no Xbox-style name become the DualSense extras:
//   PAD_EXTRA_1 left back paddle    PAD_EXTRA_2 right back paddle
//   PAD_EXTRA_3 left Fn             PAD_EXTRA_4 right Fn
//   PAD_EXTRA_5 touchpad click      PAD_EXTRA_6 mute button
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "output/pad_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DS_VID          0x054C
#define DS_PID_EDGE     0x0DF2

#define DS_ID_SIMPLE        0x01   // Bluetooth simple input, and the USB input report
#define DS_ID_BT_FULL       0x31   // Bluetooth full input, and Bluetooth output
#define DS_ID_USB_OUT       0x02
#define DS_ID_CALIBRATION   0x05
#define DS_ID_PAIRING       0x09
#define DS_ID_FIRMWARE      0x20

// Report lengths without the report ID byte (a Bluetooth LE report
// characteristic holds exactly this; the ID comes from its Report Reference).
#define DS_STATE_LEN        63     // the state block both full reports carry
#define DS_BT_SIMPLE_LEN    9
#define DS_BT_FULL_LEN      77
#define DS_BT_OUT_LEN       77
#define DS_USB_IN_LEN       63
#define DS_USB_OUT_LEN      47
#define DS_CALIBRATION_LEN  40
#define DS_PAIRING_LEN      19
#define DS_FIRMWARE_LEN     63

// Motion units the calibration report announces: 16 per degree per second
// (range +-2048 deg/s), 8192 per g. pad_state_t uses the same units.
#define DS_GYRO_PER_DPS     16
#define DS_ACCEL_PER_G      8192

// CRC-32 (the zlib one) over the seed byte, then the report ID, then body.
// Seeds: 0xA1 input, 0xA2 output, 0xA3 feature.
uint32_t ds_crc32(uint8_t seed, uint8_t id, const uint8_t *body, size_t len);

// The 63-byte state block. counter: +1 per report. sensor_ts: 1/3 us units.
void ds_pack_state(const pad_state_t *pad, uint8_t counter, uint32_t sensor_ts, uint8_t out[DS_STATE_LEN]);

// Bluetooth report bodies (without the ID). The full one ends with its CRC.
void ds_pack_bt_simple(const pad_state_t *pad, uint8_t counter, uint8_t out[DS_BT_SIMPLE_LEN]);
void ds_pack_bt_full(const pad_state_t *pad, uint8_t counter, uint32_t sensor_ts, uint8_t out[DS_BT_FULL_LEN]);

// Feature report body (without the ID) for a host's Get Feature request,
// ending with its CRC. mac: the address to report, most significant byte
// first. Returns the length, or 0 for a report this emulation doesn't have.
size_t ds_feature(uint8_t id, const uint8_t mac[6], uint8_t *out, size_t max);

// Rumble in a host output report body (without the ID): Bluetooth 0x31 or
// USB 0x02. Returns true and the motor strengths (0-255) if it sets rumble.
bool ds_parse_output(const uint8_t *body, size_t len, bool bluetooth, uint8_t *left, uint8_t *right);

// HID report descriptors (report maps).
extern const uint8_t ds_report_map_bt[];
extern const size_t ds_report_map_bt_len;
extern const uint8_t ds_report_map_usb[];
extern const size_t ds_report_map_usb_len;

#ifdef __cplusplus
}
#endif
