// Wire protocol between the ESP32-S3 and an optional nRF52840 "co-radio" that
// talks to controllers over a proprietary 2.4 GHz link. Pure C so it is
// unit-tested on a computer. Full description: docs/protocol-notes.md.
//
// UART 2 Mbaud 8N1. Each packet is COBS-encoded and ends with a 0x00 byte:
//   [type][seq][payload ...][crc16 lo][crc16 hi]     crc = CRC-16/CCITT-FALSE over type..payload
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "input/input_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CORADIO_MAX_PACKET 96

enum {
    // co-radio -> S3
    CR_HELLO = 0x01,     // payload: protocol version (1), then firmware name text
    CR_INPUT = 0x02,     // payload: see coradio_input_t
    CR_LOG = 0x03,       // payload: text
    CR_RAW = 0x04,       // payload: side, then a raw radio packet (reverse engineering)
    // S3 -> co-radio
    CR_PING = 0x81,      // no payload; answered with HELLO
    CR_RUMBLE = 0x82,    // payload: side mask, strength 0-255, duration ms (u16 LE)
    CR_RAW_MODE = 0x83,  // payload: 1 = forward raw radio packets, 0 = stop
};

#define CORADIO_PROTOCOL_VERSION 1
#define CORADIO_INPUT_LEN 25   // connected(1) + buttons(4) + touches(4) + 8 axes(16)

uint16_t coradio_crc16(const uint8_t *data, size_t len);
size_t cobs_encode(const uint8_t *in, size_t len, uint8_t *out);   // out >= len + len/254 + 1
int cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t out_max);   // -1 on error

// Builds a complete frame (COBS + trailing 0x00). Returns its length.
size_t coradio_build(uint8_t type, uint8_t seq, const uint8_t *payload, size_t len, uint8_t *out, size_t out_max);

// Checks the CRC of a decoded packet. Returns the payload length, or -1.
int coradio_check(const uint8_t *pkt, size_t len);

// CR_INPUT payload <-> input_state_t (little endian).
bool coradio_parse_input(const uint8_t *payload, size_t len, input_state_t *st);
size_t coradio_pack_input(const input_state_t *st, uint8_t *payload);

#ifdef __cplusplus
}
#endif
