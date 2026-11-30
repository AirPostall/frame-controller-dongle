#include "input/frame_proto.h"

#include <string.h>

#define NONE (-1)

// Button bit -> input button, [0] left controller, [1] right. Bit 7 is the
// trigger's touch flag (see frame_touches); bits 10..15 aren't used.
static const int8_t BUTTONS[2][16] = {
    {IN_DPAD_DOWN, IN_DPAD_RIGHT, IN_DPAD_LEFT, IN_DPAD_UP, IN_L_GRIP_CLICK, IN_L_BUMPER, IN_L_STICK_CLICK, NONE,
     IN_L_STEAM, IN_VIEW, NONE, NONE, NONE, NONE, NONE, NONE},
    {IN_A, IN_B, IN_X, IN_Y, IN_R_GRIP_CLICK, IN_R_BUMPER, IN_R_STICK_CLICK, NONE, IN_R_STEAM, IN_MENU, NONE, NONE, NONE,
     NONE, NONE, NONE},
};

#define TRIGGER_TOUCH_BIT 7

// Touch level byte -> the input it belongs to. Bytes 0 and 8 (fingers on the
// grip) have no input of their own; the left D-pad's byte covers all four
// directions.
static const int8_t TOUCHES[2][FRAME_TOUCH_LEN] = {
    {NONE, IN_DPAD_UP, IN_L_STICK_CLICK, IN_L_BUMPER, IN_VIEW, IN_L_STEAM, IN_L_GRIP_CLICK, IN_L_TRIGGER_CLICK, NONE,
     NONE, NONE, NONE, NONE, NONE},
    {NONE, NONE, IN_R_STICK_CLICK, IN_R_BUMPER, IN_MENU, IN_R_STEAM, IN_R_GRIP_CLICK, IN_R_TRIGGER_CLICK, NONE, NONE,
     IN_A, IN_B, IN_X, IN_Y},
};

static int32_t s24(const uint8_t *p)
{
    const uint32_t v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    return (v & 0x800000u) ? (int32_t)(v | 0xFF000000u) : (int32_t)v;
}

static int16_t s16(const uint8_t *p)
{
    return (int16_t)(uint16_t)(p[0] | p[1] << 8);
}

static uint32_t u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint32_t frame_parse(const uint8_t *d, size_t n, frame_raw_t *r)
{
    uint32_t have = 0;
    size_t i = 0;
    while (i + 2 <= n) {
        const uint8_t type = d[i];
        const uint8_t len = d[i + 1];
        const uint8_t *p = d + i + 2;
        if (i + 2 + len > n) {
            have |= FRAME_HAVE_TRUNCATED;
            break;
        }
        i += 2u + len;
        // A record longer than expected is read up to the known part, so a
        // firmware that appends fields keeps working.
        bool known = true;
        switch (type) {
        case FRAME_REC_INPUT:
            if (len < 8) {
                known = false;
                break;
            }
            r->buttons = (uint16_t)(p[0] | p[1] << 8);
            r->stick_x = s16(p + 2);
            r->stick_y = s16(p + 4);
            r->grab = p[6];
            r->trigger = p[7];
            have |= FRAME_HAVE_INPUT;
            break;
        case FRAME_REC_MOTION:
            if (len < 22) {
                known = false;
                break;
            }
            for (int k = 0; k < 3; k++) {
                r->accel[k] = s24(p + 3 * k);
                r->gyro[k] = s24(p + 9 + 3 * k);
            }
            r->motion_time = u32(p + 18);
            have |= FRAME_HAVE_MOTION;
            break;
        case FRAME_REC_TOUCH:
            if (len < FRAME_TOUCH_LEN) {
                known = false;
                break;
            }
            memcpy(r->touch, p, FRAME_TOUCH_LEN);
            have |= FRAME_HAVE_TOUCH;
            break;
        case FRAME_REC_SYNC:
            have |= FRAME_HAVE_SYNC;
            break;
        case FRAME_REC_BATTERY:
            if (len < 3) {
                known = false;
                break;
            }
            r->battery_mv = (uint16_t)(p[1] | p[2] << 8);
            have |= FRAME_HAVE_BATTERY;
            break;
        case FRAME_REC_SIGNAL:
            if (len < 1) {
                known = false;
                break;
            }
            r->signal = (int8_t)p[0];
            have |= FRAME_HAVE_SIGNAL;
            break;
        default:
            known = false;
            break;
        }
        if (!known) {
            r->other_type = type;
            r->other_len = len;
            have |= FRAME_HAVE_OTHER;
        }
    }
    return have;
}

uint32_t frame_buttons(uint16_t raw, int side)
{
    const int8_t *map = BUTTONS[side ? 1 : 0];
    uint32_t out = 0;
    for (int b = 0; raw && b < 16; b++, raw >>= 1) {
        if ((raw & 1u) && map[b] >= 0) out |= INPUT_BIT(map[b]);
    }
    return out;
}

uint32_t frame_touches(const frame_raw_t *r, int side)
{
    const int8_t *map = TOUCHES[side ? 1 : 0];
    uint32_t out = 0;
    for (int i = 0; i < FRAME_TOUCH_LEN; i++) {
        if (map[i] >= 0 && r->touch[i] >= FRAME_TOUCH_ON) out |= INPUT_BIT(map[i]);
    }
    if (!side && r->touch[1] >= FRAME_TOUCH_ON) {
        out |= INPUT_BIT(IN_DPAD_DOWN) | INPUT_BIT(IN_DPAD_LEFT) | INPUT_BIT(IN_DPAD_RIGHT);
    }
    if (r->buttons & (1u << TRIGGER_TOUCH_BIT)) out |= INPUT_BIT(side ? IN_R_TRIGGER_CLICK : IN_L_TRIGGER_CLICK);
    return out;
}

int16_t frame_stick(int16_t v, bool invert)
{
    int32_t x = invert ? -(int32_t)v : v;
    if (x > INPUT_AXIS_MAX) x = INPUT_AXIS_MAX;
    if (x < -INPUT_AXIS_MAX) x = -INPUT_AXIS_MAX;
    return (int16_t)x;
}

int16_t frame_analog(uint8_t v)
{
    return (int16_t)((v << 7) | (v >> 1));   // 255 -> 32767
}

static int16_t clamp16(int64_t v)
{
    if (v > 32767) return 32767;
    if (v < -32767) return -32767;
    return (int16_t)v;
}

// Rounds num / den to the nearest integer (den > 0).
static int64_t div_round(int64_t num, int64_t den)
{
    return (num >= 0 ? num + den / 2 : num - den / 2) / den;
}

void frame_motion(const frame_raw_t *r, int16_t gyro[3], int16_t accel[3])
{
    // Controller axes (x across, y along, z out of the face) to x right, y up,
    // z toward the player. The captures show z up and y tilted up when held
    // normally; this takes +x as right and +y as forward, so (x, z, -y). If a
    // game turns the wrong way on pitch or roll, the profile's gyro line
    // inverts them.
    const int64_t g[3] = {r->gyro[0], r->gyro[2], -(int64_t)r->gyro[1]};
    const int64_t a[3] = {r->accel[0], r->accel[2], -(int64_t)r->accel[1]};
    for (int k = 0; k < 3; k++) {
        gyro[k] = clamp16(div_round(g[k] * INPUT_GYRO_PER_DPS * 1000, FRAME_GYRO_MILLI_PER_DPS));
        accel[k] = clamp16(div_round(a[k] * INPUT_ACCEL_PER_G, FRAME_ACCEL_PER_G));
    }
}

void frame_apply(const frame_raw_t *r, int side, bool motion_valid, input_state_t *st)
{
    const bool left = side == 0;
    // Stick +y is up on the controller and down in input_state_t.
    st->axis[left ? IN_AX_LX : IN_AX_RX] = frame_stick(r->stick_x, false);
    st->axis[left ? IN_AX_LY : IN_AX_RY] = frame_stick(r->stick_y, true);
    st->axis[left ? IN_AX_LT : IN_AX_RT] = frame_analog(r->trigger);
    st->axis[left ? IN_AX_L_GRIP : IN_AX_R_GRIP] = frame_analog(r->grab);
    st->buttons |= frame_buttons(r->buttons, side);
    st->touches |= frame_touches(r, side);
    const uint8_t bit = left ? INPUT_SIDE_LEFT : INPUT_SIDE_RIGHT;
    st->connected |= bit;
    if (motion_valid) {
        frame_motion(r, st->gyro[left ? 0 : 1], st->accel[left ? 0 : 1]);
        st->motion |= bit;
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool frame_uuid128(const char *text, uint8_t out[16])
{
    uint8_t be[16];
    int n = 0;
    for (const char *p = text; *p; p++) {
        if (*p == '-') continue;
        const int hi = hexval(p[0]);
        const int lo = p[1] ? hexval(p[1]) : -1;
        if (hi < 0 || lo < 0 || n >= 16) return false;
        be[n++] = (uint8_t)(hi << 4 | lo);
        p++;
    }
    if (n != 16) return false;
    for (int i = 0; i < 16; i++) out[i] = be[15 - i];
    return true;
}
