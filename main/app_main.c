// Frame Dongle: ESP32-S3 firmware that receives controller input (Bluetooth LE
// or a co-radio), remaps it with live-editable profiles, and presents it to a
// host as a USB gamepad, a USB Xbox 360 controller or a Bluetooth gamepad.
//
// Startup order matters for Bluetooth: NimBLE is initialised first, then the
// output and link register their services and callbacks, then the host starts.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "ble/ble_core.h"
#include "config/config_mode.h"
#include "config/serial_cli.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "input/link.h"
#include "nvs_flash.h"
#include "output/output.h"
#include "pipeline.h"
#include "remap/profiles.h"
#include "remap/remap.h"
#include "sdkconfig.h"
#include "settings.h"
#include "util/status_led.h"

// The DualSense Edge's own Bluetooth name, if NimBLE's name limit allows it
// (sdkconfig.defaults raises it to 40; an older sdkconfig may still say 31).
#if CONFIG_BT_NIMBLE_GAP_DEVICE_NAME_MAX_LEN >= 34
#define DS_BLE_NAME "DualSense Edge Wireless Controller"
#else
#define DS_BLE_NAME "DualSense Edge"
#endif

static const char *TAG = "app";

static QueueHandle_t s_actions;
static volatile int64_t s_reboot_at;
static bool s_error;

// Survives esp_restart(): brings the hotspot back after a restart requested
// from the web page, so changing the output mode does not lose the page.
#define BOOT_FLAG_HOTSPOT 0x484F5453u   // "HOTS"
static RTC_NOINIT_ATTR uint32_t s_boot_flag;

// After such a restart, the hotspot waits until the controllers are back (at
// most this long): new Bluetooth connections start unreliably while a phone
// or laptop is busy on the hotspot.
#define HOTSPOT_WAIT_US (10 * 1000000LL)
static int64_t s_hotspot_at;

void app_post_actions(uint32_t actions)
{
    if (s_actions) xQueueSend(s_actions, &actions, 0);
}

void app_request_reboot(int delay_ms)
{
    s_reboot_at = esp_timer_get_time() + (int64_t)delay_ms * 1000;
}

void app_factory_reset(void)
{
    ESP_LOGW(TAG, "factory reset: erasing settings, profiles and pairings");
    link_stop();
    nvs_flash_erase();
    esp_restart();
}

static void on_button(void)
{
    app_post_actions(1u << ACT_HOTSPOT);
}

static void handle_actions(uint32_t a)
{
    if (a & (1u << ACT_PROFILE_NEXT)) {
        const int i = profiles_step(+1);
        status_led_blink(0, 120, 255, i + 1);   // slot i: i + 1 blue blinks
    }
    if (a & (1u << ACT_PROFILE_PREV)) {
        const int i = profiles_step(-1);
        status_led_blink(0, 120, 255, i + 1);
    }
    if (a & (1u << ACT_HOTSPOT)) {
        config_mode_toggle();
    }
    if ((a & APP_ACT_HOTSPOT_OFF) && config_mode_active()) {
        vTaskDelay(pdMS_TO_TICKS(300));   // let the web page receive its answer
        config_mode_stop();
    }
}

static void update_led(void)
{
    if (s_error) {
        status_led_set(LED_ERROR);
    } else if (link_active() == LINK_PROBE) {
        status_led_set(LED_PROBE);
    } else if (!link_connected()) {
        status_led_set(LED_NO_CONTROLLER);
    } else if (!output_connected()) {
        status_led_set(LED_NO_HOST);
    } else {
        status_led_set(LED_READY);
    }
}

static void print_banner(const settings_t *s)
{
    printf("\n"
           "=== Frame Dongle %s ===\n"
           "controller link: %s   output: %s%s\n"
           "Type `help` for commands. Press BOOT (or hold left Steam + Menu) for the Wi-Fi\n"
           "config page: hotspot \"%s\", then http://192.168.4.1\n",
           DONGLE_FW_VERSION, link_kind_name(s->link),
           s->link == LINK_PROBE ? "off (probe mode)" : output_mode_name(s->output_mode),
           s->keyboard && s->link != LINK_PROBE && output_mode_has_keyboard(s->output_mode) ? " + keyboard" : "",
           s->ap_ssid);
    if (s->link == LINK_PROBE) {
        printf("PROBE MODE: turn the Steam Frame Controllers on and watch for new devices.\n"
               "`scan` lists everything, `explore <address>` dumps one device.\n"
               "To use the Frame controllers: `link frame`.\n"
               "To check the USB or Bluetooth output with no controller: `link test`.\n");
    } else if (s->link == LINK_FRAME) {
        printf("Turn the Steam Frame headset off and wake both controllers; the dongle finds\n"
               "them by itself. `frame` shows them, `frame live` prints what they send.\n");
    }
    printf("\n");
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    status_led_init();
    status_led_set(LED_BOOT);
    ESP_ERROR_CHECK(settings_init());
    ESP_ERROR_CHECK(profiles_init());

    const settings_t *s = settings_get();
    const link_kind_t link = (link_kind_t)s->link;
    const bool probe = link == LINK_PROBE;
    const bool ble_out = !probe && (s->output_mode == OUTPUT_BLE_HID || s->output_mode == OUTPUT_BLE_DUALSENSE);
    const bool use_ble = link_needs_ble(link) || ble_out;

    s_actions = xQueueCreate(8, sizeof(uint32_t));

    if (use_ble && ble_core_init() != ESP_OK) {
        s_error = true;
    }
    // Probe mode leaves USB alone, so the native USB port keeps showing the log.
    if (!probe && output_init((output_mode_t)s->output_mode, s->keyboard) != ESP_OK) {
        s_error = true;
    }
    if (link_init(link) != ESP_OK) {
        s_error = true;
    }
    pipeline_start(app_post_actions);
    if (!probe && output_enabled() && output_start() != ESP_OK) {
        s_error = true;
    }
    if (use_ble && ble_core_initialized()) {
        const bool ds = ble_out && s->output_mode == OUTPUT_BLE_DUALSENSE;
        ble_core_start(ds ? DS_BLE_NAME : CONFIG_DONGLE_BLE_NAME);
    }
    config_mode_init(on_button);
    const bool reopen_hotspot = esp_reset_reason() == ESP_RST_SW && s_boot_flag == BOOT_FLAG_HOTSPOT;
    s_boot_flag = 0;
    if (reopen_hotspot) {
        if (link_needs_ble(link) && !probe) {
            s_hotspot_at = esp_timer_get_time() + HOTSPOT_WAIT_US;
            ESP_LOGI(TAG, "the hotspot comes back once the controllers reconnect (10 s at most)");
        } else {
            config_mode_start();
        }
    }
    print_banner(s);
    serial_cli_start();

    for (;;) {
        uint32_t a;
        if (xQueueReceive(s_actions, &a, pdMS_TO_TICKS(200)) == pdTRUE) {
            handle_actions(a);
        }
        update_led();
        if (s_hotspot_at && (link_settled() || esp_timer_get_time() >= s_hotspot_at)) {
            s_hotspot_at = 0;
            if (!config_mode_active()) config_mode_start();
        }
        if (s_reboot_at && esp_timer_get_time() >= s_reboot_at) {
            profiles_flush();
            s_boot_flag = (config_mode_active() || s_hotspot_at) ? BOOT_FLAG_HOTSPOT : 0;
            // The controllers go back to advertising now, instead of after
            // their link times out, so they reconnect as soon as the dongle is up.
            link_stop();
            ESP_LOGI(TAG, "restarting");
            vTaskDelay(pdMS_TO_TICKS(50));
            esp_restart();
        }
    }
}
