#include "output/dualsense.h"

#include <string.h>

// ---- CRC-32 (reflected polynomial 0xEDB88320), four bits at a time ----

static const uint32_t CRC_NIBBLE[16] = {
    0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
    0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
};

static uint32_t crc_update(uint32_t crc, const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        crc ^= d[i];
        crc = (crc >> 4) ^ CRC_NIBBLE[crc & 0x0F];
        crc = (crc >> 4) ^ CRC_NIBBLE[crc & 0x0F];
    }
    return crc;
}

uint32_t ds_crc32(uint8_t seed, uint8_t id, const uint8_t *body, size_t len)
{
    uint32_t crc = crc_update(0xFFFFFFFFu, &seed, 1);
    crc = crc_update(crc, &id, 1);
    return ~crc_update(crc, body, len);
}

// ---- Packing ----

static void put16(uint8_t *p, int16_t v)
{
    p[0] = (uint8_t)((uint16_t)v & 0xFF);
    p[1] = (uint8_t)((uint16_t)v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// Sticks: -32767..32767 to 0..255 with 128 at rest. +Y is down in both.
static uint8_t stick_u8(int16_t v)
{
    return (uint8_t)(((int32_t)v + 32768) >> 8);
}

static uint8_t trigger_u8(int16_t v)
{
    if (v <= 0) {
        return 0;
    }
    return (uint8_t)(((int32_t)v * 255 + PAD_AXIS_MAX / 2) / PAD_AXIS_MAX);
}

#define PRESSED(b, x) (((b) >> (x)) & 1u)
#define TRIGGER_CLICK 26   // the digital L2/R2 bit turns on past about 10%

// Byte 7: hat in the low nibble, then square, cross, circle, triangle.
static uint8_t buttons0(uint32_t b)
{
    return (uint8_t)(pad_hat(b) | PRESSED(b, PAD_X) << 4 | PRESSED(b, PAD_A) << 5 | PRESSED(b, PAD_B) << 6 |
                     PRESSED(b, PAD_Y) << 7);
}

// Byte 8: L1, R1, L2, R2, Create, Options, L3, R3.
static uint8_t buttons1(uint32_t b, uint8_t l2, uint8_t r2)
{
    const uint32_t l2_on = PRESSED(b, PAD_LT_BUTTON) | (l2 >= TRIGGER_CLICK);
    const uint32_t r2_on = PRESSED(b, PAD_RT_BUTTON) | (r2 >= TRIGGER_CLICK);
    return (uint8_t)(PRESSED(b, PAD_LB) | PRESSED(b, PAD_RB) << 1 | l2_on << 2 | r2_on << 3 |
                     PRESSED(b, PAD_BACK) << 4 | PRESSED(b, PAD_START) << 5 | PRESSED(b, PAD_LS) << 6 |
                     PRESSED(b, PAD_RS) << 7);
}

// Byte 9: PS, touchpad click, mute; the Edge's left/right Fn and back paddles.
static uint8_t buttons2(uint32_t b)
{
    return (uint8_t)(PRESSED(b, PAD_HOME) | PRESSED(b, PAD_EXTRA_5) << 1 | PRESSED(b, PAD_EXTRA_6) << 2 |
                     PRESSED(b, PAD_EXTRA_3) << 4 | PRESSED(b, PAD_EXTRA_4) << 5 | PRESSED(b, PAD_EXTRA_1) << 6 |
                     PRESSED(b, PAD_EXTRA_2) << 7);
}

void ds_pack_state(const pad_state_t *pad, uint8_t counter, uint32_t sensor_ts, uint8_t s[DS_STATE_LEN])
{
    memset(s, 0, DS_STATE_LEN);
    const uint32_t b = pad->buttons;
    const uint8_t l2 = trigger_u8(pad->axis[PAD_AX_LT]);
    const uint8_t r2 = trigger_u8(pad->axis[PAD_AX_RT]);
    s[0] = stick_u8(pad->axis[PAD_AX_LX]);
    s[1] = stick_u8(pad->axis[PAD_AX_LY]);
    s[2] = stick_u8(pad->axis[PAD_AX_RX]);
    s[3] = stick_u8(pad->axis[PAD_AX_RY]);
    s[4] = l2;
    s[5] = r2;
    s[6] = counter;
    s[7] = buttons0(b);
    s[8] = buttons1(b, l2, r2);
    s[9] = buttons2(b);
    put32(&s[11], sensor_ts / 3);       // a microsecond counter
    for (int i = 0; i < 3; i++) {
        put16(&s[15 + 2 * i], pad->gyro[i]);
        put16(&s[21 + 2 * i], pad->accel[i]);
    }
    put32(&s[27], sensor_ts);
    s[32] = 0x80;                       // touch point 1: no finger
    s[36] = 0x80;                       // touch point 2: no finger
    s[52] = 0x2A;                       // battery: full, not charging
}

void ds_pack_bt_simple(const pad_state_t *pad, uint8_t counter, uint8_t out[DS_BT_SIMPLE_LEN])
{
    const uint32_t b = pad->buttons;
    const uint8_t l2 = trigger_u8(pad->axis[PAD_AX_LT]);
    const uint8_t r2 = trigger_u8(pad->axis[PAD_AX_RT]);
    out[0] = stick_u8(pad->axis[PAD_AX_LX]);
    out[1] = stick_u8(pad->axis[PAD_AX_LY]);
    out[2] = stick_u8(pad->axis[PAD_AX_RX]);
    out[3] = stick_u8(pad->axis[PAD_AX_RY]);
    out[4] = buttons0(b);
    out[5] = buttons1(b, l2, r2);
    out[6] = (uint8_t)((buttons2(b) & 0x03) | (counter << 2));   // PS, touchpad, then a 6-bit counter
    out[7] = l2;
    out[8] = r2;
}

void ds_pack_bt_full(const pad_state_t *pad, uint8_t counter, uint32_t sensor_ts, uint8_t out[DS_BT_FULL_LEN])
{
    memset(out, 0, DS_BT_FULL_LEN);
    out[0] = (uint8_t)(counter << 4);   // sequence in the high nibble, like the output reports
    ds_pack_state(pad, counter, sensor_ts, &out[1]);
    put32(&out[DS_BT_FULL_LEN - 4], ds_crc32(0xA1, DS_ID_BT_FULL, out, DS_BT_FULL_LEN - 4));
}

// ---- Feature reports ----

static void put16u(uint8_t *p, uint16_t v)
{
    put16(p, (int16_t)v);
}

size_t ds_feature(uint8_t id, const uint8_t mac[6], uint8_t *out, size_t max)
{
    size_t len;
    switch (id) {
    case DS_ID_CALIBRATION:
        len = DS_CALIBRATION_LEN;
        break;
    case DS_ID_PAIRING:
        len = DS_PAIRING_LEN;
        break;
    case DS_ID_FIRMWARE:
        len = DS_FIRMWARE_LEN;
        break;
    default:
        return 0;
    }
    if (max < len) {
        return 0;
    }
    memset(out, 0, len);
    // Offsets below are within the body, one less than the drivers' offsets
    // (which count the report ID).
    if (id == DS_ID_CALIBRATION) {
        // Gyro: no bias, +-16000 at +-1000 deg/s, so 16 units per deg/s on
        // every axis. Accelerometer: +-8192 at +-1 g.
        for (int axis = 0; axis < 3; axis++) {
            put16(&out[6 + 4 * axis], 16000);      // pitch, yaw, roll plus
            put16(&out[8 + 4 * axis], -16000);     // ... minus
            put16(&out[22 + 4 * axis], DS_ACCEL_PER_G);
            put16(&out[24 + 4 * axis], -DS_ACCEL_PER_G);
        }
        put16(&out[18], 1000);                     // speed plus (deg/s)
        put16(&out[20], 1000);                     // speed minus
    } else if (id == DS_ID_PAIRING) {
        for (int i = 0; i < 6; i++) {
            out[i] = mac[5 - i];                   // least significant byte first
        }
    } else {
        static const char date[] = "Jan  1 2026";  // build date and time, as text
        static const char time[] = "00:00:00";
        memcpy(&out[0], date, sizeof(date) - 1);
        memcpy(&out[11], time, sizeof(time) - 1);
        put16u(&out[19], 0x0003);                  // firmware type
        put16u(&out[21], 0x0001);                  // software series
        put32(&out[23], 0x00000001);               // hardware version
        put32(&out[27], 0x01000000);               // firmware version
        put16u(&out[43], 0x0300);                  // update (feature) version
    }
    put32(&out[len - 4], ds_crc32(0xA3, id, out, len - 4));
    return len;
}

bool ds_parse_output(const uint8_t *body, size_t len, bool bluetooth, uint8_t *left, uint8_t *right)
{
    // Bluetooth bodies start with a sequence byte and a tag before the common
    // part; USB bodies start with the common part. Common part: valid flags 0
    // and 1, right motor, left motor, ...
    const size_t off = bluetooth ? 2 : 0;
    if (len < off + 4) {
        return false;
    }
    const uint8_t flags0 = body[off];
    if (!(flags0 & 0x03)) {   // compatible vibration or haptics select
        return false;
    }
    *right = body[off + 2];
    *left = body[off + 3];
    return true;
}

// ---- Report maps ----

#define DS_GAMEPAD_BEGIN 0x05, 0x01, 0x09, 0x05, 0xA1, 0x01   // Generic Desktop, Game Pad, Application
#define DS_U8_FIELDS 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08
#define DS_HAT 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3B, 0x01, 0x65, 0x14, \
               0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x65, 0x00, 0x45, 0x00   // unit and physical range reset
#define DS_FEATURES                                                                                     \
    0x85, DS_ID_CALIBRATION, 0x09, 0x05, 0x95, DS_CALIBRATION_LEN, 0xB1, 0x02,                          \
    0x85, DS_ID_PAIRING, 0x09, 0x09, 0x95, DS_PAIRING_LEN, 0xB1, 0x02,                                  \
    0x85, DS_ID_FIRMWARE, 0x09, 0x20, 0x95, DS_FIRMWARE_LEN, 0xB1, 0x02

const uint8_t ds_report_map_bt[] = {
    DS_GAMEPAD_BEGIN,
    0x85, DS_ID_SIMPLE,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35,           // X, Y, Z, Rz: the sticks
    DS_U8_FIELDS, 0x95, 0x04, 0x81, 0x02,
    DS_HAT,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x0E,                       // buttons 1-14
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0E, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x01,                       // 6-bit counter
    0x05, 0x01, 0x09, 0x33, 0x09, 0x34,                       // Rx, Ry: the triggers
    DS_U8_FIELDS, 0x95, 0x02, 0x81, 0x02,
    0x06, 0x00, 0xFF,                                         // vendor page from here on
    DS_U8_FIELDS,
    0x85, DS_ID_BT_FULL,
    0x09, 0x31, 0x95, DS_BT_FULL_LEN, 0x81, 0x02,             // full input report
    0x09, 0x3B, 0x95, DS_BT_OUT_LEN, 0x91, 0x02,              // output report (rumble, lights)
    DS_FEATURES,
    0xC0,
};
const size_t ds_report_map_bt_len = sizeof(ds_report_map_bt);

const uint8_t ds_report_map_usb[] = {
    DS_GAMEPAD_BEGIN,
    0x85, DS_ID_SIMPLE,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x09, 0x33, 0x09, 0x34,   // sticks, then triggers
    DS_U8_FIELDS, 0x95, 0x06, 0x81, 0x02,
    0x06, 0x00, 0xFF, 0x09, 0x20, 0x95, 0x01, 0x81, 0x02,     // counter
    0x05, 0x01, DS_HAT,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x0F,                       // buttons 1-15
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0F, 0x81, 0x02,
    0x06, 0x00, 0xFF, 0x09, 0x21, 0x95, 0x0D, 0x81, 0x02,     // 13 more button bits (Edge)
    0x09, 0x22, DS_U8_FIELDS, 0x95, 0x34, 0x81, 0x02,         // motion, touchpad, status: 52 bytes
    0x85, DS_ID_USB_OUT, 0x09, 0x23, 0x95, DS_USB_OUT_LEN, 0x91, 0x02,
    DS_FEATURES,
    0xC0,
};
const size_t ds_report_map_usb_len = sizeof(ds_report_map_usb);
