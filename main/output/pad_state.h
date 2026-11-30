// The virtual gamepad (plus keyboard) that the host sees.
//
// The remap engine fills a pad_state_t from an input_state_t, and each output
// backend (USB HID, USB Xbox 360, BLE HID, DualSense) packs it into its own
// report format.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PAD_A = 0,
    PAD_B,
    PAD_X,
    PAD_Y,
    PAD_LB,
    PAD_RB,
    PAD_BACK,
    PAD_START,
    PAD_HOME,
    PAD_LS,
    PAD_RS,
    PAD_DPAD_UP,
    PAD_DPAD_DOWN,
    PAD_DPAD_LEFT,
    PAD_DPAD_RIGHT,
    PAD_LT_BUTTON,     // digital trigger buttons, generic HID mode only
    PAD_RT_BUTTON,
    PAD_EXTRA_1,       // extra buttons: generic HID modes, and DualSense paddles,
                       // Fn buttons, touchpad click and mute (output/dualsense.h)
    PAD_EXTRA_2,
    PAD_EXTRA_3,
    PAD_EXTRA_4,
    PAD_EXTRA_5,
    PAD_EXTRA_6,
    PAD_EXTRA_7,
    PAD_EXTRA_8,
    PAD_BUTTON_COUNT
} pad_button_t;

// Sticks: -32767..32767, +X right, +Y down. Triggers: 0..32767.
typedef enum {
    PAD_AX_LX = 0,
    PAD_AX_LY,
    PAD_AX_RX,
    PAD_AX_RY,
    PAD_AX_LT,
    PAD_AX_RT,
    PAD_AXIS_COUNT
} pad_axis_t;

#define PAD_AXIS_MAX 32767
#define PAD_BIT(b) (1u << (b))
#define PAD_MAX_KEYS 6

// Motion (DualSense modes only), in the DualSense's own units and axes, which
// are also SDL's: x points right, y up, z toward the player; gyro is the
// rotation rate about each axis (right-hand rule: +x is tilting the far edge
// up, +y turning left, +z rolling left), 16 units per degree per second;
// accel is 8192 per g and reads +8192 on y when the pad lies flat.
#define PAD_GYRO_PER_DPS 16
#define PAD_ACCEL_PER_G 8192

typedef struct {
    uint32_t buttons;                  // bit n set = pad_button_t n pressed
    int16_t  axis[PAD_AXIS_COUNT];
    uint8_t  modifiers;                // HID keyboard modifier bits (Ctrl, Shift, Alt, GUI)
    uint8_t  keys[PAD_MAX_KEYS];       // HID keyboard usages held, 0 = empty slot
    int16_t  gyro[3];                  // x pitch, y yaw, z roll
    int16_t  accel[3];
} pad_state_t;

// HID hat switch value (0 = up, clockwise, 8 = centered) from the D-pad bits.
static inline uint8_t pad_hat(uint32_t buttons)
{
    const int up = (buttons >> PAD_DPAD_UP) & 1, down = (buttons >> PAD_DPAD_DOWN) & 1;
    const int left = (buttons >> PAD_DPAD_LEFT) & 1, right = (buttons >> PAD_DPAD_RIGHT) & 1;
    const int y = up ? -1 : (down ? 1 : 0);
    const int x = left ? -1 : (right ? 1 : 0);
    if (y < 0 && x == 0) return 0;
    if (y < 0 && x > 0) return 1;
    if (y == 0 && x > 0) return 2;
    if (y > 0 && x > 0) return 3;
    if (y > 0 && x == 0) return 4;
    if (y > 0 && x < 0) return 5;
    if (y == 0 && x < 0) return 6;
    if (y < 0 && x < 0) return 7;
    return 8;
}

#ifdef __cplusplus
}
#endif
