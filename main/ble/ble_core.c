#include "ble/ble_core.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

void ble_store_config_init(void);

static const char *TAG = "ble";

#define MAX_SYNC_FNS 4

static ble_core_sync_fn s_sync_fns[MAX_SYNC_FNS];
static int s_sync_count;
static uint8_t s_own_addr_type;
static volatile bool s_ready;
static bool s_initialized;

static void on_reset(int reason)
{
    s_ready = false;
    ESP_LOGW(TAG, "host reset, reason %d", reason);
}

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "no usable Bluetooth address (%d)", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "address type error %d", rc);
        return;
    }
    uint8_t a[6] = {0};
    ble_hs_id_copy_addr(s_own_addr_type, a, NULL);
    ESP_LOGI(TAG, "Bluetooth ready, dongle address %02x:%02x:%02x:%02x:%02x:%02x", a[5], a[4], a[3], a[2], a[1],
             a[0]);
    s_ready = true;
    for (int i = 0; i < s_sync_count; i++) {
        s_sync_fns[i]();
    }
}

static void host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_core_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    const esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    // "Just Works" pairing with bonding and LE Secure Connections: neither side
    // has a screen or keypad.
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    s_initialized = true;
    return ESP_OK;
}

void ble_core_on_sync(ble_core_sync_fn fn)
{
    if (s_sync_count < MAX_SYNC_FNS) {
        s_sync_fns[s_sync_count++] = fn;
    }
}

esp_err_t ble_core_start(const char *device_name)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    ble_svc_gap_device_name_set(device_name);
    ble_store_config_init();
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

bool ble_core_ready(void)
{
    return s_ready;
}

bool ble_core_initialized(void)
{
    return s_initialized;
}

uint8_t ble_core_own_addr_type(void)
{
    return s_own_addr_type;
}

int ble_core_repeat_pairing(const struct ble_gap_event *event)
{
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
        ble_store_util_delete_peer(&desc.peer_id_addr);
    }
    return BLE_GAP_REPEAT_PAIRING_RETRY;
}

char *ble_addr_to_str(const ble_addr_t *addr, char *buf)
{
    const uint8_t *v = addr->val;
    snprintf(buf, 18, "%02x:%02x:%02x:%02x:%02x:%02x", v[5], v[4], v[3], v[2], v[1], v[0]);
    return buf;
}

int ble_addr_from_str(const char *s, ble_addr_t *out)
{
    unsigned b[6];
    char kind = 0;
    const int n = sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x/%c", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &kind);
    if (n < 6) {
        return -1;
    }
    for (int i = 0; i < 6; i++) {
        out->val[5 - i] = (uint8_t)b[i];
    }
    out->type = (kind == 'r' || kind == 'R') ? BLE_ADDR_RANDOM : BLE_ADDR_PUBLIC;
    return 0;
}
