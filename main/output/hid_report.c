#include "output/hid_report.h"

#include <string.h>

// pad_button_t -> HID button number - 1 (bit index), -1 = not a HID button.
static const int8_t PAD_TO_HID_BIT[PAD_BUTTON_COUNT] = {
    [PAD_A] = 0,
    [PAD_B] = 1,
    [PAD_X] = 3,
    [PAD_Y] = 4,
    [PAD_LB] = 6,
    [PAD_RB] = 7,
    [PAD_LT_BUTTON] = 8,
    [PAD_RT_BUTTON] = 9,
    [PAD_BACK] = 10,
    [PAD_START] = 11,
    [PAD_HOME] = 12,
    [PAD_LS] = 13,
    [PAD_RS] = 14,
    [PAD_DPAD_UP] = -1,
    [PAD_DPAD_DOWN] = -1,
    [PAD_DPAD_LEFT] = -1,
    [PAD_DPAD_RIGHT] = -1,
    [PAD_EXTRA_1] = 16,
    [PAD_EXTRA_2] = 17,
    [PAD_EXTRA_3] = 18,
    [PAD_EXTRA_4] = 19,
    [PAD_EXTRA_5] = 20,
    [PAD_EXTRA_6] = 21,
    [PAD_EXTRA_7] = 22,
    [PAD_EXTRA_8] = 23,
};

void hid_pack_gamepad(const pad_state_t *pad, dongle_gamepad_report_t *r)
{
    uint32_t bits = 0;
    for (int b = 0; b < PAD_BUTTON_COUNT; b++) {
        if ((pad->buttons & PAD_BIT(b)) && PAD_TO_HID_BIT[b] >= 0) {
            bits |= 1u << PAD_TO_HID_BIT[b];
        }
    }
    r->buttons[0] = (uint8_t)bits;
    r->buttons[1] = (uint8_t)(bits >> 8);
    r->buttons[2] = (uint8_t)(bits >> 16);
    r->hat = pad_hat(pad->buttons);
    r->x = pad->axis[PAD_AX_LX];
    r->y = pad->axis[PAD_AX_LY];
    r->z = pad->axis[PAD_AX_RX];
    r->rz = pad->axis[PAD_AX_RY];
    r->brake = (uint16_t)(pad->axis[PAD_AX_LT] < 0 ? 0 : pad->axis[PAD_AX_LT]);
    r->accel = (uint16_t)(pad->axis[PAD_AX_RT] < 0 ? 0 : pad->axis[PAD_AX_RT]);
}

void hid_pack_keyboard(const pad_state_t *pad, uint8_t r[HID_KEYBOARD_REPORT_LEN])
{
    r[0] = pad->modifiers;
    r[1] = 0;
    memcpy(&r[2], pad->keys, PAD_MAX_KEYS);
}

static uint8_t trigger8(int16_t v)
{
    if (v <= 0) return 0;
    return (uint8_t)(((int32_t)v * 255 + PAD_AXIS_MAX / 2) / PAD_AXIS_MAX);
}

static void put16(uint8_t *p, int16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)((uint16_t)v >> 8);
}

void xinput_pack(const pad_state_t *pad, uint8_t r[XINPUT_REPORT_LEN])
{
    const uint32_t b = pad->buttons;
    memset(r, 0, XINPUT_REPORT_LEN);
    r[0] = 0x00;   // message type: input report
    r[1] = 0x14;   // length
    r[2] = (uint8_t)(((b >> PAD_DPAD_UP) & 1) << 0 | ((b >> PAD_DPAD_DOWN) & 1) << 1 |
                     ((b >> PAD_DPAD_LEFT) & 1) << 2 | ((b >> PAD_DPAD_RIGHT) & 1) << 3 |
                     ((b >> PAD_START) & 1) << 4 | ((b >> PAD_BACK) & 1) << 5 |
                     ((b >> PAD_LS) & 1) << 6 | ((b >> PAD_RS) & 1) << 7);
    r[3] = (uint8_t)(((b >> PAD_LB) & 1) << 0 | ((b >> PAD_RB) & 1) << 1 | ((b >> PAD_HOME) & 1) << 2 |
                     ((b >> PAD_A) & 1) << 4 | ((b >> PAD_B) & 1) << 5 |
                     ((b >> PAD_X) & 1) << 6 | ((b >> PAD_Y) & 1) << 7);
    // XInput triggers are analog only; pad.lt_button / pad.rt_button (the
    // digital trigger buttons of the HID modes) are ignored here. Bind pad.lt
    // or pad.rt to make a button pull a trigger fully.
    r[4] = trigger8(pad->axis[PAD_AX_LT]);
    r[5] = trigger8(pad->axis[PAD_AX_RT]);
    // XInput Y axes point up.
    put16(&r[6], pad->axis[PAD_AX_LX]);
    put16(&r[8], (int16_t)-pad->axis[PAD_AX_LY]);
    put16(&r[10], pad->axis[PAD_AX_RX]);
    put16(&r[12], (int16_t)-pad->axis[PAD_AX_RY]);
}
