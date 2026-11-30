#include "util/status_led.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if CONFIG_DONGLE_LED_WS2812
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#endif

static const char *TAG = "led";

#define TICK_MS 50

static volatile led_state_t s_state = LED_BOOT;
static volatile bool s_hotspot;
static volatile int s_blinks;
static volatile uint8_t s_blink_rgb[3];
static bool s_ok;

#if CONFIG_DONGLE_LED_WS2812
static rmt_channel_handle_t s_chan;
static rmt_encoder_handle_t s_enc;
#endif

static void write_rgb(uint8_t r, uint8_t g, uint8_t b)
{
#if CONFIG_DONGLE_LED_WS2812
    const uint32_t k = CONFIG_DONGLE_LED_BRIGHTNESS;
    const uint8_t grb[3] = {(uint8_t)(g * k / 255), (uint8_t)(r * k / 255), (uint8_t)(b * k / 255)};
    const rmt_transmit_config_t tc = {.loop_count = 0};
    rmt_transmit(s_chan, s_enc, grb, sizeof(grb), &tc);
    rmt_tx_wait_all_done(s_chan, 10);
#else
    gpio_set_level(CONFIG_DONGLE_LED_GPIO, (r | g | b) ? 1 : 0);
#endif
}

static void led_task(void *arg)
{
    (void)arg;
    uint32_t t = 0;
    uint32_t last = 0xFFFFFFFF;
    for (;;) {
        uint8_t r = 0, g = 0, b = 0;
        const bool slow_on = (t % 20) < 10;    // 1 Hz
        const bool fast_on = (t % 6) < 3;      // ~3 Hz
        if (s_blinks > 0) {
            // Feedback blinks take over: 150 ms on, 150 ms off.
            const int phase = (int)(t % 6);
            if (phase < 3) {
                r = s_blink_rgb[0];
                g = s_blink_rgb[1];
                b = s_blink_rgb[2];
            }
            if (phase == 5) s_blinks--;
        } else {
            switch (s_state) {
            case LED_BOOT: r = g = b = 255; break;
            case LED_PROBE: if ((t % 40) < 30) { g = 255; b = 255; } break;
            case LED_NO_CONTROLLER: if (slow_on) b = 255; break;
            case LED_NO_HOST: if (slow_on) { r = 255; g = 160; } break;
            case LED_READY: g = 255; break;
            case LED_ERROR: if (fast_on) r = 255; break;
            }
            // Hotspot: a purple flash every 2 seconds.
            if (s_hotspot && (t % 40) >= 36) {
                r = 200;
                g = 0;
                b = 255;
            }
        }
        const uint32_t rgb = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
        if (rgb != last) {
            write_rgb(r, g, b);
            last = rgb;
        }
        t++;
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}

void status_led_init(void)
{
#if CONFIG_DONGLE_LED_GPIO < 0
    return;
#else
#if CONFIG_DONGLE_LED_WS2812
    const rmt_tx_channel_config_t cfg = {
        .gpio_num = CONFIG_DONGLE_LED_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,   // 0.1 us per tick
        .mem_block_symbols = 48,
        .trans_queue_depth = 2,
    };
    if (rmt_new_tx_channel(&cfg, &s_chan) != ESP_OK) {
        ESP_LOGW(TAG, "no RMT channel for the LED");
        return;
    }
    // WS2812 timing: 0 = 0.3 us high + 0.9 us low, 1 = 0.9 us high + 0.3 us low.
    const rmt_bytes_encoder_config_t enc = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
        .bit1 = {.level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3},
        .flags.msb_first = 1,
    };
    if (rmt_new_bytes_encoder(&enc, &s_enc) != ESP_OK || rmt_enable(s_chan) != ESP_OK) {
        ESP_LOGW(TAG, "LED encoder setup failed");
        return;
    }
#else
    gpio_reset_pin(CONFIG_DONGLE_LED_GPIO);
    gpio_set_direction(CONFIG_DONGLE_LED_GPIO, GPIO_MODE_OUTPUT);
#endif
    s_ok = true;
    xTaskCreate(led_task, "led", 2560, NULL, 2, NULL);
#endif
}

void status_led_set(led_state_t state)
{
    s_state = state;
}

void status_led_hotspot(bool on)
{
    s_hotspot = on;
}

void status_led_blink(uint8_t r, uint8_t g, uint8_t b, int times)
{
    if (!s_ok) return;
    s_blink_rgb[0] = r;
    s_blink_rgb[1] = g;
    s_blink_rgb[2] = b;
    s_blinks = times;
}
