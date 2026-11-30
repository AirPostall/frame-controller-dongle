#include "ble/gattc_sync.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define OP_TIMEOUT_MS 6000

// One operation at a time. The op number guards against a late callback from
// a timed-out operation writing into the next one's buffers.
static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_done;
static struct {
    uint32_t op;
    int status;
    void *out;
    int max;
    int n;
    uint16_t len;
} s_ctx;

void gs_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        s_done = xSemaphoreCreateBinary();
    }
}

static uint32_t begin(void *out, int max)
{
    gs_init();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    xSemaphoreTake(s_done, 0);   // drop a stale completion
    s_ctx.op++;
    s_ctx.status = 0;
    s_ctx.out = out;
    s_ctx.max = max;
    s_ctx.n = 0;
    s_ctx.len = 0;
    return s_ctx.op;
}

static int finish(int rc, int *n)
{
    if (rc == 0) {
        if (xSemaphoreTake(s_done, pdMS_TO_TICKS(OP_TIMEOUT_MS)) != pdTRUE) {
            rc = BLE_HS_ETIMEOUT;
            s_ctx.op++;   // ignore whatever arrives later
        } else {
            rc = s_ctx.status;
        }
    }
    if (n) {
        *n = s_ctx.n;
    }
    xSemaphoreGive(s_lock);
    return rc;
}

static bool current(void *arg)
{
    return (uint32_t)(uintptr_t)arg == s_ctx.op;
}

static void complete(const struct ble_gatt_error *err)
{
    s_ctx.status = (err->status == BLE_HS_EDONE) ? 0 : err->status;
    xSemaphoreGive(s_done);
}

static int svc_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    (void)conn;
    if (!current(arg)) return 0;
    if (err->status == 0 && svc) {
        if (s_ctx.n < s_ctx.max) {
            gs_svc_t *o = &((gs_svc_t *)s_ctx.out)[s_ctx.n++];
            o->start = svc->start_handle;
            o->end = svc->end_handle;
            o->uuid = svc->uuid;
        }
        return 0;
    }
    complete(err);
    return 0;
}

int gs_disc_svcs(uint16_t conn, gs_svc_t *out, int max, int *n)
{
    const uint32_t op = begin(out, max);
    return finish(ble_gattc_disc_all_svcs(conn, svc_cb, (void *)(uintptr_t)op), n);
}

static int chr_cb(uint16_t conn, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    (void)conn;
    if (!current(arg)) return 0;
    if (err->status == 0 && chr) {
        if (s_ctx.n < s_ctx.max) {
            gs_chr_t *o = &((gs_chr_t *)s_ctx.out)[s_ctx.n++];
            o->def_handle = chr->def_handle;
            o->val_handle = chr->val_handle;
            o->properties = chr->properties;
            o->uuid = chr->uuid;
        }
        return 0;
    }
    complete(err);
    return 0;
}

int gs_disc_chrs(uint16_t conn, uint16_t start, uint16_t end, gs_chr_t *out, int max, int *n)
{
    const uint32_t op = begin(out, max);
    return finish(ble_gattc_disc_all_chrs(conn, start, end, chr_cb, (void *)(uintptr_t)op), n);
}

static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)conn;
    (void)chr_val_handle;
    if (!current(arg)) return 0;
    if (err->status == 0 && dsc) {
        if (s_ctx.n < s_ctx.max) {
            gs_dsc_t *o = &((gs_dsc_t *)s_ctx.out)[s_ctx.n++];
            o->handle = dsc->handle;
            o->uuid = dsc->uuid;
        }
        return 0;
    }
    complete(err);
    return 0;
}

int gs_disc_dscs(uint16_t conn, uint16_t start, uint16_t end, gs_dsc_t *out, int max, int *n)
{
    // start is the characteristic's value handle; descriptors follow it up to end.
    if (start >= end) {
        if (n) *n = 0;
        return 0;
    }
    const uint32_t op = begin(out, max);
    return finish(ble_gattc_disc_all_dscs(conn, start, end, dsc_cb, (void *)(uintptr_t)op), n);
}

static int read_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    if (!current(arg)) return 0;
    if (err->status == 0 && attr) {
        const uint16_t chunk = OS_MBUF_PKTLEN(attr->om);
        uint16_t room = (uint16_t)(s_ctx.max - s_ctx.len);
        const uint16_t take = chunk < room ? chunk : room;
        if (take) {
            os_mbuf_copydata(attr->om, 0, take, (uint8_t *)s_ctx.out + s_ctx.len);
            s_ctx.len = (uint16_t)(s_ctx.len + take);
        }
        return 0;
    }
    complete(err);
    return 0;
}

int gs_read(uint16_t conn, uint16_t handle, uint8_t *buf, uint16_t max, uint16_t *len)
{
    const uint32_t op = begin(buf, max);
    const int rc = finish(ble_gattc_read_long(conn, handle, 0, read_cb, (void *)(uintptr_t)op), NULL);
    if (len) {
        *len = s_ctx.len;
    }
    return rc;
}

static int write_cb(uint16_t conn, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    (void)attr;
    if (!current(arg)) return 0;
    s_ctx.status = err->status;
    xSemaphoreGive(s_done);
    return 0;
}

int gs_write(uint16_t conn, uint16_t handle, const void *data, uint16_t len)
{
    const uint32_t op = begin(NULL, 0);
    return finish(ble_gattc_write_flat(conn, handle, data, len, write_cb, (void *)(uintptr_t)op), NULL);
}

static int mtu_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg)
{
    (void)conn;
    (void)mtu;
    if (!current(arg)) return 0;
    s_ctx.status = err->status;
    xSemaphoreGive(s_done);
    return 0;
}

int gs_exchange_mtu(uint16_t conn)
{
    const uint32_t op = begin(NULL, 0);
    return finish(ble_gattc_exchange_mtu(conn, mtu_cb, (void *)(uintptr_t)op), NULL);
}

uint16_t gs_uuid16(const ble_uuid_any_t *u)
{
    return u->u.type == BLE_UUID_TYPE_16 ? u->u16.value : 0;
}
