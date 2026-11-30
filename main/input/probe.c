// Probe mode: lists every Bluetooth LE device nearby and can connect to one to
// dump its GATT services and live notifications. This answers the first open
// question of the project: do the Steam Frame Controllers speak Bluetooth LE
// at all, and if so, what do their reports look like?
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble/ble_core.h"
#include "ble/gattc_sync.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "input/link.h"

static const char *TAG = "probe";

#define MAX_DEVICES 64

typedef struct {
    ble_addr_t addr;
    int8_t rssi;
    char name[30];
    uint16_t appearance;
    uint16_t company;
    uint16_t uuid16[4];
    ble_uuid128_t uuid128;    // first 128-bit service UUID advertised
    uint8_t mfg[10];          // manufacturer data after the company ID
    uint8_t mfg_len;
    uint8_t n_uuid16;
    uint8_t n_uuid128;
    uint8_t has_company : 1;
    uint8_t hid : 1;
    uint8_t interesting : 1;
    uint8_t connectable : 1;
    uint32_t seen;
    int64_t last_us;
} probe_dev_t;

static probe_dev_t s_dev[MAX_DEVICES];
static int s_ndev;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_paused;
static volatile uint32_t s_adv_count;

// Explore session
static SemaphoreHandle_t s_evt;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile int s_conn_status;
static volatile int s_enc_status;

static void start_scan(void);

static bool contains_ci(const char *hay, const char *needle)
{
    const size_t n = strlen(needle);
    for (; *hay; hay++) {
        if (strncasecmp(hay, needle, n) == 0) return true;
    }
    return false;
}

static bool looks_interesting(const char *name)
{
    return contains_ci(name, "steam") || contains_ci(name, "valve") || contains_ci(name, "frame") ||
           contains_ci(name, "roy");
}

static const char *appearance_name(uint16_t a)
{
    switch (a) {
    case 0x03C0: return "HID";
    case 0x03C1: return "keyboard";
    case 0x03C2: return "mouse";
    case 0x03C3: return "joystick";
    case 0x03C4: return "gamepad";
    default: return NULL;
    }
}

static void hex(const uint8_t *d, int n, char *out, size_t len)
{
    size_t p = 0;
    for (int i = 0; i < n && p + 3 < len; i++) {
        p += (size_t)snprintf(out + p, len - p, "%02x ", d[i]);
    }
    if (p > 0) out[p - 1] = '\0';
    else out[0] = '\0';
}

// snprintf at buf + n that never runs past the end; returns the new length.
static int append(char *buf, size_t len, int n, const char *fmt, ...)
{
    if (n < 0 || (size_t)n >= len) return n;
    va_list ap;
    va_start(ap, fmt);
    const int k = vsnprintf(buf + n, len - (size_t)n, fmt, ap);
    va_end(ap);
    if (k < 0) return n;
    return (size_t)(n + k) >= len ? (int)len - 1 : n + k;
}

static void describe(const probe_dev_t *d, char *buf, size_t len)
{
    char addr[18];
    buf[0] = '\0';
    int n = append(buf, len, 0, "%s/%c rssi %d", ble_addr_to_str(&d->addr, addr),
                   d->addr.type == BLE_ADDR_PUBLIC ? 'p' : 'r', d->rssi);
    if (d->name[0]) n = append(buf, len, n, " \"%s\"", d->name);
    if (d->appearance) {
        const char *an = appearance_name(d->appearance);
        n = an ? append(buf, len, n, " %s", an) : append(buf, len, n, " appearance 0x%04x", d->appearance);
    }
    if (d->hid) n = append(buf, len, n, " HID-service");
    if (d->has_company) {
        n = append(buf, len, n, " company 0x%04x", d->company);
        if (d->mfg_len) {
            char h[3 * sizeof(d->mfg) + 1];
            hex(d->mfg, d->mfg_len, h, sizeof(h));
            n = append(buf, len, n, " data %s", h);
        }
    }
    for (int i = 0; i < d->n_uuid16; i++) {
        if (d->uuid16[i] != 0x1812) n = append(buf, len, n, " svc 0x%04x", d->uuid16[i]);
    }
    if (d->n_uuid128) {
        char u[BLE_UUID_STR_LEN];
        n = append(buf, len, n, " svc %s", ble_uuid_to_str(&d->uuid128.u, u));
        if (d->n_uuid128 > 1) n = append(buf, len, n, " +%u", (unsigned)(d->n_uuid128 - 1));
    }
    if (!d->connectable) append(buf, len, n, " (not connectable)");
}

static void handle_adv(const struct ble_gap_disc_desc *disc)
{
    struct ble_hs_adv_fields f;
    if (ble_hs_adv_parse_fields(&f, disc->data, disc->length_data) != 0) {
        memset(&f, 0, sizeof(f));
    }
    s_adv_count++;

    bool is_new = false, name_new = false, now_interesting = false;
    probe_dev_t snap;
    portENTER_CRITICAL(&s_mux);
    probe_dev_t *d = NULL;
    for (int i = 0; i < s_ndev; i++) {
        if (ble_addr_cmp(&s_dev[i].addr, &disc->addr) == 0) {
            d = &s_dev[i];
            break;
        }
    }
    if (!d) {
        int slot = s_ndev;
        if (s_ndev >= MAX_DEVICES) {
            // Full: replace the device seen longest ago.
            slot = 0;
            for (int i = 1; i < s_ndev; i++) {
                if (s_dev[i].last_us < s_dev[slot].last_us) slot = i;
            }
        } else {
            s_ndev++;
        }
        d = &s_dev[slot];
        memset(d, 0, sizeof(*d));
        d->addr = disc->addr;
        is_new = true;
    }
    d->rssi = disc->rssi;
    d->seen++;
    d->last_us = esp_timer_get_time();
    if (disc->event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND || disc->event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND) {
        d->connectable = 1;
    }
    if (f.name && f.name_len) {
        const size_t n = f.name_len < sizeof(d->name) - 1 ? f.name_len : sizeof(d->name) - 1;
        if (strncmp(d->name, (const char *)f.name, n) != 0 || d->name[n] != '\0') {
            name_new = !is_new;
            memcpy(d->name, f.name, n);
            d->name[n] = '\0';
        }
    }
    if (f.appearance_is_present) d->appearance = f.appearance;
    if (f.mfg_data && f.mfg_data_len >= 2) {
        d->company = (uint16_t)(f.mfg_data[0] | (f.mfg_data[1] << 8));
        d->has_company = 1;
        d->mfg_len = (uint8_t)(f.mfg_data_len - 2 < sizeof(d->mfg) ? f.mfg_data_len - 2 : sizeof(d->mfg));
        memcpy(d->mfg, f.mfg_data + 2, d->mfg_len);
    }
    for (int i = 0; i < f.num_uuids16; i++) {
        const uint16_t u = f.uuids16[i].value;
        if (u == 0x1812) d->hid = 1;
        bool known = false;
        for (int k = 0; k < d->n_uuid16; k++) known |= d->uuid16[k] == u;
        if (!known && d->n_uuid16 < 4) d->uuid16[d->n_uuid16++] = u;
    }
    if (f.num_uuids128 > 0) d->uuid128 = f.uuids128[0];
    if (f.num_uuids128 > d->n_uuid128) d->n_uuid128 = f.num_uuids128;
    if (!d->interesting && d->name[0] && looks_interesting(d->name)) {
        d->interesting = 1;
        now_interesting = true;
    }
    snap = *d;
    portEXIT_CRITICAL(&s_mux);

    if (is_new || name_new || now_interesting) {
        char line[240];
        describe(&snap, line, sizeof(line));
        if (now_interesting) {
            ESP_LOGW(TAG, "*** possible Valve device: %s", line);
        } else {
            ESP_LOGI(TAG, "%s %s", is_new ? "new " : "name", line);
        }
    }
}

static int scan_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        handle_adv(&event->disc);
        return 0;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (!s_paused) start_scan();
        return 0;
    default:
        return 0;
    }
}

static void start_scan(void)
{
    if (!ble_core_ready() || s_paused || ble_gap_disc_active()) {
        return;
    }
    const struct ble_gap_disc_params p = {
        .itvl = 0x50,              // 50 ms
        .window = 0x40,            // 40 ms (80% duty: nothing else needs the radio here)
        .filter_policy = 0,
        .limited = 0,
        .passive = 0,              // active: also get scan responses (names are often there)
        .filter_duplicates = 0,    // keep RSSI fresh
    };
    const int rc = ble_gap_disc(ble_core_own_addr_type(), BLE_HS_FOREVER, &p, scan_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "scan start error %d", rc);
    }
}

static void on_sync(void)
{
    ESP_LOGI(TAG, "scanning for Bluetooth LE devices. Turn the controllers on now; `scan` lists everything seen.");
    start_scan();
}

// ---------------------------------------------------------------------------
// Explore and guided capture
// ---------------------------------------------------------------------------

#define NTF_MAX   244     // longest notification with the 247-byte ATT MTU
#define NTF_SLOTS 8       // characteristics tracked per connection

// Per-characteristic notification state. Written by the NimBLE host task,
// read by the console task, both under s_ntf_mux.
typedef struct {
    uint16_t handle;
    uint16_t len;
    uint16_t printed_len;
    bool ref_set;
    uint32_t count;
    uint32_t step_count;
    int64_t last_print_us;
    uint8_t last[NTF_MAX];      // newest payload
    uint8_t printed[NTF_MAX];   // payload last queued for printing
    uint8_t ref[NTF_MAX];       // payload when the current capture step started
    uint8_t noise[NTF_MAX];     // bits that changed while the controller lay still
    uint8_t toggled[NTF_MAX];   // bits that differed from ref during the current step
} ntf_slot_t;

// A payload queued for printing, so the host task never waits on the UART.
typedef struct {
    uint32_t t_ms;
    uint16_t handle;
    uint16_t len;
    uint16_t total;
    bool indication;
    uint8_t data[NTF_MAX];
} ntf_rec_t;

typedef enum { TRACK_OFF, TRACK_NOISE, TRACK_STEP } track_t;

static ntf_slot_t *s_ntf;              // NTF_SLOTS entries, allocated on first use
static QueueHandle_t s_ntf_q;
static portMUX_TYPE s_ntf_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_stream;         // queue changed payloads for printing (explore)
static volatile track_t s_track;       // what the guided capture is recording
static volatile uint32_t s_ntf_dropped;
static int64_t s_t0_us;

// Prints `head`, then the bytes 32 to a line, later lines indented under the first.
static void print_bytes(const char *head, const uint8_t *d, int n)
{
    char line[3 * 32 + 1];
    const int w = (int)strlen(head);
    int off = 0;
    do {
        hex(d + off, n - off < 32 ? n - off : 32, line, sizeof(line));
        printf("%*s%s\n", w, off ? "" : head, line);
        off += 32;
    } while (off < n);
}

static ntf_slot_t *slot_for(uint16_t handle)   // with s_ntf_mux held
{
    for (int i = 0; i < NTF_SLOTS; i++) {
        if (s_ntf[i].handle == handle || s_ntf[i].handle == 0) {
            s_ntf[i].handle = handle;
            return &s_ntf[i];
        }
    }
    return NULL;
}

// NimBLE host task.
static void on_notification(uint16_t handle, struct os_mbuf *om, bool indication)
{
    static ntf_rec_t rec;   // only the host task gets here
    if (!s_ntf) return;
    const uint16_t total = OS_MBUF_PKTLEN(om);
    const uint16_t n = total < NTF_MAX ? total : NTF_MAX;
    if (os_mbuf_copydata(om, 0, n, rec.data) != 0) return;
    const int64_t now = esp_timer_get_time();
    bool queue = false;
    portENTER_CRITICAL(&s_ntf_mux);
    ntf_slot_t *s = slot_for(handle);
    if (s) {
        s->count++;
        s->step_count++;
        memcpy(s->last, rec.data, n);
        s->len = n;
        if (s_track != TRACK_OFF) {
            if (!s->ref_set) {
                memcpy(s->ref, rec.data, n);
                s->ref_set = true;
            }
            uint8_t *acc = s_track == TRACK_NOISE ? s->noise : s->toggled;
            for (int i = 0; i < n; i++) acc[i] |= rec.data[i] ^ s->ref[i];
        }
        if (s_stream) {
            // Changes at most every 50 ms per characteristic, and a heartbeat every 2 s.
            const int64_t since = now - s->last_print_us;
            const bool same = n == s->printed_len && memcmp(rec.data, s->printed, n) == 0;
            if ((!same && since >= 50000) || since >= 2000000) {
                memcpy(s->printed, rec.data, n);
                s->printed_len = n;
                s->last_print_us = now;
                queue = true;
            }
        }
    }
    portEXIT_CRITICAL(&s_ntf_mux);
    if (queue) {
        rec.t_ms = (uint32_t)((now - s_t0_us) / 1000);
        rec.handle = handle;
        rec.len = n;
        rec.total = total;
        rec.indication = indication;
        if (xQueueSend(s_ntf_q, &rec, 0) != pdTRUE) s_ntf_dropped++;
    }
}

static int explore_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        s_conn_status = event->connect.status;
        if (event->connect.status == 0) s_conn = event->connect.conn_handle;
        xSemaphoreGive(s_evt);
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        printf("disconnected (reason 0x%x)\n", event->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_enc_status = -1;
        xSemaphoreGive(s_evt);
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        s_enc_status = event->enc_change.status;
        xSemaphoreGive(s_evt);
        return 0;
    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ: {
        const struct ble_gap_upd_params *p = event->conn_update_req.peer_params;
        if (p) {
            printf("  the device asks for a %u.%02u to %u.%02u ms connection interval, latency %u\n",
                   p->itvl_min * 125 / 100, p->itvl_min * 125 % 100, p->itvl_max * 125 / 100, p->itvl_max * 125 % 100,
                   p->latency);
        }
        return 0;   // accept
    }
    case BLE_GAP_EVENT_CONN_UPDATE: {
        struct ble_gap_conn_desc d;
        if (event->conn_update.status == 0 && ble_gap_conn_find(event->conn_update.conn_handle, &d) == 0) {
            printf("  connection interval now %u.%02u ms, latency %u\n", d.conn_itvl * 125 / 100,
                   d.conn_itvl * 125 % 100, d.conn_latency);
        }
        return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX:
        on_notification(event->notify_rx.attr_handle, event->notify_rx.om, event->notify_rx.indication);
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        return ble_core_repeat_pairing(event);
    default:
        return 0;
    }
}

static bool wait_evt(int ms)
{
    return xSemaphoreTake(s_evt, pdMS_TO_TICKS(ms)) == pdTRUE;
}

static bool needs_security(int rc)
{
    return rc == BLE_HS_ERR_ATT_BASE + BLE_ATT_ERR_INSUFFICIENT_AUTHEN ||
           rc == BLE_HS_ERR_ATT_BASE + BLE_ATT_ERR_INSUFFICIENT_ENC;
}

static bool secure(void)
{
    if (s_enc_status == 0) return true;
    printf("  (pairing with the device)\n");
    xSemaphoreTake(s_evt, 0);
    if (ble_gap_security_initiate(s_conn) != 0) return false;
    while (wait_evt(15000)) {
        if (s_enc_status != -2) break;
    }
    printf("  pairing %s\n", s_enc_status == 0 ? "ok" : "failed");
    return s_enc_status == 0;
}

static const char *chr_name(uint16_t u)
{
    switch (u) {
    case 0x2A00: return "Device Name";
    case 0x2A01: return "Appearance";
    case 0x2A04: return "Conn Params";
    case 0x2A19: return "Battery Level";
    case 0x2A24: return "Model Number";
    case 0x2A25: return "Serial Number";
    case 0x2A26: return "Firmware Rev";
    case 0x2A27: return "Hardware Rev";
    case 0x2A28: return "Software Rev";
    case 0x2A29: return "Manufacturer";
    case 0x2A50: return "PnP ID";
    case 0x2A4A: return "HID Information";
    case 0x2A4B: return "Report Map";
    case 0x2A4C: return "HID Control Point";
    case 0x2A4D: return "Report";
    case 0x2A4E: return "Protocol Mode";
    default: return "";
    }
}

// Checks probe mode and parses the address; prints why when it can't go on.
static bool parse_target(const char *addr_str, ble_addr_t *addr)
{
    if (link_active() != LINK_PROBE) {
        printf("this works in probe mode: `link probe` first\n");
        return false;
    }
    if (ble_addr_from_str(addr_str, addr) != 0) {
        printf("address must look like aa:bb:cc:dd:ee:ff (add /r for a random address)\n");
        return false;
    }
    if (!strchr(addr_str, '/')) {
        // Take the address type from the scan table.
        portENTER_CRITICAL(&s_mux);
        for (int i = 0; i < s_ndev; i++) {
            if (!memcmp(s_dev[i].addr.val, addr->val, 6)) addr->type = s_dev[i].addr.type;
        }
        portEXIT_CRITICAL(&s_mux);
    }
    if (!s_evt) s_evt = xSemaphoreCreateBinary();
    if (!s_ntf) s_ntf = calloc(NTF_SLOTS, sizeof(ntf_slot_t));
    if (!s_ntf_q) s_ntf_q = xQueueCreate(16, sizeof(ntf_rec_t));
    if (!s_evt || !s_ntf || !s_ntf_q) {
        printf("out of memory\n");
        return false;
    }
    return true;
}

// Connects, prints every service and characteristic, reads what can be read
// and subscribes to everything that notifies. Call explore_close() afterwards,
// whatever this returns.
static bool explore_open(const ble_addr_t *addr, const char *addr_str, bool pair)
{
    static gs_svc_t svcs[24];
    static gs_chr_t chrs[40];
    static gs_dsc_t dscs[8];
    static uint8_t val[512];
    char line[3 * 32 + 1];

    gs_init();
    s_stream = false;
    s_track = TRACK_OFF;
    memset(s_ntf, 0, NTF_SLOTS * sizeof(ntf_slot_t));   // not connected yet: nothing writes to it
    xQueueReset(s_ntf_q);
    s_ntf_dropped = 0;

    s_paused = true;
    ble_gap_disc_cancel();
    xSemaphoreTake(s_evt, 0);
    s_enc_status = -2;
    printf("connecting to %s ...\n", addr_str);
    const struct ble_gap_conn_params cp = {
        .scan_itvl = 0x10,
        .scan_window = 0x10,
        .itvl_min = 6,                 // 7.5 ms
        .itvl_max = 12,                // 15 ms
        .latency = 0,
        .supervision_timeout = 400,    // 4 s
        .min_ce_len = 0,
        .max_ce_len = 0,
    };
    int rc = ble_gap_connect(ble_core_own_addr_type(), addr, 8000, &cp, explore_event, NULL);
    if (rc != 0 || !wait_evt(9000) || s_conn_status != 0) {
        ble_gap_conn_cancel();
        printf("connect failed (%d/%d). Is it on and advertising? `scan` shows when it was last seen.\n", rc,
               s_conn_status);
        return false;
    }
    const uint16_t conn = s_conn;
    gs_exchange_mtu(conn);
    struct ble_gap_conn_desc d;
    if (ble_gap_conn_find(conn, &d) == 0) {
        printf("connected: MTU %u, interval %u.%02u ms, %s\n", ble_att_mtu(conn), d.conn_itvl * 125 / 100,
               d.conn_itvl * 125 % 100, d.sec_state.encrypted ? "encrypted" : "not encrypted");
    }
    if (pair) secure();

    int nsvc = 0;
    rc = gs_disc_svcs(conn, svcs, 24, &nsvc);
    printf("%d services (rc %d)\n", nsvc, rc);
    for (int s = 0; s < nsvc && s_conn != BLE_HS_CONN_HANDLE_NONE; s++) {
        char ustr[BLE_UUID_STR_LEN];
        printf("service %s  handles 0x%04x-0x%04x\n", ble_uuid_to_str(&svcs[s].uuid.u, ustr), svcs[s].start,
               svcs[s].end);
        int nchr = 0;
        gs_disc_chrs(conn, svcs[s].start, svcs[s].end, chrs, 40, &nchr);
        for (int c = 0; c < nchr && s_conn != BLE_HS_CONN_HANDLE_NONE; c++) {
            const uint8_t pr = chrs[c].properties;
            printf("  chr %s %s val 0x%04x [%s%s%s%s%s]\n", ble_uuid_to_str(&chrs[c].uuid.u, ustr),
                   chr_name(gs_uuid16(&chrs[c].uuid)), chrs[c].val_handle, pr & BLE_GATT_CHR_PROP_READ ? "read " : "",
                   pr & BLE_GATT_CHR_PROP_WRITE ? "write " : "", pr & BLE_GATT_CHR_PROP_WRITE_NO_RSP ? "write-nr " : "",
                   pr & BLE_GATT_CHR_PROP_NOTIFY ? "notify " : "", pr & BLE_GATT_CHR_PROP_INDICATE ? "indicate" : "");
            const uint16_t end = (c + 1 < nchr) ? (uint16_t)(chrs[c + 1].def_handle - 1) : svcs[s].end;
            int ndsc = 0;
            gs_disc_dscs(conn, chrs[c].val_handle, end, dscs, 8, &ndsc);
            uint16_t cccd = 0;
            for (int k = 0; k < ndsc; k++) {
                const uint16_t u = gs_uuid16(&dscs[k].uuid);
                if (u == 0x2902) cccd = dscs[k].handle;
                if (u == 0x2908) {
                    uint16_t n = 0;
                    if (gs_read(conn, dscs[k].handle, val, 2, &n) == 0 && n == 2) {
                        printf("    report reference: id %u, %s\n", val[0],
                               val[1] == 1 ? "input" : val[1] == 2 ? "output" : "feature");
                    }
                } else {
                    printf("    dsc %s handle 0x%04x\n", ble_uuid_to_str(&dscs[k].uuid.u, ustr), dscs[k].handle);
                }
            }
            if (pr & BLE_GATT_CHR_PROP_READ) {
                uint16_t n = 0;
                rc = gs_read(conn, chrs[c].val_handle, val, sizeof(val), &n);
                if (needs_security(rc) && secure()) {
                    rc = gs_read(conn, chrs[c].val_handle, val, sizeof(val), &n);
                }
                if (rc == 0) {
                    printf("    value [%u]:%s\n", n, n ? "" : " (empty)");
                    for (int off = 0; off < n; off += 32) {
                        hex(val + off, (n - off) < 32 ? (n - off) : 32, line, sizeof(line));
                        printf("      %s\n", line);
                    }
                    bool text = n > 0;
                    for (int k = 0; k < n; k++) text &= isprint(val[k]) != 0;
                    if (text) printf("    text: \"%.*s\"\n", n, (const char *)val);
                } else {
                    printf("    read error %d\n", rc);
                }
            }
            if (cccd && (pr & (BLE_GATT_CHR_PROP_NOTIFY | BLE_GATT_CHR_PROP_INDICATE))) {
                const uint8_t on[2] = {(pr & BLE_GATT_CHR_PROP_NOTIFY) ? 1 : 2, 0};
                rc = gs_write(conn, cccd, on, 2);
                if (needs_security(rc) && secure()) rc = gs_write(conn, cccd, on, 2);
                printf("    subscribe: %s\n", rc == 0 ? "ok" : "failed");
            }
        }
    }
    return s_conn != BLE_HS_CONN_HANDLE_NONE;
}

static void explore_close(void)
{
    s_stream = false;
    s_track = TRACK_OFF;
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        xSemaphoreTake(s_evt, 0);
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        wait_evt(3000);
    }
    s_paused = false;
    start_scan();
}

static void reset_counts(void)
{
    portENTER_CRITICAL(&s_ntf_mux);
    for (int i = 0; i < NTF_SLOTS; i++) s_ntf[i].count = 0;
    portEXIT_CRITICAL(&s_ntf_mux);
    s_ntf_dropped = 0;
}

static void print_counts(int64_t since_us)
{
    const int64_t ms = (esp_timer_get_time() - since_us) / 1000;
    bool any = false;
    for (int i = 0; i < NTF_SLOTS; i++) {
        portENTER_CRITICAL(&s_ntf_mux);
        const uint16_t h = s_ntf[i].handle;
        const uint16_t len = s_ntf[i].len;
        const uint32_t c = s_ntf[i].count;
        portEXIT_CRITICAL(&s_ntf_mux);
        if (!h) break;
        any = true;
        printf("  0x%04x: %lu notifications, %lu per second, the last one %u bytes\n", h, (unsigned long)c,
               ms > 0 ? (unsigned long)((uint64_t)c * 1000u / (uint64_t)ms) : 0ul, len);
    }
    if (!any) printf("  no notifications at all\n");
    if (s_ntf_dropped) {
        printf("  (%lu not printed: the console couldn't keep up)\n", (unsigned long)s_ntf_dropped);
    }
}

// Prints queued notifications for `ms` milliseconds, or until the link drops.
static void pump(int ms)
{
    static ntf_rec_t r;   // console task only
    const int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        const int64_t left_us = end - esp_timer_get_time();
        if (left_us <= 0) break;
        TickType_t wait = pdMS_TO_TICKS((uint32_t)(left_us / 1000));
        if (wait == 0) wait = 1;
        if (xQueueReceive(s_ntf_q, &r, wait) == pdTRUE) {
            char head[48];
            snprintf(head, sizeof(head), "%6lu ms %s 0x%04x [%u] ", (unsigned long)r.t_ms,
                     r.indication ? "ind" : "ntf", r.handle, r.total);
            print_bytes(head, r.data, r.len);
        }
    }
}

int probe_explore(const char *addr_str, int listen_s, bool pair)
{
    ble_addr_t addr;
    if (!parse_target(addr_str, &addr)) return -1;
    const bool ok = explore_open(&addr, addr_str, pair);
    if (ok && listen_s > 0) {
        printf("listening for %d s: press buttons and move the sticks...\n", listen_s);
        reset_counts();
        s_t0_us = esp_timer_get_time();
        s_stream = true;
        pump(listen_s * 1000);
        s_stream = false;
        print_counts(s_t0_us);
    }
    explore_close();
    printf("explore done\n");
    return ok ? 0 : -1;
}

// ---- Guided capture --------------------------------------------------------
//
// Walks the user through every control of one controller and, after each
// step, lists the bytes that changed. That is what the Frame link's decoder
// is written from.

typedef enum { STEP_REST, STEP_HOLD, STEP_MOVE } step_kind_t;

typedef struct {
    uint8_t kind;       // step_kind_t
    uint16_t ms;
    const char *what;
} cap_step_t;

static const cap_step_t CAP_FIRST[] = {
    {STEP_REST, 6000, "Put the controller down on the table and don't touch it."},
    {STEP_HOLD, 4000, "Pick it up and hold it normally, without touching the buttons or the stick."},
    {STEP_HOLD, 3000, "Rest your thumb on the stick without moving it."},
    {STEP_HOLD, 2500, "Push the stick all the way UP and hold it there."},
    {STEP_HOLD, 2500, "Push the stick all the way RIGHT and hold it there."},
    {STEP_HOLD, 2500, "Push the stick all the way DOWN and hold it there."},
    {STEP_HOLD, 2500, "Push the stick all the way LEFT and hold it there."},
    {STEP_MOVE, 5000, "Roll the stick slowly round its edge, in full circles."},
    {STEP_HOLD, 2500, "Click the stick in and hold it."},
};

static const cap_step_t CAP_LEFT[] = {
    {STEP_HOLD, 2500, "Rest your thumb on the D-pad without pressing it."},
    {STEP_HOLD, 2500, "Press and hold D-pad UP."},
    {STEP_HOLD, 2500, "Press and hold D-pad DOWN."},
    {STEP_HOLD, 2500, "Press and hold D-pad LEFT."},
    {STEP_HOLD, 2500, "Press and hold D-pad RIGHT."},
    {STEP_HOLD, 2500, "Press and hold View."},
};

static const cap_step_t CAP_RIGHT[] = {
    {STEP_HOLD, 2500, "Rest your thumb on A, B, X and Y without pressing them."},
    {STEP_HOLD, 2500, "Press and hold A."},
    {STEP_HOLD, 2500, "Press and hold B."},
    {STEP_HOLD, 2500, "Press and hold X."},
    {STEP_HOLD, 2500, "Press and hold Y."},
    {STEP_HOLD, 2500, "Press and hold Menu."},
};

static const cap_step_t CAP_LAST[] = {
    {STEP_HOLD, 2500, "Rest a finger on the bumper without pressing it."},
    {STEP_HOLD, 2500, "Press and hold the bumper."},
    {STEP_HOLD, 2500, "Rest a finger on the trigger without pulling it."},
    {STEP_MOVE, 5000, "Pull the trigger in slowly all the way, then let it out slowly."},
    {STEP_HOLD, 2500, "Pull the trigger all the way in and hold it there."},
    {STEP_MOVE, 5000, "Squeeze the grip slowly as hard as you can, then let go slowly."},
    {STEP_HOLD, 2500, "Squeeze the grip hard and hold it."},
    {STEP_HOLD, 2500, "Press the Steam button once, briefly."},
    {STEP_MOVE, 5000, "Hold it normally and turn it left and right a few times, as if looking left and right."},
    {STEP_MOVE, 5000, "Tilt it up and down a few times, as if looking up and down."},
    {STEP_MOVE, 5000, "Roll it left and right a few times, like turning a doorknob."},
};

#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void step_begin(bool rest)
{
    portENTER_CRITICAL(&s_ntf_mux);
    for (int i = 0; i < NTF_SLOTS && s_ntf[i].handle; i++) {
        ntf_slot_t *s = &s_ntf[i];
        s->step_count = 0;
        memset(s->toggled, 0, NTF_MAX);
        if (rest) {
            memset(s->noise, 0, NTF_MAX);
            s->ref_set = false;          // the first packet of the step becomes the reference
        } else {
            memcpy(s->ref, s->last, NTF_MAX);
            s->ref_set = s->len > 0;
        }
    }
    s_track = rest ? TRACK_NOISE : TRACK_STEP;
    portEXIT_CRITICAL(&s_ntf_mux);
}

static void print_noise(const ntf_slot_t *s)
{
    char buf[160];
    int n = 0;
    buf[0] = '\0';
    for (int i = 0; i < s->len && n < (int)sizeof(buf) - 12; i++) {
        if (!s->noise[i]) continue;
        int j = i;
        while (j + 1 < s->len && s->noise[j + 1]) j++;
        n += snprintf(buf + n, sizeof(buf) - (size_t)n, j > i ? " %d-%d" : " %d", i, j);
        i = j;
    }
    printf("    bytes that changed while it lay still:%s\n", n ? buf : " none");
}

// Bytes that changed during the step and didn't change at rest.
static void print_changes(const ntf_slot_t *s)
{
    int total = 0;
    for (int i = 0; i < s->len; i++) total += (s->toggled[i] & (uint8_t)~s->noise[i]) != 0;
    if (total == 0) {
        printf("  0x%04x (%lu packets): no change\n", s->handle, (unsigned long)s->step_count);
        return;
    }
    printf("  0x%04x (%lu packets): %d byte%s changed\n", s->handle, (unsigned long)s->step_count, total,
           total == 1 ? "" : "s");
    char line[128];
    int n = 0, shown = 0;
    for (int i = 0; i < s->len && shown < 48; i++) {
        const uint8_t t = s->toggled[i] & (uint8_t)~s->noise[i];
        if (!t) continue;
        n += snprintf(line + n, sizeof(line) - (size_t)n, "  [%d] %02x>%02x ^%02x", i, s->ref[i], s->last[i], t);
        shown++;
        if (n > 84) {
            printf("   %s\n", line);
            n = 0;
        }
    }
    if (n) printf("   %s\n", line);
    if (total > shown) printf("     ...and %d more\n", total - shown);
}

static void step_end(const cap_step_t *st, int64_t started_us)
{
    static ntf_slot_t s;   // console task only
    portENTER_CRITICAL(&s_ntf_mux);
    s_track = TRACK_OFF;
    portEXIT_CRITICAL(&s_ntf_mux);
    const int64_t ms = (esp_timer_get_time() - started_us) / 1000;
    bool any = false;
    for (int i = 0; i < NTF_SLOTS; i++) {
        portENTER_CRITICAL(&s_ntf_mux);
        s = s_ntf[i];
        portEXIT_CRITICAL(&s_ntf_mux);
        if (!s.handle) break;
        any = true;
        if (st->kind == STEP_REST) {
            printf("  0x%04x: %lu packets in %lld ms (%lu per second), %u bytes\n", s.handle,
                   (unsigned long)s.step_count, (long long)ms,
                   ms > 0 ? (unsigned long)((uint64_t)s.step_count * 1000u / (uint64_t)ms) : 0ul, s.len);
            if (s.ref_set) print_bytes("    at rest: ", s.ref, s.len);
            print_noise(&s);
        } else {
            print_changes(&s);
        }
    }
    if (!any) printf("  nothing received yet\n");
}

// Waits `ms` from `started_us`; in move steps prints the newest packets every 250 ms.
static void step_wait(int ms, bool samples, int64_t started_us)
{
    static uint8_t buf[NTF_MAX];   // console task only
    int64_t next = started_us;
    while (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        const int64_t now = esp_timer_get_time();
        if (now - started_us >= (int64_t)ms * 1000) break;
        if (samples && now >= next) {
            next += 250000;
            for (int i = 0; i < NTF_SLOTS; i++) {
                portENTER_CRITICAL(&s_ntf_mux);
                const uint16_t h = s_ntf[i].handle;
                const uint16_t len = s_ntf[i].len;
                const uint32_t fresh = s_ntf[i].step_count;
                memcpy(buf, s_ntf[i].last, len);
                portEXIT_CRITICAL(&s_ntf_mux);
                if (!h) break;
                if (!fresh) continue;
                char head[32];
                snprintf(head, sizeof(head), "  %5lld ms 0x%04x: ", (long long)((now - started_us) / 1000), h);
                print_bytes(head, buf, len);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

int probe_capture(bool right, const char *addr_str, bool pair)
{
    ble_addr_t addr;
    if (!parse_target(addr_str, &addr)) return -1;
    if (!explore_open(&addr, addr_str, pair)) {
        explore_close();
        printf("capture stopped\n");
        return -1;
    }
    const cap_step_t *parts[3] = {CAP_FIRST, right ? CAP_RIGHT : CAP_LEFT, CAP_LAST};
    const int counts[3] = {COUNT_OF(CAP_FIRST), right ? COUNT_OF(CAP_RIGHT) : COUNT_OF(CAP_LEFT), COUNT_OF(CAP_LAST)};
    const int total = counts[0] + counts[1] + counts[2];
    printf("\n===== Guided capture of the %s controller: %d steps, about 2 minutes =====\n",
           right ? "RIGHT" : "LEFT", total);
    printf("Each step says what to do. Start as soon as it appears and keep at it until \"let go\".\n");
    printf("After each step the changed bytes are listed as [byte] before>after ^changed bits.\n");
    printf("Starting in 3 seconds...\n");
    vTaskDelay(pdMS_TO_TICKS(3000));
    reset_counts();
    s_t0_us = esp_timer_get_time();
    int k = 0;
    for (int p = 0; p < 3 && s_conn != BLE_HS_CONN_HANDLE_NONE; p++) {
        for (int i = 0; i < counts[p] && s_conn != BLE_HS_CONN_HANDLE_NONE; i++) {
            const cap_step_t *st = &parts[p][i];
            k++;
            printf("\n>>> Step %d/%d: %s\n", k, total, st->what);
            const int64_t start = esp_timer_get_time();
            step_begin(st->kind == STEP_REST);
            step_wait(st->ms, st->kind == STEP_MOVE, start);
            step_end(st, start);
            if (k < total) {
                printf("    ok, let go.\n");
                step_wait(1500, false, esp_timer_get_time());
            }
        }
    }
    const bool ok = k == total && s_conn != BLE_HS_CONN_HANDLE_NONE;
    printf("\n===== Capture %s =====\n", ok ? "done" : "stopped: the controller disconnected");
    print_counts(s_t0_us);
    explore_close();
    printf("capture done\n");
    return ok ? 0 : -1;
}

void probe_print_devices(int max)
{
    static probe_dev_t copy[MAX_DEVICES];
    portENTER_CRITICAL(&s_mux);
    const int n = s_ndev;
    memcpy(copy, s_dev, sizeof(copy[0]) * (size_t)n);
    portEXIT_CRITICAL(&s_mux);
    // Strongest signal first.
    for (int i = 1; i < n; i++) {
        probe_dev_t t = copy[i];
        int j = i - 1;
        while (j >= 0 && copy[j].rssi < t.rssi) {
            copy[j + 1] = copy[j];
            j--;
        }
        copy[j + 1] = t;
    }
    const int64_t now = esp_timer_get_time();
    printf("%d devices seen (%lu advertisements). Strongest first:\n", n, (unsigned long)s_adv_count);
    char line[240];
    for (int i = 0; i < n && i < max; i++) {
        describe(&copy[i], line, sizeof(line));
        printf("%s%2d  %s  (%lu adv, last %llds ago)\n", copy[i].interesting ? "***" : "   ", i + 1, line,
               (unsigned long)copy[i].seen, (long long)((now - copy[i].last_us) / 1000000));
    }
    if (n == 0) {
        printf("nothing yet: is Bluetooth working? (`status`)\n");
    }
}

static esp_err_t probe_init(void)
{
    ble_core_on_sync(on_sync);
    return ESP_OK;
}

static bool probe_connected(void)
{
    return false;
}

static void probe_status(char *buf, size_t len)
{
    snprintf(buf, len, "probe: %d devices seen, %lu advertisements%s", s_ndev, (unsigned long)s_adv_count,
             s_paused ? " (exploring)" : "");
}

const link_driver_t link_probe = {
    .name = "probe",
    .needs_ble = true,
    .init = probe_init,
    .connected = probe_connected,
    .status = probe_status,
};
