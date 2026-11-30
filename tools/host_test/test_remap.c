// Unit tests for the remap engine and the profile text format.
// Runs on a computer: `make -C tools/host_test -f tests.mk` (needs gcc or clang).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "remap/remap.h"

static int s_failures;
static int s_checks;

#define CHECK(cond)                                                              \
    do {                                                                         \
        s_checks++;                                                              \
        if (!(cond)) {                                                           \
            s_failures++;                                                        \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        s_checks++;                                                              \
        long long _a = (long long)(a), _b = (long long)(b);                      \
        if (_a != _b) {                                                          \
            s_failures++;                                                        \
            fprintf(stderr, "%s:%d: %s == %lld, expected %s == %lld\n", __FILE__, \
                    __LINE__, #a, _a, #b, _b);                                   \
        }                                                                        \
    } while (0)

typedef struct {
    remap_profile_t prof;
    remap_ctx_t ctx;
    input_state_t in;
    pad_state_t out;
    remap_events_t ev;
    int64_t now;
} rig_t;

static void rig_init(rig_t *r)
{
    memset(r, 0, sizeof(*r));
    remap_profile_default(&r->prof);
    remap_ctx_reset(&r->ctx);
    r->now = 1000000;
}

static void step(rig_t *r, int64_t dt_us)
{
    r->now += dt_us;
    remap_apply(&r->prof, &r->ctx, &r->in, r->now, &r->out, &r->ev);
}

static void press(rig_t *r, int b) { r->in.buttons |= INPUT_BIT(b); }
static void release(rig_t *r, int b) { r->in.buttons &= ~INPUT_BIT(b); }

static void load(rig_t *r, const char *text)
{
    char err[128] = {0};
    const int rc = remap_from_text(&r->prof, text, err, sizeof(err));
    if (rc != 0) {
        fprintf(stderr, "profile parse failed: %s\n", err);
    }
    CHECK_EQ(rc, 0);
    remap_ctx_reset(&r->ctx);
}

static void test_default_buttons(void)
{
    rig_t r;
    rig_init(&r);
    press(&r, IN_A);
    press(&r, IN_MENU);
    step(&r, 1000);
    CHECK(r.out.buttons & PAD_BIT(PAD_A));
    CHECK(r.out.buttons & PAD_BIT(PAD_START));
    CHECK(!(r.out.buttons & PAD_BIT(PAD_B)));
    release(&r, IN_A);
    step(&r, 1000);
    CHECK(!(r.out.buttons & PAD_BIT(PAD_A)));
    CHECK(r.out.buttons & PAD_BIT(PAD_START));

    press(&r, IN_L_GRIP_CLICK);
    press(&r, IN_EXTRA_4);
    step(&r, 1000);
    CHECK(r.out.buttons & PAD_BIT(PAD_EXTRA_1));
    CHECK(r.out.buttons & PAD_BIT(PAD_EXTRA_6));
}

static void test_shift_tap_sends_home(void)
{
    rig_t r;
    rig_init(&r);
    press(&r, IN_L_STEAM);
    step(&r, 1000);
    CHECK_EQ(r.out.buttons, 0);           // held: shift only, nothing sent yet
    release(&r, IN_L_STEAM);
    step(&r, 1000);
    CHECK(r.out.buttons & PAD_BIT(PAD_HOME));   // tap: Home for REMAP_TAP_US
    CHECK(remap_needs_tick(&r.ctx, r.now));
    step(&r, REMAP_TAP_US / 2);
    CHECK(r.out.buttons & PAD_BIT(PAD_HOME));
    step(&r, REMAP_TAP_US);
    CHECK(!(r.out.buttons & PAD_BIT(PAD_HOME)));
    CHECK(!remap_needs_tick(&r.ctx, r.now));
}

static void test_shift_layer_actions(void)
{
    rig_t r;
    rig_init(&r);
    press(&r, IN_L_STEAM);
    step(&r, 1000);
    press(&r, IN_DPAD_UP);
    step(&r, 1000);
    CHECK(r.ev.actions & (1u << ACT_PROFILE_NEXT));
    CHECK(!(r.out.buttons & PAD_BIT(PAD_DPAD_UP)));   // overridden in the shift layer
    step(&r, 1000);
    CHECK_EQ(r.ev.actions, 0);                         // fires once per press
    release(&r, IN_DPAD_UP);
    step(&r, 1000);
    press(&r, IN_DPAD_UP);
    step(&r, 1000);
    CHECK(r.ev.actions & (1u << ACT_PROFILE_NEXT));   // and again on the next press

    // Inputs the shift layer does not override keep their base binding.
    press(&r, IN_A);
    step(&r, 1000);
    CHECK(r.out.buttons & PAD_BIT(PAD_A));

    // Using the shift layer cancels the Home tap on release.
    release(&r, IN_DPAD_UP);
    release(&r, IN_A);
    release(&r, IN_L_STEAM);
    step(&r, 1000);
    CHECK(!(r.out.buttons & PAD_BIT(PAD_HOME)));

    // Shift + Menu toggles the hotspot.
    press(&r, IN_L_STEAM);
    step(&r, 1000);
    press(&r, IN_MENU);
    step(&r, 1000);
    CHECK(r.ev.actions & (1u << ACT_HOTSPOT));
    CHECK(!(r.out.buttons & PAD_BIT(PAD_START)));
}

static void test_shift_chord_same_report(void)
{
    rig_t r;
    rig_init(&r);
    press(&r, IN_L_STEAM);
    press(&r, IN_DPAD_DOWN);
    step(&r, 1000);
    CHECK(r.ev.actions & (1u << ACT_PROFILE_PREV));
    release(&r, IN_L_STEAM);
    release(&r, IN_DPAD_DOWN);
    step(&r, 1000);
    CHECK(!(r.out.buttons & PAD_BIT(PAD_HOME)));
}

static void test_sticks(void)
{
    rig_t r;
    rig_init(&r);
    // Inside the 6% deadzone.
    r.in.axis[IN_AX_LX] = 1500;
    r.in.axis[IN_AX_LY] = -1000;
    step(&r, 1000);
    CHECK_EQ(r.out.axis[PAD_AX_LX], 0);
    CHECK_EQ(r.out.axis[PAD_AX_LY], 0);
    // Full right reaches full scale (outer 98%).
    r.in.axis[IN_AX_LX] = 32767;
    r.in.axis[IN_AX_LY] = 0;
    step(&r, 1000);
    CHECK_EQ(r.out.axis[PAD_AX_LX], 32767);
    CHECK_EQ(r.out.axis[PAD_AX_LY], 0);
    // Half way is scaled past the deadzone: (0.5 - 0.06) / (0.98 - 0.06) = 0.478.
    r.in.axis[IN_AX_LX] = 16384;
    step(&r, 1000);
    CHECK(r.out.axis[PAD_AX_LX] > 15500 && r.out.axis[PAD_AX_LX] < 15800);
    // Right stick goes to the right stick, untouched by the left one.
    r.in.axis[IN_AX_RX] = -32767;
    r.in.axis[IN_AX_RY] = 32767;   // diagonal: clamped per axis, not wrapped
    step(&r, 1000);
    CHECK(r.out.axis[PAD_AX_RX] <= -23000);
    CHECK(r.out.axis[PAD_AX_RY] >= 23000);

    // Swap sticks, invert Y, and turn the left stick into a D-pad.
    load(&r, "stick left to=right invert_y=1\nstick right to=left\n");
    r.in.axis[IN_AX_LX] = 0;
    r.in.axis[IN_AX_LY] = 32767;
    r.in.axis[IN_AX_RX] = 0;
    r.in.axis[IN_AX_RY] = 0;
    step(&r, 1000);
    CHECK_EQ(r.out.axis[PAD_AX_RY], -32767);
    CHECK_EQ(r.out.axis[PAD_AX_LY], 0);

    load(&r, "stick left to=dpad dpad_threshold=50\n");
    r.in.axis[IN_AX_LX] = -30000;
    r.in.axis[IN_AX_LY] = -30000;
    step(&r, 1000);
    CHECK(r.out.buttons & PAD_BIT(PAD_DPAD_LEFT));
    CHECK(r.out.buttons & PAD_BIT(PAD_DPAD_UP));
    CHECK_EQ(pad_hat(r.out.buttons), 7);
    CHECK_EQ(r.out.axis[PAD_AX_LX], 0);
}

static void test_triggers(void)
{
    rig_t r;
    rig_init(&r);
    r.in.axis[IN_AX_LT] = 32767;
    step(&r, 1000);
    CHECK_EQ(r.out.axis[PAD_AX_LT], 32767);
    CHECK(r.out.buttons & PAD_BIT(PAD_LT_BUTTON));
    // Hysteresis: stays pressed down to threshold - 5%.
    r.in.axis[IN_AX_LT] = (int16_t)(0.87 * 32767);
    step(&r, 1000);
    CHECK(r.out.buttons & PAD_BIT(PAD_LT_BUTTON));
    r.in.axis[IN_AX_LT] = (int16_t)(0.80 * 32767);
    step(&r, 1000);
    CHECK(!(r.out.buttons & PAD_BIT(PAD_LT_BUTTON)));
    CHECK(r.out.axis[PAD_AX_LT] > 0);
    // And needs the full threshold again to press.
    r.in.axis[IN_AX_LT] = (int16_t)(0.88 * 32767);
    step(&r, 1000);
    CHECK(!(r.out.buttons & PAD_BIT(PAD_LT_BUTTON)));
    // Under the 2% deadzone: zero.
    r.in.axis[IN_AX_LT] = 300;
    step(&r, 1000);
    CHECK_EQ(r.out.axis[PAD_AX_LT], 0);

    // Grips as digital buttons, and a grip feeding the right trigger.
    load(&r, "trigger l_grip threshold=40 press=pad.a,key.space\ntrigger r_grip to=rt deadzone=0\n");
    r.in.axis[IN_AX_L_GRIP] = 20000;
    r.in.axis[IN_AX_R_GRIP] = 32767;
    step(&r, 1000);
    CHECK(r.out.buttons & PAD_BIT(PAD_A));
    CHECK_EQ(r.out.keys[0], 0x2C);
    CHECK_EQ(r.out.axis[PAD_AX_RT], 32767);
    CHECK_EQ(r.out.axis[PAD_AX_LT], 0);   // l_trigger is unbound in this profile
}

static void test_keys_and_axis_targets(void)
{
    rig_t r;
    rig_init(&r);
    load(&r, "bind a key.lctrl key.c\nbind b pad.lstick_up\nbind x pad.rt\nbind y key.w key.a key.s\n");
    press(&r, IN_A);
    press(&r, IN_B);
    press(&r, IN_X);
    press(&r, IN_Y);
    step(&r, 1000);
    CHECK_EQ(r.out.modifiers, 0x01);
    CHECK_EQ(r.out.keys[0], 0x06);
    CHECK_EQ(r.out.keys[1], 0x1A);
    CHECK_EQ(r.out.keys[2], 0x04);
    CHECK_EQ(r.out.keys[3], 0x16);
    CHECK_EQ(r.out.axis[PAD_AX_LY], -32767);
    CHECK_EQ(r.out.axis[PAD_AX_RT], 32767);
    // Stick plus opposite axis target cancel out and clamp correctly.
    load(&r, "bind b pad.lstick_up\nstick left to=left deadzone=0 outer=100\n");
    press(&r, IN_B);
    r.in.axis[IN_AX_LY] = 32767;
    step(&r, 1000);
    CHECK_EQ(r.out.axis[PAD_AX_LY], 0);
    r.in.axis[IN_AX_LY] = -32767;
    step(&r, 1000);
    CHECK_EQ(r.out.axis[PAD_AX_LY], -32767);
}

static void test_text_round_trip(void)
{
    remap_profile_t a, b;
    remap_profile_default(&a);
    // Add a few non-default settings so the round trip covers them.
    char err[128];
    CHECK_EQ(remap_parse_line(&a, "shift stick right to=dpad deadzone=10", err, sizeof(err)), 0);
    CHECK_EQ(remap_parse_line(&a, "shift trigger r_trigger press=key.lshift", err, sizeof(err)), 0);
    CHECK_EQ(remap_parse_line(&a, "bind extra_1 key.f1 pad.a action.profile_next", err, sizeof(err)), 0);
    CHECK_EQ(remap_parse_line(&a, "stick left curve=1.5 anti=10", err, sizeof(err)), 0);
    CHECK_EQ(remap_parse_line(&a, "name   My racing setup  ", err, sizeof(err)), 0);
    CHECK(strcmp(a.name, "My racing setup") == 0);

    // A shift-layer partial edit starts from the base layer's settings.
    CHECK_EQ(a.layer[1].stick[1].outer, a.layer[0].stick[1].outer);
    CHECK_EQ(a.layer[1].stick[1].deadzone, 10);
    CHECK_EQ(a.layer[1].trigger[TRIG_SRC_RT].threshold, 90);

    static char t1[4096], t2[4096];
    const int n1 = remap_to_text(&a, t1, sizeof(t1));
    CHECK(n1 > 0);
    CHECK_EQ(remap_from_text(&b, t1, err, sizeof(err)), 0);
    const int n2 = remap_to_text(&b, t2, sizeof(t2));
    CHECK_EQ(n1, n2);
    CHECK(strcmp(t1, t2) == 0);
    CHECK(memcmp(&a, &b, sizeof(a)) == 0);

    // Too small a buffer reports failure instead of truncating silently.
    char tiny[64];
    CHECK_EQ(remap_to_text(&a, tiny, sizeof(tiny)), -1);
}

static void test_parse_errors(void)
{
    remap_profile_t p;
    remap_profile_default(&p);
    const remap_profile_t before = p;
    char err[128];
    CHECK_EQ(remap_parse_line(&p, "bind nosuchbutton pad.a", err, sizeof(err)), -1);
    CHECK(strstr(err, "nosuchbutton") != NULL);
    CHECK_EQ(remap_parse_line(&p, "bind a pad.nosuchtarget", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "bind a pad.a pad.b pad.x pad.y", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "stick left deadzone=99", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "stick middle", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "trigger l_trigger press=pad.a,pad.b,pad.x", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "frobnicate", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "shift", err, sizeof(err)), -1);
    CHECK(memcmp(&p, &before, sizeof(p)) == 0);   // failed lines change nothing

    CHECK_EQ(remap_parse_line(&p, "   # just a comment", err, sizeof(err)), 0);
    CHECK_EQ(remap_parse_line(&p, "", err, sizeof(err)), 0);

    // A bad line in a whole profile leaves the old profile untouched.
    CHECK_EQ(remap_from_text(&p, "bind a pad.b\nbind q pad.a\n", err, sizeof(err)), -1);
    CHECK(strstr(err, "line 2") != NULL);
    CHECK(memcmp(&p, &before, sizeof(p)) == 0);

    // Windows line endings are fine.
    CHECK_EQ(remap_from_text(&p, "name Test\r\nbind a pad.b\r\n", err, sizeof(err)), 0);
    CHECK(strcmp(p.name, "Test") == 0);
    CHECK_EQ(p.layer[0].button[IN_A].t[0].kind, TGT_PAD_BUTTON);
    CHECK_EQ(p.layer[0].button[IN_A].t[0].arg, PAD_B);
}

static void test_shift_inherit(void)
{
    remap_profile_t p;
    remap_profile_default(&p);
    char err[128];
    CHECK(p.layer[1].override_buttons & INPUT_BIT(IN_MENU));
    CHECK_EQ(remap_parse_line(&p, "shift bind menu inherit", err, sizeof(err)), 0);
    CHECK(!(p.layer[1].override_buttons & INPUT_BIT(IN_MENU)));
    CHECK_EQ(remap_parse_line(&p, "shift stick left to=none", err, sizeof(err)), 0);
    CHECK(p.layer[1].override_stick & 1);
    CHECK_EQ(remap_parse_line(&p, "shift stick left inherit", err, sizeof(err)), 0);
    CHECK(!(p.layer[1].override_stick & 1));
}

static void test_target_names(void)
{
    char buf[32];
    int count = 0;
    for (int i = 0; remap_target_name_at(i, buf, sizeof(buf)); i++) {
        remap_target_t t;
        CHECK_EQ(remap_target_parse(buf, &t), 0);
        char back[32];
        CHECK(strcmp(remap_target_name(t, back, sizeof(back)), buf) == 0);
        count++;
    }
    CHECK(count > 100);
    for (int b = 0; b < IN_BUTTON_COUNT; b++) {
        CHECK_EQ(input_button_from_name(input_button_name(b)), b);
    }
    for (int a = 0; a < IN_AXIS_COUNT; a++) {
        CHECK_EQ(input_axis_from_name(input_axis_name(a)), a);
    }
}

static void test_hat(void)
{
    CHECK_EQ(pad_hat(0), 8);
    CHECK_EQ(pad_hat(PAD_BIT(PAD_DPAD_UP)), 0);
    CHECK_EQ(pad_hat(PAD_BIT(PAD_DPAD_UP) | PAD_BIT(PAD_DPAD_RIGHT)), 1);
    CHECK_EQ(pad_hat(PAD_BIT(PAD_DPAD_RIGHT)), 2);
    CHECK_EQ(pad_hat(PAD_BIT(PAD_DPAD_DOWN) | PAD_BIT(PAD_DPAD_RIGHT)), 3);
    CHECK_EQ(pad_hat(PAD_BIT(PAD_DPAD_DOWN)), 4);
    CHECK_EQ(pad_hat(PAD_BIT(PAD_DPAD_DOWN) | PAD_BIT(PAD_DPAD_LEFT)), 5);
    CHECK_EQ(pad_hat(PAD_BIT(PAD_DPAD_LEFT)), 6);
}

static void test_gyro(void)
{
    rig_t r;
    rig_init(&r);
    // Default: right controller, real speed, nothing inverted.
    CHECK_EQ(r.prof.gyro.source, GYRO_SRC_RIGHT);
    CHECK_EQ(r.prof.gyro.scale_pct, 100);
    CHECK_EQ(r.prof.gyro.invert, 0);

    // No motion data yet: still, lying flat.
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[0], 0);
    CHECK_EQ(r.out.gyro[1], 0);
    CHECK_EQ(r.out.accel[1], PAD_ACCEL_PER_G);

    r.in.motion = INPUT_SIDE_LEFT | INPUT_SIDE_RIGHT;
    const int16_t lg[3] = {11, 22, 33}, rg[3] = {100, -200, 20000};
    for (int i = 0; i < 3; i++) {
        r.in.gyro[0][i] = lg[i];
        r.in.gyro[1][i] = rg[i];
        r.in.accel[0][i] = (int16_t)(1000 + i);
        r.in.accel[1][i] = (int16_t)(2000 + i);
    }
    step(&r, 1000);
    for (int i = 0; i < 3; i++) {
        CHECK_EQ(r.out.gyro[i], rg[i]);
        CHECK_EQ(r.out.accel[i], 2000 + i);
    }

    // Scale, invert, clamp; and the left controller as the source.
    load(&r, "gyro left scale=2.0 invert_yaw=1");
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[0], 22);
    CHECK_EQ(r.out.gyro[1], -44);
    CHECK_EQ(r.out.gyro[2], 66);
    CHECK_EQ(r.out.accel[0], 1000);
    load(&r, "gyro right scale=2.0 invert_roll=1");
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[1], -400);
    CHECK_EQ(r.out.gyro[2], -32767);    // 40000 clamped, then inverted

    // The source half has no motion data: still and flat again.
    r.in.motion = INPUT_SIDE_LEFT;
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[2], 0);
    CHECK_EQ(r.out.accel[0], 0);
    CHECK_EQ(r.out.accel[1], PAD_ACCEL_PER_G);
    r.in.motion = INPUT_SIDE_LEFT | INPUT_SIDE_RIGHT;

    // A held gyro_off stops the rotation (also from the shift layer) but
    // keeps the accelerometer; releasing it brings the gyro back.
    load(&r, "bind r_grip_click action.gyro_off\nbind view action.shift\nshift bind a action.gyro_off");
    press(&r, IN_R_GRIP_CLICK);
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[0], 0);
    CHECK_EQ(r.out.gyro[1], 0);
    CHECK_EQ(r.out.gyro[2], 0);
    CHECK_EQ(r.out.accel[1], 2001);
    CHECK_EQ(r.out.buttons, 0);         // the action sends no button
    release(&r, IN_R_GRIP_CLICK);
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[1], -200);
    press(&r, IN_VIEW);
    press(&r, IN_A);
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[1], 0);
    release(&r, IN_A);
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[1], -200);
    release(&r, IN_VIEW);

    // Source off: nothing moves.
    load(&r, "gyro off");
    step(&r, 1000);
    CHECK_EQ(r.out.gyro[2], 0);
    CHECK_EQ(r.out.accel[1], PAD_ACCEL_PER_G);
}

static void test_gyro_text(void)
{
    remap_profile_t p;
    remap_profile_default(&p);
    char err[128];
    CHECK_EQ(remap_parse_line(&p, "gyro left scale=1.5 invert_pitch=1 invert_roll=yes", err, sizeof(err)), 0);
    CHECK_EQ(p.gyro.source, GYRO_SRC_LEFT);
    CHECK_EQ(p.gyro.scale_pct, 150);
    CHECK_EQ(p.gyro.invert, 1 | 4);
    CHECK_EQ(remap_parse_line(&p, "gyro invert_pitch=0", err, sizeof(err)), 0);   // partial edit
    CHECK_EQ(p.gyro.invert, 4);
    CHECK_EQ(p.gyro.source, GYRO_SRC_LEFT);

    static char t[4096];
    CHECK(remap_to_text(&p, t, sizeof(t)) > 0);
    CHECK(strstr(t, "gyro source=left scale=1.50 invert_pitch=0 invert_yaw=0 invert_roll=1\n") != NULL);
    remap_profile_t q;
    CHECK_EQ(remap_from_text(&q, t, err, sizeof(err)), 0);
    CHECK(memcmp(&p, &q, sizeof(p)) == 0);

    const remap_profile_t before = p;
    CHECK_EQ(remap_parse_line(&p, "gyro sideways", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "gyro scale=5", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "gyro scale=0.05", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "gyro invert_up=1", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "gyro right left", err, sizeof(err)), -1);
    CHECK_EQ(remap_parse_line(&p, "shift gyro left", err, sizeof(err)), -1);
    CHECK(strstr(err, "whole profile") != NULL);
    CHECK(memcmp(&p, &before, sizeof(p)) == 0);

    // A profile saved before gyro existed gets the default.
    CHECK_EQ(remap_from_text(&q, "name Old\nbind a pad.b\n", err, sizeof(err)), 0);
    CHECK_EQ(q.gyro.source, GYRO_SRC_RIGHT);
    CHECK_EQ(q.gyro.scale_pct, 100);

    remap_target_t tgt;
    CHECK_EQ(remap_target_parse("action.gyro_off", &tgt), 0);
    CHECK_EQ(tgt.kind, TGT_ACTION);
    CHECK_EQ(tgt.arg, ACT_GYRO_OFF);
}

int main(void)
{
    test_default_buttons();
    test_shift_tap_sends_home();
    test_shift_layer_actions();
    test_shift_chord_same_report();
    test_sticks();
    test_triggers();
    test_keys_and_axis_targets();
    test_text_round_trip();
    test_parse_errors();
    test_shift_inherit();
    test_target_names();
    test_hat();
    test_gyro();
    test_gyro_text();
    if (s_failures) {
        fprintf(stderr, "%d of %d checks failed\n", s_failures, s_checks);
        return 1;
    }
    printf("all %d checks passed\n", s_checks);
    return 0;
}
