// Normalized controller input shared by every controller link.
//
// Every link driver (probe, stand-in BLE gamepad, Frame controllers, co-radio)
// translates its packets into one input_state_t and hands it to the pipeline
// with input_publish(). Nothing downstream knows which link produced it.
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Physical buttons, named after the Steam Frame Controllers. Stand-in pads map
// their own controls onto the closest names (see link_ble_gamepad.c).
typedef enum {
    IN_A = 0,
    IN_B,
    IN_X,
    IN_Y,
    IN_DPAD_UP,
    IN_DPAD_DOWN,
    IN_DPAD_LEFT,
    IN_DPAD_RIGHT,
    IN_L_BUMPER,
    IN_R_BUMPER,
    IN_L_TRIGGER_CLICK,
    IN_R_TRIGGER_CLICK,
    IN_L_GRIP_CLICK,     // second stage of the left grip
    IN_R_GRIP_CLICK,
    IN_L_STICK_CLICK,
    IN_R_STICK_CLICK,
    IN_VIEW,
    IN_MENU,
    IN_L_STEAM,
    IN_R_STEAM,
    IN_EXTRA_1,          // stand-in pads only: share button, paddles...
    IN_EXTRA_2,
    IN_EXTRA_3,
    IN_EXTRA_4,
    IN_BUTTON_COUNT
} input_button_t;

// Analog inputs. Sticks: -32767..32767 with +X right and +Y down (HID
// convention). Triggers and grips: 0..32767.
typedef enum {
    IN_AX_LX = 0,
    IN_AX_LY,
    IN_AX_RX,
    IN_AX_RY,
    IN_AX_LT,
    IN_AX_RT,
    IN_AX_L_GRIP,
    IN_AX_R_GRIP,
    IN_AXIS_COUNT
} input_axis_t;

#define INPUT_AXIS_MAX 32767
#define INPUT_BIT(b) (1u << (b))

#define INPUT_SIDE_LEFT  0x01
#define INPUT_SIDE_RIGHT 0x02

// Motion from each half, in the same units and axes as pad_state_t's (see
// output/pad_state.h): x right, y up, z toward the player while the controller
// is held normally; gyro 16 units per deg/s, accel 8192 per g.
#define INPUT_GYRO_PER_DPS 16
#define INPUT_ACCEL_PER_G 8192

typedef struct {
    uint32_t buttons;              // bit n set = input_button_t n pressed
    uint32_t touches;              // bit n set = capacitive touch on input n (if reported)
    int16_t  axis[IN_AXIS_COUNT];
    int16_t  gyro[2][3];           // [0] left half, [1] right half: x pitch, y yaw, z roll
    int16_t  accel[2][3];
    uint8_t  motion;               // INPUT_SIDE_* bits for halves whose gyro and accel are valid
    uint8_t  connected;            // INPUT_SIDE_* bits for halves that are linked
    uint32_t seq;                  // set by the pipeline
    int64_t  t_rx_us;              // esp_timer time when the packet arrived
} input_state_t;

// Names used in profiles, the serial console and the web page.
const char *input_button_name(int b);   // "a", "dpad_up", "l_steam", ...
const char *input_axis_name(int a);     // "l_stick_x", "l_trigger", ...
int input_button_from_name(const char *name);  // -1 if unknown
int input_axis_from_name(const char *name);    // -1 if unknown

// Hand a new state to the pipeline. Safe to call from any task; only the
// newest state is kept, so a slow consumer never builds up a backlog.
void input_publish(const input_state_t *st);

#ifdef __cplusplus
}
#endif
