// Stand-in controller link: any Bluetooth LE gamepad (HID over GATT), such as
// an Xbox Wireless Controller, an 8BitDo pad or a Steam Controller in BLE mode.
// It lets the whole dongle (remapping, outputs, latency) be tested end to end
// before the Steam Frame Controllers' own link is known.
//
// Buttons follow the layout Android and Linux expect from HID gamepads (the
// one Xbox controllers use): 1 A, 2 B, 4 X, 5 Y, 7 LB, 8 RB, 11 View, 12 Menu,
// 13 Guide, 14 LS, 15 RS. Guide maps to l_steam, so the default profile's
// shift layer works on the stand-in pad too.
#include <stdio.h>
#include <string.h>

#include "ble/ble_core.h"
#include "ble/gattc_sync.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "input/hid_parse.h"
#include "input/input_state.h"
#include "input/link.h"
#include "settings.h"

static const char *TAG = "ble_pad";

#define MAX_REPORTS 8
#define MAP_MAX 1024
#define TASK_STACK 6144
#define TASK_PRIO 6

#define EVT_FOUND (1u << 0)
#define EVT_CONNECTED (1u << 1)
#define EVT_CONNECT_FAILED (1u << 2)
#define EVT_ENC (1u << 3)
#define EVT_DISCONNECTED (1u << 4)
#define EVT_PAIR_NEW (1u << 5)

enum {
    R_BTN0 = 0,          // HID buttons 1..32
    R_X = 32, R_Y, R_Z, R_RZ, R_RX, R_RY, R_BRAKE, R_ACCEL, R_HAT,
    R_HOME, R_RECORD, R_BACK, R_DUP, R_DDOWN, R_DRIGHT, R_DLEFT,
    R_COUNT
};

static const uint32_t ROLE_USAGE[R_COUNT] = {
    [R_X] = HP_USAGE(0x01, 0x30),     [R_Y] = HP_USAGE(0x01, 0x31),     [R_Z] = HP_USAGE(0x01, 0x32),
    [R_RZ] = HP_USAGE(0x01, 0x35),    [R_RX] = HP_USAGE(0x01, 0x33),    [R_RY] = HP_USAGE(0x01, 0x34),
    [R_BRAKE] = HP_USAGE(0x02, 0xC5), [R_ACCEL] = HP_USAGE(0x02, 0xC4), [R_HAT] = HP_USAGE(0x01, 0x39),
    [R_HOME] = HP_USAGE(0x0C, 0x223), [R_RECORD] = HP_USAGE(0x0C, 0xB2), [R_BACK] = HP_USAGE(0x0C, 0x224),
    [R_DUP] = HP_USAGE(0x01, 0x90),   [R_DDOWN] = HP_USAGE(0x01, 0x91), [R_DRIGHT] = HP_USAGE(0x01, 0x92),
    [R_DLEFT] = HP_USAGE(0x01, 0x93),
};

// HID button number - 1 -> input button.
static const int8_t BTN_TO_IN[32] = {
    [0] = IN_A,            [1] = IN_B,            [2] = IN_EXTRA_1,      [3] = IN_X,
    [4] = IN_Y,            [5] = IN_EXTRA_2,      [6] = IN_L_BUMPER,     [7] = IN_R_BUMPER,
    [8] = IN_L_TRIGGER_CLICK, [9] = IN_R_TRIGGER_CLICK, [10] = IN_VIEW, [11] = IN_MENU,
    [12] = IN_L_STEAM,     [13] = IN_L_STICK_CLICK, [14] = IN_R_STICK_CLICK, [15] = IN_EXTRA_3,
    [16] = IN_EXTRA_4,     [17] = -1, [18] = -1, [19] = -1, [20] = -1, [21] = -1, [22] = -1, [23] = -1,
    [24] = -1, [25] = -1, [26] = -1, [27] = -1, [28] = -1, [29] = -1, [30] = -1, [31] = -1,
};

typedef struct {
    uint16_t val_handle;
    uint16_t cccd;
    uint8_t id;
    uint8_t type;   // 1 input, 2 output, 3 feature
} report_t;

static struct {
    TaskHandle_t task;
    volatile uint16_t conn;
    volatile int conn_status;
    volatile int enc_status;
    ble_addr_t addr;
    char name[32];
    report_t rep[MAX_REPORTS];
    int nrep;
    hid_desc_t desc;
    int16_t role_field[R_COUNT];
    int32_t role_raw[R_COUNT];
    uint16_t vid, pid;
    input_state_t st;
    volatile bool ready;
    volatile bool pair_new;
    volatile bool scanning;
    uint32_t reports;
    uint32_t rate;
    uint32_t rate_count;
    int64_t rate_start;
    uint32_t itvl_us;
} g = {.conn = BLE_HS_CONN_HANDLE_NONE};

static uint8_t s_map[MAP_MAX];

// ---------------------------------------------------------------------------
// Report decoding
// ---------------------------------------------------------------------------

static int16_t norm_centered(const hid_field_t *f, int32_t v)
{
    const int64_t lo = f->logical_min, hi = f->logical_max;
    if (hi <= lo) return 0;
    int64_t x = ((int64_t)(v - lo) * 65534) / (hi - lo) - 32767;
    if (x < -32767) x = -32767;
    if (x > 32767) x = 32767;
    return (int16_t)x;
}

static int16_t norm_trigger(const hid_field_t *f, int32_t v)
{
    const int64_t lo = f->logical_min, hi = f->logical_max;
    if (hi <= lo) return 0;
    int64_t x = ((int64_t)(v - lo) * 32767) / (hi - lo);
    if (x < 0) x = 0;
    if (x > 32767) x = 32767;
    return (int16_t)x;
}

static bool has(int role)
{
    return g.role_field[role] >= 0;
}

static int16_t axis_c(int role)
{
    return has(role) ? norm_centered(&g.desc.fields[g.role_field[role]], g.role_raw[role]) : 0;
}

static int16_t axis_t(int role)
{
    return has(role) ? norm_trigger(&g.desc.fields[g.role_field[role]], g.role_raw[role]) : 0;
}

static void rebuild_state(void)
{
    uint32_t b = 0;
    for (int i = 0; i < 32; i++) {
        if (g.role_raw[R_BTN0 + i] && BTN_TO_IN[i] >= 0) b |= INPUT_BIT(BTN_TO_IN[i]);
    }
    if (g.role_raw[R_HOME]) b |= INPUT_BIT(IN_L_STEAM);
    if (g.role_raw[R_RECORD]) b |= INPUT_BIT(IN_EXTRA_4);
    if (g.role_raw[R_BACK]) b |= INPUT_BIT(IN_VIEW);
    if (g.role_raw[R_DUP]) b |= INPUT_BIT(IN_DPAD_UP);
    if (g.role_raw[R_DDOWN]) b |= INPUT_BIT(IN_DPAD_DOWN);
    if (g.role_raw[R_DRIGHT]) b |= INPUT_BIT(IN_DPAD_RIGHT);
    if (g.role_raw[R_DLEFT]) b |= INPUT_BIT(IN_DPAD_LEFT);
    if (has(R_HAT)) {
        const hid_field_t *f = &g.desc.fields[g.role_field[R_HAT]];
        const int32_t v = g.role_raw[R_HAT] - f->logical_min;
        const int32_t range = f->logical_max - f->logical_min;
        int dir = -1;   // 0 up, clockwise, 8 directions
        if (v >= 0 && v <= range) dir = (range == 3) ? v * 2 : v;
        static const uint8_t HAT_BITS[8] = {0x1, 0x9, 0x8, 0xA, 0x2, 0x6, 0x4, 0x5};   // up=1 down=2 left=4 right=8
        if (dir >= 0 && dir < 8) {
            const uint8_t m = HAT_BITS[dir];
            if (m & 1) b |= INPUT_BIT(IN_DPAD_UP);
            if (m & 2) b |= INPUT_BIT(IN_DPAD_DOWN);
            if (m & 4) b |= INPUT_BIT(IN_DPAD_LEFT);
            if (m & 8) b |= INPUT_BIT(IN_DPAD_RIGHT);
        }
    }
    g.st.buttons = b;
    g.st.axis[IN_AX_LX] = axis_c(R_X);
    g.st.axis[IN_AX_LY] = axis_c(R_Y);
    // Right stick on Z/Rz (Xbox, Android, DualShock layout) or Rx/Ry (Linux layout).
    const bool right_on_z = has(R_Z) && has(R_RZ);
    g.st.axis[IN_AX_RX] = right_on_z ? axis_c(R_Z) : axis_c(R_RX);
    g.st.axis[IN_AX_RY] = right_on_z ? axis_c(R_RZ) : axis_c(R_RY);
    if (has(R_BRAKE) || has(R_ACCEL)) {
        g.st.axis[IN_AX_LT] = axis_t(R_BRAKE);
        g.st.axis[IN_AX_RT] = axis_t(R_ACCEL);
    } else if (right_on_z) {
        g.st.axis[IN_AX_LT] = axis_t(R_RX);
        g.st.axis[IN_AX_RT] = axis_t(R_RY);
    } else {
        g.st.axis[IN_AX_LT] = axis_t(R_Z);
        g.st.axis[IN_AX_RT] = axis_t(R_RZ);
    }
}

static void decode_report(uint8_t id, const uint8_t *data, uint16_t len)
{
    for (int r = 0; r < R_COUNT; r++) {
        const int fi = g.role_field[r];
        if (fi < 0) continue;
        const hid_field_t *f = &g.desc.fields[fi];
        if (g.desc.uses_report_ids && f->report_id != id) continue;
        g.role_raw[r] = hid_get(f, data, len, 0);
    }
    rebuild_state();
}

static void build_roles(void)
{
    for (int r = 0; r < R_COUNT; r++) {
        g.role_field[r] = -1;
        g.role_raw[r] = 0;
    }
    for (int i = 0; i < 32; i++) {
        g.role_field[R_BTN0 + i] = (int16_t)hid_find(&g.desc, HP_USAGE(0x09, i + 1));
    }
    for (int r = R_X; r < R_COUNT; r++) {
        g.role_field[r] = (int16_t)hid_find(&g.desc, ROLE_USAGE[r]);
    }
    // A centered hat reports a value outside its range: start there.
    if (has(R_HAT)) {
        g.role_raw[R_HAT] = g.desc.fields[g.role_field[R_HAT]].logical_min - 1;
    }
    // Sticks start centered.
    const int centered[] = {R_X, R_Y, R_Z, R_RZ, R_RX, R_RY};
    for (size_t i = 0; i < sizeof(centered) / sizeof(centered[0]); i++) {
        if (has(centered[i])) {
            const hid_field_t *f = &g.desc.fields[g.role_field[centered[i]]];
            g.role_raw[centered[i]] = (f->logical_min + f->logical_max) / 2;
        }
    }
    int buttons = 0;
    for (int i = 0; i < 32; i++) buttons += has(R_BTN0 + i);
    ESP_LOGI(TAG, "report map: %d fields, %d buttons, hat %s, sticks %s, triggers %s", g.desc.count, buttons,
             has(R_HAT) ? "yes" : "no", (has(R_Z) && has(R_RZ)) ? "X/Y + Z/Rz" : "X/Y + Rx/Ry",
             (has(R_BRAKE) || has(R_ACCEL)) ? "brake/accelerator" : "axes");
}

// ---------------------------------------------------------------------------
// GAP
// ---------------------------------------------------------------------------

static void notify_task(uint32_t bits)
{
    if (g.task) xTaskNotify(g.task, bits, eSetBits);
}

// Drops events left over from an earlier step.
static void clear_bits(void)
{
    xTaskNotifyStateClear(NULL);
    ulTaskNotifyValueClear(NULL, UINT32_MAX);
}

static void publish_neutral(void)
{
    memset(&g.st, 0, sizeof(g.st));
    g.st.t_rx_us = esp_timer_get_time();
    input_publish(&g.st);
}

static int conn_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        g.conn_status = event->connect.status;
        if (event->connect.status == 0) {
            g.conn = event->connect.conn_handle;
            if (ble_gap_conn_find(g.conn, &desc) == 0) g.itvl_us = desc.conn_itvl * 1250;
            notify_task(EVT_CONNECTED);
        } else {
            notify_task(EVT_CONNECT_FAILED);
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "pad disconnected (reason 0x%x)", event->disconnect.reason);
        g.conn = BLE_HS_CONN_HANDLE_NONE;
        g.ready = false;
        g.enc_status = -1;
        publish_neutral();
        notify_task(EVT_DISCONNECTED);
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        g.enc_status = event->enc_change.status;
        notify_task(EVT_ENC);
        return 0;
    case BLE_GAP_EVENT_CONN_UPDATE:
        if (ble_gap_conn_find(event->conn_update.conn_handle, &desc) == 0) g.itvl_us = desc.conn_itvl * 1250;
        return 0;
    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
        // Accept, but at the fastest interval the pad allows.
        if (event->conn_update_req.self_params) {
            struct ble_gap_upd_params *p = event->conn_update_req.self_params;
            const uint16_t fastest = event->conn_update_req.peer_params->itvl_min < 6
                                         ? 6
                                         : event->conn_update_req.peer_params->itvl_min;
            p->itvl_min = p->itvl_max = fastest;
            p->latency = 0;
        }
        return 0;
    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (!g.ready) return 0;
        const int64_t now = esp_timer_get_time();
        uint8_t buf[64];
        const uint16_t n = OS_MBUF_PKTLEN(event->notify_rx.om) < sizeof(buf) ? OS_MBUF_PKTLEN(event->notify_rx.om)
                                                                            : sizeof(buf);
        os_mbuf_copydata(event->notify_rx.om, 0, n, buf);
        for (int i = 0; i < g.nrep; i++) {
            if (g.rep[i].val_handle == event->notify_rx.attr_handle) {
                decode_report(g.rep[i].id, buf, n);
                g.st.connected = INPUT_SIDE_LEFT | INPUT_SIDE_RIGHT;
                g.st.t_rx_us = now;
                input_publish(&g.st);
                g.reports++;
                g.rate_count++;
                if (now - g.rate_start >= 1000000) {
                    g.rate = (uint32_t)((uint64_t)g.rate_count * 1000000 / (uint64_t)(now - g.rate_start));
                    g.rate_count = 0;
                    g.rate_start = now;
                }
                break;
            }
        }
        return 0;
    }
    case BLE_GAP_EVENT_REPEAT_PAIRING:
        return ble_core_repeat_pairing(event);
    default:
        return 0;
    }
}

static bool name_says_gamepad(const char *n)
{
    static const char *const words[] = {"controller", "gamepad", "game pad", "joystick", "pad"};
    for (size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++) {
        const size_t len = strlen(words[w]);
        for (const char *p = n; *p; p++) {
            if (strncasecmp(p, words[w], len) == 0) return true;
        }
    }
    return false;
}

static int scan_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        g.scanning = false;
        return 0;
    }
    if (event->type != BLE_GAP_EVENT_DISC || g.conn != BLE_HS_CONN_HANDLE_NONE) {
        return 0;
    }
    const struct ble_gap_disc_desc *d = &event->disc;
    const settings_t *s = settings_get();
    bool pick = false;
    struct ble_hs_adv_fields f;
    const bool parsed = ble_hs_adv_parse_fields(&f, d->data, d->length_data) == 0;
    if (s->peer_valid && !g.pair_new) {
        pick = memcmp(d->addr.val, s->peer_addr, 6) == 0;
    } else if (parsed && (d->event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND ||
                          d->event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND)) {
        bool hid = false;
        for (int i = 0; i < f.num_uuids16; i++) hid |= f.uuids16[i].value == 0x1812;
        const bool pad_look = f.appearance_is_present && (f.appearance == 0x03C4 || f.appearance == 0x03C3);
        char name[32] = "";
        if (f.name && f.name_len) {
            const size_t n = f.name_len < sizeof(name) - 1 ? f.name_len : sizeof(name) - 1;
            memcpy(name, f.name, n);
            name[n] = '\0';
        }
        pick = pad_look || (hid && (g.pair_new || name_says_gamepad(name)));
    }
    if (!pick) {
        return 0;
    }
    g.addr = d->addr;
    g.name[0] = '\0';
    if (parsed && f.name && f.name_len) {
        const size_t n = f.name_len < sizeof(g.name) - 1 ? f.name_len : sizeof(g.name) - 1;
        memcpy(g.name, f.name, n);
        g.name[n] = '\0';
    }
    ble_gap_disc_cancel();
    g.scanning = false;
    notify_task(EVT_FOUND);
    return 0;
}

static void start_scan(void)
{
    if (ble_gap_disc_active()) return;
    const struct ble_gap_disc_params p = {
        .itvl = 0x40,      // 40 ms
        .window = 0x30,    // 30 ms
        .passive = 0,
        .filter_duplicates = 1,
    };
    const int rc = ble_gap_disc(ble_core_own_addr_type(), 30000, &p, scan_event, NULL);
    g.scanning = rc == 0 || rc == BLE_HS_EALREADY;
    if (rc != 0 && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "scan error %d", rc);
}

// ---------------------------------------------------------------------------
// Connection task
// ---------------------------------------------------------------------------

static uint32_t wait_bits(uint32_t want, int ms)
{
    uint32_t got = 0;
    const TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
    for (;;) {
        const TickType_t now = xTaskGetTickCount();
        if ((int32_t)(end - now) <= 0) return got;
        uint32_t bits = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &bits, end - now) == pdTRUE) {
            got |= bits;
            if (got & (want | EVT_DISCONNECTED | EVT_PAIR_NEW)) return got;
        }
    }
}

static bool secure_link(void)
{
    g.enc_status = -2;
    ulTaskNotifyValueClear(NULL, EVT_ENC);
    if (ble_gap_security_initiate(g.conn) != 0) return false;
    const uint32_t got = wait_bits(EVT_ENC, 20000);
    if (!(got & EVT_ENC)) return false;
    if (g.enc_status == 0) return true;
    // The pad forgot our keys (re-paired with something else): drop ours and pair again.
    ESP_LOGW(TAG, "encryption failed (%d); pairing again", g.enc_status);
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(g.conn, &desc) == 0) ble_store_util_delete_peer(&desc.peer_id_addr);
    g.enc_status = -2;
    if (ble_gap_security_initiate(g.conn) != 0) return false;
    return (wait_bits(EVT_ENC, 20000) & EVT_ENC) && g.enc_status == 0;
}

static bool setup_hid(void)
{
    static gs_svc_t svcs[16];
    static gs_chr_t chrs[24];
    static gs_dsc_t dscs[6];
    const uint16_t conn = g.conn;
    int nsvc = 0, rc;
    gs_exchange_mtu(conn);
    rc = gs_disc_svcs(conn, svcs, 16, &nsvc);
    if (rc != 0) return false;
    int hid = -1, dis = -1;
    for (int i = 0; i < nsvc; i++) {
        const uint16_t u = gs_uuid16(&svcs[i].uuid);
        if (u == 0x1812 && hid < 0) hid = i;
        if (u == 0x180A && dis < 0) dis = i;
    }
    if (hid < 0) {
        ESP_LOGW(TAG, "no HID service: not a gamepad");
        return false;
    }
    g.vid = g.pid = 0;
    if (dis >= 0) {
        int nchr = 0;
        gs_disc_chrs(conn, svcs[dis].start, svcs[dis].end, chrs, 24, &nchr);
        for (int i = 0; i < nchr; i++) {
            if (gs_uuid16(&chrs[i].uuid) == 0x2A50) {
                uint8_t pnp[7];
                uint16_t n = 0;
                if (gs_read(conn, chrs[i].val_handle, pnp, sizeof(pnp), &n) == 0 && n == 7) {
                    g.vid = (uint16_t)(pnp[1] | pnp[2] << 8);
                    g.pid = (uint16_t)(pnp[3] | pnp[4] << 8);
                }
            }
        }
    }
    int nchr = 0;
    rc = gs_disc_chrs(conn, svcs[hid].start, svcs[hid].end, chrs, 24, &nchr);
    if (rc != 0) return false;
    uint16_t map_handle = 0, proto_handle = 0;
    g.nrep = 0;
    for (int i = 0; i < nchr; i++) {
        const uint16_t u = gs_uuid16(&chrs[i].uuid);
        if (u == 0x2A4B) map_handle = chrs[i].val_handle;
        if (u == 0x2A4E) proto_handle = chrs[i].val_handle;
        if (u != 0x2A4D || g.nrep >= MAX_REPORTS) continue;
        report_t *r = &g.rep[g.nrep++];
        memset(r, 0, sizeof(*r));
        r->val_handle = chrs[i].val_handle;
        r->type = (chrs[i].properties & BLE_GATT_CHR_PROP_NOTIFY) ? 1 : 2;
        const uint16_t end = (i + 1 < nchr) ? (uint16_t)(chrs[i + 1].def_handle - 1) : svcs[hid].end;
        int ndsc = 0;
        gs_disc_dscs(conn, chrs[i].val_handle, end, dscs, 6, &ndsc);
        for (int k = 0; k < ndsc; k++) {
            const uint16_t du = gs_uuid16(&dscs[k].uuid);
            if (du == 0x2902) r->cccd = dscs[k].handle;
            if (du == 0x2908) {
                uint8_t ref[2];
                uint16_t n = 0;
                if (gs_read(conn, dscs[k].handle, ref, 2, &n) == 0 && n == 2) {
                    r->id = ref[0];
                    r->type = ref[1];
                }
            }
        }
    }
    if (!map_handle) {
        ESP_LOGW(TAG, "no report map");
        return false;
    }
    uint16_t map_len = 0;
    rc = gs_read(conn, map_handle, s_map, sizeof(s_map), &map_len);
    if (rc != 0 || hid_parse(s_map, map_len, &g.desc) != 0) {
        ESP_LOGW(TAG, "report map unreadable (%d)", rc);
        return false;
    }
    build_roles();
    if (proto_handle) {
        const uint8_t report_mode = 1;
        ble_gattc_write_no_rsp_flat(conn, proto_handle, &report_mode, 1);
    }
    int subscribed = 0;
    for (int i = 0; i < g.nrep; i++) {
        if (g.rep[i].type != 1 || !g.rep[i].cccd) continue;
        const uint8_t on[2] = {1, 0};
        if (gs_write(conn, g.rep[i].cccd, on, 2) == 0) subscribed++;
    }
    if (!subscribed) {
        ESP_LOGW(TAG, "could not subscribe to any input report");
        return false;
    }
    ESP_LOGI(TAG, "pad ready: \"%s\" %04x:%04x, %d input report(s), interval %.2f ms", g.name, g.vid, g.pid,
             subscribed, g.itvl_us / 1000.0);
    return true;
}

static void remember_peer(void)
{
    const settings_t *cur = settings_get();
    if (cur->peer_valid && !memcmp(cur->peer_addr, g.addr.val, 6)) return;
    settings_t s = *cur;
    s.peer_valid = 1;
    s.peer_addr_type = g.addr.type;
    memcpy(s.peer_addr, g.addr.val, 6);
    settings_save(&s);
    ESP_LOGI(TAG, "remembered this pad; `pair` forgets it");
}

static void link_task(void *arg)
{
    (void)arg;
    char addr[18];
    for (;;) {
        while (!ble_core_ready()) vTaskDelay(pdMS_TO_TICKS(100));
        const settings_t *s = settings_get();
        if (s->peer_valid && !g.pair_new) {
            ble_addr_t a = {.type = s->peer_addr_type};
            memcpy(a.val, s->peer_addr, 6);
            ESP_LOGI(TAG, "looking for the remembered pad %s (turn it on)", ble_addr_to_str(&a, addr));
        } else {
            ESP_LOGI(TAG, "looking for a Bluetooth gamepad: put one in pairing mode");
        }
        uint32_t got = 0;
        clear_bits();
        while (!(got & EVT_FOUND)) {
            start_scan();
            got = wait_bits(EVT_FOUND, 31000);
        }
        ESP_LOGI(TAG, "connecting to %s \"%s\"", ble_addr_to_str(&g.addr, addr), g.name);
        const struct ble_gap_conn_params cp = {
            .scan_itvl = 0x10,
            .scan_window = 0x10,
            .itvl_min = 6,                 // 7.5 ms, the fastest Bluetooth LE allows
            .itvl_max = 6,
            .latency = 0,
            .supervision_timeout = 100,    // 1 s
            .min_ce_len = 0,
            .max_ce_len = 0,
        };
        clear_bits();
        if (ble_gap_connect(ble_core_own_addr_type(), &g.addr, 10000, &cp, conn_event, NULL) != 0) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        got = wait_bits(EVT_CONNECTED | EVT_CONNECT_FAILED, 11000);
        if (!(got & EVT_CONNECTED)) {
            ble_gap_conn_cancel();
            continue;
        }
        if (!secure_link()) {
            ESP_LOGW(TAG, "pairing failed; continuing without encryption");
        }
        if (g.conn == BLE_HS_CONN_HANDLE_NONE) continue;
        if (!setup_hid()) {
            ble_gap_terminate(g.conn, BLE_ERR_REM_USER_CONN_TERM);
            wait_bits(EVT_DISCONNECTED, 3000);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        g.rate_start = esp_timer_get_time();
        g.rate_count = 0;
        g.ready = true;
        g.pair_new = false;
        remember_peer();
        // Connected: wait until it drops or a new pairing is requested.
        got = 0;
        while (!(got & (EVT_DISCONNECTED | EVT_PAIR_NEW))) {
            got = wait_bits(EVT_DISCONNECTED | EVT_PAIR_NEW, 60000);
        }
        if (g.conn != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(g.conn, BLE_ERR_REM_USER_CONN_TERM);
            wait_bits(EVT_DISCONNECTED, 3000);
        }
    }
}

void ble_gamepad_pair_new(void)
{
    settings_t s = *settings_get();
    s.peer_valid = 0;
    settings_save(&s);
    g.pair_new = true;
    if (ble_gap_disc_active()) ble_gap_disc_cancel();
    notify_task(EVT_PAIR_NEW);
    ESP_LOGI(TAG, "forgot the remembered pad; put the new one in pairing mode");
}

static esp_err_t pad_init(void)
{
    for (int r = 0; r < R_COUNT; r++) g.role_field[r] = -1;
    gs_init();
    if (xTaskCreatePinnedToCore(link_task, "ble_pad", TASK_STACK, NULL, TASK_PRIO, &g.task, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static bool pad_connected(void)
{
    return g.ready;
}

static void pad_status(char *buf, size_t len)
{
    char addr[18];
    if (g.ready) {
        snprintf(buf, len, "stand-in pad \"%s\" %s (%04x:%04x), interval %.2f ms, %lu reports/s", g.name,
                 ble_addr_to_str(&g.addr, addr), g.vid, g.pid, g.itvl_us / 1000.0, (unsigned long)g.rate);
    } else if (g.conn != BLE_HS_CONN_HANDLE_NONE) {
        snprintf(buf, len, "stand-in pad: setting up \"%s\"", g.name);
    } else {
        snprintf(buf, len, "stand-in pad: %s", g.pair_new || !settings_get()->peer_valid
                                                   ? "searching, put a gamepad in pairing mode"
                                                   : "searching for the remembered pad");
    }
}

const link_driver_t link_ble_gamepad = {
    .name = "ble_gamepad",
    .needs_ble = true,
    .init = pad_init,
    .connected = pad_connected,
    .status = pad_status,
};
