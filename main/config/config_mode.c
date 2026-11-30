#include "config/config_mode.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_coexist.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "settings.h"
#include "util/status_led.h"

static const char *TAG = "hotspot";

#define AP_CHANNEL 11   // clear of Bluetooth LE advertising channels 37-39

static bool s_wifi_ready;
static volatile bool s_active;
static volatile int s_clients;
static volatile int64_t s_last_activity;
static esp_timer_handle_t s_idle_timer;
static config_button_fn s_on_press;

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == WIFI_EVENT_AP_STACONNECTED) {
        s_clients++;
        config_mode_touch();
        ESP_LOGI(TAG, "device joined the hotspot, open http://192.168.4.1");
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (s_clients > 0) s_clients--;
    }
}

static void idle_check(void *arg)
{
    (void)arg;
    const uint8_t minutes = settings_get()->ap_timeout_min;
    if (!s_active || minutes == 0) return;
    if (esp_timer_get_time() - s_last_activity > (int64_t)minutes * 60 * 1000000) {
        ESP_LOGI(TAG, "no activity for %u min: hotspot off", minutes);
        config_mode_stop();
    }
}

static esp_err_t wifi_setup(void)
{
    if (s_wifi_ready) return ESP_OK;
    esp_netif_create_default_wifi_ap();
    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) return err;
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
    const esp_timer_create_args_t targs = {.callback = idle_check, .name = "hotspot_idle"};
    esp_timer_create(&targs, &s_idle_timer);
    s_wifi_ready = true;
    return ESP_OK;
}

esp_err_t config_mode_start(void)
{
    if (s_active) return ESP_OK;
    esp_err_t err = wifi_setup();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed: %s", esp_err_to_name(err));
        return err;
    }
    const settings_t *s = settings_get();
    wifi_config_t wc = {0};
    const size_t ssid_len = strnlen(s->ap_ssid, sizeof(wc.ap.ssid));
    memcpy(wc.ap.ssid, s->ap_ssid, ssid_len);
    wc.ap.ssid_len = (uint8_t)ssid_len;
    snprintf((char *)wc.ap.password, sizeof(wc.ap.password), "%s", s->ap_pass);
    wc.ap.channel = AP_CHANNEL;
    wc.ap.max_connection = 2;
    wc.ap.authmode = strlen(s->ap_pass) >= 8 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.ap.pmf_cfg.required = false;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wc));
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(err));
        return err;
    }
    // The controllers' Bluetooth traffic keeps priority over the web page.
    esp_coex_preference_set(ESP_COEX_PREFER_BT);
    web_api_start();
    dns_hijack_start();
    s_active = true;
    s_clients = 0;
    config_mode_touch();
    esp_timer_start_periodic(s_idle_timer, 15 * 1000000);
    status_led_hotspot(true);
    ESP_LOGI(TAG, "hotspot ON: join \"%s\" (password \"%s\"), then open http://192.168.4.1", s->ap_ssid,
             s->ap_pass[0] ? s->ap_pass : "none");
    return ESP_OK;
}

void config_mode_stop(void)
{
    if (!s_active) return;
    s_active = false;
    esp_timer_stop(s_idle_timer);
    dns_hijack_stop();
    web_api_stop();
    esp_wifi_stop();
    status_led_hotspot(false);
    ESP_LOGI(TAG, "hotspot OFF");
}

void config_mode_toggle(void)
{
    if (s_active) config_mode_stop();
    else config_mode_start();
}

bool config_mode_active(void)
{
    return s_active;
}

int config_mode_clients(void)
{
    return s_clients;
}

void config_mode_touch(void)
{
    s_last_activity = esp_timer_get_time();
}

static void button_task(void *arg)
{
    (void)arg;
    const int pin = CONFIG_DONGLE_BUTTON_GPIO;
    int held_ms = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20));
        if (gpio_get_level(pin) == 0) {
            held_ms += 20;
        } else {
            if (held_ms >= 40 && s_on_press) s_on_press();   // debounced press, fires on release
            held_ms = 0;
        }
    }
}

void config_mode_init(config_button_fn on_press)
{
    s_on_press = on_press;
#if CONFIG_DONGLE_BUTTON_GPIO >= 0
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << CONFIG_DONGLE_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    xTaskCreate(button_task, "button", 2048, NULL, 3, NULL);
#endif
}
