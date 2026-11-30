// Host tests for the HID descriptor parser, the HID/XInput/DualSense report
// packers, the co-radio UART protocol and the Frame controller reports. Build and run: make -C tools/host_test -f tests.mk
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input/coradio_proto.h"
#include "input/frame_proto.h"
#include "input/hid_parse.h"
#include "output/dualsense.h"
#include "output/hid_report.h"

static int s_checks, s_failed;

#define CHECK(cond)                                                              \
    do {                                                                         \
        s_checks++;                                                              \
        if (!(cond)) {                                                           \
            s_failed++;                                                          \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        s_checks++;                                                              \
        const long long a_ = (long long)(a), b_ = (long long)(b);                \
        if (a_ != b_) {                                                          \
            s_failed++;                                                          \
            fprintf(stderr, "%s:%d: %s == %lld, expected %s == %lld\n", __FILE__, __LINE__, #a, a_, #b, b_); \
        }                                                                        \
    } while (0)

// The pipeline is not linked here.
void input_publish(const input_state_t *st) { (void)st; }

#define GD(id) HP_USAGE(0x01, id)
#define BTN(n) HP_USAGE(0x09, n)
#define SIM(id) HP_USAGE(0x02, id)

static const uint8_t DESC_PLAIN[] = {HID_DESC_GAMEPAD()};
static const uint8_t DESC_BLE[] = {HID_DESC_GAMEPAD(0x85, HID_REPORT_ID_GAMEPAD, ),
                                   HID_DESC_KEYBOARD(0x85, HID_REPORT_ID_KEYBOARD, )};

static int field(const hid_desc_t *d, uint32_t usage)
{
    const int i = hid_find(d, usage);
    CHECK(i >= 0);
    return i < 0 ? 0 : i;
}

static void test_parse_own_gamepad(void)
{
    hid_desc_t d;
    CHECK_EQ(hid_parse(DESC_PLAIN, sizeof(DESC_PLAIN), &d), 0);
    CHECK(!d.uses_report_ids);
    CHECK(!d.truncated);
    CHECK_EQ(d.count, 24 + 1 + 4 + 2);   // buttons, hat, sticks, triggers

    const hid_field_t *b1 = &d.fields[field(&d, BTN(1))];
    CHECK_EQ(b1->bit_offset, 0);
    CHECK_EQ(b1->bit_size, 1);
    CHECK_EQ(d.fields[field(&d, BTN(24))].bit_offset, 23);

    const hid_field_t *hat = &d.fields[field(&d, GD(0x39))];
    CHECK_EQ(hat->bit_offset, 24);
    CHECK_EQ(hat->bit_size, 4);
    CHECK_EQ(hat->logical_max, 7);

    const uint32_t axes[] = {GD(0x30), GD(0x31), GD(0x32), GD(0x35), SIM(0xC5), SIM(0xC4)};
    for (int i = 0; i < 6; i++) {
        const hid_field_t *f = &d.fields[field(&d, axes[i])];
        CHECK_EQ(f->bit_offset, 32 + 16 * i);
        CHECK_EQ(f->bit_size, 16);
        CHECK_EQ(f->logical_min, i < 4 ? -32767 : 0);
        CHECK_EQ(f->logical_max, 32767);
    }
}

// What hid_pack_gamepad writes must read back through the descriptor.
static void test_pack_matches_descriptor(void)
{
    hid_desc_t d;
    hid_parse(DESC_PLAIN, sizeof(DESC_PLAIN), &d);
    pad_state_t pad = {0};
    pad.buttons = PAD_BIT(PAD_A) | PAD_BIT(PAD_Y) | PAD_BIT(PAD_HOME) | PAD_BIT(PAD_DPAD_UP) |
                  PAD_BIT(PAD_DPAD_RIGHT) | PAD_BIT(PAD_EXTRA_8);
    pad.axis[PAD_AX_LX] = -32767;
    pad.axis[PAD_AX_LY] = 1234;
    pad.axis[PAD_AX_RX] = 32767;
    pad.axis[PAD_AX_RY] = -1;
    pad.axis[PAD_AX_LT] = 16000;
    pad.axis[PAD_AX_RT] = 32767;
    dongle_gamepad_report_t r;
    hid_pack_gamepad(&pad, &r);
    const uint8_t *raw = (const uint8_t *)&r;
    const size_t len = sizeof(r);

    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(1))], raw, len, 0), 1);    // A
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(2))], raw, len, 0), 0);    // B
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(5))], raw, len, 0), 1);    // Y
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(13))], raw, len, 0), 1);   // Home
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(24))], raw, len, 0), 1);   // extra 8
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x39))], raw, len, 0), 1);  // hat up-right
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x30))], raw, len, 0), -32767);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x31))], raw, len, 0), 1234);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x32))], raw, len, 0), 32767);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x35))], raw, len, 0), -1);
    CHECK_EQ(hid_get(&d.fields[field(&d, SIM(0xC5))], raw, len, 0), 16000);
    CHECK_EQ(hid_get(&d.fields[field(&d, SIM(0xC4))], raw, len, 0), 32767);

    pad.buttons = 0;
    hid_pack_gamepad(&pad, &r);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x39))], raw, len, 0), 8);  // centered (null)
    pad.buttons = PAD_BIT(PAD_DPAD_LEFT);
    hid_pack_gamepad(&pad, &r);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x39))], raw, len, 0), 6);
}

static void test_parse_report_ids(void)
{
    hid_desc_t d;
    CHECK_EQ(hid_parse(DESC_BLE, sizeof(DESC_BLE), &d), 0);
    CHECK(d.uses_report_ids);
    CHECK_EQ(d.fields[field(&d, GD(0x30))].report_id, HID_REPORT_ID_GAMEPAD);
    CHECK_EQ(d.fields[field(&d, GD(0x30))].bit_offset, 32);   // offsets restart per report ID

    const hid_field_t *lctrl = &d.fields[field(&d, HP_USAGE(0x07, 0xE0))];
    CHECK_EQ(lctrl->report_id, HID_REPORT_ID_KEYBOARD);
    CHECK_EQ(lctrl->bit_offset, 0);
    // The key array comes after 8 modifier bits and the reserved byte; LED
    // output bits do not count.
    const hid_field_t *keys = NULL;
    for (int i = 0; i < d.count; i++) {
        if (d.fields[i].is_array) keys = &d.fields[i];
    }
    CHECK(keys != NULL);
    if (keys) {
        CHECK_EQ(keys->report_id, HID_REPORT_ID_KEYBOARD);
        CHECK_EQ(keys->bit_offset, 16);
        CHECK_EQ(keys->count, 6);
        CHECK_EQ(keys->usage, HP_USAGE(0x07, 0x00));
        CHECK_EQ(keys->usage_max, HP_USAGE(0x07, 0xFF));
        CHECK_EQ(keys->logical_max, 255);
    }
    pad_state_t pad = {0};
    pad.modifiers = 0x01;
    pad.keys[0] = 0x2C;   // space
    pad.keys[1] = 0x04;   // a
    uint8_t kr[HID_KEYBOARD_REPORT_LEN];
    hid_pack_keyboard(&pad, kr);
    CHECK_EQ(hid_get(lctrl, kr, sizeof(kr), 0), 1);
    if (keys) {
        CHECK_EQ(hid_get(keys, kr, sizeof(kr), 0), 0x2C);
        CHECK_EQ(hid_get(keys, kr, sizeof(kr), 1), 0x04);
        CHECK_EQ(hid_get(keys, kr, sizeof(kr), 2), 0);
    }
}

// A typical third-party Bluetooth pad: report ID 3, 8-bit axes 0..255 (one
// written with the common "Logical Maximum (255)" in a single byte), a
// consumer-page Back button, push/pop of globals.
static void test_parse_third_party(void)
{
    static const uint8_t desc[] = {
        0x05, 0x01, 0x09, 0x05, 0xA1, 0x01,
        0x85, 0x03,
        0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81, 0x02,
        0xA4,                                  // push
        0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35,
        0x15, 0x00, 0x25, 0xFF,                // logical max written as 1 byte: -1 if read signed
        0x75, 0x08, 0x95, 0x04, 0x81, 0x02,
        0xB4,                                  // pop: back to 1-bit buttons
        0x05, 0x0C, 0x0A, 0x24, 0x02, 0x95, 0x01, 0x81, 0x02,   // AC Back, 1 bit
        0x75, 0x07, 0x95, 0x01, 0x81, 0x03,   // padding
        0x05, 0x02, 0x09, 0xC5, 0x09, 0xC4, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
        0xC0,
    };
    hid_desc_t d;
    CHECK_EQ(hid_parse(desc, sizeof(desc), &d), 0);
    CHECK(d.uses_report_ids);
    const hid_field_t *x = &d.fields[field(&d, GD(0x30))];
    CHECK_EQ(x->report_id, 3);
    CHECK_EQ(x->bit_offset, 16);
    CHECK_EQ(x->bit_size, 8);
    CHECK_EQ(x->logical_max, 255);
    const hid_field_t *rz = &d.fields[field(&d, GD(0x35))];
    CHECK_EQ(rz->bit_offset, 40);
    const hid_field_t *back = &d.fields[field(&d, HP_USAGE(0x0C, 0x224))];
    CHECK_EQ(back->bit_offset, 48);
    CHECK_EQ(back->bit_size, 1);
    const hid_field_t *brake = &d.fields[field(&d, SIM(0xC5))];
    CHECK_EQ(brake->bit_offset, 56);
    CHECK_EQ(brake->logical_max, 255);

    // Report body (after the ID byte): buttons 1 and 16, X = 255, Y = 0x80, AC Back, brake 200.
    uint8_t rep[9] = {0x01, 0x80, 0xFF, 0x80, 0x00, 0x00, 0x01, 200, 0};
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(1))], rep, sizeof(rep), 0), 1);
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(16))], rep, sizeof(rep), 0), 1);
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(2))], rep, sizeof(rep), 0), 0);
    CHECK_EQ(hid_get(x, rep, sizeof(rep), 0), 255);   // unsigned, not -1
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x31))], rep, sizeof(rep), 0), 128);
    CHECK_EQ(hid_get(back, rep, sizeof(rep), 0), 1);
    CHECK_EQ(hid_get(brake, rep, sizeof(rep), 0), 200);
    // Reading past the end of a short report gives 0 instead of garbage.
    CHECK_EQ(hid_get(brake, rep, 7, 0), 0);
}

static void test_put_get(void)
{
    const hid_field_t f = {.bit_offset = 3, .bit_size = 12, .count = 1, .logical_min = -2048, .logical_max = 2047};
    uint8_t buf[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    hid_put(&f, buf, sizeof(buf), 0, -5);
    CHECK_EQ(hid_get(&f, buf, sizeof(buf), 0), -5);
    CHECK_EQ(buf[0] & 0x07, 0x07);   // neighbouring bits untouched
    CHECK_EQ(buf[1] >> 7, 1);
    hid_put(&f, buf, sizeof(buf), 0, 2047);
    CHECK_EQ(hid_get(&f, buf, sizeof(buf), 0), 2047);
    // Truncated descriptors fail cleanly.
    hid_desc_t d;
    static const uint8_t bad[] = {0x05, 0x01, 0x26, 0xFF};
    CHECK_EQ(hid_parse(bad, sizeof(bad), &d), -1);
}

static void test_xinput(void)
{
    pad_state_t pad = {0};
    pad.buttons = PAD_BIT(PAD_A) | PAD_BIT(PAD_START) | PAD_BIT(PAD_DPAD_DOWN) | PAD_BIT(PAD_RB) |
                  PAD_BIT(PAD_HOME) | PAD_BIT(PAD_LT_BUTTON);
    pad.axis[PAD_AX_LX] = 1000;
    pad.axis[PAD_AX_LY] = 2000;     // HID: down is positive
    pad.axis[PAD_AX_RY] = -32767;
    pad.axis[PAD_AX_LT] = 32767;
    pad.axis[PAD_AX_RT] = 16384;
    uint8_t r[XINPUT_REPORT_LEN];
    xinput_pack(&pad, r);
    CHECK_EQ(r[0], 0x00);
    CHECK_EQ(r[1], 0x14);
    CHECK_EQ(r[2], 0x02 | 0x10);            // D-pad down, Start
    CHECK_EQ(r[3], 0x02 | 0x04 | 0x10);     // RB, Guide, A (LT button is ignored)
    CHECK_EQ(r[4], 255);
    CHECK_EQ(r[5], 128);
    CHECK_EQ((int16_t)(r[6] | r[7] << 8), 1000);
    CHECK_EQ((int16_t)(r[8] | r[9] << 8), -2000);   // XInput: up is positive
    CHECK_EQ((int16_t)(r[12] | r[13] << 8), 32767);
}

static void test_crc_cobs(void)
{
    CHECK_EQ(coradio_crc16((const uint8_t *)"123456789", 9), 0x29B1);

    uint8_t in[300], enc[320], dec[300];
    srand(7);
    for (int round = 0; round < 200; round++) {
        const size_t len = (size_t)(rand() % 300) + 1;
        for (size_t i = 0; i < len; i++) {
            in[i] = (rand() % 4 == 0) ? 0 : (uint8_t)rand();
        }
        if (round == 0) memset(in, 0, len);
        if (round == 1) memset(in, 0xAB, len);
        const size_t n = cobs_encode(in, len, enc);
        CHECK(n <= len + len / 254 + 1);
        int zeros = 0;
        for (size_t i = 0; i < n; i++) zeros += enc[i] == 0;
        CHECK_EQ(zeros, 0);
        const int m = cobs_decode(enc, n, dec, sizeof(dec));
        CHECK_EQ(m, (int)len);
        CHECK(m == (int)len && memcmp(in, dec, len) == 0);
    }
    const uint8_t broken[] = {0x05, 0x11, 0x22};   // code says 4 bytes follow, only 2 do
    CHECK_EQ(cobs_decode(broken, sizeof(broken), dec, sizeof(dec)), -1);
}

static void test_coradio_frames(void)
{
    input_state_t st = {0};
    st.connected = INPUT_SIDE_LEFT | INPUT_SIDE_RIGHT;
    st.buttons = INPUT_BIT(IN_A) | INPUT_BIT(IN_R_STEAM);
    st.touches = INPUT_BIT(IN_L_STICK_CLICK);
    for (int i = 0; i < IN_AXIS_COUNT; i++) st.axis[i] = (int16_t)(i * 4000 - 16000);

    uint8_t payload[CORADIO_INPUT_LEN];
    CHECK_EQ(coradio_pack_input(&st, payload), CORADIO_INPUT_LEN);
    uint8_t frame[CORADIO_MAX_PACKET + 8];
    const size_t n = coradio_build(CR_INPUT, 42, payload, sizeof(payload), frame, sizeof(frame));
    CHECK(n > 0);
    CHECK_EQ(frame[n - 1], 0x00);   // delimiter
    for (size_t i = 0; i + 1 < n; i++) CHECK(frame[i] != 0);

    uint8_t pkt[CORADIO_MAX_PACKET];
    const int m = cobs_decode(frame, n - 1, pkt, sizeof(pkt));
    CHECK_EQ(m, 2 + CORADIO_INPUT_LEN + 2);
    CHECK_EQ(pkt[0], CR_INPUT);
    CHECK_EQ(pkt[1], 42);
    CHECK_EQ(coradio_check(pkt, (size_t)m), CORADIO_INPUT_LEN);

    input_state_t back = {0};
    CHECK(coradio_parse_input(pkt + 2, CORADIO_INPUT_LEN, &back));
    CHECK_EQ(back.connected, st.connected);
    CHECK_EQ(back.buttons, st.buttons);
    CHECK_EQ(back.touches, st.touches);
    for (int i = 0; i < IN_AXIS_COUNT; i++) CHECK_EQ(back.axis[i], st.axis[i]);
    CHECK(!coradio_parse_input(pkt + 2, CORADIO_INPUT_LEN - 1, &back));

    pkt[5] ^= 0x40;   // one flipped bit fails the CRC
    CHECK_EQ(coradio_check(pkt, (size_t)m), -1);
    CHECK_EQ(coradio_check(pkt, 3), -1);

    // Payload too big for the buffer: nothing is written.
    uint8_t big[CORADIO_MAX_PACKET];
    memset(big, 1, sizeof(big));
    uint8_t small[16];
    CHECK_EQ(coradio_build(CR_LOG, 1, big, sizeof(big), small, sizeof(small)), 0);
}

// ---- DualSense Edge ----

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int16_t le16(const uint8_t *p)
{
    return (int16_t)(p[0] | p[1] << 8);
}

static void test_ds_crc(void)
{
    // The standard CRC-32 check value: "123456789" -> 0xCBF43926. Seed and
    // report ID are simply the first two bytes.
    CHECK_EQ(ds_crc32('1', '2', (const uint8_t *)"3456789", 7), 0xCBF43926u);
    CHECK_EQ(ds_crc32(0, 0, NULL, 0) != 0, 1);
}

static pad_state_t ds_sample_pad(void)
{
    pad_state_t p = {0};
    p.buttons = PAD_BIT(PAD_A) | PAD_BIT(PAD_Y) | PAD_BIT(PAD_DPAD_RIGHT) | PAD_BIT(PAD_LB) | PAD_BIT(PAD_START) |
                PAD_BIT(PAD_RS) | PAD_BIT(PAD_HOME) | PAD_BIT(PAD_EXTRA_1) | PAD_BIT(PAD_EXTRA_4);
    p.axis[PAD_AX_LX] = -32767;
    p.axis[PAD_AX_LY] = 0;
    p.axis[PAD_AX_RX] = 32767;
    p.axis[PAD_AX_RY] = 16384;
    p.axis[PAD_AX_LT] = 32767;
    p.axis[PAD_AX_RT] = 1000;           // about 3%: below the digital R2 point
    p.gyro[0] = 160;                    // 10 deg/s pitch
    p.gyro[1] = -1600;                  // 100 deg/s yaw to the right
    p.gyro[2] = 32767;
    p.accel[0] = -100;
    p.accel[1] = 8192;
    p.accel[2] = 4096;
    return p;
}

static void check_ds_state(const uint8_t *s, uint8_t counter, uint32_t ts)
{
    CHECK_EQ(s[0], 0);                  // left stick full left
    CHECK_EQ(s[1], 128);                // centred
    CHECK_EQ(s[2], 255);
    CHECK_EQ(s[3], 192);
    CHECK_EQ(s[4], 255);                // L2 full
    CHECK_EQ(s[5], 8);
    CHECK_EQ(s[6], counter);
    CHECK_EQ(s[7], 2 | 1 << 5 | 1 << 7);           // hat right, cross, triangle
    CHECK_EQ(s[8], 1 | 1 << 2 | 1 << 5 | 1 << 7);  // L1, L2 (pulled past the click point), Options, R3
    CHECK_EQ(s[9], 1 | 1 << 5 | 1 << 6);           // PS, right Fn, left paddle
    CHECK_EQ(le16(&s[15]), 160);
    CHECK_EQ(le16(&s[17]), -1600);
    CHECK_EQ(le16(&s[19]), 32767);
    CHECK_EQ(le16(&s[21]), -100);
    CHECK_EQ(le16(&s[23]), 8192);
    CHECK_EQ(le16(&s[25]), 4096);
    CHECK_EQ(le32(&s[27]), ts);
    CHECK_EQ(s[32] & 0x80, 0x80);       // no finger on the touchpad
    CHECK_EQ(s[36] & 0x80, 0x80);
    CHECK_EQ(s[52], 0x2A);              // battery full
}

static void test_ds_reports(void)
{
    const pad_state_t p = ds_sample_pad();
    uint8_t usb[DS_USB_IN_LEN];
    ds_pack_state(&p, 7, 3000000u, usb);
    check_ds_state(usb, 7, 3000000u);

    uint8_t bt[DS_BT_FULL_LEN];
    ds_pack_bt_full(&p, 9, 123456u, bt);
    check_ds_state(&bt[1], 9, 123456u);
    CHECK_EQ(bt[0] >> 4, 9);
    // CRC over seed 0xA1, the report ID and the body before the CRC.
    CHECK_EQ(le32(&bt[DS_BT_FULL_LEN - 4]), ds_crc32(0xA1, DS_ID_BT_FULL, bt, DS_BT_FULL_LEN - 4));
    bt[20] ^= 1;
    CHECK(le32(&bt[DS_BT_FULL_LEN - 4]) != ds_crc32(0xA1, DS_ID_BT_FULL, bt, DS_BT_FULL_LEN - 4));

    uint8_t simple[DS_BT_SIMPLE_LEN];
    ds_pack_bt_simple(&p, 0x45, simple);
    CHECK_EQ(simple[0], 0);
    CHECK_EQ(simple[2], 255);
    CHECK_EQ(simple[4], 2 | 1 << 5 | 1 << 7);
    CHECK_EQ(simple[5], 1 | 1 << 2 | 1 << 5 | 1 << 7);
    CHECK_EQ(simple[6], 1 | (0x45 << 2 & 0xFC));   // PS, then the counter's low 6 bits
    CHECK_EQ(simple[7], 255);
    CHECK_EQ(simple[8], 8);

    // At rest: sticks centred, no buttons, hat centred.
    const pad_state_t rest = {0};
    ds_pack_state(&rest, 0, 0, usb);
    CHECK_EQ(usb[0], 128);
    CHECK_EQ(usb[3], 128);
    CHECK_EQ(usb[7], 8);
    CHECK_EQ(usb[8], 0);
    CHECK_EQ(usb[9], 0);
}

static void test_ds_features(void)
{
    const uint8_t mac[6] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};
    uint8_t f[64];

    CHECK_EQ(ds_feature(DS_ID_CALIBRATION, mac, f, sizeof(f)), DS_CALIBRATION_LEN);
    CHECK_EQ(le32(&f[DS_CALIBRATION_LEN - 4]), ds_crc32(0xA3, DS_ID_CALIBRATION, f, DS_CALIBRATION_LEN - 4));
    // The Linux driver's gyro scale: (speed+ + speed-) * 1024 / (|plus - bias| + |minus - bias|)
    // must turn 16 units per deg/s into its 1024 per deg/s, i.e. be 64. Offsets
    // here are the driver's minus one (no report ID byte).
    for (int axis = 0; axis < 3; axis++) {
        const int bias = le16(&f[0 + 2 * axis]);
        const int plus = le16(&f[6 + 4 * axis]), minus = le16(&f[8 + 4 * axis]);
        const int speed2x = le16(&f[18]) + le16(&f[20]);
        CHECK_EQ(bias, 0);
        CHECK_EQ(speed2x * 1024 / (abs(plus - bias) + abs(minus - bias)), 64);
        // Accelerometer: range (plus - minus) maps to 2 g.
        const int ap = le16(&f[22 + 4 * axis]), am = le16(&f[24 + 4 * axis]);
        CHECK_EQ(ap - am, 2 * DS_ACCEL_PER_G);
    }

    CHECK_EQ(ds_feature(DS_ID_PAIRING, mac, f, sizeof(f)), DS_PAIRING_LEN);
    CHECK_EQ(f[0], 0xBC);               // least significant byte first
    CHECK_EQ(f[5], 0x12);
    CHECK_EQ(le32(&f[DS_PAIRING_LEN - 4]), ds_crc32(0xA3, DS_ID_PAIRING, f, DS_PAIRING_LEN - 4));

    CHECK_EQ(ds_feature(DS_ID_FIRMWARE, mac, f, sizeof(f)), DS_FIRMWARE_LEN);
    CHECK_EQ(le32(&f[DS_FIRMWARE_LEN - 4]), ds_crc32(0xA3, DS_ID_FIRMWARE, f, DS_FIRMWARE_LEN - 4));
    CHECK(f[0] >= 'A' && f[0] <= 'Z');  // build date text
    CHECK_EQ((uint16_t)le16(&f[43]), 0x0300);   // update version SDL and Linux read

    CHECK_EQ(ds_feature(0x99, mac, f, sizeof(f)), 0);              // not emulated
    CHECK_EQ(ds_feature(DS_ID_FIRMWARE, mac, f, 40), 0);           // buffer too small
}

static void test_ds_output(void)
{
    uint8_t usb[DS_USB_OUT_LEN] = {0};
    uint8_t left = 0, right = 0;
    CHECK(!ds_parse_output(usb, sizeof(usb), false, &left, &right));   // no rumble flags
    usb[0] = 0x01;
    usb[2] = 0x40;   // right (small) motor
    usb[3] = 0x80;   // left (big) motor
    CHECK(ds_parse_output(usb, sizeof(usb), false, &left, &right));
    CHECK_EQ(left, 0x80);
    CHECK_EQ(right, 0x40);

    uint8_t bt[DS_BT_OUT_LEN] = {0};
    bt[0] = 0x10;    // sequence
    bt[1] = 0x10;    // tag
    bt[2] = 0x02;
    bt[4] = 0x11;
    bt[5] = 0x22;
    CHECK(ds_parse_output(bt, sizeof(bt), true, &left, &right));
    CHECK_EQ(right, 0x11);
    CHECK_EQ(left, 0x22);
    CHECK(!ds_parse_output(bt, 3, true, &left, &right));
}

// Bits a report map declares for one report: main_tag 0x80 input, 0x90
// output, 0xB0 feature. (Our maps use no Push/Pop or long items.)
static int map_bits(const uint8_t *d, size_t n, uint8_t id, uint8_t main_tag)
{
    int bits = 0;
    uint32_t size = 0, count = 0, cur_id = 0;
    for (size_t i = 0; i < n;) {
        const uint8_t prefix = d[i];
        const size_t len = (prefix & 3) == 3 ? 4 : (prefix & 3);
        uint32_t v = 0;
        for (size_t k = 0; k < len && i + 1 + k < n; k++) v |= (uint32_t)d[i + 1 + k] << (8 * k);
        switch (prefix & 0xFC) {
        case 0x74: size = v; break;
        case 0x94: count = v; break;
        case 0x84: cur_id = v; break;
        default:
            if ((prefix & 0xFC) == main_tag && cur_id == id) bits += (int)(size * count);
            break;
        }
        i += 1 + len;
    }
    return bits;
}

// The report maps must parse and put the controls where the packers do.
static void test_ds_report_maps(void)
{
    // Report lengths, as the drivers expect them (without the ID byte).
    const uint8_t *u = ds_report_map_usb, *b = ds_report_map_bt;
    const size_t ul = ds_report_map_usb_len, bl = ds_report_map_bt_len;
    CHECK_EQ(map_bits(u, ul, DS_ID_SIMPLE, 0x80), DS_USB_IN_LEN * 8);
    CHECK_EQ(map_bits(u, ul, DS_ID_USB_OUT, 0x90), DS_USB_OUT_LEN * 8);
    CHECK_EQ(map_bits(b, bl, DS_ID_SIMPLE, 0x80), DS_BT_SIMPLE_LEN * 8);
    CHECK_EQ(map_bits(b, bl, DS_ID_BT_FULL, 0x80), DS_BT_FULL_LEN * 8);
    CHECK_EQ(map_bits(b, bl, DS_ID_BT_FULL, 0x90), DS_BT_OUT_LEN * 8);
    for (int m = 0; m < 2; m++) {
        const uint8_t *map = m ? b : u;
        const size_t len = m ? bl : ul;
        CHECK_EQ(map_bits(map, len, DS_ID_CALIBRATION, 0xB0), DS_CALIBRATION_LEN * 8);
        CHECK_EQ(map_bits(map, len, DS_ID_PAIRING, 0xB0), DS_PAIRING_LEN * 8);
        CHECK_EQ(map_bits(map, len, DS_ID_FIRMWARE, 0xB0), DS_FIRMWARE_LEN * 8);
    }

    // USB: the gamepad controls sit where ds_pack_state puts them. (The
    // vendor bytes after them overflow the parser's field table, which only
    // drops vendor fields.)
    hid_desc_t d;
    CHECK_EQ(hid_parse(ds_report_map_usb, ds_report_map_usb_len, &d), 0);
    CHECK(d.uses_report_ids);
    const uint32_t usb_axes[] = {GD(0x30), GD(0x31), GD(0x32), GD(0x35), GD(0x33), GD(0x34)};
    for (int i = 0; i < 6; i++) {
        const hid_field_t *f = &d.fields[field(&d, usb_axes[i])];
        CHECK_EQ(f->report_id, DS_ID_SIMPLE);
        CHECK_EQ(f->bit_offset, 8 * i);
        CHECK_EQ(f->bit_size, 8);
    }
    CHECK_EQ(d.fields[field(&d, GD(0x39))].bit_offset, 7 * 8);
    CHECK_EQ(d.fields[field(&d, BTN(1))].bit_offset, 7 * 8 + 4);
    CHECK_EQ(d.fields[field(&d, BTN(15))].bit_offset, 7 * 8 + 4 + 14);

    // Bluetooth: the simple report reads back what ds_pack_bt_simple wrote.
    CHECK_EQ(hid_parse(ds_report_map_bt, ds_report_map_bt_len, &d), 0);
    const pad_state_t p = ds_sample_pad();
    uint8_t simple[DS_BT_SIMPLE_LEN];
    ds_pack_bt_simple(&p, 3, simple);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x30))], simple, sizeof(simple), 0), 0);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x32))], simple, sizeof(simple), 0), 255);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x39))], simple, sizeof(simple), 0), 2);
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(2))], simple, sizeof(simple), 0), 1);    // cross
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(3))], simple, sizeof(simple), 0), 0);    // circle
    CHECK_EQ(hid_get(&d.fields[field(&d, BTN(13))], simple, sizeof(simple), 0), 1);   // PS
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x33))], simple, sizeof(simple), 0), 255);
    CHECK_EQ(hid_get(&d.fields[field(&d, GD(0x34))], simple, sizeof(simple), 0), 8);
}

// ---- Steam Frame controller reports (real packets from the guided captures) ----

// Left controller, grab squeezed to its click: motion, input, touch.
static const uint8_t FRAME_GRAB_CLICK[] = {
    0x1e, 0x16, 0x70, 0xf7, 0xff, 0x30, 0x23, 0x00, 0xd0, 0x33, 0x00, 0x00, 0xfe, 0xff, 0xb0, 0x01, 0x00, 0xc0, 0x04,
    0x00, 0x3a, 0xed, 0xcc, 0x69, 0x14, 0x08, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x19, 0x0e, 0xfc, 0x02,
    0x07, 0x0b, 0x08, 0x08, 0xff, 0x20, 0xff, 0x27, 0x02, 0x02, 0x02, 0x02};
// Left controller: motion, touch, signal (no input record).
static const uint8_t FRAME_NO_INPUT[] = {
    0x1e, 0x16, 0xf0, 0xff, 0xff, 0x30, 0x12, 0x00, 0x40, 0x40, 0x00, 0xc0, 0x03, 0x00, 0x30, 0xfc, 0xff, 0xd0, 0xe5,
    0xff, 0xbd, 0x39, 0xde, 0x7a, 0x19, 0x0e, 0x45, 0x03, 0x0f, 0x5e, 0x08, 0x20, 0x2a, 0x21, 0x2d, 0x4e, 0x03, 0x03,
    0x03, 0x03, 0x24, 0x01, 0xe3};
// Right controller, stick pushed right: sync, battery, motion, input.
static const uint8_t FRAME_STICK_RIGHT[] = {
    0x03, 0x06, 0x29, 0x88, 0x15, 0x2d, 0x52, 0x0a, 0x23, 0x03, 0x00, 0x58, 0x05, 0x1e, 0x16, 0x90, 0x03, 0x00, 0x30,
    0x10, 0x00, 0xb0, 0x3e, 0x00, 0xc0, 0xff, 0xff, 0x50, 0xff, 0xff, 0xf0, 0xfe, 0xff, 0xd8, 0x71, 0x17, 0x2d, 0x14,
    0x08, 0x00, 0x00, 0xff, 0x7f, 0x20, 0xef, 0x00, 0x00};
// Right controller, grab half squeezed: sync, motion, input, signal.
static const uint8_t FRAME_GRAB_HALF[] = {
    0x03, 0x06, 0xab, 0x5c, 0xf5, 0x63, 0x4e, 0x19, 0x1e, 0x16, 0x70, 0x05, 0x00, 0xd0, 0x18, 0x00, 0xc0, 0x3b, 0x00,
    0xd0, 0xff, 0xff, 0x20, 0x01, 0x00, 0xc0, 0xff, 0xff, 0x89, 0xc1, 0xf7, 0x63, 0x14, 0x08, 0x00, 0x00, 0xe5, 0xfe,
    0x62, 0xfe, 0x8f, 0x00, 0x24, 0x01, 0xee};

static void test_frame_parse(void)
{
    frame_raw_t r;
    memset(&r, 0, sizeof(r));
    uint32_t have = frame_parse(FRAME_GRAB_CLICK, sizeof(FRAME_GRAB_CLICK), &r);
    CHECK_EQ(have, FRAME_HAVE_MOTION | FRAME_HAVE_INPUT | FRAME_HAVE_TOUCH);
    CHECK_EQ(r.buttons, 0x0010);
    CHECK_EQ(r.stick_x, 0);
    CHECK_EQ(r.stick_y, 0);
    CHECK_EQ(r.grab, 255);
    CHECK_EQ(r.trigger, 0);
    CHECK_EQ(r.accel[0], -2192);
    CHECK_EQ(r.accel[1], 9008);
    CHECK_EQ(r.accel[2], 13264);
    CHECK_EQ(r.gyro[0], -512);
    CHECK_EQ(r.gyro[1], 432);
    CHECK_EQ(r.gyro[2], 1216);
    CHECK_EQ(r.motion_time, 0x69ccED3Au);
    CHECK_EQ(r.touch[0], 0xfc);
    CHECK_EQ(r.touch[6], 0xff);
    CHECK_EQ(r.touch[13], 0x02);

    // A packet without an input record keeps the last input.
    have = frame_parse(FRAME_NO_INPUT, sizeof(FRAME_NO_INPUT), &r);
    CHECK_EQ(have, FRAME_HAVE_MOTION | FRAME_HAVE_TOUCH | FRAME_HAVE_SIGNAL);
    CHECK_EQ(r.buttons, 0x0010);
    CHECK_EQ(r.grab, 255);
    CHECK_EQ(r.touch[0], 0x45);
    CHECK_EQ(r.accel[2], 16448);
    CHECK_EQ(r.gyro[2], -6704);
    CHECK_EQ(r.signal, -29);

    memset(&r, 0, sizeof(r));
    have = frame_parse(FRAME_STICK_RIGHT, sizeof(FRAME_STICK_RIGHT), &r);
    CHECK_EQ(have, FRAME_HAVE_SYNC | FRAME_HAVE_BATTERY | FRAME_HAVE_MOTION | FRAME_HAVE_INPUT);
    CHECK_EQ(r.battery_mv, 1368);
    CHECK_EQ(r.stick_x, 32767);
    CHECK_EQ(r.stick_y, -4320);
    CHECK_EQ(r.accel[2], 16048);

    have = frame_parse(FRAME_GRAB_HALF, sizeof(FRAME_GRAB_HALF), &r);
    CHECK_EQ(have, FRAME_HAVE_SYNC | FRAME_HAVE_MOTION | FRAME_HAVE_INPUT | FRAME_HAVE_SIGNAL);
    CHECK_EQ(r.grab, 143);
    CHECK_EQ(r.stick_x, -283);
    CHECK_EQ(r.stick_y, -414);
    CHECK_EQ(r.signal, -18);
    CHECK_EQ(r.battery_mv, 1368);   // kept from the packet before

    // Cut short in the touch record: what came before still counts.
    memset(&r, 0, sizeof(r));
    have = frame_parse(FRAME_GRAB_CLICK, 45, &r);
    CHECK_EQ(have, FRAME_HAVE_MOTION | FRAME_HAVE_INPUT | FRAME_HAVE_TRUNCATED);
    CHECK_EQ(r.buttons, 0x0010);
    CHECK_EQ(r.touch[0], 0);

    // Unknown and too-short records are reported, not decoded.
    const uint8_t odd[] = {0x42, 0x02, 0xaa, 0xbb, 0x14, 0x02, 0x01, 0x00, 0x14, 0x08, 0x01, 0x00, 0x10, 0x00,
                           0xf0, 0xff, 0x80, 0x40, 0x99};
    memset(&r, 0, sizeof(r));
    have = frame_parse(odd, sizeof(odd), &r);
    CHECK_EQ(have, FRAME_HAVE_OTHER | FRAME_HAVE_INPUT);
    CHECK_EQ(r.other_type, 0x14);   // the short input record came last
    CHECK_EQ(r.other_len, 2);
    CHECK_EQ(r.buttons, 0x0001);
    CHECK_EQ(r.stick_x, 16);
    CHECK_EQ(r.stick_y, -16);
    CHECK_EQ(r.grab, 0x80);
    CHECK_EQ(r.trigger, 0x40);
    CHECK_EQ(frame_parse(odd, 0, &r), 0);
    CHECK_EQ(frame_parse(odd, 1, &r), 0);
}

static void test_frame_convert(void)
{
    // Button bits, from the input map plus the grab click.
    CHECK_EQ(frame_buttons(0x0001, 0), INPUT_BIT(IN_DPAD_DOWN));
    CHECK_EQ(frame_buttons(0x0008, 0), INPUT_BIT(IN_DPAD_UP));
    CHECK_EQ(frame_buttons(0x0001, 1), INPUT_BIT(IN_A));
    CHECK_EQ(frame_buttons(0x0004, 1), INPUT_BIT(IN_X));
    CHECK_EQ(frame_buttons(0x03ff, 0), INPUT_BIT(IN_DPAD_DOWN) | INPUT_BIT(IN_DPAD_RIGHT) | INPUT_BIT(IN_DPAD_LEFT) |
                                           INPUT_BIT(IN_DPAD_UP) | INPUT_BIT(IN_L_GRIP_CLICK) | INPUT_BIT(IN_L_BUMPER) |
                                           INPUT_BIT(IN_L_STICK_CLICK) | INPUT_BIT(IN_L_STEAM) | INPUT_BIT(IN_VIEW));
    CHECK_EQ(frame_buttons(0x03ff, 1), INPUT_BIT(IN_A) | INPUT_BIT(IN_B) | INPUT_BIT(IN_X) | INPUT_BIT(IN_Y) |
                                           INPUT_BIT(IN_R_GRIP_CLICK) | INPUT_BIT(IN_R_BUMPER) |
                                           INPUT_BIT(IN_R_STICK_CLICK) | INPUT_BIT(IN_R_STEAM) | INPUT_BIT(IN_MENU));
    CHECK_EQ(frame_buttons(0xfc80, 0), 0);   // trigger touch flag and unused bits
    CHECK_EQ(frame_buttons(0xfc80, 1), 0);

    CHECK_EQ(frame_stick(-32768, true), 32767);
    CHECK_EQ(frame_stick(-32768, false), -32767);
    CHECK_EQ(frame_stick(1234, true), -1234);
    CHECK_EQ(frame_analog(0), 0);
    CHECK_EQ(frame_analog(255), 32767);
    CHECK_EQ(frame_analog(143), 18375);

    frame_raw_t r;
    memset(&r, 0, sizeof(r));
    frame_parse(FRAME_GRAB_CLICK, sizeof(FRAME_GRAB_CLICK), &r);
    input_state_t st;
    memset(&st, 0, sizeof(st));
    frame_apply(&r, 0, true, &st);
    CHECK_EQ(st.buttons, INPUT_BIT(IN_L_GRIP_CLICK));
    CHECK_EQ(st.touches, INPUT_BIT(IN_L_GRIP_CLICK));   // only the grab's touch level is high
    CHECK_EQ(st.axis[IN_AX_L_GRIP], 32767);
    CHECK_EQ(st.axis[IN_AX_LT], 0);
    CHECK_EQ(st.connected, INPUT_SIDE_LEFT);
    CHECK_EQ(st.motion, INPUT_SIDE_LEFT);
    // (x, z, -y): gyro to 16 per deg/s from 131.072, accel to 8192 per g from 16384.
    CHECK_EQ(st.gyro[0][0], -63);
    CHECK_EQ(st.gyro[0][1], 148);
    CHECK_EQ(st.gyro[0][2], -53);
    CHECK_EQ(st.accel[0][0], -1096);
    CHECK_EQ(st.accel[0][1], 6632);
    CHECK_EQ(st.accel[0][2], -4504);

    frame_raw_t rr;
    memset(&rr, 0, sizeof(rr));
    frame_parse(FRAME_STICK_RIGHT, sizeof(FRAME_STICK_RIGHT), &rr);
    rr.buttons = 0x0081;   // A and the trigger touch flag
    rr.touch[10] = 200;    // thumb on A
    frame_apply(&rr, 1, false, &st);
    CHECK_EQ(st.axis[IN_AX_RX], 32767);
    CHECK_EQ(st.axis[IN_AX_RY], 4320);   // +y up on the controller, down here
    CHECK_EQ(st.buttons, INPUT_BIT(IN_L_GRIP_CLICK) | INPUT_BIT(IN_A));
    CHECK_EQ(st.touches, INPUT_BIT(IN_L_GRIP_CLICK) | INPUT_BIT(IN_A) | INPUT_BIT(IN_R_TRIGGER_CLICK));
    CHECK_EQ(st.connected, INPUT_SIDE_LEFT | INPUT_SIDE_RIGHT);
    CHECK_EQ(st.motion, INPUT_SIDE_LEFT);   // the right half's motion isn't valid yet
    CHECK_EQ(st.gyro[1][0], 0);

    // The left D-pad's one touch level covers all four directions.
    memset(&r, 0, sizeof(r));
    r.touch[1] = 255;
    CHECK_EQ(frame_touches(&r, 0), INPUT_BIT(IN_DPAD_UP) | INPUT_BIT(IN_DPAD_DOWN) | INPUT_BIT(IN_DPAD_LEFT) |
                                       INPUT_BIT(IN_DPAD_RIGHT));
    CHECK_EQ(frame_touches(&r, 1), 0);

    // Clamping: +-32 g and +-4000 deg/s stay inside int16.
    memset(&r, 0, sizeof(r));
    r.accel[1] = -524288;
    r.gyro[0] = 524287;
    int16_t g[3], a[3];
    frame_motion(&r, g, a);
    CHECK_EQ(a[2], 32767);
    CHECK_EQ(g[0], 32767);

    uint8_t u[16];
    CHECK(frame_uuid128(FRAME_SVC_UUID, u));
    const uint8_t svc[16] = {0xd4, 0x86, 0x48, 0x24, 0x54, 0xb3, 0x43, 0xa1,
                             0xbc, 0x20, 0x97, 0x8f, 0xc3, 0x76, 0xc2, 0x75};
    CHECK(memcmp(u, svc, 16) == 0);
    CHECK(frame_uuid128(FRAME_CHR_UUID, u));
    CHECK_EQ(u[0], 0xed);
    CHECK_EQ(u[15], 0xd3);
    CHECK(!frame_uuid128("75c276c3", u));
    CHECK(!frame_uuid128("75c276c3-8f97-20bc-a143-b354244886dz", u));
}

int main(void)
{
    test_parse_own_gamepad();
    test_pack_matches_descriptor();
    test_parse_report_ids();
    test_parse_third_party();
    test_put_get();
    test_xinput();
    test_crc_cobs();
    test_coradio_frames();
    test_ds_crc();
    test_ds_reports();
    test_ds_features();
    test_ds_output();
    test_ds_report_maps();
    test_frame_parse();
    test_frame_convert();
    if (s_failed) {
        fprintf(stderr, "%d of %d checks FAILED\n", s_failed, s_checks);
        return 1;
    }
    printf("test_io: all %d checks passed\n", s_checks);
    return 0;
}
