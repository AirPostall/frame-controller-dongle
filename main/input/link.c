#include "input/link.h"

#include <stdio.h>

#include "esp_log.h"

static const char *TAG = "link";

static const link_driver_t *const DRIVERS[LINK_KIND_COUNT] = {
    [LINK_PROBE] = &link_probe,
    [LINK_BLE_GAMEPAD] = &link_ble_gamepad,
    [LINK_FRAME] = &link_frame,
    [LINK_CORADIO] = &link_coradio,
    [LINK_TEST] = &link_test,
};

static const link_driver_t *s_drv;
static link_kind_t s_kind;

bool link_needs_ble(link_kind_t kind)
{
    return kind < LINK_KIND_COUNT && DRIVERS[kind]->needs_ble;
}

esp_err_t link_init(link_kind_t kind)
{
    if (kind >= LINK_KIND_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    s_kind = kind;
    s_drv = DRIVERS[kind];
    ESP_LOGI(TAG, "controller link: %s", s_drv->name);
    const esp_err_t err = s_drv->init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "link init failed: %s", esp_err_to_name(err));
    }
    return err;
}

link_kind_t link_active(void)
{
    return s_kind;
}

bool link_connected(void)
{
    return s_drv && s_drv->connected();
}

bool link_settled(void)
{
    if (!s_drv) return false;
    return s_drv->settled ? s_drv->settled() : s_drv->connected();
}

void link_stop(void)
{
    if (s_drv && s_drv->stop) s_drv->stop();
}

void link_status(char *buf, size_t len)
{
    if (!s_drv) {
        snprintf(buf, len, "not started");
        return;
    }
    s_drv->status(buf, len);
}
