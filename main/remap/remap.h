// Remap engine: turns a normalized input_state_t into the virtual pad_state_t.
//
// Pure C with no ESP-IDF dependencies, so it is unit-tested on a computer
// (tools/host_test). A profile has a base layer and a shift layer; the shift
// layer is active while a button bound to action.shift is held, and only the
// inputs it overrides differ from the base layer.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "input/input_state.h"
#include "output/pad_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define REMAP_MAX_TARGETS 3
#define REMAP_LAYERS 2
#define REMAP_NAME_LEN 24
#define REMAP_TAP_US 60000       // how long a shift-button tap holds its tap target

typedef enum {
    TGT_NONE = 0,
    TGT_PAD_BUTTON,   // arg = pad_button_t
    TGT_PAD_AXIS,     // arg = pad_axis_t, | REMAP_AXIS_NEG for the negative direction
    TGT_KEY,          // arg = HID keyboard usage; 0xE0..0xE7 are modifiers
    TGT_ACTION,       // arg = remap_action_t
} remap_target_kind_t;

#define REMAP_AXIS_NEG 0x80

typedef struct {
    uint8_t kind;
    uint8_t arg;
} remap_target_t;

typedef enum {
    ACT_NONE = 0,
    ACT_SHIFT,          // hold: shift layer; tap: sends the binding's second target
    ACT_PROFILE_NEXT,
    ACT_PROFILE_PREV,
    ACT_HOTSPOT,        // toggle the Wi-Fi config hotspot
    ACT_GYRO_OFF,       // hold: the gyro reads zero (DualSense modes)
    ACT_COUNT
} remap_action_t;

typedef struct {
    remap_target_t t[REMAP_MAX_TARGETS];
} remap_button_t;

typedef enum {
    STICK_TO_NONE = 0,
    STICK_TO_LEFT,
    STICK_TO_RIGHT,
    STICK_TO_DPAD,
} remap_stick_to_t;

typedef struct {
    uint8_t to;              // remap_stick_to_t
    uint8_t deadzone;        // percent of full scale, radial
    uint8_t outer;           // percent at which the output reaches full scale
    uint8_t anti_deadzone;   // percent added to any non-zero output
    uint8_t curve_x10;       // response exponent x10 (10 = linear, 20 = squared)
    uint8_t invert_x;
    uint8_t invert_y;
    uint8_t dpad_threshold;  // percent, used when to == STICK_TO_DPAD
} remap_stick_t;

typedef enum {
    TRIG_SRC_LT = 0,
    TRIG_SRC_RT,
    TRIG_SRC_L_GRIP,
    TRIG_SRC_R_GRIP,
    TRIG_SRC_COUNT
} remap_trig_src_t;

typedef enum {
    TRIG_TO_NONE = 0,
    TRIG_TO_LT,
    TRIG_TO_RT,
} remap_trig_to_t;

typedef struct {
    uint8_t to;              // remap_trig_to_t: analog output
    uint8_t deadzone;        // percent
    uint8_t curve_x10;
    uint8_t threshold;       // percent at which `press` fires; 0 = never
    remap_target_t press[2];
} remap_trigger_t;

typedef struct {
    remap_button_t  button[IN_BUTTON_COUNT];
    remap_stick_t   stick[2];                // 0 = left stick, 1 = right stick
    remap_trigger_t trigger[TRIG_SRC_COUNT];
    // Shift layer only: which inputs override the base layer.
    uint32_t override_buttons;
    uint8_t  override_stick;                 // bit 0 left, bit 1 right
    uint8_t  override_trigger;               // bit n = remap_trig_src_t n
} remap_layer_t;

typedef enum {
    GYRO_SRC_OFF = 0,
    GYRO_SRC_LEFT,           // the left controller's motion sensors
    GYRO_SRC_RIGHT,
} remap_gyro_src_t;

// Gyro passthrough (DualSense modes): one controller's motion goes to the
// host as the DualSense's. Applies to the whole profile, not per layer.
typedef struct {
    uint8_t  source;         // remap_gyro_src_t
    uint8_t  invert;         // bit 0 pitch, bit 1 yaw, bit 2 roll
    uint16_t scale_pct;      // 100 = as measured; 10 to 400
} remap_gyro_t;

typedef struct {
    char name[REMAP_NAME_LEN];
    remap_layer_t layer[REMAP_LAYERS];
    remap_gyro_t gyro;
} remap_profile_t;

// Per-session state carried between updates.
typedef struct {
    uint32_t prev_buttons;
    uint32_t prev_actions;
    uint8_t  trig_latched;
    bool     shift_held;
    bool     shift_used;
    int8_t   shift_button;
    remap_target_t tap_target;
    int64_t  tap_until_us;
} remap_ctx_t;

typedef struct {
    uint32_t actions;        // bit n set = action n fired (rising edge) this update
} remap_events_t;

void remap_profile_clear(remap_profile_t *p);
void remap_profile_default(remap_profile_t *p);
void remap_ctx_reset(remap_ctx_t *ctx);

// One update. Pure function of (profile, ctx, input, time); about 10 us on the S3.
void remap_apply(const remap_profile_t *p, remap_ctx_t *ctx, const input_state_t *in,
                 int64_t now_us, pad_state_t *out, remap_events_t *ev);

// True if the engine needs another update at now_us even without new input
// (a shift-button tap is waiting to be released).
bool remap_needs_tick(const remap_ctx_t *ctx, int64_t now_us);

// ---- Text format (profiles on flash, serial console, web page) ----
// One command per line; see docs/profile-format.md.
//   name <text>
//   [shift] bind <input> <target> [<target> ...]       (or: none / inherit)
//   [shift] stick <left|right> [to=..] [deadzone=..] ...  (or: inherit)
//   [shift] trigger <l_trigger|r_trigger|l_grip|r_grip> [to=..] [threshold=..] [press=a,b] ...
//   gyro [source=left|right|off] [scale=1.0] [invert_pitch=0] [invert_yaw=0] [invert_roll=0]
// Returns 0 on success, -1 with a message in err.
int remap_parse_line(remap_profile_t *p, const char *line, char *err, size_t err_len);
// Replaces p with the profile in text (starts from an empty profile).
int remap_from_text(remap_profile_t *p, const char *text, char *err, size_t err_len);
// Writes p as text. Returns the length, or -1 if buf is too small.
int remap_to_text(const remap_profile_t *p, char *buf, size_t len);

// ---- Names ----
int  remap_target_parse(const char *s, remap_target_t *out);    // 0 ok, -1 unknown
const char *remap_target_name(remap_target_t t, char *buf, size_t len);
const char *remap_action_name(int act);
const char *pad_button_name(int b);     // output buttons: "a", "lb", "start", ...
const char *pad_axis_name(int a);       // output axes: "lx", "ly", "rx", "ry", "lt", "rt"

// Iterate every valid target name (for the web page). Returns NULL past the end.
const char *remap_target_name_at(int index, char *buf, size_t len);

#ifdef __cplusplus
}
#endif
