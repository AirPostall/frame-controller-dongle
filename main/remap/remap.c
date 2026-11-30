// Remap engine and the profile text format. No ESP-IDF dependencies.
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "remap/remap.h"

// ---------------------------------------------------------------------------
// Profiles
// ---------------------------------------------------------------------------

static const remap_stick_t STICK_DEFAULT = {
    .to = STICK_TO_NONE, .deadzone = 6, .outer = 98, .anti_deadzone = 0,
    .curve_x10 = 10, .invert_x = 0, .invert_y = 0, .dpad_threshold = 50,
};

static const remap_trigger_t TRIGGER_DEFAULT = {
    .to = TRIG_TO_NONE, .deadzone = 2, .curve_x10 = 10, .threshold = 0,
    .press = {{TGT_NONE, 0}, {TGT_NONE, 0}},
};

static const remap_gyro_t GYRO_DEFAULT = {.source = GYRO_SRC_RIGHT, .invert = 0, .scale_pct = 100};

void remap_profile_clear(remap_profile_t *p)
{
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "Unnamed");
    p->gyro = GYRO_DEFAULT;
    for (int l = 0; l < REMAP_LAYERS; l++) {
        p->layer[l].stick[0] = STICK_DEFAULT;
        p->layer[l].stick[1] = STICK_DEFAULT;
        for (int t = 0; t < TRIG_SRC_COUNT; t++) {
            p->layer[l].trigger[t] = TRIGGER_DEFAULT;
        }
    }
}

static void bind1(remap_layer_t *l, int in, uint8_t kind, uint8_t arg)
{
    l->button[in].t[0] = (remap_target_t){kind, arg};
}

void remap_profile_default(remap_profile_t *p)
{
    remap_profile_clear(p);
    snprintf(p->name, sizeof(p->name), "Default");
    remap_layer_t *b = &p->layer[0];
    bind1(b, IN_A, TGT_PAD_BUTTON, PAD_A);
    bind1(b, IN_B, TGT_PAD_BUTTON, PAD_B);
    bind1(b, IN_X, TGT_PAD_BUTTON, PAD_X);
    bind1(b, IN_Y, TGT_PAD_BUTTON, PAD_Y);
    bind1(b, IN_DPAD_UP, TGT_PAD_BUTTON, PAD_DPAD_UP);
    bind1(b, IN_DPAD_DOWN, TGT_PAD_BUTTON, PAD_DPAD_DOWN);
    bind1(b, IN_DPAD_LEFT, TGT_PAD_BUTTON, PAD_DPAD_LEFT);
    bind1(b, IN_DPAD_RIGHT, TGT_PAD_BUTTON, PAD_DPAD_RIGHT);
    bind1(b, IN_L_BUMPER, TGT_PAD_BUTTON, PAD_LB);
    bind1(b, IN_R_BUMPER, TGT_PAD_BUTTON, PAD_RB);
    bind1(b, IN_L_GRIP_CLICK, TGT_PAD_BUTTON, PAD_EXTRA_1);
    bind1(b, IN_R_GRIP_CLICK, TGT_PAD_BUTTON, PAD_EXTRA_2);
    bind1(b, IN_L_STICK_CLICK, TGT_PAD_BUTTON, PAD_LS);
    bind1(b, IN_R_STICK_CLICK, TGT_PAD_BUTTON, PAD_RS);
    bind1(b, IN_VIEW, TGT_PAD_BUTTON, PAD_BACK);
    bind1(b, IN_MENU, TGT_PAD_BUTTON, PAD_START);
    // Left Steam button: hold for the shift layer, tap for Home.
    b->button[IN_L_STEAM].t[0] = (remap_target_t){TGT_ACTION, ACT_SHIFT};
    b->button[IN_L_STEAM].t[1] = (remap_target_t){TGT_PAD_BUTTON, PAD_HOME};
    bind1(b, IN_R_STEAM, TGT_PAD_BUTTON, PAD_HOME);
    bind1(b, IN_EXTRA_1, TGT_PAD_BUTTON, PAD_EXTRA_3);
    bind1(b, IN_EXTRA_2, TGT_PAD_BUTTON, PAD_EXTRA_4);
    bind1(b, IN_EXTRA_3, TGT_PAD_BUTTON, PAD_EXTRA_5);
    bind1(b, IN_EXTRA_4, TGT_PAD_BUTTON, PAD_EXTRA_6);

    b->stick[0].to = STICK_TO_LEFT;
    b->stick[1].to = STICK_TO_RIGHT;

    b->trigger[TRIG_SRC_LT].to = TRIG_TO_LT;
    b->trigger[TRIG_SRC_LT].threshold = 90;
    b->trigger[TRIG_SRC_LT].press[0] = (remap_target_t){TGT_PAD_BUTTON, PAD_LT_BUTTON};
    b->trigger[TRIG_SRC_RT].to = TRIG_TO_RT;
    b->trigger[TRIG_SRC_RT].threshold = 90;
    b->trigger[TRIG_SRC_RT].press[0] = (remap_target_t){TGT_PAD_BUTTON, PAD_RT_BUTTON};

    // Shift layer (hold left Steam): profile switching and the config hotspot.
    remap_layer_t *s = &p->layer[1];
    bind1(s, IN_DPAD_UP, TGT_ACTION, ACT_PROFILE_NEXT);
    bind1(s, IN_DPAD_DOWN, TGT_ACTION, ACT_PROFILE_PREV);
    bind1(s, IN_MENU, TGT_ACTION, ACT_HOTSPOT);
    s->override_buttons = INPUT_BIT(IN_DPAD_UP) | INPUT_BIT(IN_DPAD_DOWN) | INPUT_BIT(IN_MENU);
}

void remap_ctx_reset(remap_ctx_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->shift_button = -1;
}

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------

typedef struct {
    pad_state_t *out;
    int32_t acc[PAD_AXIS_COUNT];
    uint32_t actions;
} apply_t;

static void add_key(pad_state_t *out, uint8_t usage)
{
    if (usage >= 0xE0 && usage <= 0xE7) {
        out->modifiers |= (uint8_t)(1u << (usage - 0xE0));
        return;
    }
    for (int i = 0; i < PAD_MAX_KEYS; i++) {
        if (out->keys[i] == usage) {
            return;
        }
        if (out->keys[i] == 0) {
            out->keys[i] = usage;
            return;
        }
    }
    // More than 6 keys held: extra keys are dropped (6-key rollover).
}

static void apply_target(apply_t *a, remap_target_t t)
{
    switch (t.kind) {
    case TGT_PAD_BUTTON:
        if (t.arg < PAD_BUTTON_COUNT) {
            a->out->buttons |= PAD_BIT(t.arg);
        }
        break;
    case TGT_PAD_AXIS: {
        const int axis = t.arg & 0x7F;
        if (axis >= PAD_AXIS_COUNT) {
            break;
        }
        if (axis == PAD_AX_LT || axis == PAD_AX_RT) {
            a->acc[axis] = PAD_AXIS_MAX;
        } else {
            a->acc[axis] += (t.arg & REMAP_AXIS_NEG) ? -PAD_AXIS_MAX : PAD_AXIS_MAX;
        }
        break;
    }
    case TGT_KEY:
        add_key(a->out, t.arg);
        break;
    case TGT_ACTION:
        if (t.arg != ACT_SHIFT && t.arg < ACT_COUNT) {
            a->actions |= 1u << t.arg;
        }
        break;
    default:
        break;
    }
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// Radial deadzone, outer saturation, response curve and anti-deadzone.
static void shape_stick(const remap_stick_t *st, float x, float y, float *ox, float *oy)
{
    if (st->invert_x) {
        x = -x;
    }
    if (st->invert_y) {
        y = -y;
    }
    const float mag = sqrtf(x * x + y * y);
    const float dz = st->deadzone / 100.0f;
    float outer = st->outer / 100.0f;
    if (outer < dz + 0.01f) {
        outer = dz + 0.01f;
    }
    if (mag <= dz || mag < 1e-6f) {
        *ox = *oy = 0.0f;
        return;
    }
    float m = clampf((mag - dz) / (outer - dz), 0.0f, 1.0f);
    const float curve = st->curve_x10 ? st->curve_x10 / 10.0f : 1.0f;
    if (curve != 1.0f) {
        m = powf(m, curve);
    }
    const float anti = st->anti_deadzone / 100.0f;
    m = anti + (1.0f - anti) * m;
    const float k = m / mag;
    *ox = clampf(x * k, -1.0f, 1.0f);
    *oy = clampf(y * k, -1.0f, 1.0f);
}

static float shape_trigger(const remap_trigger_t *tr, float v)
{
    const float dz = tr->deadzone / 100.0f;
    if (v <= dz) {
        return 0.0f;
    }
    float m = clampf((v - dz) / (1.0f - dz), 0.0f, 1.0f);
    const float curve = tr->curve_x10 ? tr->curve_x10 / 10.0f : 1.0f;
    if (curve != 1.0f) {
        m = powf(m, curve);
    }
    return m;
}

static const uint8_t TRIG_AXIS[TRIG_SRC_COUNT] = {IN_AX_LT, IN_AX_RT, IN_AX_L_GRIP, IN_AX_R_GRIP};

void remap_apply(const remap_profile_t *p, remap_ctx_t *ctx, const input_state_t *in,
                 int64_t now_us, pad_state_t *out, remap_events_t *ev)
{
    memset(out, 0, sizeof(*out));
    apply_t a = {.out = out};
    const remap_layer_t *base = &p->layer[0];
    const remap_layer_t *sh = &p->layer[1];
    const uint32_t btn = in->buttons;
    const uint32_t rising = btn & ~ctx->prev_buttons;

    // 1. Shift: the first held button whose base binding is action.shift.
    int shift_src = -1;
    for (int b = 0; b < IN_BUTTON_COUNT; b++) {
        if ((btn & INPUT_BIT(b)) && base->button[b].t[0].kind == TGT_ACTION &&
            base->button[b].t[0].arg == ACT_SHIFT) {
            shift_src = b;
            break;
        }
    }
    const bool shift = shift_src >= 0;
    if (shift && !ctx->shift_held) {
        ctx->shift_held = true;
        // Pressing another button in the same report counts as a chord, not a tap.
        ctx->shift_used = (rising & ~INPUT_BIT(shift_src)) != 0;
        ctx->shift_button = (int8_t)shift_src;
    } else if (shift && (rising & ~INPUT_BIT(shift_src))) {
        ctx->shift_used = true;
    } else if (!shift && ctx->shift_held) {
        // Released: a tap (shift layer unused) sends the binding's second target.
        if (!ctx->shift_used && ctx->shift_button >= 0) {
            const remap_target_t tap = base->button[ctx->shift_button].t[1];
            if (tap.kind != TGT_NONE) {
                ctx->tap_target = tap;
                ctx->tap_until_us = now_us + REMAP_TAP_US;
            }
        }
        ctx->shift_held = false;
        ctx->shift_button = -1;
    }

    // 2. Buttons.
    for (int b = 0; b < IN_BUTTON_COUNT; b++) {
        if (!(btn & INPUT_BIT(b)) || b == shift_src) {
            continue;
        }
        const remap_button_t *bb = (shift && (sh->override_buttons & INPUT_BIT(b))) ? &sh->button[b]
                                                                                   : &base->button[b];
        if (bb->t[0].kind == TGT_ACTION && bb->t[0].arg == ACT_SHIFT) {
            continue;   // a second shift button does nothing while shift is held
        }
        for (int i = 0; i < REMAP_MAX_TARGETS; i++) {
            apply_target(&a, bb->t[i]);
        }
    }
    if (ctx->tap_target.kind != TGT_NONE) {
        if (now_us < ctx->tap_until_us) {
            apply_target(&a, ctx->tap_target);
        } else {
            ctx->tap_target.kind = TGT_NONE;
        }
    }

    // 3. Sticks.
    for (int s = 0; s < 2; s++) {
        const bool ovr = shift && (sh->override_stick & (1u << s));
        const remap_stick_t *st = ovr ? &sh->stick[s] : &base->stick[s];
        if (st->to == STICK_TO_NONE) {
            continue;
        }
        const float x = in->axis[s ? IN_AX_RX : IN_AX_LX] / (float)INPUT_AXIS_MAX;
        const float y = in->axis[s ? IN_AX_RY : IN_AX_LY] / (float)INPUT_AXIS_MAX;
        float ox, oy;
        shape_stick(st, x, y, &ox, &oy);
        if (ovr && (ox != 0.0f || oy != 0.0f)) {
            ctx->shift_used = true;
        }
        switch (st->to) {
        case STICK_TO_LEFT:
            a.acc[PAD_AX_LX] += (int32_t)lrintf(ox * PAD_AXIS_MAX);
            a.acc[PAD_AX_LY] += (int32_t)lrintf(oy * PAD_AXIS_MAX);
            break;
        case STICK_TO_RIGHT:
            a.acc[PAD_AX_RX] += (int32_t)lrintf(ox * PAD_AXIS_MAX);
            a.acc[PAD_AX_RY] += (int32_t)lrintf(oy * PAD_AXIS_MAX);
            break;
        case STICK_TO_DPAD: {
            const float thr = st->dpad_threshold / 100.0f;
            if (ox <= -thr) out->buttons |= PAD_BIT(PAD_DPAD_LEFT);
            if (ox >= thr) out->buttons |= PAD_BIT(PAD_DPAD_RIGHT);
            if (oy <= -thr) out->buttons |= PAD_BIT(PAD_DPAD_UP);
            if (oy >= thr) out->buttons |= PAD_BIT(PAD_DPAD_DOWN);
            break;
        }
        default:
            break;
        }
    }

    // 4. Triggers and grips: analog output plus a digital press with hysteresis.
    for (int t = 0; t < TRIG_SRC_COUNT; t++) {
        const bool ovr = shift && (sh->override_trigger & (1u << t));
        const remap_trigger_t *tr = ovr ? &sh->trigger[t] : &base->trigger[t];
        const float v = clampf(in->axis[TRIG_AXIS[t]] / (float)INPUT_AXIS_MAX, 0.0f, 1.0f);
        if (tr->to != TRIG_TO_NONE) {
            const int32_t shaped = (int32_t)lrintf(shape_trigger(tr, v) * PAD_AXIS_MAX);
            const int axis = (tr->to == TRIG_TO_LT) ? PAD_AX_LT : PAD_AX_RT;
            if (shaped > a.acc[axis]) {
                a.acc[axis] = shaped;
            }
        }
        bool on = false;
        if (tr->threshold > 0) {
            const float thr = tr->threshold / 100.0f;
            const bool latched = ctx->trig_latched & (1u << t);
            on = latched ? (v > thr - 0.05f) : (v >= thr);
        }
        if (on) {
            ctx->trig_latched |= (uint8_t)(1u << t);
            if (ovr) {
                ctx->shift_used = true;
            }
            apply_target(&a, tr->press[0]);
            apply_target(&a, tr->press[1]);
        } else {
            ctx->trig_latched &= (uint8_t)~(1u << t);
        }
    }

    // 5. Axes: sticks sum and clamp, triggers take the largest request.
    for (int i = 0; i < PAD_AXIS_COUNT; i++) {
        int32_t v = a.acc[i];
        const int32_t lo = (i == PAD_AX_LT || i == PAD_AX_RT) ? 0 : -PAD_AXIS_MAX;
        if (v < lo) v = lo;
        if (v > PAD_AXIS_MAX) v = PAD_AXIS_MAX;
        out->axis[i] = (int16_t)v;
    }

    // 6. Motion from the chosen controller. Holding action.gyro_off zeroes the
    // rotation but keeps the accelerometer, so the host still knows which way
    // is down. Without a motion source the pad looks like it lies still.
    const remap_gyro_t *g = &p->gyro;
    const int side = g->source == GYRO_SRC_LEFT ? 0 : 1;
    const uint8_t side_bit = side ? INPUT_SIDE_RIGHT : INPUT_SIDE_LEFT;
    if (g->source != GYRO_SRC_OFF && (in->motion & side_bit)) {
        const bool off = (a.actions & (1u << ACT_GYRO_OFF)) != 0;
        for (int i = 0; i < 3; i++) {
            int32_t v = off ? 0 : (int32_t)in->gyro[side][i] * g->scale_pct / 100;
            if (g->invert & (1u << i)) v = -v;
            if (v > 32767) v = 32767;
            if (v < -32767) v = -32767;
            out->gyro[i] = (int16_t)v;
            out->accel[i] = in->accel[side][i];
        }
    } else {
        out->accel[1] = PAD_ACCEL_PER_G;
    }

    // 7. Actions fire once, on the update where they start.
    ev->actions = a.actions & ~ctx->prev_actions;
    ctx->prev_actions = a.actions;
    ctx->prev_buttons = btn;
}

bool remap_needs_tick(const remap_ctx_t *ctx, int64_t now_us)
{
    (void)now_us;
    return ctx->tap_target.kind != TGT_NONE;
}

// ---------------------------------------------------------------------------
// Text format
// ---------------------------------------------------------------------------

#define MAX_TOKENS 12

static void set_err(char *err, size_t len, const char *fmt, ...)
{
    if (!err || !len) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, len, fmt, ap);
    va_end(ap);
}

static int tokenize(char *s, char **tok, int max)
{
    int n = 0;
    while (*s && n < max) {
        while (*s && isspace((unsigned char)*s)) s++;
        if (!*s || *s == '#') break;
        tok[n++] = s;
        while (*s && !isspace((unsigned char)*s)) s++;
        if (*s) *s++ = '\0';
    }
    return n;
}

static int parse_percent(const char *v, uint8_t *out, int lo, int hi)
{
    char *end;
    const long n = strtol(v, &end, 10);
    if (*end || n < lo || n > hi) {
        return -1;
    }
    *out = (uint8_t)n;
    return 0;
}

static int parse_curve(const char *v, uint8_t *out)
{
    char *end;
    const float f = strtof(v, &end);
    if (*end || f < 0.2f || f > 5.0f) {
        return -1;
    }
    *out = (uint8_t)lrintf(f * 10.0f);
    return 0;
}

static int parse_bool(const char *v, uint8_t *out)
{
    if (!strcmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes")) {
        *out = 1;
        return 0;
    }
    if (!strcmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "no")) {
        *out = 0;
        return 0;
    }
    return -1;
}

static int stick_index(const char *s)
{
    if (!strcasecmp(s, "left") || !strcasecmp(s, "l_stick")) return 0;
    if (!strcasecmp(s, "right") || !strcasecmp(s, "r_stick")) return 1;
    return -1;
}

static const char *const TRIG_SRC_NAMES[TRIG_SRC_COUNT] = {"l_trigger", "r_trigger", "l_grip", "r_grip"};

static int trig_index(const char *s)
{
    for (int i = 0; i < TRIG_SRC_COUNT; i++) {
        if (!strcasecmp(s, TRIG_SRC_NAMES[i])) return i;
    }
    return -1;
}

static int parse_bind(remap_layer_t *l, bool shift, char **tok, int n, char *err, size_t el)
{
    if (n < 2) {
        set_err(err, el, "usage: bind <input> <target> [target...]");
        return -1;
    }
    const int in = input_button_from_name(tok[0]);
    if (in < 0) {
        set_err(err, el, "unknown input '%s'", tok[0]);
        return -1;
    }
    if (shift && !strcasecmp(tok[1], "inherit")) {
        l->override_buttons &= ~INPUT_BIT(in);
        memset(&l->button[in], 0, sizeof(l->button[in]));
        return 0;
    }
    if (n - 1 > REMAP_MAX_TARGETS) {
        set_err(err, el, "at most %d targets per input", REMAP_MAX_TARGETS);
        return -1;
    }
    remap_button_t nb = {0};
    for (int i = 1; i < n; i++) {
        if (remap_target_parse(tok[i], &nb.t[i - 1]) != 0) {
            set_err(err, el, "unknown target '%s'", tok[i]);
            return -1;
        }
    }
    l->button[in] = nb;
    if (shift) {
        l->override_buttons |= INPUT_BIT(in);
    }
    return 0;
}

static int parse_stick(remap_layer_t *l, const remap_layer_t *base, bool shift, char **tok, int n,
                       char *err, size_t el)
{
    if (n < 1) {
        set_err(err, el, "usage: stick <left|right> [to=left|right|dpad|none] [deadzone=N] ...");
        return -1;
    }
    const int s = stick_index(tok[0]);
    if (s < 0) {
        set_err(err, el, "unknown stick '%s' (left or right)", tok[0]);
        return -1;
    }
    if (shift && n >= 2 && !strcasecmp(tok[1], "inherit")) {
        l->override_stick &= (uint8_t)~(1u << s);
        l->stick[s] = STICK_DEFAULT;
        return 0;
    }
    remap_stick_t st = l->stick[s];
    if (shift && !(l->override_stick & (1u << s)) && base) {
        st = base->stick[s];   // shift edits start from the base layer's settings
    }
    for (int i = 1; i < n; i++) {
        char *eq = strchr(tok[i], '=');
        if (!eq) {
            set_err(err, el, "expected key=value, got '%s'", tok[i]);
            return -1;
        }
        *eq = '\0';
        const char *k = tok[i], *v = eq + 1;
        int rc = 0;
        if (!strcasecmp(k, "to")) {
            if (!strcasecmp(v, "left")) st.to = STICK_TO_LEFT;
            else if (!strcasecmp(v, "right")) st.to = STICK_TO_RIGHT;
            else if (!strcasecmp(v, "dpad")) st.to = STICK_TO_DPAD;
            else if (!strcasecmp(v, "none")) st.to = STICK_TO_NONE;
            else rc = -1;
        } else if (!strcasecmp(k, "deadzone")) {
            rc = parse_percent(v, &st.deadzone, 0, 50);
        } else if (!strcasecmp(k, "outer")) {
            rc = parse_percent(v, &st.outer, 50, 100);
        } else if (!strcasecmp(k, "anti")) {
            rc = parse_percent(v, &st.anti_deadzone, 0, 50);
        } else if (!strcasecmp(k, "curve")) {
            rc = parse_curve(v, &st.curve_x10);
        } else if (!strcasecmp(k, "invert_x")) {
            rc = parse_bool(v, &st.invert_x);
        } else if (!strcasecmp(k, "invert_y")) {
            rc = parse_bool(v, &st.invert_y);
        } else if (!strcasecmp(k, "dpad_threshold")) {
            rc = parse_percent(v, &st.dpad_threshold, 10, 95);
        } else {
            set_err(err, el, "unknown stick option '%s'", k);
            return -1;
        }
        if (rc) {
            set_err(err, el, "bad value '%s' for %s", v, k);
            return -1;
        }
    }
    l->stick[s] = st;
    if (shift) {
        l->override_stick |= (uint8_t)(1u << s);
    }
    return 0;
}

static int parse_trigger(remap_layer_t *l, const remap_layer_t *base, bool shift, char **tok, int n,
                         char *err, size_t el)
{
    if (n < 1) {
        set_err(err, el, "usage: trigger <l_trigger|r_trigger|l_grip|r_grip> [to=lt|rt|none] ...");
        return -1;
    }
    const int t = trig_index(tok[0]);
    if (t < 0) {
        set_err(err, el, "unknown trigger '%s'", tok[0]);
        return -1;
    }
    if (shift && n >= 2 && !strcasecmp(tok[1], "inherit")) {
        l->override_trigger &= (uint8_t)~(1u << t);
        l->trigger[t] = TRIGGER_DEFAULT;
        return 0;
    }
    remap_trigger_t tr = l->trigger[t];
    if (shift && !(l->override_trigger & (1u << t)) && base) {
        tr = base->trigger[t];
    }
    for (int i = 1; i < n; i++) {
        char *eq = strchr(tok[i], '=');
        if (!eq) {
            set_err(err, el, "expected key=value, got '%s'", tok[i]);
            return -1;
        }
        *eq = '\0';
        const char *k = tok[i];
        char *v = eq + 1;
        int rc = 0;
        if (!strcasecmp(k, "to")) {
            if (!strcasecmp(v, "lt") || !strcasecmp(v, "pad.lt")) tr.to = TRIG_TO_LT;
            else if (!strcasecmp(v, "rt") || !strcasecmp(v, "pad.rt")) tr.to = TRIG_TO_RT;
            else if (!strcasecmp(v, "none")) tr.to = TRIG_TO_NONE;
            else rc = -1;
        } else if (!strcasecmp(k, "deadzone")) {
            rc = parse_percent(v, &tr.deadzone, 0, 50);
        } else if (!strcasecmp(k, "curve")) {
            rc = parse_curve(v, &tr.curve_x10);
        } else if (!strcasecmp(k, "threshold")) {
            rc = parse_percent(v, &tr.threshold, 0, 100);
        } else if (!strcasecmp(k, "press")) {
            remap_target_t press[2] = {{TGT_NONE, 0}, {TGT_NONE, 0}};
            int count = 0;
            char *save = NULL;
            for (char *part = strtok_r(v, ",", &save); part; part = strtok_r(NULL, ",", &save)) {
                if (count >= 2 || remap_target_parse(part, &press[count]) != 0) {
                    set_err(err, el, "bad press target '%s' (up to 2, comma separated)", part);
                    return -1;
                }
                count++;
            }
            tr.press[0] = press[0];
            tr.press[1] = press[1];
        } else {
            set_err(err, el, "unknown trigger option '%s'", k);
            return -1;
        }
        if (rc) {
            set_err(err, el, "bad value '%s' for %s", v, k);
            return -1;
        }
    }
    l->trigger[t] = tr;
    if (shift) {
        l->override_trigger |= (uint8_t)(1u << t);
    }
    return 0;
}

static int parse_gyro(remap_gyro_t *g, char **tok, int n, char *err, size_t el)
{
    remap_gyro_t ng = *g;
    static const char *const INVERT_KEYS[3] = {"invert_pitch", "invert_yaw", "invert_roll"};
    for (int i = 0; i < n; i++) {
        char *eq = strchr(tok[i], '=');
        const char *k = "source", *v = tok[i];
        if (eq) {
            *eq = '\0';
            k = tok[i];
            v = eq + 1;
        } else if (i != 0) {
            set_err(err, el, "expected key=value, got '%s'", tok[i]);
            return -1;
        }
        int rc = 0;
        if (!strcasecmp(k, "source")) {
            if (!strcasecmp(v, "left")) ng.source = GYRO_SRC_LEFT;
            else if (!strcasecmp(v, "right")) ng.source = GYRO_SRC_RIGHT;
            else if (!strcasecmp(v, "off") || !strcasecmp(v, "none")) ng.source = GYRO_SRC_OFF;
            else rc = -1;
        } else if (!strcasecmp(k, "scale")) {
            char *end;
            const float f = strtof(v, &end);
            if (*end || !(f >= 0.1f && f <= 4.0f)) rc = -1;
            else ng.scale_pct = (uint16_t)lrintf(f * 100.0f);
        } else {
            int axis = -1;
            for (int a = 0; a < 3; a++) {
                if (!strcasecmp(k, INVERT_KEYS[a])) axis = a;
            }
            if (axis < 0) {
                set_err(err, el, "unknown gyro option '%s'", k);
                return -1;
            }
            uint8_t on = 0;
            rc = parse_bool(v, &on);
            if (!rc) {
                ng.invert = on ? (uint8_t)(ng.invert | (1u << axis)) : (uint8_t)(ng.invert & ~(1u << axis));
            }
        }
        if (rc) {
            set_err(err, el, "bad value '%s' for %s", v, k);
            return -1;
        }
    }
    *g = ng;
    return 0;
}

int remap_parse_line(remap_profile_t *p, const char *line, char *err, size_t err_len)
{
    char buf[256];
    while (*line && isspace((unsigned char)*line)) line++;
    if (!*line || *line == '#') {
        return 0;
    }
    if (!strncasecmp(line, "name", 4) && (line[4] == ' ' || line[4] == '\t')) {
        const char *v = line + 5;
        while (*v && isspace((unsigned char)*v)) v++;
        size_t n = strcspn(v, "\r\n");
        if (n == 0) {
            set_err(err, err_len, "name is empty");
            return -1;
        }
        if (n >= sizeof(p->name)) n = sizeof(p->name) - 1;
        memcpy(p->name, v, n);
        p->name[n] = '\0';
        while (n > 0 && isspace((unsigned char)p->name[n - 1])) p->name[--n] = '\0';
        return 0;
    }
    snprintf(buf, sizeof(buf), "%s", line);
    char *tok[MAX_TOKENS];
    int n = tokenize(buf, tok, MAX_TOKENS);
    if (n == 0) {
        return 0;
    }
    bool shift = false;
    if (!strcasecmp(tok[0], "shift")) {
        shift = true;
        memmove(tok, tok + 1, (size_t)(n - 1) * sizeof(tok[0]));
        n--;
        if (n == 0) {
            set_err(err, err_len, "shift needs a command (bind, stick or trigger)");
            return -1;
        }
    }
    if (!strcasecmp(tok[0], "gyro")) {
        if (shift) {
            set_err(err, err_len, "gyro settings apply to the whole profile, not the shift layer");
            return -1;
        }
        return parse_gyro(&p->gyro, tok + 1, n - 1, err, err_len);
    }
    remap_layer_t *l = &p->layer[shift ? 1 : 0];
    const remap_layer_t *base = shift ? &p->layer[0] : NULL;
    if (!strcasecmp(tok[0], "bind")) {
        return parse_bind(l, shift, tok + 1, n - 1, err, err_len);
    }
    if (!strcasecmp(tok[0], "stick")) {
        return parse_stick(l, base, shift, tok + 1, n - 1, err, err_len);
    }
    if (!strcasecmp(tok[0], "trigger")) {
        return parse_trigger(l, base, shift, tok + 1, n - 1, err, err_len);
    }
    set_err(err, err_len, "unknown command '%s'", tok[0]);
    return -1;
}

int remap_from_text(remap_profile_t *p, const char *text, char *err, size_t err_len)
{
    remap_profile_t tmp;
    remap_profile_clear(&tmp);
    int line_no = 0;
    const char *s = text;
    while (*s) {
        line_no++;
        const size_t n = strcspn(s, "\n");
        char line[256];
        if (n >= sizeof(line)) {
            set_err(err, err_len, "line %d is too long", line_no);
            return -1;
        }
        memcpy(line, s, n);
        line[n] = '\0';
        char msg[96] = {0};
        if (remap_parse_line(&tmp, line, msg, sizeof(msg)) != 0) {
            set_err(err, err_len, "line %d: %s", line_no, msg);
            return -1;
        }
        s += n;
        if (*s == '\n') s++;
    }
    *p = tmp;
    return 0;
}

typedef struct {
    char *buf;
    size_t len;
    size_t pos;
    bool overflow;
} wbuf_t;

static void wprintf_(wbuf_t *w, const char *fmt, ...)
{
    if (w->overflow) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(w->buf + w->pos, w->len - w->pos, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= w->len - w->pos) {
        w->overflow = true;
        return;
    }
    w->pos += (size_t)n;
}

static const char *stick_to_name(uint8_t to)
{
    switch (to) {
    case STICK_TO_LEFT: return "left";
    case STICK_TO_RIGHT: return "right";
    case STICK_TO_DPAD: return "dpad";
    default: return "none";
    }
}

static const char *trig_to_name(uint8_t to)
{
    switch (to) {
    case TRIG_TO_LT: return "lt";
    case TRIG_TO_RT: return "rt";
    default: return "none";
    }
}

static void write_layer(wbuf_t *w, const remap_layer_t *l, bool shift)
{
    const char *pre = shift ? "shift " : "";
    char a[32], b[32], c[32];
    for (int i = 0; i < IN_BUTTON_COUNT; i++) {
        if (shift && !(l->override_buttons & INPUT_BIT(i))) {
            continue;
        }
        const remap_button_t *bb = &l->button[i];
        if (!shift && bb->t[0].kind == TGT_NONE && bb->t[1].kind == TGT_NONE && bb->t[2].kind == TGT_NONE) {
            continue;
        }
        wprintf_(w, "%sbind %s %s", pre, input_button_name(i), remap_target_name(bb->t[0], a, sizeof(a)));
        if (bb->t[1].kind != TGT_NONE || bb->t[2].kind != TGT_NONE) {
            wprintf_(w, " %s", remap_target_name(bb->t[1], b, sizeof(b)));
        }
        if (bb->t[2].kind != TGT_NONE) {
            wprintf_(w, " %s", remap_target_name(bb->t[2], c, sizeof(c)));
        }
        wprintf_(w, "\n");
    }
    for (int s = 0; s < 2; s++) {
        if (shift && !(l->override_stick & (1u << s))) {
            continue;
        }
        const remap_stick_t *st = &l->stick[s];
        wprintf_(w, "%sstick %s to=%s deadzone=%u outer=%u anti=%u curve=%u.%u invert_x=%u invert_y=%u dpad_threshold=%u\n",
                 pre, s ? "right" : "left", stick_to_name(st->to), st->deadzone, st->outer, st->anti_deadzone,
                 st->curve_x10 / 10, st->curve_x10 % 10, st->invert_x, st->invert_y, st->dpad_threshold);
    }
    for (int t = 0; t < TRIG_SRC_COUNT; t++) {
        if (shift && !(l->override_trigger & (1u << t))) {
            continue;
        }
        const remap_trigger_t *tr = &l->trigger[t];
        wprintf_(w, "%strigger %s to=%s deadzone=%u curve=%u.%u threshold=%u press=", pre, TRIG_SRC_NAMES[t],
                 trig_to_name(tr->to), tr->deadzone, tr->curve_x10 / 10, tr->curve_x10 % 10, tr->threshold);
        if (tr->press[0].kind == TGT_NONE && tr->press[1].kind == TGT_NONE) {
            wprintf_(w, "none\n");
        } else if (tr->press[1].kind == TGT_NONE) {
            wprintf_(w, "%s\n", remap_target_name(tr->press[0], a, sizeof(a)));
        } else {
            wprintf_(w, "%s,%s\n", remap_target_name(tr->press[0], a, sizeof(a)),
                     remap_target_name(tr->press[1], b, sizeof(b)));
        }
    }
}

int remap_to_text(const remap_profile_t *p, char *buf, size_t len)
{
    if (!buf || len == 0) {
        return -1;
    }
    wbuf_t w = {.buf = buf, .len = len, .pos = 0, .overflow = false};
    buf[0] = '\0';
    wprintf_(&w, "# Frame Dongle profile (see docs/profile-format.md)\n");
    wprintf_(&w, "name %s\n", p->name);
    write_layer(&w, &p->layer[0], false);
    static const char *const SRC[] = {"off", "left", "right"};
    const remap_gyro_t *g = &p->gyro;
    wprintf_(&w, "gyro source=%s scale=%u.%02u invert_pitch=%u invert_yaw=%u invert_roll=%u\n",
             g->source <= GYRO_SRC_RIGHT ? SRC[g->source] : "off", g->scale_pct / 100, g->scale_pct % 100,
             g->invert & 1u, (g->invert >> 1) & 1u, (g->invert >> 2) & 1u);
    write_layer(&w, &p->layer[1], true);
    return w.overflow ? -1 : (int)w.pos;
}
