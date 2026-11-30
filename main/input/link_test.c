// Test pattern: a fake controller, so the outputs and the remapping can be
// checked with no controller at all (`link test`, then open a gamepad tester
// on the host). Both sticks circle, the triggers ramp up and down, the
// buttons take turns, and in the DualSense modes the gyro sways the pad left
// and right. It goes through the remap engine like real input, so binding
// changes show up in the pattern too.
#include <math.h>
#include <stdio.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "input/input_state.h"
#include "input/link.h"

#define PERIOD_MS 10           // 100 packets per second, like a fast controller
#define STICK_TURN_S 4.0f      // one stick revolution
#define TRIGGER_CYCLE_S 3.0f   // trigger: full pull and back
#define BUTTON_STEP_S 0.4f     // each button is held this long
#define SWAY_CYCLE_S 2.0f      // gyro: turn left, then right
#define SWAY_DPS 90.0f         // peak turn rate, degrees per second

static volatile uint32_t s_packets;

static void test_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        // 264 s is a multiple of every period below, so the pattern wraps
        // seamlessly and the float math never loses precision.
        const float t = (float)((esp_timer_get_time() / 1000) % 264000) / 1000.0f;
        input_state_t st = {0};
        st.connected = INPUT_SIDE_LEFT | INPUT_SIDE_RIGHT;

        const float a = t * 2.0f * (float)M_PI / STICK_TURN_S;
        st.axis[IN_AX_LX] = (int16_t)lrintf(cosf(a) * INPUT_AXIS_MAX);
        st.axis[IN_AX_LY] = (int16_t)lrintf(sinf(a) * INPUT_AXIS_MAX);
        st.axis[IN_AX_RX] = (int16_t)lrintf(cosf(-a) * INPUT_AXIS_MAX * 0.5f);
        st.axis[IN_AX_RY] = (int16_t)lrintf(sinf(-a) * INPUT_AXIS_MAX * 0.5f);

        const float ramp = fabsf(fmodf(t, TRIGGER_CYCLE_S) / (TRIGGER_CYCLE_S / 2.0f) - 1.0f);   // 1 -> 0 -> 1
        st.axis[IN_AX_LT] = (int16_t)lrintf((1.0f - ramp) * INPUT_AXIS_MAX);
        st.axis[IN_AX_RT] = (int16_t)lrintf(ramp * INPUT_AXIS_MAX);

        // One button at a time. The Steam buttons are skipped: on a PC they
        // open the Steam or Xbox overlay.
        int b = (int)(t / BUTTON_STEP_S) % (IN_BUTTON_COUNT - 2);
        if (b >= IN_L_STEAM) b += 2;
        st.buttons = INPUT_BIT(b);

        // Motion: both halves lie flat and turn left and right (yaw); the
        // left half also tilts its far edge up and down (pitch) half as fast.
        const float sway = t * 2.0f * (float)M_PI / SWAY_CYCLE_S;
        for (int side = 0; side < 2; side++) {
            st.gyro[side][1] = (int16_t)lrintf(sinf(sway) * SWAY_DPS * INPUT_GYRO_PER_DPS);
            st.accel[side][1] = INPUT_ACCEL_PER_G;
        }
        st.gyro[0][0] = (int16_t)lrintf(cosf(sway) * SWAY_DPS * 0.5f * INPUT_GYRO_PER_DPS);
        st.motion = INPUT_SIDE_LEFT | INPUT_SIDE_RIGHT;

        input_publish(&st);
        s_packets++;
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(PERIOD_MS));
    }
}

static esp_err_t test_init(void)
{
    return xTaskCreatePinnedToCore(test_task, "test_pad", 3072, NULL, 5, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

static bool test_connected(void)
{
    return true;
}

static void test_status(char *buf, size_t len)
{
    snprintf(buf, len, "test pattern: sticks circle, triggers ramp, buttons take turns, gyro sways (%lu packets)",
             (unsigned long)s_packets);
}

const link_driver_t link_test = {
    .name = "test",
    .needs_ble = false,
    .init = test_init,
    .connected = test_connected,
    .status = test_status,
};
