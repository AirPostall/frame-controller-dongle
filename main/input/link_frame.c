// Steam Frame Controllers link, over Bluetooth LE.
//
// Each controller advertises as "Frame Controller" and takes a connection
// without pairing. This link connects to both halves, subscribes to their
// report characteristic and turns every notification into input_state_t (the
// format is in frame_proto.h). The first time, it takes the first left and
// right controllers it finds (the advertising data says which hand) and
// remembers their addresses; `frame` on the serial console shows them, and
// `frame left|right <address>`, `frame swap` or `frame forget` change them.
//
// Connecting: the link opens each connection at a relaxed 15-30 ms interval,
// which starts reliably even while the radio is shared with the Wi-Fi hotspot
// or the Bluetooth output, subscribes, then switches to 7.5 ms. Before the
// dongle restarts, frame_stop() hangs up on both controllers, so they go back
// to advertising at once instead of waiting for the link to time out. While a
// controller is missing, the log and `frame` say why: not advertising, not
// taking connections, or connection attempts failing.
//
// Latency: notifications are decoded on the Bluetooth host task as they
// arrive and handed to the pipeline straight away. A controller sends one
// report per connection event: 133 a second at 7.5 ms. If a controller ends
// up on a slower interval (its own request, or an update that collided with
// one), the link asks for 7.5 ms again, a few times.
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "ble/ble_core.h"
#include "ble/gattc_sync.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "input/frame_proto.h"
#include "input/input_state.h"
#include "input/link.h"
#include "nvs.h"

static const char *TAG = "frame";

#define TASK_STACK 6144
#define TASK_PRIO 6
#define NVS_NS "frame"
#define NTF_MAX 244

// Connection parameters: intervals in 1.25 ms units, timeouts in 10 ms units.
#define CONNECT_ITVL_MIN 12          // 15 ms while connecting and setting up
#define CONNECT_ITVL_MAX 24          // 30 ms
#define FAST_ITVL 6                  // 7.5 ms once reports flow, the fastest Bluetooth LE allows
#define SUPERVISION_TIMEOUT 200      // 2 s
#define CONNECT_TIMEOUT_MS 4000
#define FAST_RETRY_US (3 * 1000000LL)

// Intervals to ask for once reports flow, fastest first. The dongle's own
// radio refuses an interval it can't fit next to its other links (with an
// iPad connected at 15 ms it refused 7.5 ms: HCI error 0x12), and a
// controller may refuse one too, so the link steps down to the fastest that
// works. 1.25 ms units: 7.5, 10, 11.25, 15 and 22.5 ms.
static const uint16_t FAST_STEPS[] = {6, 8, 9, 12, 18};
#define FAST_STEP_COUNT (sizeof(FAST_STEPS) / sizeof(FAST_STEPS[0]))
#define FAST_STEP_TRIES 2            // requests per step before trying the next slower one

#define HINT_AFTER_US (15 * 1000000LL)   // a side missing this long logs what's in the way
#define SEEN_RECENT_US (5 * 1000000LL)
#define SEEN_NEVER 0xFF                  // seen_type before any advertisement

#define EVT_FOUND (1u << 0)
#define EVT_CONNECTED (1u << 1)
#define EVT_CONNECT_FAILED (1u << 2)
#define EVT_DISCONNECTED (1u << 3)
#define EVT_CHANGED (1u << 4)   // remembered addresses changed
#define EVT_SLOW (1u << 5)      // a connection ended up slower than 7.5 ms

static const char *const SIDE_NAME[2] = {"left", "right"};

typedef struct {
    // Link task and console, under s_mux
    bool known;                // address remembered
    ble_addr_t addr;
    // Set from the host task
    volatile uint16_t conn;
    volatile bool ready;       // subscribed, reports flowing
    uint16_t val_handle;
    uint32_t itvl_us;
    // Host task writes, others read under s_mux
    frame_raw_t raw;
    bool motion_valid;
    uint32_t reports;
    uint32_t rate;
    uint32_t rate_count;
    int64_t rate_start;
    uint8_t warned_other;      // last unknown record type logged, +1
    // Why it isn't connected, under s_mux
    int64_t seen_us;           // last advertisement from the remembered address, 0 never
    uint8_t seen_type;         // its BLE_HCI_ADV_RPT_EVTYPE_*, or SEEN_NEVER
    int8_t seen_rssi;
    int fail_status;           // last failed connection attempt, BLE_HS_* code
    uint16_t fails;            // failed attempts since it was last connected
    // Link task only
    int64_t search_us;         // when it went missing, 0 while connected
    bool hinted;               // what's in the way was logged for this search
    uint8_t fast_step;         // FAST_STEPS index being asked for
    uint8_t fast_tries;        // requests at that step
    bool fast_warned;          // said it stays slower
    int64_t fast_at;           // when to check the interval again
    // Shown by `frame`
    uint16_t fast_refused;     // fastest interval refused (1.25 ms units), 0 if none
    int fast_err;              // why (NimBLE status)
} side_t;

static side_t s_side[2] = {
    {.conn = BLE_HS_CONN_HANDLE_NONE, .seen_type = SEEN_NEVER},
    {.conn = BLE_HS_CONN_HANDLE_NONE, .seen_type = SEEN_NEVER},
};
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_task;
static uint8_t s_svc_uuid[16], s_chr_uuid[16];
static volatile bool s_stopping;   // the dongle is restarting: no new connections

// Scan result, host task -> link task.
static volatile bool s_found;
static ble_addr_t s_found_addr;
static int s_found_side;

// The last Frame controller seen for a hand that already has a remembered
// address (under s_mux), and the last one logged (link task).
static ble_addr_t s_other_addr;
static int s_other_side = -1;
static int64_t s_other_us;
static ble_addr_t s_other_logged;
static bool s_other_logged_valid;

// ---------------------------------------------------------------------------
// Remembered addresses (NVS namespace "frame", keys "left" and "right")
// ---------------------------------------------------------------------------

static void load_addrs(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    for (int s = 0; s < 2; s++) {
        uint8_t b[7];
        size_t len = sizeof(b);
        if (nvs_get_blob(h, SIDE_NAME[s], b, &len) == ESP_OK && len == sizeof(b)) {
            s_side[s].known = true;
            s_side[s].addr.type = b[0];
            memcpy(s_side[s].addr.val, b + 1, 6);
        }
    }
    nvs_close(h);
}

static void save_addrs(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "can't save the controller addresses");
        return;
    }
    for (int s = 0; s < 2; s++) {
        if (s_side[s].known) {
            uint8_t b[7] = {s_side[s].addr.type};
            memcpy(b + 1, s_side[s].addr.val, 6);
            nvs_set_blob(h, SIDE_NAME[s], b, sizeof(b));
        } else {
            nvs_erase_key(h, SIDE_NAME[s]);
        }
    }
    nvs_commit(h);
    nvs_close(h);
}

// ---------------------------------------------------------------------------
// Words for the log
// ---------------------------------------------------------------------------

static bool connectable(uint8_t type)
{
    return type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND || type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND;
}

static const char *adv_kind(uint8_t type)
{
    switch (type) {
    case BLE_HCI_ADV_RPT_EVTYPE_ADV_IND:
        return "connectable";
    case BLE_HCI_ADV_RPT_EVTYPE_DIR_IND:
        return "connectable, directed at the dongle";
    case BLE_HCI_ADV_RPT_EVTYPE_SCAN_IND:
    case BLE_HCI_ADV_RPT_EVTYPE_NONCONN_IND:
        return "not taking connections";
    default:
        return "?";
    }
}

// A failed connection attempt, from a BLE_HS_* code.
static const char *fail_text(int status, char *buf, size_t len)
{
    switch (status) {
    case BLE_HS_ETIMEOUT:
        return "no answer";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_ESTABLISHMENT):
        return "the link didn't start (busy radio?)";
    case BLE_HS_ENOTCONN:
        return "dropped while setting up";
    case BLE_HS_EAPP:
        return "no report service";
    default:
        snprintf(buf, len, "error %d", status);
        return buf;
    }
}

// A disconnect reason, from a BLE_HS_* code.
static const char *reason_text(int reason)
{
    switch (reason) {
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO):
        return "lost it: asleep, out of range or a busy radio";
    case BLE_HS_HCI_ERR(BLE_ERR_REM_USER_CONN_TERM):
        return "the controller hung up";
    case BLE_HS_HCI_ERR(BLE_ERR_RD_CONN_TERM_PWROFF):
        return "the controller turned off";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_TERM_LOCAL):
        return "the dongle hung up";
    case BLE_HS_HCI_ERR(BLE_ERR_AUTH_FAIL):
        return "pairing failed";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_ESTABLISHMENT):
        return "the link didn't start";
    default:
        return "";
    }
}

// ---------------------------------------------------------------------------
// Reports (host task)
// ---------------------------------------------------------------------------

static void notify_task(uint32_t bits)
{
    if (s_task) xTaskNotify(s_task, bits, eSetBits);
}

// Both halves into one input_state_t. With s_mux held.
static void build_state(input_state_t *st)
{
    memset(st, 0, sizeof(*st));
    for (int s = 0; s < 2; s++) {
        if (s_side[s].ready) frame_apply(&s_side[s].raw, s, s_side[s].motion_valid, st);
    }
}

static void publish(int64_t now)
{
    input_state_t st;
    portENTER_CRITICAL(&s_mux);
    build_state(&st);
    portEXIT_CRITICAL(&s_mux);
    st.t_rx_us = now;
    input_publish(&st);
}

static void on_report(int side, struct os_mbuf *om)
{
    const int64_t now = esp_timer_get_time();
    uint8_t buf[NTF_MAX];
    const uint16_t total = OS_MBUF_PKTLEN(om);
    const uint16_t n = total < sizeof(buf) ? total : sizeof(buf);
    if (os_mbuf_copydata(om, 0, n, buf) != 0) return;
    side_t *sd = &s_side[side];
    input_state_t st;
    portENTER_CRITICAL(&s_mux);
    const uint32_t have = frame_parse(buf, n, &sd->raw);
    if (have & FRAME_HAVE_MOTION) sd->motion_valid = true;
    sd->reports++;
    sd->rate_count++;
    if (now - sd->rate_start >= 1000000) {
        sd->rate = (uint32_t)((uint64_t)sd->rate_count * 1000000u / (uint64_t)(now - sd->rate_start));
        sd->rate_count = 0;
        sd->rate_start = now;
    }
    const uint8_t other = sd->raw.other_type;
    const uint8_t other_len = sd->raw.other_len;
    const bool new_other = (have & FRAME_HAVE_OTHER) && sd->warned_other != (uint8_t)(other + 1);
    if (new_other) sd->warned_other = (uint8_t)(other + 1);
    build_state(&st);
    portEXIT_CRITICAL(&s_mux);
    st.t_rx_us = now;
    input_publish(&st);
    if (new_other) {
        ESP_LOGI(TAG, "%s controller sent a record this firmware doesn't know: type 0x%02x, %u bytes",
                 SIDE_NAME[side], other, other_len);
    }
}

static int conn_event(struct ble_gap_event *event, void *arg)
{
    const int side = (int)(intptr_t)arg;
    side_t *sd = &s_side[side];
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            const uint32_t itvl =
                ble_gap_conn_find(event->connect.conn_handle, &desc) == 0 ? desc.conn_itvl * 1250u : 0;
            portENTER_CRITICAL(&s_mux);
            sd->conn = event->connect.conn_handle;
            sd->itvl_us = itvl;
            portEXIT_CRITICAL(&s_mux);
            notify_task(EVT_CONNECTED);
        } else {
            portENTER_CRITICAL(&s_mux);
            sd->fail_status = event->connect.status;
            portEXIT_CRITICAL(&s_mux);
            notify_task(EVT_CONNECT_FAILED);
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT: {
        // A handle this side has moved on from (NimBLE retried the connection).
        if (event->disconnect.conn.conn_handle != sd->conn) return 0;
        const bool was_ready = sd->ready;
        ESP_LOGI(TAG, "%s controller disconnected: %s (reason 0x%x)", SIDE_NAME[side],
                 reason_text(event->disconnect.reason), event->disconnect.reason);
        portENTER_CRITICAL(&s_mux);
        sd->conn = BLE_HS_CONN_HANDLE_NONE;
        sd->ready = false;
        sd->val_handle = 0;
        sd->rate = 0;
        portEXIT_CRITICAL(&s_mux);
        if (was_ready) publish(esp_timer_get_time());   // that half goes neutral
        notify_task(EVT_DISCONNECTED);
        return 0;
    }
    case BLE_GAP_EVENT_CONN_UPDATE:
        if (ble_gap_conn_find(event->conn_update.conn_handle, &desc) == 0) {
            sd->itvl_us = desc.conn_itvl * 1250u;
            if (event->conn_update.status == 0) {
                ESP_LOGI(TAG, "%s controller: interval %.2f ms", SIDE_NAME[side], sd->itvl_us / 1000.0);
            } else {
                ESP_LOGW(TAG, "%s controller kept a %.2f ms interval (update refused: %d)", SIDE_NAME[side],
                         sd->itvl_us / 1000.0, event->conn_update.status);
                sd->fast_err = event->conn_update.status;
            }
            if (desc.conn_itvl > FAST_ITVL) notify_task(EVT_SLOW);
        }
        return 0;
    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
        // Accept, at the fastest interval the controller allows.
        if (event->conn_update_req.self_params && event->conn_update_req.peer_params) {
            struct ble_gap_upd_params *p = event->conn_update_req.self_params;
            const struct ble_gap_upd_params *peer = event->conn_update_req.peer_params;
            const uint16_t lo = peer->itvl_min;
            const uint16_t fastest = lo < FAST_ITVL ? FAST_ITVL : lo;
            p->itvl_min = p->itvl_max = fastest;
            p->latency = 0;
            ESP_LOGI(TAG, "%s controller asks for %.2f-%.2f ms (latency %u); answering %.2f ms", SIDE_NAME[side],
                     peer->itvl_min * 1.25, peer->itvl_max * 1.25, peer->latency, fastest * 1.25);
        }
        return 0;
    case BLE_GAP_EVENT_NOTIFY_RX:
        if (sd->val_handle && event->notify_rx.attr_handle == sd->val_handle) on_report(side, event->notify_rx.om);
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        // The controllers work without pairing, so this only shows up if one asks for it.
        ESP_LOGI(TAG, "%s controller: encryption %s (%d)", SIDE_NAME[side],
                 event->enc_change.status == 0 ? "on" : "failed", event->enc_change.status);
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        return ble_core_repeat_pairing(event);
#if MYNEWT_VAL(BLE_ENABLE_CONN_REATTEMPT)
    case BLE_GAP_EVENT_REATTEMPT_COUNT:
        // The link failed to start and NimBLE is connecting again by itself;
        // a CONNECT event follows, with a new handle.
        portENTER_CRITICAL(&s_mux);
        if (sd->conn == event->reattempt_cnt.conn_handle) {
            sd->conn = BLE_HS_CONN_HANDLE_NONE;
            sd->ready = false;
            sd->val_handle = 0;
        }
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "the link to the %s controller didn't start; trying again (%u)", SIDE_NAME[side],
                 event->reattempt_cnt.count);
        return 0;
#endif
    default:
        return 0;
    }
}

// ---------------------------------------------------------------------------
// Scanning (host task)
// ---------------------------------------------------------------------------

// Is this advertisement a Frame controller? *hint: 0 left, 1 right, -1 unknown.
static bool adv_is_frame(const struct ble_hs_adv_fields *f, int *hint)
{
    bool match = false;
    *hint = -1;
    const size_t name_len = strlen(FRAME_ADV_NAME);
    if (f->name && f->name_len == name_len && memcmp(f->name, FRAME_ADV_NAME, name_len) == 0) match = true;
    for (int i = 0; i < f->num_uuids128; i++) {
        if (memcmp(f->uuids128[i].value, s_svc_uuid, 16) == 0) match = true;
    }
    if (f->mfg_data && f->mfg_data_len >= 3 && (f->mfg_data[0] | f->mfg_data[1] << 8) == FRAME_COMPANY_ID) {
        if (f->mfg_data[2] == FRAME_ADV_LEFT) *hint = 0;
        if (f->mfg_data[2] == FRAME_ADV_RIGHT) *hint = 1;
    }
    return match;
}

static int scan_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (event->type != BLE_GAP_EVENT_DISC) return 0;
    const struct ble_gap_disc_desc *d = &event->disc;
    const uint8_t type = d->event_type;
    int want = -1;
    int match = -1;
    for (int s = 0; s < 2; s++) {
        if (s_side[s].known && ble_addr_cmp(&s_side[s].addr, &d->addr) == 0) match = s;
    }
    if (match >= 0) {
        // A remembered controller. A scan response doesn't say whether it
        // takes connections; the advertisement before it does.
        side_t *sd = &s_side[match];
        portENTER_CRITICAL(&s_mux);
        sd->seen_us = esp_timer_get_time();
        sd->seen_rssi = d->rssi;
        if (type != BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP) sd->seen_type = type;
        const bool can = connectable(sd->seen_type);
        portEXIT_CRITICAL(&s_mux);
        if (sd->conn != BLE_HS_CONN_HANDLE_NONE || !can) return 0;
        want = match;
    } else {
        // A controller we don't know yet: take it if its hand's place is free.
        if (type == BLE_HCI_ADV_RPT_EVTYPE_NONCONN_IND || type == BLE_HCI_ADV_RPT_EVTYPE_SCAN_IND) return 0;
        struct ble_hs_adv_fields f;
        if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return 0;
        int hint;
        if (!adv_is_frame(&f, &hint)) return 0;
        if (hint >= 0) {
            if (s_side[hint].known) {
                portENTER_CRITICAL(&s_mux);
                s_other_addr = d->addr;
                s_other_side = hint;
                s_other_us = esp_timer_get_time();
                portEXIT_CRITICAL(&s_mux);
                return 0;
            }
            want = hint;
        } else {
            want = !s_side[0].known ? 0 : !s_side[1].known ? 1 : -1;
        }
        if (want < 0) return 0;
    }
    if (s_found || s_stopping) return 0;
    s_found_addr = d->addr;
    s_found_side = want;
    s_found = true;
    ble_gap_disc_cancel();
    notify_task(EVT_FOUND);
    return 0;
}

static void start_scan(bool busy)
{
    // A connection attempt in progress (maybe NimBLE retrying one) comes first.
    if (ble_gap_disc_active() || ble_gap_conn_active()) return;
    // Scan gently while one controller is streaming, so its reports keep
    // flowing, and while the Bluetooth output advertises, so hosts can find it.
    busy = busy || ble_gap_adv_active();
    const struct ble_gap_disc_params p = {
        .itvl = busy ? 0xA0 : 0x40,   // 100 ms : 40 ms
        .window = 0x30,               // 30 ms
        .passive = 0,
        .filter_duplicates = 0,
    };
    const int rc = ble_gap_disc(ble_core_own_addr_type(), 30000, &p, scan_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "scan error %d", rc);
}

// ---------------------------------------------------------------------------
// Connection task
// ---------------------------------------------------------------------------

// Waits for any of `want`. Other events that arrive meanwhile are kept for
// the next wait.
static uint32_t wait_bits(uint32_t want, int ms)
{
    uint32_t got = 0;
    const TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
    for (;;) {
        const TickType_t now = xTaskGetTickCount();
        const TickType_t left = (int32_t)(end - now) > 0 ? end - now : 0;
        uint32_t bits = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &bits, left) == pdTRUE) {
            got |= bits;
            if (got & want) break;
        }
        if (!left) break;
    }
    if (got & ~want) xTaskNotify(xTaskGetCurrentTaskHandle(), got & ~want, eSetBits);
    return got & want;
}

static bool uuid_is(const ble_uuid_any_t *u, const uint8_t want[16])
{
    return u->u.type == BLE_UUID_TYPE_128 && memcmp(u->u128.value, want, 16) == 0;
}

// Finds the report characteristic and subscribes. Returns 0 or why not.
static int setup_reports(int side, uint16_t conn)
{
    static gs_svc_t svcs[8];
    static gs_chr_t chrs[8];
    static gs_dsc_t dscs[4];
    side_t *sd = &s_side[side];
    gs_exchange_mtu(conn);   // reports are longer than the default 20 bytes
    int nsvc = 0;
    int rc = gs_disc_svcs(conn, svcs, 8, &nsvc);
    if (rc != 0) {
        ESP_LOGW(TAG, "%s controller: service discovery failed (%d)", SIDE_NAME[side], rc);
        return rc;
    }
    int svc = -1;
    for (int i = 0; i < nsvc; i++) {
        if (uuid_is(&svcs[i].uuid, s_svc_uuid)) svc = i;
    }
    if (svc < 0) {
        ESP_LOGW(TAG, "no report service: this isn't a Frame controller (`frame forget` picks new ones)");
        return BLE_HS_EAPP;
    }
    int nchr = 0;
    rc = gs_disc_chrs(conn, svcs[svc].start, svcs[svc].end, chrs, 8, &nchr);
    int chr = -1;
    for (int i = 0; rc == 0 && i < nchr; i++) {
        if (uuid_is(&chrs[i].uuid, s_chr_uuid) && (chrs[i].properties & BLE_GATT_CHR_PROP_NOTIFY)) chr = i;
    }
    if (chr < 0) {
        ESP_LOGW(TAG, "%s controller: no report characteristic (%d)", SIDE_NAME[side], rc);
        return rc ? rc : BLE_HS_EAPP;
    }
    const uint16_t end = chr + 1 < nchr ? (uint16_t)(chrs[chr + 1].def_handle - 1) : svcs[svc].end;
    uint16_t cccd = 0;
    int ndsc = 0;
    if (gs_disc_dscs(conn, chrs[chr].val_handle, end, dscs, 4, &ndsc) == 0) {
        for (int k = 0; k < ndsc; k++) {
            if (gs_uuid16(&dscs[k].uuid) == 0x2902) cccd = dscs[k].handle;
        }
    }
    if (!cccd) cccd = (uint16_t)(chrs[chr].val_handle + 1);   // where it usually is
    portENTER_CRITICAL(&s_mux);
    memset(&sd->raw, 0, sizeof(sd->raw));
    sd->motion_valid = false;
    sd->warned_other = 0;
    sd->val_handle = chrs[chr].val_handle;
    portEXIT_CRITICAL(&s_mux);
    const uint8_t on[2] = {1, 0};
    rc = gs_write(conn, cccd, on, sizeof(on));
    if (rc != 0) ESP_LOGW(TAG, "%s controller: subscribing failed (%d)", SIDE_NAME[side], rc);
    return rc;
}

static void note_failure(int side, int status)
{
    side_t *sd = &s_side[side];
    portENTER_CRITICAL(&s_mux);
    sd->fail_status = status;
    if (sd->fails < UINT16_MAX) sd->fails++;
    const unsigned n = sd->fails;
    portEXIT_CRITICAL(&s_mux);
    char buf[24];
    ESP_LOGI(TAG, "the %s controller didn't connect: %s (%u in a row); looking again", SIDE_NAME[side],
             fail_text(status, buf, sizeof(buf)), n);
}

// A side has a connection: subscribe to its reports, switch to the fast
// interval and mark it ready, or hang up if that fails.
static void finish_connect(int side)
{
    side_t *sd = &s_side[side];
    const uint16_t conn = sd->conn;
    struct ble_gap_conn_desc desc;
    if (conn == BLE_HS_CONN_HANDLE_NONE) return;
    if (ble_gap_conn_find(conn, &desc) != 0) {
        // Gone without a disconnect event: NimBLE is retrying it.
        portENTER_CRITICAL(&s_mux);
        if (sd->conn == conn) sd->conn = BLE_HS_CONN_HANDLE_NONE;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    const ble_addr_t addr = desc.peer_id_addr;
    char a[18];
    ble_addr_to_str(&addr, a);
    const int rc = setup_reports(side, conn);
    if (rc != 0) {
        note_failure(side, ble_gap_conn_find(conn, &desc) == 0 ? rc : BLE_HS_ENOTCONN);
        if (ble_gap_conn_find(conn, &desc) == 0 && ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM) == 0) {
            wait_bits(EVT_DISCONNECTED, 2000);
        }
        portENTER_CRITICAL(&s_mux);
        if (sd->conn == conn) {
            sd->conn = BLE_HS_CONN_HANDLE_NONE;
            sd->val_handle = 0;
        }
        portEXIT_CRITICAL(&s_mux);
        vTaskDelay(pdMS_TO_TICKS(500));
        return;
    }
    // Reports flow at the relaxed interval already; keep_fast() asks for a
    // faster one on the link task's next pass.
    sd->fast_step = 0;
    sd->fast_tries = 0;
    sd->fast_warned = false;
    sd->fast_refused = 0;
    sd->fast_err = 0;
    sd->fast_at = 0;
    portENTER_CRITICAL(&s_mux);
    if (sd->conn != conn) {   // dropped during setup
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    const bool remember = !sd->known || ble_addr_cmp(&sd->addr, &addr) != 0;
    sd->known = true;
    sd->addr = addr;
    sd->rate = 0;
    sd->rate_count = 0;
    sd->rate_start = esp_timer_get_time();
    sd->fails = 0;
    sd->ready = true;
    portEXIT_CRITICAL(&s_mux);
    if (remember) save_addrs();
    ESP_LOGI(TAG, "%s controller ready: %s, MTU %u%s", SIDE_NAME[side], a, ble_att_mtu(conn),
             remember ? " (remembered)" : "");
}

static void connect_side(int side, const ble_addr_t *addr)
{
    side_t *sd = &s_side[side];
    char a[18];
    ble_addr_to_str(addr, a);
    ESP_LOGI(TAG, "connecting to the %s controller %s", SIDE_NAME[side], a);
    if (ble_gap_disc_active()) ble_gap_disc_cancel();
    // Listen for its advertising nonstop, or half the time while the
    // Bluetooth output advertises too.
    const bool adv = ble_gap_adv_active();
    const struct ble_gap_conn_params cp = {
        .scan_itvl = adv ? 0x40 : 0x10,     // 40 ms : 10 ms
        .scan_window = adv ? 0x20 : 0x10,   // 20 ms : 10 ms
        .itvl_min = CONNECT_ITVL_MIN,
        .itvl_max = CONNECT_ITVL_MAX,
        .latency = 0,
        .supervision_timeout = SUPERVISION_TIMEOUT,
        .min_ce_len = 0,
        .max_ce_len = 0,
    };
    wait_bits(EVT_CONNECTED | EVT_CONNECT_FAILED, 0);   // drop stale results
    const int rc =
        ble_gap_connect(ble_core_own_addr_type(), addr, CONNECT_TIMEOUT_MS, &cp, conn_event, (void *)(intptr_t)side);
    if (rc == BLE_HS_EDONE) {
        // Already connected to it, on a connection the link lost track of:
        // hang that one up and start over.
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find_by_addr(addr, &desc) == 0) {
            ble_gap_terminate(desc.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        return;
    }
    if (rc != 0) {
        ESP_LOGW(TAG, "connect failed to start (%d)", rc);
        vTaskDelay(pdMS_TO_TICKS(500));
        return;
    }
    const uint32_t got = wait_bits(EVT_CONNECTED | EVT_CONNECT_FAILED, CONNECT_TIMEOUT_MS + 1000);
    if (!(got & EVT_CONNECTED)) {
        if (ble_gap_conn_active()) ble_gap_conn_cancel();
        note_failure(side, (got & EVT_CONNECT_FAILED) ? sd->fail_status : BLE_HS_ETIMEOUT);
        return;
    }
    finish_connect(side);
}

// Logs, once per search, what keeps a remembered controller from connecting.
static void log_hints(uint8_t missing, int64_t now)
{
    for (int s = 0; s < 2; s++) {
        side_t *sd = &s_side[s];
        if (!(missing & (1u << s)) || !sd->known || sd->hinted || now - sd->search_us < HINT_AFTER_US) continue;
        sd->hinted = true;
        portENTER_CRITICAL(&s_mux);
        const int64_t seen = sd->seen_us;
        const uint8_t type = sd->seen_type;
        const int rssi = sd->seen_rssi;
        const unsigned fails = sd->fails;
        const int status = sd->fail_status;
        portEXIT_CRITICAL(&s_mux);
        char a[18], buf[24];
        ble_addr_to_str(&sd->addr, a);
        if (!seen || now - seen > SEEN_RECENT_US) {
            ESP_LOGW(TAG, "the %s controller %s isn't advertising: wake it, and keep the headset off", SIDE_NAME[s], a);
        } else if (!connectable(type)) {
            ESP_LOGW(TAG, "the %s controller %s is advertising but %s (%d dBm): turn the headset off, then turn the "
                          "controller off and on",
                     SIDE_NAME[s], a, adv_kind(type), rssi);
        } else if (fails) {
            ESP_LOGW(TAG, "the %s controller %s is advertising (%d dBm) but %u connection tries failed, last: %s",
                     SIDE_NAME[s], a, rssi, fails, fail_text(status, buf, sizeof(buf)));
        }
    }
    portENTER_CRITICAL(&s_mux);
    const int os = s_other_side;
    const ble_addr_t oa = s_other_addr;
    const int64_t ot = s_other_us;
    portEXIT_CRITICAL(&s_mux);
    if (os >= 0 && (missing & (1u << os)) && now - ot < SEEN_RECENT_US &&
        !(s_other_logged_valid && ble_addr_cmp(&s_other_logged, &oa) == 0)) {
        s_other_logged = oa;
        s_other_logged_valid = true;
        char a[18], b[18];
        ble_addr_to_str(&oa, a);
        ESP_LOGW(TAG, "another %s Frame controller, %s, is advertising; the dongle uses %s for that hand. "
                      "`frame %s %s` switches to it",
                 SIDE_NAME[os], a, ble_addr_to_str(&s_side[os].addr, b), SIDE_NAME[os], a);
    }
}

// Asks again for the 7.5 ms interval on connections that ended up slower.
// Returns the milliseconds until the next check is due (60000 if none).
// Asks each connected controller for the fastest interval in FAST_STEPS
// that both the dongle's radio and the controller accept. Returns the number
// of ms until it wants to run again.
static int keep_fast(int64_t now)
{
    int64_t next = now + 60000000LL;
    for (int s = 0; s < 2; s++) {
        side_t *sd = &s_side[s];
        const uint16_t conn = sd->conn;
        if (!sd->ready || conn == BLE_HS_CONN_HANDLE_NONE) continue;
        const uint32_t cur = sd->itvl_us / 1250u;   // 1.25 ms units
        if (now < sd->fast_at) {
            if (sd->fast_at < next) next = sd->fast_at;
            continue;
        }
        while (sd->fast_step < FAST_STEP_COUNT && FAST_STEPS[sd->fast_step] < cur) {
            if (sd->fast_tries >= FAST_STEP_TRIES) {   // asked twice and still slower: try the next step
                sd->fast_step++;
                sd->fast_tries = 0;
                continue;
            }
            const uint16_t want = FAST_STEPS[sd->fast_step];
            const struct ble_gap_upd_params p = {
                .itvl_min = want,
                .itvl_max = want,
                .latency = 0,
                .supervision_timeout = SUPERVISION_TIMEOUT,
                .min_ce_len = 0,
                .max_ce_len = 0,
            };
            const int rc = ble_gap_update_params(conn, &p);
            if (rc == 0) {
                sd->fast_tries++;
                ESP_LOGI(TAG, "%s controller is on %.2f ms; asking for %.2f ms", SIDE_NAME[s], cur * 1.25, want * 1.25);
                break;
            }
            if (rc == BLE_HS_EALREADY) {
                break;   // an interval change is under way; look again later
            }
            // Refused on the spot by the dongle's own radio, which can't fit
            // this interval next to its other Bluetooth links right now.
            ESP_LOGI(TAG, "%s controller: the dongle's radio can't do %.2f ms now (%d)", SIDE_NAME[s], want * 1.25, rc);
            if (!sd->fast_refused) sd->fast_refused = want;
            sd->fast_err = rc;
            sd->fast_step++;
            sd->fast_tries = 0;
        }
        if (sd->fast_step >= FAST_STEP_COUNT || FAST_STEPS[sd->fast_step] >= cur) {
            // As fast as this link gets.
            if (cur > FAST_ITVL && !sd->fast_warned) {
                sd->fast_warned = true;
                ESP_LOGW(TAG, "the %s controller runs on a %.2f ms interval, %lu reports a second%s", SIDE_NAME[s],
                         cur * 1.25, (unsigned long)(800u / cur), sd->fast_err ? " (faster ones were refused)" : "");
            }
            continue;
        }
        sd->fast_at = now + FAST_RETRY_US;
        if (sd->fast_at < next) next = sd->fast_at;
    }
    const int64_t ms = (next - now) / 1000;
    return ms < 10 ? 10 : (int)ms;
}

static void link_task(void *arg)
{
    (void)arg;
    uint8_t last_logged = 0xFF;
    for (;;) {
        while (!ble_core_ready() || s_stopping) vTaskDelay(pdMS_TO_TICKS(100));
        // A connection this task didn't finish setting up: NimBLE retried one
        // that failed to start, or setup was cut short.
        for (int s = 0; s < 2; s++) {
            if (s_side[s].conn != BLE_HS_CONN_HANDLE_NONE && !s_side[s].ready) finish_connect(s);
        }
        const uint8_t missing = (uint8_t)((s_side[0].conn == BLE_HS_CONN_HANDLE_NONE ? 1 : 0) |
                                          (s_side[1].conn == BLE_HS_CONN_HANDLE_NONE ? 2 : 0));
        const int64_t now = esp_timer_get_time();
        for (int s = 0; s < 2; s++) {
            if (!(missing & (1u << s))) {
                s_side[s].search_us = 0;
            } else if (!s_side[s].search_us) {
                s_side[s].search_us = now;
                s_side[s].hinted = false;
            }
        }
        const int fast_ms = keep_fast(now);
        if (!missing) {
            last_logged = 0;
            wait_bits(EVT_DISCONNECTED | EVT_CHANGED | EVT_CONNECTED | EVT_SLOW, fast_ms);
            continue;
        }
        if (missing != last_logged) {
            last_logged = missing;
            char a[18];
            for (int s = 0; s < 2; s++) {
                if (!(missing & (1u << s))) continue;
                if (s_side[s].known) {
                    ESP_LOGI(TAG, "looking for the %s controller %s (turn it on)", SIDE_NAME[s],
                             ble_addr_to_str(&s_side[s].addr, a));
                } else {
                    ESP_LOGI(TAG, "looking for a %s Frame controller (turn it on; keep the headset off)",
                             SIDE_NAME[s]);
                }
            }
        }
        log_hints(missing, now);
        s_found = false;
        start_scan(missing != 3);
        const uint32_t want = EVT_FOUND | EVT_DISCONNECTED | EVT_CHANGED | EVT_CONNECTED | EVT_SLOW;
        const uint32_t got = wait_bits(want, fast_ms < 5000 ? fast_ms : 5000);
        if (s_stopping) continue;
        if (got & EVT_FOUND) {
            const ble_addr_t addr = s_found_addr;
            connect_side(s_found_side, &addr);
        } else if (got & EVT_CHANGED) {
            if (ble_gap_disc_active()) ble_gap_disc_cancel();
            last_logged = 0xFF;
            for (int s = 0; s < 2; s++) {
                s_side[s].search_us = 0;
                s_side[s].fails = 0;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Console
// ---------------------------------------------------------------------------

static bool running(void)
{
    if (s_task) return true;
    printf("the Frame link isn't running: `link frame` switches to it (restarts)\n");
    return false;
}

void frame_print_status(void)
{
    if (!running()) return;
    const int64_t now = esp_timer_get_time();
    for (int s = 0; s < 2; s++) {
        bool known, ready, linked;
        ble_addr_t addr;
        uint32_t rate, itvl;
        uint16_t mv;
        int8_t signal;
        int64_t seen;
        uint8_t type;
        int rssi, status, fast_err;
        unsigned fails, refused;
        portENTER_CRITICAL(&s_mux);
        const side_t *sd = &s_side[s];
        refused = sd->fast_refused;
        fast_err = sd->fast_err;
        known = sd->known;
        addr = sd->addr;
        ready = sd->ready;
        linked = sd->conn != BLE_HS_CONN_HANDLE_NONE;
        rate = sd->rate;
        itvl = sd->itvl_us;
        mv = sd->raw.battery_mv;
        signal = sd->raw.signal;
        seen = sd->seen_us;
        type = sd->seen_type;
        rssi = sd->seen_rssi;
        fails = sd->fails;
        status = sd->fail_status;
        portEXIT_CRITICAL(&s_mux);
        char a[18] = "(none yet)";
        if (known) ble_addr_to_str(&addr, a);
        printf("%-5s %s", SIDE_NAME[s], a);
        if (ready) {
            printf(", connected: %" PRIu32 " reports/s, interval %.2f ms", rate, itvl / 1000.0);
            if (itvl > FAST_ITVL * 1250u && fast_err) {
                if (refused) {
                    printf(" (the dongle's radio refused %.2f ms)", refused * 1.25);
                } else {
                    printf(" (faster refused: %d)", fast_err);
                }
            }
            if (mv) printf(", battery %u mV", mv);
            if (signal) printf(", signal %d dBm", signal);
            printf("\n");
            continue;
        }
        if (linked) {
            printf(", setting up\n");
            continue;
        }
        if (!known) {
            printf(", searching for one\n");
            continue;
        }
        if (seen) {
            printf(", searching: last seen %.1f s ago (%s, %d dBm)", (now - seen) / 1e6, adv_kind(type), rssi);
        } else {
            printf(", searching: not seen since the dongle started (wake it)");
        }
        if (fails) {
            char buf[24];
            printf(", %u connection tries failed, last: %s", fails, fail_text(status, buf, sizeof(buf)));
        }
        printf("\n");
    }
}

void frame_print_live(int seconds)
{
    if (!running()) return;
    if (seconds <= 0) seconds = 5;
    const int64_t end = esp_timer_get_time() + (int64_t)seconds * 1000000;
    while (esp_timer_get_time() < end) {
        for (int s = 0; s < 2; s++) {
            frame_raw_t r;
            bool ready;
            portENTER_CRITICAL(&s_mux);
            r = s_side[s].raw;
            ready = s_side[s].ready;
            portEXIT_CRITICAL(&s_mux);
            if (!ready) continue;
            printf("%c btn %04x stick %6d %6d trig %3u grab %3u | gyro %7" PRId32 " %7" PRId32 " %7" PRId32
                   " accel %7" PRId32 " %7" PRId32 " %7" PRId32 " | touch",
                   s ? 'R' : 'L', r.buttons, r.stick_x, r.stick_y, r.trigger, r.grab, r.gyro[0], r.gyro[1], r.gyro[2],
                   r.accel[0], r.accel[1], r.accel[2]);
            for (int i = 0; i < FRAME_TOUCH_LEN; i++) printf(" %02x", r.touch[i]);
            printf("\n");
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

int frame_set_addr(int side, const char *text)
{
    if (!running()) return -1;
    ble_addr_t a = {0};
    const bool forget = !strcmp(text, "none") || !strcmp(text, "auto");
    if (!forget && ble_addr_from_str(text, &a) != 0) {
        printf("not an address: %s (like aa:bb:cc:dd:ee:ff/r)\n", text);
        return -1;
    }
    if (!forget && !strchr(text, '/')) a.type = BLE_ADDR_RANDOM;   // Frame controllers use random addresses
    uint16_t drop = BLE_HS_CONN_HANDLE_NONE;
    portENTER_CRITICAL(&s_mux);
    side_t *sd = &s_side[side];
    if (sd->conn != BLE_HS_CONN_HANDLE_NONE && (forget || ble_addr_cmp(&sd->addr, &a) != 0)) drop = sd->conn;
    sd->known = !forget;
    sd->addr = a;
    sd->seen_us = 0;
    sd->seen_type = SEEN_NEVER;
    portEXIT_CRITICAL(&s_mux);
    save_addrs();
    if (drop != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(drop, BLE_ERR_REM_USER_CONN_TERM);
    notify_task(EVT_CHANGED);
    printf("%s controller: %s\n", SIDE_NAME[side], forget ? "forgotten; the next one found is used" : text);
    return 0;
}

void frame_swap(void)
{
    if (!running()) return;
    uint16_t drop[2];
    portENTER_CRITICAL(&s_mux);
    const bool known = s_side[0].known;
    const ble_addr_t addr = s_side[0].addr;
    s_side[0].known = s_side[1].known;
    s_side[0].addr = s_side[1].addr;
    s_side[1].known = known;
    s_side[1].addr = addr;
    for (int s = 0; s < 2; s++) {
        drop[s] = s_side[s].conn;
        s_side[s].seen_us = 0;
        s_side[s].seen_type = SEEN_NEVER;
    }
    portEXIT_CRITICAL(&s_mux);
    save_addrs();
    // Reconnect both, so each lands on its new side.
    for (int s = 0; s < 2; s++) {
        if (drop[s] != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(drop[s], BLE_ERR_REM_USER_CONN_TERM);
    }
    notify_task(EVT_CHANGED);
    printf("swapped left and right; reconnecting\n");
}

// ---------------------------------------------------------------------------
// Driver
// ---------------------------------------------------------------------------

static esp_err_t frame_init(void)
{
    if (!frame_uuid128(FRAME_SVC_UUID, s_svc_uuid) || !frame_uuid128(FRAME_CHR_UUID, s_chr_uuid)) {
        return ESP_ERR_INVALID_ARG;
    }
    load_addrs();
    gs_init();
    if (xTaskCreatePinnedToCore(link_task, "frame", TASK_STACK, NULL, TASK_PRIO, &s_task, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

// Before a restart: hang up on both controllers so they start advertising
// again right away. Without this they wait out the supervision timeout first.
static void frame_stop(void)
{
    s_stopping = true;
    if (!s_task || !ble_core_ready()) return;
    if (ble_gap_disc_active()) ble_gap_disc_cancel();
    if (ble_gap_conn_active()) ble_gap_conn_cancel();
    int n = 0;
    for (int s = 0; s < 2; s++) {
        const uint16_t c = s_side[s].conn;
        if (c != BLE_HS_CONN_HANDLE_NONE && ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM) == 0) n++;
    }
    for (int i = 0; n && i < 50; i++) {   // up to 500 ms; it usually takes a few connection events
        if (s_side[0].conn == BLE_HS_CONN_HANDLE_NONE && s_side[1].conn == BLE_HS_CONN_HANDLE_NONE) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (n) ESP_LOGI(TAG, "hung up on the controllers");
}

static bool frame_connected(void)
{
    return s_side[0].ready || s_side[1].ready;
}

// Every remembered controller is back (and at least one is connected).
static bool frame_settled(void)
{
    bool any = false;
    for (int s = 0; s < 2; s++) {
        if (s_side[s].ready) {
            any = true;
        } else if (s_side[s].known) {
            return false;
        }
    }
    return any;
}

static void frame_status(char *buf, size_t len)
{
    const int64_t now = esp_timer_get_time();
    size_t n = 0;
    buf[0] = '\0';
    for (int s = 0; s < 2 && n < len; s++) {
        const side_t *sd = &s_side[s];
        int w;
        if (sd->ready) {
            w = snprintf(buf + n, len - n, "%s%s %lu/s at %g ms", s ? ", " : "", SIDE_NAME[s], (unsigned long)sd->rate,
                         sd->itvl_us / 1000.0);
        } else if (sd->conn != BLE_HS_CONN_HANDLE_NONE) {
            w = snprintf(buf + n, len - n, "%s%s setting up", s ? ", " : "", SIDE_NAME[s]);
        } else {
            const bool seen = sd->seen_us && now - sd->seen_us < SEEN_RECENT_US;
            w = snprintf(buf + n, len - n, "%s%s searching%s", s ? ", " : "", SIDE_NAME[s],
                         !sd->known ? "" : !seen ? " (not seen: wake it)" : sd->fails ? " (seen, not answering)" : "");
        }
        if (w < 0) break;
        n += (size_t)w;
    }
}

const link_driver_t link_frame = {
    .name = "frame",
    .needs_ble = true,
    .init = frame_init,
    .connected = frame_connected,
    .settled = frame_settled,
    .stop = frame_stop,
    .status = frame_status,
};
