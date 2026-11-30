// Steam Frame Controller ("Roy") reports, as sent over Bluetooth LE.
//
// From guided captures of a left and a right controller and an input map
// (November 2026, docs/protocol-notes.md). The controller has one custom
// service with one characteristic; once subscribed, it notifies once per
// connection event (133 times a second at 7.5 ms). Each notification is a
// list of records, [type][length][payload]:
//
//   0x14   8 bytes  input: 16-bit button bits (below), stick x and y (16-bit
//                   signed, +x right, +y up), grab squeeze and trigger
//                   travel (0..255).
//   0x1e  22 bytes  motion: accel x, y, z, then gyro x, y, z, each 24-bit
//                   little-endian signed, then a 32-bit sample time (16 MHz
//                   ticks). Accel 16384 per g, gyro about 131 per deg/s.
//                   Axes: x across the controller, y along it, z out of its
//                   face (up when held normally); right-handed.
//   0x19  14 bytes  touch levels (0..255): 0 ring finger on the grip,
//                   1 D-pad, 2 stick, 3 bumper, 4 View/Menu, 5 Steam,
//                   6 grab, 7 trigger, 8 little finger on the grip,
//                   10..13 A, B, X, Y (right controller).
//   0x03   6 bytes  32-bit time (16 MHz ticks) and a 16-bit packet counter.
//   0x23   3 bytes  battery: one byte (0 so far), then the AA cell's millivolts.
//   0x24   1 byte   signal strength, probably dBm (signed).
//
// Button bits, the same positions on both controllers:
//   0 D-pad down / A    1 D-pad right / B   2 D-pad left / X   3 D-pad up / Y
//   4 grab full click   5 bumper            6 stick click      7 trigger touch flag
//   8 Steam             9 View / Menu
//
// A notification holds at most about 50 bytes, so records that haven't
// changed, or don't fit, are left out: a missing record keeps its last value.
// Pure C with no ESP-IDF calls, so the host tests cover it.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "input/input_state.h"

#ifdef __cplusplus
extern "C" {
#endif

// The report service and characteristic, as NimBLE prints UUIDs.
#define FRAME_SVC_UUID "75c276c3-8f97-20bc-a143-b354244886d4"
#define FRAME_CHR_UUID "d3d46a35-4394-e9aa-5a43-e7921120aaed"
#define FRAME_ADV_NAME "Frame Controller"
#define FRAME_COMPANY_ID 0x055D   // Valve, in the advertising manufacturer data
// First byte after the company ID in the advertising data.
#define FRAME_ADV_LEFT  0x05
#define FRAME_ADV_RIGHT 0x04

#define FRAME_REC_SYNC    0x03
#define FRAME_REC_INPUT   0x14
#define FRAME_REC_TOUCH   0x19
#define FRAME_REC_MOTION  0x1e
#define FRAME_REC_BATTERY 0x23
#define FRAME_REC_SIGNAL  0x24

// frame_parse() result bits: which records the notification carried.
#define FRAME_HAVE_INPUT     (1u << 0)
#define FRAME_HAVE_MOTION    (1u << 1)
#define FRAME_HAVE_TOUCH     (1u << 2)
#define FRAME_HAVE_SYNC      (1u << 3)
#define FRAME_HAVE_BATTERY   (1u << 4)
#define FRAME_HAVE_SIGNAL    (1u << 5)
#define FRAME_HAVE_OTHER     (1u << 6)   // a record type not listed above
#define FRAME_HAVE_TRUNCATED (1u << 7)   // the last record ran past the end

#define FRAME_TOUCH_LEN 14
#define FRAME_TOUCH_ON 128   // touch level that counts as a finger on the control

#define FRAME_ACCEL_PER_G 16384
#define FRAME_GYRO_MILLI_PER_DPS 131072   // gyro units per deg/s, x1000

// Latest state of one controller. Fields keep their value until a record
// carrying them arrives.
typedef struct {
    uint16_t buttons;          // raw button bits
    int16_t stick_x, stick_y;  // +x right, +y up
    uint8_t grab, trigger;     // 0..255
    int32_t accel[3];          // FRAME_ACCEL_PER_G per g
    int32_t gyro[3];           // FRAME_GYRO_MILLI_PER_DPS / 1000 per deg/s
    uint32_t motion_time;      // 16 MHz ticks
    uint8_t touch[FRAME_TOUCH_LEN];
    uint16_t battery_mv;
    int8_t signal;
    uint8_t other_type;        // the last record type this file doesn't know, and its length
    uint8_t other_len;
} frame_raw_t;

// Parses one notification into *r. Returns the FRAME_HAVE_* bits of the
// records found; 0 for an empty packet.
uint32_t frame_parse(const uint8_t *d, size_t n, frame_raw_t *r);

// Raw button bits -> input_state_t button bits. side: 0 left, 1 right.
uint32_t frame_buttons(uint16_t raw, int side);

// Touch levels and the trigger touch flag -> input_state_t touch bits.
uint32_t frame_touches(const frame_raw_t *r, int side);

// Stick, 16-bit signed -> -32767..32767 (never -32768), optionally inverted.
int16_t frame_stick(int16_t v, bool invert);

// Grab or trigger 0..255 -> 0..32767.
int16_t frame_analog(uint8_t v);

// Motion in input_state_t units and axes: x right, y up, z toward the
// player; INPUT_GYRO_PER_DPS and INPUT_ACCEL_PER_G.
void frame_motion(const frame_raw_t *r, int16_t gyro[3], int16_t accel[3]);

// Adds one controller to *st: ORs in its buttons, touches and the connected
// and motion bits, and writes its stick, trigger, grab and motion. Start from
// a zeroed input_state_t and apply each linked controller.
void frame_apply(const frame_raw_t *r, int side, bool motion_valid, input_state_t *st);

// "75c276c3-..." -> 16 bytes, least significant first (as NimBLE stores
// 128-bit UUIDs). Returns false if the text isn't a UUID.
bool frame_uuid128(const char *text, uint8_t out[16]);

#ifdef __cplusplus
}
#endif
