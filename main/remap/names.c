// Names for inputs and targets, shared by profiles, the console and the web page.
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "remap/remap.h"

static const char *const s_button_names[IN_BUTTON_COUNT] = {
    [IN_A] = "a",
    [IN_B] = "b",
    [IN_X] = "x",
    [IN_Y] = "y",
    [IN_DPAD_UP] = "dpad_up",
    [IN_DPAD_DOWN] = "dpad_down",
    [IN_DPAD_LEFT] = "dpad_left",
    [IN_DPAD_RIGHT] = "dpad_right",
    [IN_L_BUMPER] = "l_bumper",
    [IN_R_BUMPER] = "r_bumper",
    [IN_L_TRIGGER_CLICK] = "l_trigger_click",
    [IN_R_TRIGGER_CLICK] = "r_trigger_click",
    [IN_L_GRIP_CLICK] = "l_grip_click",
    [IN_R_GRIP_CLICK] = "r_grip_click",
    [IN_L_STICK_CLICK] = "l_stick_click",
    [IN_R_STICK_CLICK] = "r_stick_click",
    [IN_VIEW] = "view",
    [IN_MENU] = "menu",
    [IN_L_STEAM] = "l_steam",
    [IN_R_STEAM] = "r_steam",
    [IN_EXTRA_1] = "extra_1",
    [IN_EXTRA_2] = "extra_2",
    [IN_EXTRA_3] = "extra_3",
    [IN_EXTRA_4] = "extra_4",
};

static const char *const s_axis_names[IN_AXIS_COUNT] = {
    [IN_AX_LX] = "l_stick_x",
    [IN_AX_LY] = "l_stick_y",
    [IN_AX_RX] = "r_stick_x",
    [IN_AX_RY] = "r_stick_y",
    [IN_AX_LT] = "l_trigger",
    [IN_AX_RT] = "r_trigger",
    [IN_AX_L_GRIP] = "l_grip",
    [IN_AX_R_GRIP] = "r_grip",
};

static const char *const s_pad_button_names[PAD_BUTTON_COUNT] = {
    [PAD_A] = "a",
    [PAD_B] = "b",
    [PAD_X] = "x",
    [PAD_Y] = "y",
    [PAD_LB] = "lb",
    [PAD_RB] = "rb",
    [PAD_BACK] = "back",
    [PAD_START] = "start",
    [PAD_HOME] = "home",
    [PAD_LS] = "ls",
    [PAD_RS] = "rs",
    [PAD_DPAD_UP] = "dpad_up",
    [PAD_DPAD_DOWN] = "dpad_down",
    [PAD_DPAD_LEFT] = "dpad_left",
    [PAD_DPAD_RIGHT] = "dpad_right",
    [PAD_LT_BUTTON] = "lt_button",
    [PAD_RT_BUTTON] = "rt_button",
    [PAD_EXTRA_1] = "extra_1",
    [PAD_EXTRA_2] = "extra_2",
    [PAD_EXTRA_3] = "extra_3",
    [PAD_EXTRA_4] = "extra_4",
    [PAD_EXTRA_5] = "extra_5",
    [PAD_EXTRA_6] = "extra_6",
    [PAD_EXTRA_7] = "extra_7",
    [PAD_EXTRA_8] = "extra_8",
};

// Button-to-axis targets: "pad.lt" is a full trigger pull, "pad.lstick_up"
// pushes the left stick fully up.
typedef struct {
    const char *name;
    uint8_t arg;
} axis_target_t;

static const axis_target_t s_axis_targets[] = {
    {"lt", PAD_AX_LT},
    {"rt", PAD_AX_RT},
    {"lstick_up", PAD_AX_LY | REMAP_AXIS_NEG},
    {"lstick_down", PAD_AX_LY},
    {"lstick_left", PAD_AX_LX | REMAP_AXIS_NEG},
    {"lstick_right", PAD_AX_LX},
    {"rstick_up", PAD_AX_RY | REMAP_AXIS_NEG},
    {"rstick_down", PAD_AX_RY},
    {"rstick_left", PAD_AX_RX | REMAP_AXIS_NEG},
    {"rstick_right", PAD_AX_RX},
};
#define AXIS_TARGET_COUNT (sizeof(s_axis_targets) / sizeof(s_axis_targets[0]))

typedef struct {
    const char *name;
    uint8_t usage;
} key_name_t;

// USB HID keyboard usages (HID Usage Tables, page 0x07).
static const key_name_t s_keys[] = {
    {"a", 0x04}, {"b", 0x05}, {"c", 0x06}, {"d", 0x07}, {"e", 0x08}, {"f", 0x09},
    {"g", 0x0A}, {"h", 0x0B}, {"i", 0x0C}, {"j", 0x0D}, {"k", 0x0E}, {"l", 0x0F},
    {"m", 0x10}, {"n", 0x11}, {"o", 0x12}, {"p", 0x13}, {"q", 0x14}, {"r", 0x15},
    {"s", 0x16}, {"t", 0x17}, {"u", 0x18}, {"v", 0x19}, {"w", 0x1A}, {"x", 0x1B},
    {"y", 0x1C}, {"z", 0x1D},
    {"1", 0x1E}, {"2", 0x1F}, {"3", 0x20}, {"4", 0x21}, {"5", 0x22},
    {"6", 0x23}, {"7", 0x24}, {"8", 0x25}, {"9", 0x26}, {"0", 0x27},
    {"enter", 0x28}, {"esc", 0x29}, {"backspace", 0x2A}, {"tab", 0x2B}, {"space", 0x2C},
    {"minus", 0x2D}, {"equal", 0x2E}, {"lbracket", 0x2F}, {"rbracket", 0x30},
    {"backslash", 0x31}, {"semicolon", 0x33}, {"quote", 0x34}, {"grave", 0x35},
    {"comma", 0x36}, {"period", 0x37}, {"slash", 0x38}, {"capslock", 0x39},
    {"f1", 0x3A}, {"f2", 0x3B}, {"f3", 0x3C}, {"f4", 0x3D}, {"f5", 0x3E}, {"f6", 0x3F},
    {"f7", 0x40}, {"f8", 0x41}, {"f9", 0x42}, {"f10", 0x43}, {"f11", 0x44}, {"f12", 0x45},
    {"printscreen", 0x46}, {"scrolllock", 0x47}, {"pause", 0x48}, {"insert", 0x49},
    {"home", 0x4A}, {"pageup", 0x4B}, {"delete", 0x4C}, {"end", 0x4D}, {"pagedown", 0x4E},
    {"right", 0x4F}, {"left", 0x50}, {"down", 0x51}, {"up", 0x52},
    {"lctrl", 0xE0}, {"lshift", 0xE1}, {"lalt", 0xE2}, {"lgui", 0xE3},
    {"rctrl", 0xE4}, {"rshift", 0xE5}, {"ralt", 0xE6}, {"rgui", 0xE7},
};
#define KEY_COUNT (sizeof(s_keys) / sizeof(s_keys[0]))

static const char *const s_action_names[ACT_COUNT] = {
    [ACT_NONE] = "none",
    [ACT_SHIFT] = "shift",
    [ACT_PROFILE_NEXT] = "profile_next",
    [ACT_PROFILE_PREV] = "profile_prev",
    [ACT_HOTSPOT] = "hotspot",
    [ACT_GYRO_OFF] = "gyro_off",
};

const char *input_button_name(int b)
{
    return (b >= 0 && b < IN_BUTTON_COUNT) ? s_button_names[b] : "?";
}

const char *input_axis_name(int a)
{
    return (a >= 0 && a < IN_AXIS_COUNT) ? s_axis_names[a] : "?";
}

int input_button_from_name(const char *name)
{
    for (int i = 0; i < IN_BUTTON_COUNT; i++) {
        if (strcasecmp(name, s_button_names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

int input_axis_from_name(const char *name)
{
    for (int i = 0; i < IN_AXIS_COUNT; i++) {
        if (strcasecmp(name, s_axis_names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

const char *pad_button_name(int b)
{
    return (b >= 0 && b < PAD_BUTTON_COUNT) ? s_pad_button_names[b] : "?";
}

const char *pad_axis_name(int a)
{
    static const char *const names[PAD_AXIS_COUNT] = {"lx", "ly", "rx", "ry", "lt", "rt"};
    return (a >= 0 && a < PAD_AXIS_COUNT) ? names[a] : "?";
}

const char *remap_action_name(int act)
{
    return (act >= 0 && act < ACT_COUNT) ? s_action_names[act] : "?";
}

int remap_target_parse(const char *s, remap_target_t *out)
{
    out->kind = TGT_NONE;
    out->arg = 0;
    if (strcasecmp(s, "none") == 0) {
        return 0;
    }
    if (strncasecmp(s, "pad.", 4) == 0) {
        const char *n = s + 4;
        for (int i = 0; i < PAD_BUTTON_COUNT; i++) {
            if (strcasecmp(n, s_pad_button_names[i]) == 0) {
                out->kind = TGT_PAD_BUTTON;
                out->arg = (uint8_t)i;
                return 0;
            }
        }
        for (size_t i = 0; i < AXIS_TARGET_COUNT; i++) {
            if (strcasecmp(n, s_axis_targets[i].name) == 0) {
                out->kind = TGT_PAD_AXIS;
                out->arg = s_axis_targets[i].arg;
                return 0;
            }
        }
        return -1;
    }
    if (strncasecmp(s, "key.", 4) == 0) {
        for (size_t i = 0; i < KEY_COUNT; i++) {
            if (strcasecmp(s + 4, s_keys[i].name) == 0) {
                out->kind = TGT_KEY;
                out->arg = s_keys[i].usage;
                return 0;
            }
        }
        return -1;
    }
    if (strncasecmp(s, "action.", 7) == 0) {
        for (int i = 1; i < ACT_COUNT; i++) {
            if (strcasecmp(s + 7, s_action_names[i]) == 0) {
                out->kind = TGT_ACTION;
                out->arg = (uint8_t)i;
                return 0;
            }
        }
        return -1;
    }
    return -1;
}

const char *remap_target_name(remap_target_t t, char *buf, size_t len)
{
    switch (t.kind) {
    case TGT_PAD_BUTTON:
        if (t.arg < PAD_BUTTON_COUNT) {
            snprintf(buf, len, "pad.%s", s_pad_button_names[t.arg]);
            return buf;
        }
        break;
    case TGT_PAD_AXIS:
        for (size_t i = 0; i < AXIS_TARGET_COUNT; i++) {
            if (s_axis_targets[i].arg == t.arg) {
                snprintf(buf, len, "pad.%s", s_axis_targets[i].name);
                return buf;
            }
        }
        break;
    case TGT_KEY:
        for (size_t i = 0; i < KEY_COUNT; i++) {
            if (s_keys[i].usage == t.arg) {
                snprintf(buf, len, "key.%s", s_keys[i].name);
                return buf;
            }
        }
        break;
    case TGT_ACTION:
        if (t.arg > 0 && t.arg < ACT_COUNT) {
            snprintf(buf, len, "action.%s", s_action_names[t.arg]);
            return buf;
        }
        break;
    default:
        break;
    }
    snprintf(buf, len, "none");
    return buf;
}

const char *remap_target_name_at(int index, char *buf, size_t len)
{
    if (index < 0) {
        return NULL;
    }
    if (index == 0) {
        snprintf(buf, len, "none");
        return buf;
    }
    index -= 1;
    if (index < PAD_BUTTON_COUNT) {
        snprintf(buf, len, "pad.%s", s_pad_button_names[index]);
        return buf;
    }
    index -= PAD_BUTTON_COUNT;
    if (index < (int)AXIS_TARGET_COUNT) {
        snprintf(buf, len, "pad.%s", s_axis_targets[index].name);
        return buf;
    }
    index -= (int)AXIS_TARGET_COUNT;
    if (index < (int)KEY_COUNT) {
        snprintf(buf, len, "key.%s", s_keys[index].name);
        return buf;
    }
    index -= (int)KEY_COUNT;
    if (index < ACT_COUNT - 1) {
        snprintf(buf, len, "action.%s", s_action_names[index + 1]);
        return buf;
    }
    return NULL;
}
