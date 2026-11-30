// Bluetooth LE output (HID over GATT), in two personalities:
//   ble_hid        a generic gamepad (+ optional keyboard) for phones, tablets and PCs
//   ble_dualsense  a DualSense Edge, with gyro, for Steam, SDL games, Linux and Android
//
// Latency: the host picks the connection interval (we ask for 7.5 to 15 ms).
// Notifications are rate limited to about two per connection interval and
// always carry the newest state, so the radio queue never holds stale reports.
#include <stdio.h>
#include <string.h>

#include "ble/ble_core.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "output/dualsense.h"
#include "output/hid_report.h"
#include "output/output.h"
#include "sdkconfig.h"
#include "services/gap/ble_svc_gap.h"

static const char *TAG = "ble_hid";

#define APPEARANCE_GAMEPAD 0x03C4
#define HID_INFO_FLAGS 0x02   // normally connectable
#define DS_MIN_MTU (DS_BT_FULL_LEN + 3)
#define ADV_NAME_MAX 18       // what flags, appearance and the HID service leave free

static const uint8_t s_map_gamepad[] = {HID_DESC_GAMEPAD(0x85, HID_REPORT_ID_GAMEPAD, )};
static const uint8_t s_map_both[] = {
    HID_DESC_GAMEPAD(0x85, HID_REPORT_ID_GAMEPAD, ),
    HID_DESC_KEYBOARD(0x85, HID_REPORT_ID_KEYBOARD, ),
};

static bool s_ds;                     // DualSense personality
static bool s_keyboard;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_h_gamepad, s_h_keyboard, s_h_kbd_out, s_h_battery;
static uint16_t s_h_ds_simple, s_h_ds_full;
static bool s_sub_gamepad, s_sub_keyboard;
static bool s_sub_ds_simple, s_sub_ds_full;
static volatile bool s_ds_full;       // the host asked for full reports
static bool s_mtu_warned;
static uint8_t s_ds_counter;
static uint8_t s_rumble_left, s_rumble_right;
static uint8_t s_mac[6];              // our address, most significant byte first
static bool s_encrypted;
static uint8_t s_protocol_mode = 1;   // report protocol
static uint8_t s_battery = 100;
static uint8_t s_kbd_leds;
static uint32_t s_itvl_us = 15000;
static ble_addr_t s_peer;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static pad_state_t s_latest;
static uint8_t s_pending;             // bit 0 gamepad, bit 1 keyboard
static int64_t s_last_tx_us;
static esp_timer_handle_t s_tx_timer;
static uint32_t s_tx_fail;

// What each host connection did, so `status` can say why a host went away.
enum {
    DID_MAP = 1 << 0,       // read the HID report map
    DID_SUB = 1 << 1,       // subscribed to an input report
    DID_FEATURE = 1 << 2,   // read a feature report (DualSense)
    DID_OUTPUT = 1 << 3,    // sent an output report (DualSense)
    DID_REPAIR = 1 << 4,    // paired again over an old pairing
};
typedef struct {
    ble_addr_t peer;
    int64_t start_us, end_us;
    int reason;             // why it ended (NimBLE status)
    bool enc_on;            // the link was encrypted
    int enc_err;            // the last security step that failed (NimBLE status), 0 if none
    uint16_t mtu;
    uint8_t did;
    uint32_t sent;          // reports sent
    const char *note;       // a request the host never answered, if any
} host_session_t;
static host_session_t s_cur, s_prev;   // this connection, and the last one that ended
static uint32_t s_links;               // host connections since boot
static uint8_t s_param_tries;          // connection parameter requests on this connection

// Requests to the host wait until it has finished connecting: a request it
// leaves unanswered makes the Bluetooth stack hang up after 30 seconds, and
// some hosts (iPads) ignore requests that arrive while they set up the link.
#define SETUP_MTU_US 1500000      // hosts exchange the MTU themselves well within this
#define SETUP_PARAMS_US 5000000   // then ask for connection settings
static esp_timer_handle_t s_setup_timer;
static uint16_t s_setup_conn = BLE_HS_CONN_HANDLE_NONE;
static uint8_t s_setup_step;

// Report Reference descriptor values: report ID, type (1 input, 2 output, 3 feature).
static const uint8_t s_ref_gamepad_in[2] = {HID_REPORT_ID_GAMEPAD, 1};
static const uint8_t s_ref_keyboard_in[2] = {HID_REPORT_ID_KEYBOARD, 1};
static const uint8_t s_ref_keyboard_out[2] = {HID_REPORT_ID_KEYBOARD, 2};
static const uint8_t s_ref_ds_simple[2] = {DS_ID_SIMPLE, 1};
static const uint8_t s_ref_ds_full[2] = {DS_ID_BT_FULL, 1};
static const uint8_t s_ref_ds_out[2] = {DS_ID_BT_FULL, 2};
static const uint8_t s_ref_ds_cal[2] = {DS_ID_CALIBRATION, 3};
static const uint8_t s_ref_ds_pair[2] = {DS_ID_PAIRING, 3};
static const uint8_t s_ref_ds_fw[2] = {DS_ID_FIRMWARE, 3};

enum {
    ARG_REPORT_MAP = 1,
    ARG_HID_INFO,
    ARG_CONTROL_POINT,
    ARG_PROTOCOL_MODE,
    ARG_GAMEPAD_IN,
    ARG_KEYBOARD_IN,
    ARG_KEYBOARD_OUT,
    ARG_BATTERY,
    ARG_MANUFACTURER,
    ARG_PNP_ID,
    ARG_DS_SIMPLE_IN,     // DualSense arguments from here on
    ARG_DS_FULL_IN,
    ARG_DS_OUT,
    ARG_DS_FEATURE,       // with the report ID in bits 8-15
};

#define ARG_FEATURE(id) (ARG_DS_FEATURE | ((id) << 8))

static void start_advertising(void);

static int append(struct ble_gatt_access_ctxt *ctxt, const void *data, size_t len)
{
    return os_mbuf_append(ctxt->om, data, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static uint32_t sensor_ts(void)
{
    return (uint32_t)(esp_timer_get_time() * 3);   // 1/3 us units; wraps every 24 minutes
}

static pad_state_t latest(void)
{
    portENTER_CRITICAL(&s_mux);
    const pad_state_t pad = s_latest;
    portEXIT_CRITICAL(&s_mux);
    return pad;
}

// A real DualSense switches to its full report once the host reads a feature
// report or sends an output report; hosts that want motion do one of those.
static void ds_enter_full_mode(const char *why)
{
    if (s_ds_full) {
        return;
    }
    s_ds_full = true;
    ESP_LOGI(TAG, "DualSense: full reports on (%s)", why);
    portENTER_CRITICAL(&s_mux);
    s_pending |= 1;
    portEXIT_CRITICAL(&s_mux);
}

static int ds_access(int which, struct ble_gatt_access_ctxt *ctxt)
{
    if (which == ARG_DS_SIMPLE_IN) {
        const pad_state_t pad = latest();
        uint8_t r[DS_BT_SIMPLE_LEN];
        ds_pack_bt_simple(&pad, s_ds_counter, r);
        return append(ctxt, r, sizeof(r));
    }
    if (which == ARG_DS_FULL_IN) {
        const pad_state_t pad = latest();
        uint8_t r[DS_BT_FULL_LEN];
        ds_pack_bt_full(&pad, s_ds_counter, sensor_ts(), r);
        return append(ctxt, r, sizeof(r));
    }
    if (which == ARG_DS_OUT) {
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
            uint8_t body[DS_BT_OUT_LEN];
            const uint16_t n = OS_MBUF_PKTLEN(ctxt->om) < sizeof(body) ? OS_MBUF_PKTLEN(ctxt->om) : sizeof(body);
            os_mbuf_copydata(ctxt->om, 0, n, body);
            ds_parse_output(body, n, true, &s_rumble_left, &s_rumble_right);
            s_cur.did |= DID_OUTPUT;
            ds_enter_full_mode("the host sent an output report");
            return 0;
        }
        static const uint8_t zero[DS_BT_OUT_LEN];
        return append(ctxt, zero, sizeof(zero));
    }
    // Feature reports.
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return 0;   // Set Feature: accepted and ignored
    }
    uint8_t buf[DS_FIRMWARE_LEN];
    const size_t n = ds_feature((uint8_t)(which >> 8), s_mac, buf, sizeof(buf));
    if (n == 0) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    s_cur.did |= DID_FEATURE;
    ds_enter_full_mode("the host read a feature report");
    return append(ctxt, buf, n);
}

static int chr_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    const int which = (int)(intptr_t)arg;
    if ((which & 0xFF) >= ARG_DS_SIMPLE_IN) {
        return ds_access(which, ctxt);
    }
    switch (which) {
    case ARG_REPORT_MAP:
        s_cur.did |= DID_MAP;
        if (s_ds) {
            return append(ctxt, ds_report_map_bt, ds_report_map_bt_len);
        }
        return s_keyboard ? append(ctxt, s_map_both, sizeof(s_map_both))
                          : append(ctxt, s_map_gamepad, sizeof(s_map_gamepad));
    case ARG_HID_INFO: {
        const uint8_t info[4] = {0x11, 0x01, 0x00, HID_INFO_FLAGS};   // HID 1.11, no country
        return append(ctxt, info, sizeof(info));
    }
    case ARG_CONTROL_POINT:
        return 0;   // suspend / exit suspend: nothing to do
    case ARG_PROTOCOL_MODE:
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
            if (OS_MBUF_PKTLEN(ctxt->om) >= 1) {
                os_mbuf_copydata(ctxt->om, 0, 1, &s_protocol_mode);
            }
            return 0;
        }
        return append(ctxt, &s_protocol_mode, 1);
    case ARG_GAMEPAD_IN: {
        const pad_state_t pad = latest();
        dongle_gamepad_report_t r;
        hid_pack_gamepad(&pad, &r);
        return append(ctxt, &r, sizeof(r));
    }
    case ARG_KEYBOARD_IN: {
        const pad_state_t pad = latest();
        uint8_t r[HID_KEYBOARD_REPORT_LEN];
        hid_pack_keyboard(&pad, r);
        return append(ctxt, r, sizeof(r));
    }
    case ARG_KEYBOARD_OUT:
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
            if (OS_MBUF_PKTLEN(ctxt->om) >= 1) {
                os_mbuf_copydata(ctxt->om, 0, 1, &s_kbd_leds);
            }
            return 0;
        }
        return append(ctxt, &s_kbd_leds, 1);
    case ARG_BATTERY:
        return append(ctxt, &s_battery, 1);
    case ARG_MANUFACTURER: {
        static const char name[] = "Frame Dongle";
        return append(ctxt, name, sizeof(name) - 1);
    }
    case ARG_PNP_ID: {
        // Vendor ID source 2 = USB-IF. Hosts pick their driver from these IDs.
        const uint16_t vid = s_ds ? DS_VID : DONGLE_USB_VID;
        const uint16_t pid = s_ds ? DS_PID_EDGE : DONGLE_USB_PID;
        const uint8_t pnp[7] = {0x02, vid & 0xFF, vid >> 8, pid & 0xFF, pid >> 8, 0x00, 0x01};
        return append(ctxt, pnp, sizeof(pnp));
    }
    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

static int ref_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    return append(ctxt, arg, 2);
}

// ---- GATT tables ----

#define REPORT_REF(ref)                                                                                       \
    (struct ble_gatt_dsc_def[])                                                                               \
    {                                                                                                         \
        {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,                \
         .access_cb = ref_access, .arg = (void *)(ref)},                                                      \
        {0},                                                                                                  \
    }

#define CHR_PROTOCOL_MODE                                                                                     \
    {.uuid = BLE_UUID16_DECLARE(0x2A4E), .access_cb = chr_access, .arg = (void *)ARG_PROTOCOL_MODE,           \
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE_ENC}
#define CHR_REPORT_MAP                                                                                        \
    {.uuid = BLE_UUID16_DECLARE(0x2A4B), .access_cb = chr_access, .arg = (void *)ARG_REPORT_MAP,              \
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC}
#define CHR_HID_INFO                                                                                          \
    {.uuid = BLE_UUID16_DECLARE(0x2A4A), .access_cb = chr_access, .arg = (void *)ARG_HID_INFO,                \
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC}
#define CHR_CONTROL_POINT                                                                                     \
    {.uuid = BLE_UUID16_DECLARE(0x2A4C), .access_cb = chr_access, .arg = (void *)ARG_CONTROL_POINT,           \
     .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC}
#define CHR_INPUT(arg_, ref, handle)                                                                          \
    {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = chr_access, .arg = (void *)(arg_),                      \
     .descriptors = REPORT_REF(ref), .val_handle = (handle),                                                  \
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ_ENC}
#define CHR_WRITABLE(arg_, ref, handle)                                                                       \
    {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = chr_access, .arg = (void *)(arg_),                      \
     .descriptors = REPORT_REF(ref), .val_handle = (handle),                                                  \
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP |                      \
              BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE_ENC}
#define CHR_FEATURE(id, ref)                                                                                  \
    {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = chr_access, .arg = (void *)ARG_FEATURE(id),             \
     .descriptors = REPORT_REF(ref),                                                                          \
     .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE_ENC}

#define SVC_BATTERY                                                                                           \
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,                                                                       \
     .uuid = BLE_UUID16_DECLARE(0x180F),                                                                      \
     .characteristics = (struct ble_gatt_chr_def[]){                                                          \
         {.uuid = BLE_UUID16_DECLARE(0x2A19), .access_cb = chr_access, .arg = (void *)ARG_BATTERY,            \
          .val_handle = &s_h_battery, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY},                  \
         {0},                                                                                                 \
     }}

#define SVC_DEVICE_INFO                                                                                       \
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,                                                                       \
     .uuid = BLE_UUID16_DECLARE(0x180A),                                                                      \
     .characteristics = (struct ble_gatt_chr_def[]){                                                          \
         {.uuid = BLE_UUID16_DECLARE(0x2A29), .access_cb = chr_access, .arg = (void *)ARG_MANUFACTURER,       \
          .flags = BLE_GATT_CHR_F_READ},                                                                      \
         {.uuid = BLE_UUID16_DECLARE(0x2A50), .access_cb = chr_access, .arg = (void *)ARG_PNP_ID,             \
          .flags = BLE_GATT_CHR_F_READ},                                                                      \
         {0},                                                                                                 \
     }}

static const struct ble_gatt_svc_def s_svcs_gamepad[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = BLE_UUID16_DECLARE(0x1812),
     .characteristics = (struct ble_gatt_chr_def[]){
         CHR_PROTOCOL_MODE,
         CHR_REPORT_MAP,
         CHR_HID_INFO,
         CHR_CONTROL_POINT,
         CHR_INPUT(ARG_GAMEPAD_IN, s_ref_gamepad_in, &s_h_gamepad),
         {0},
     }},
    SVC_BATTERY,
    SVC_DEVICE_INFO,
    {0},
};

static const struct ble_gatt_svc_def s_svcs_both[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = BLE_UUID16_DECLARE(0x1812),
     .characteristics = (struct ble_gatt_chr_def[]){
         CHR_PROTOCOL_MODE,
         CHR_REPORT_MAP,
         CHR_HID_INFO,
         CHR_CONTROL_POINT,
         CHR_INPUT(ARG_GAMEPAD_IN, s_ref_gamepad_in, &s_h_gamepad),
         CHR_INPUT(ARG_KEYBOARD_IN, s_ref_keyboard_in, &s_h_keyboard),
         CHR_WRITABLE(ARG_KEYBOARD_OUT, s_ref_keyboard_out, &s_h_kbd_out),
         {0},
     }},
    SVC_BATTERY,
    SVC_DEVICE_INFO,
    {0},
};

static const struct ble_gatt_svc_def s_svcs_dualsense[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = BLE_UUID16_DECLARE(0x1812),
     .characteristics = (struct ble_gatt_chr_def[]){
         CHR_PROTOCOL_MODE,
         CHR_REPORT_MAP,
         CHR_HID_INFO,
         CHR_CONTROL_POINT,
         CHR_INPUT(ARG_DS_SIMPLE_IN, s_ref_ds_simple, &s_h_ds_simple),
         CHR_INPUT(ARG_DS_FULL_IN, s_ref_ds_full, &s_h_ds_full),
         CHR_WRITABLE(ARG_DS_OUT, s_ref_ds_out, NULL),
         CHR_FEATURE(DS_ID_CALIBRATION, s_ref_ds_cal),
         CHR_FEATURE(DS_ID_PAIRING, s_ref_ds_pair),
         CHR_FEATURE(DS_ID_FIRMWARE, s_ref_ds_fw),
         {0},
     }},
    SVC_BATTERY,
    SVC_DEVICE_INFO,
    {0},
};

// ---- Sending ----

static bool notify(uint16_t conn, uint16_t handle, const void *data, size_t len)
{
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    const bool ok = om && ble_gatts_notify_custom(conn, handle, om) == 0;
    if (ok) {
        s_cur.sent++;
    }
    return ok;
}

// Returns 1 if the report couldn't be queued.
static uint8_t ds_notify(uint16_t conn, const pad_state_t *pad)
{
    const bool want_full = s_ds_full && s_sub_ds_full;
    const bool full_ok = want_full && ble_att_mtu(conn) >= DS_MIN_MTU;
    if (want_full && !full_ok && !s_mtu_warned) {
        s_mtu_warned = true;
        ESP_LOGW(TAG, "DualSense: the host's MTU (%u) is too small for full reports; sending simple ones",
                 ble_att_mtu(conn));
    }
    bool ok;
    if (full_ok) {
        uint8_t r[DS_BT_FULL_LEN];
        ds_pack_bt_full(pad, s_ds_counter, sensor_ts(), r);
        ok = notify(conn, s_h_ds_full, r, sizeof(r));
    } else if (s_sub_ds_simple) {
        uint8_t r[DS_BT_SIMPLE_LEN];
        ds_pack_bt_simple(pad, s_ds_counter, r);
        ok = notify(conn, s_h_ds_simple, r, sizeof(r));
    } else {
        return 0;
    }
    if (ok) {
        s_ds_counter++;
    }
    return ok ? 0 : 1;
}

static void notify_now(void)
{
    portENTER_CRITICAL(&s_mux);
    const uint8_t pend = s_pending;
    s_pending = 0;
    const pad_state_t pad = s_latest;
    portEXIT_CRITICAL(&s_mux);
    const uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE || !pend) {
        return;
    }
    uint8_t failed = 0;
    if (s_ds) {
        if (pend & 1) failed = ds_notify(conn, &pad);
    } else {
        if ((pend & 1) && s_sub_gamepad) {
            dongle_gamepad_report_t r;
            hid_pack_gamepad(&pad, &r);
            if (!notify(conn, s_h_gamepad, &r, sizeof(r))) failed |= 1;
        }
        if ((pend & 2) && s_sub_keyboard) {
            uint8_t r[HID_KEYBOARD_REPORT_LEN];
            hid_pack_keyboard(&pad, r);
            if (!notify(conn, s_h_keyboard, r, sizeof(r))) failed |= 2;
        }
    }
    s_last_tx_us = esp_timer_get_time();
    if (failed) {
        // Out of buffers: try again with the newest state shortly.
        s_tx_fail++;
        portENTER_CRITICAL(&s_mux);
        s_pending |= failed;
        portEXIT_CRITICAL(&s_mux);
        if (!esp_timer_is_active(s_tx_timer)) {
            esp_timer_start_once(s_tx_timer, 2000);
        }
    }
}

static void tx_timer_cb(void *arg)
{
    (void)arg;
    notify_now();
}

static void ble_hid_send(const pad_state_t *pad)
{
    uint8_t pend = 0;
    portENTER_CRITICAL(&s_mux);
    if (pad->buttons != s_latest.buttons || memcmp(pad->axis, s_latest.axis, sizeof(pad->axis)) != 0 ||
        (s_ds && (memcmp(pad->gyro, s_latest.gyro, sizeof(pad->gyro)) != 0 ||
                  memcmp(pad->accel, s_latest.accel, sizeof(pad->accel)) != 0))) {
        pend |= 1;
    }
    if (s_keyboard &&
        (pad->modifiers != s_latest.modifiers || memcmp(pad->keys, s_latest.keys, sizeof(pad->keys)) != 0)) {
        pend |= 2;
    }
    s_latest = *pad;
    s_pending |= pend;
    portEXIT_CRITICAL(&s_mux);
    if (!pend || s_conn == BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
    int64_t spacing = s_itvl_us / 2;
    if (spacing < 2000) {
        spacing = 2000;
    }
    const int64_t since = esp_timer_get_time() - s_last_tx_us;
    if (since >= spacing) {
        notify_now();
    } else if (!esp_timer_is_active(s_tx_timer)) {
        esp_timer_start_once(s_tx_timer, (uint64_t)(spacing - since));
    }
}

// ---- GAP ----

static void clear_subscriptions(void)
{
    s_sub_gamepad = s_sub_keyboard = false;
    s_sub_ds_simple = s_sub_ds_full = false;
    s_ds_full = false;   // a real DualSense starts over with simple reports too
    s_mtu_warned = false;
}

static const char *reason_text(int reason)
{
    switch (reason) {
    case BLE_HS_HCI_ERR(BLE_ERR_REM_USER_CONN_TERM):
        return "the host hung up";
    case BLE_HS_HCI_ERR(BLE_ERR_RD_CONN_TERM_PWROFF):
        return "the host turned Bluetooth off";
    case BLE_HS_HCI_ERR(BLE_ERR_RD_CONN_TERM_RESRCS):
        return "the host ran out of resources";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO):
        return "the link timed out (busy radio or out of range)";
    case BLE_HS_HCI_ERR(BLE_ERR_LMP_LL_RSP_TMO):
        return "the host stopped answering";
    case BLE_HS_HCI_ERR(BLE_ERR_INSTANT_PASSED):
        return "a timing change arrived too late (busy radio)";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_TERM_LOCAL):
        return "the dongle hung up";
    case BLE_HS_HCI_ERR(BLE_ERR_AUTH_FAIL):
        return "pairing failed";
    case BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING):
        return "the pairing keys didn't match";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_TERM_MIC):
        return "encryption error";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_PARMS):
        return "the host refused the connection settings";
    case BLE_HS_HCI_ERR(BLE_ERR_CONN_ESTABLISHMENT):
        return "the link didn't start";
    default:
        return "other";
    }
}

// "0x13" for Bluetooth reason codes, "status 0x7" for the host stack's own.
static void code_text(int code, char *buf, size_t len)
{
    if (code > BLE_HS_ERR_HCI_BASE && code < BLE_HS_ERR_HCI_BASE + 0x100) {
        snprintf(buf, len, "0x%02x", code - BLE_HS_ERR_HCI_BASE);
    } else {
        snprintf(buf, len, "status 0x%x", code);
    }
}

// What a host connection did, e.g. "encrypted, MTU 185, read the map, subscribed, 0 reports sent".
static void session_text(const host_session_t *h, char *buf, size_t len)
{
    char code[16];
    code_text(h->enc_err, code, sizeof(code));
    char enc[64];
    if (h->enc_on && !h->enc_err) {
        snprintf(enc, sizeof(enc), "encrypted");
    } else if (h->enc_on) {
        snprintf(enc, sizeof(enc), "encrypted, then a security step failed (%s)", code);
    } else if (h->enc_err) {
        snprintf(enc, sizeof(enc), "encryption failed (%s)", code);
    } else {
        snprintf(enc, sizeof(enc), "never encrypted");
    }
    const int n = snprintf(buf, len, "%s, MTU %u, %s%s%s%s%s%lu reports sent", enc, h->mtu ? h->mtu : 23,
             h->did & DID_REPAIR ? "paired again, " : "", h->did & DID_MAP ? "read the map, " : "didn't read the map, ",
             h->did & DID_SUB ? "subscribed, " : "never subscribed, ", h->did & DID_FEATURE ? "read features, " : "",
             h->did & DID_OUTPUT ? "sent output, " : "", (unsigned long)h->sent);
    if (n > 0 && n < (int)len && h->note) {
        snprintf(buf + n, len - (size_t)n, "; %s", h->note);
    } else if (n >= (int)len && len > 4) {
        memcpy(buf + len - 4, "...", 4);   // cut short: say so
    }
}

// Asks the host for a short connection interval and a 5 s supervision
// timeout, so a few busy moments on the radio don't drop the link. The first
// try asks for 7.5-15 ms; Apple devices refuse anything outside their rules,
// and the dongle's own radio refuses 7.5 ms while it also runs the controller
// links, so the second try asks for exactly 15 ms.
static void request_params(uint16_t conn)
{
    while (s_param_tries < 2) {
        const bool apple_rules = s_param_tries > 0;
        const struct ble_gap_upd_params p = {
            .itvl_min = apple_rules ? 12 : 6,   // 15 ms : 7.5 ms
            .itvl_max = 12,                     // 15 ms
            .latency = 0,
            .supervision_timeout = 500,         // 5 s
            .min_ce_len = 0,
            .max_ce_len = 0,
        };
        s_param_tries++;
        const int rc = ble_gap_update_params(conn, &p);
        if (rc == 0) {
            return;   // the answer comes as BLE_GAP_EVENT_CONN_UPDATE
        }
        ESP_LOGI(TAG, "couldn't ask the host for %s (%d)", apple_rules ? "15 ms" : "7.5-15 ms", rc);
        if (rc == BLE_HS_EALREADY || rc == BLE_HS_ENOTCONN) {
            return;
        }
    }
}

static int mtu_done(uint16_t conn, const struct ble_gatt_error *error, uint16_t mtu, void *arg)
{
    (void)arg;
    if (error->status == 0) {
        return 0;
    }
    if (error->status == BLE_HS_ETIMEOUT && conn == s_conn) {
        s_cur.note = "the host never answered the MTU exchange";
    }
    ESP_LOGW(TAG, "MTU exchange failed (status 0x%x)", error->status);
    return 0;
}

// Runs SETUP_MTU_US after a host connects, then again at SETUP_PARAMS_US.
static void setup_timer_cb(void *arg)
{
    (void)arg;
    const uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE || conn != s_setup_conn) {
        return;
    }
    if (s_setup_step == 0) {
        s_setup_step = 1;
        if (!s_encrypted) {
            // Most hosts encrypt by themselves (a bonded iPad within 50 ms);
            // ask the others. Asking a host that already did leaves a request
            // that only expires after 30 seconds.
            ble_gap_security_initiate(conn);
        }
        if (s_ds && s_cur.mtu == 0) {
            // The host didn't exchange the MTU itself; full reports need 80 or more.
            ESP_LOGI(TAG, "asking the host for a bigger MTU");
            ble_gattc_exchange_mtu(conn, mtu_done, NULL);
        }
        esp_timer_start_once(s_setup_timer, SETUP_PARAMS_US - SETUP_MTU_US);
    } else if (s_setup_step == 1) {
        s_setup_step = 2;
        request_params(conn);
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    struct ble_gap_conn_desc desc;
    char addr[18];
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) {
            start_advertising();
            return 0;
        }
        s_conn = event->connect.conn_handle;
        s_encrypted = false;
        clear_subscriptions();
        portENTER_CRITICAL(&s_mux);
        memset(&s_cur, 0, sizeof(s_cur));
        s_cur.start_us = esp_timer_get_time();
        s_links++;
        portEXIT_CRITICAL(&s_mux);
        s_param_tries = 0;
        if (ble_gap_conn_find(s_conn, &desc) == 0) {
            s_peer = desc.peer_id_addr;
            s_cur.peer = desc.peer_id_addr;
            s_itvl_us = desc.conn_itvl * 1250;
            ESP_LOGI(TAG, "host %s connected (interval %.2f ms, timeout %u ms)",
                     ble_addr_to_str(&desc.peer_id_addr, addr), s_itvl_us / 1000.0, desc.supervision_timeout * 10u);
        }
        // MTU and connection settings come later (setup_timer_cb).
        s_setup_conn = s_conn;
        s_setup_step = 0;
        esp_timer_stop(s_setup_timer);
        esp_timer_start_once(s_setup_timer, SETUP_MTU_US);
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        if (event->disconnect.conn.conn_handle == s_conn) {
            s_conn = BLE_HS_CONN_HANDLE_NONE;
            s_setup_conn = BLE_HS_CONN_HANDLE_NONE;
            esp_timer_stop(s_setup_timer);
            clear_subscriptions();
            s_encrypted = false;
            portENTER_CRITICAL(&s_mux);
            s_cur.end_us = esp_timer_get_time();
            s_cur.reason = event->disconnect.reason;
            s_prev = s_cur;
            portEXIT_CRITICAL(&s_mux);
            char code[16], what[256];
            code_text(s_prev.reason, code, sizeof(code));
            session_text(&s_prev, what, sizeof(what));
            ESP_LOGW(TAG, "host disconnected (reason %s: %s) after %.1f s; %s", code, reason_text(s_prev.reason),
                     (s_prev.end_us - s_prev.start_us) / 1e6, what);
        } else {
            ESP_LOGI(TAG, "host disconnected (reason 0x%x)", event->disconnect.reason);
        }
        start_advertising();
        return 0;

    case BLE_GAP_EVENT_CONN_UPDATE:
        if (ble_gap_conn_find(event->conn_update.conn_handle, &desc) == 0) {
            s_itvl_us = desc.conn_itvl * 1250;
            if (event->conn_update.status == 0) {
                ESP_LOGI(TAG, "connection interval %.2f ms (timeout %u ms)", s_itvl_us / 1000.0,
                         desc.supervision_timeout * 10u);
            } else if (event->conn_update.status == BLE_HS_ETIMEOUT) {
                // NimBLE hangs up right after this.
                if (event->conn_update.conn_handle == s_conn) {
                    s_cur.note = "the host never answered the connection settings request";
                }
                ESP_LOGW(TAG, "the host never answered the connection settings request");
            } else {
                ESP_LOGI(TAG, "the host refused new connection settings (status 0x%x); it keeps %.2f ms, timeout %u ms",
                         event->conn_update.status, s_itvl_us / 1000.0, desc.supervision_timeout * 10u);
                if (event->conn_update.conn_handle == s_conn && s_param_tries == 1) {
                    request_params(s_conn);   // again, within Apple's rules
                }
            }
        }
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE: {
        const int st = event->enc_change.status;
        if (event->enc_change.conn_handle != s_conn) {
            return 0;
        }
        if (st == 0) {
            s_encrypted = true;
            s_cur.enc_on = true;
            ESP_LOGI(TAG, "encryption on");
            return 0;
        }
        if (s_encrypted && (st == BLE_HS_ETIMEOUT || st == BLE_HS_ENOTCONN)) {
            return 0;   // a security step the encrypted link didn't need expired or was cut off
        }
        s_cur.enc_err = st;
        char code[16];
        code_text(st, code, sizeof(code));
        ESP_LOGW(TAG, "encryption failed (%s)%s", code,
                 st == BLE_HS_ENOTCONN ? ": the link dropped first"
                 : st == BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING)
                     ? ": the host's pairing doesn't match. Forget the dongle in the host's Bluetooth settings and pair "
                       "again"
                     : "");
        return 0;
    }

    case BLE_GAP_EVENT_SUBSCRIBE: {
        const uint16_t h = event->subscribe.attr_handle;
        const bool on = event->subscribe.cur_notify;
        uint8_t which = 1;
        if (s_ds && h == s_h_ds_simple) {
            s_sub_ds_simple = on;
        } else if (s_ds && h == s_h_ds_full) {
            s_sub_ds_full = on;
        } else if (!s_ds && h == s_h_gamepad) {
            s_sub_gamepad = on;
        } else if (!s_ds && h == s_h_keyboard) {
            s_sub_keyboard = on;
            which = 2;
        } else {
            return 0;
        }
        if (on) {
            s_cur.did |= DID_SUB;
        }
        portENTER_CRITICAL(&s_mux);
        s_pending |= which;   // send the current state once subscribed
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGI(TAG, "host %s report handle 0x%04x", on ? "subscribed to" : "unsubscribed from", h);
        return 0;
    }

    case BLE_GAP_EVENT_MTU:
        if (event->mtu.conn_handle == s_conn) {
            s_cur.mtu = event->mtu.value;
        }
        ESP_LOGI(TAG, "MTU %d", event->mtu.value);
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        // The host lost its pairing (forgot the dongle) and pairs again.
        s_cur.did |= DID_REPAIR;
        ESP_LOGI(TAG, "the host is pairing again; replacing the old pairing");
        return ble_core_repeat_pairing(event);

    case BLE_GAP_EVENT_IDENTITY_RESOLVED:
        if (event->identity_resolved.conn_handle == s_conn &&
            ble_gap_conn_find(event->identity_resolved.conn_handle, &desc) == 0) {
            s_peer = desc.peer_id_addr;
            s_cur.peer = desc.peer_id_addr;
        }
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_conn == BLE_HS_CONN_HANDLE_NONE) {
            start_advertising();
        }
        return 0;

    default:
        return 0;
    }
}

static void start_advertising(void)
{
    if (s_conn != BLE_HS_CONN_HANDLE_NONE || ble_gap_adv_active()) {
        return;
    }
    if (s_ds) {
        // Our identity address, for the DualSense's pairing-info feature report.
        const uint8_t own = ble_core_own_addr_type();
        const bool random = own == BLE_OWN_ADDR_RANDOM || own == BLE_OWN_ADDR_RPA_RANDOM_DEFAULT;
        uint8_t val[6];
        if (ble_hs_id_copy_addr(random ? BLE_ADDR_RANDOM : BLE_ADDR_PUBLIC, val, NULL) == 0) {
            for (int i = 0; i < 6; i++) s_mac[i] = val[5 - i];
        }
    }
    struct ble_hs_adv_fields f = {0};
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.appearance = APPEARANCE_GAMEPAD;
    f.appearance_is_present = 1;
    static const ble_uuid16_t hid_uuid = BLE_UUID16_INIT(0x1812);
    f.uuids16 = &hid_uuid;
    f.num_uuids16 = 1;
    f.uuids16_is_complete = 1;
    // Longer names are advertised shortened; hosts read the full one after connecting.
    const char *name = ble_svc_gap_device_name();
    const size_t len = strlen(name);
    static const char ds_short[] = "DualSense Edge";
    if (s_ds && len > ADV_NAME_MAX) {
        f.name = (const uint8_t *)ds_short;
        f.name_len = sizeof(ds_short) - 1;
        f.name_is_complete = 0;
    } else {
        f.name = (const uint8_t *)name;
        f.name_len = (uint8_t)(len > ADV_NAME_MAX ? ADV_NAME_MAX : len);
        f.name_is_complete = len <= ADV_NAME_MAX;
    }
    int rc = ble_gap_adv_set_fields(&f);
    if (rc != 0) {
        ESP_LOGE(TAG, "advertising data error %d", rc);
        return;
    }
    const struct ble_gap_adv_params p = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
        .itvl_min = 32,   // 20 ms: hosts find and reconnect quickly
        .itvl_max = 48,   // 30 ms
    };
    rc = ble_gap_adv_start(ble_core_own_addr_type(), NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "advertising start error %d", rc);
    } else {
        ESP_LOGI(TAG, "advertising as \"%s\"", name);
    }
}

static esp_err_t register_services(const struct ble_gatt_svc_def *svcs)
{
    if (!ble_core_initialized()) {
        return ESP_ERR_INVALID_STATE;
    }
    int rc = ble_gatts_count_cfg(svcs);
    if (rc == 0) {
        rc = ble_gatts_add_svcs(svcs);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT registration failed: %d", rc);
        return ESP_FAIL;
    }
    const esp_timer_create_args_t targs = {.callback = tx_timer_cb, .name = "ble_hid_tx"};
    ESP_ERROR_CHECK(esp_timer_create(&targs, &s_tx_timer));
    const esp_timer_create_args_t sargs = {.callback = setup_timer_cb, .name = "ble_hid_setup"};
    ESP_ERROR_CHECK(esp_timer_create(&sargs, &s_setup_timer));
    ble_svc_gap_device_appearance_set(APPEARANCE_GAMEPAD);
    ble_core_on_sync(start_advertising);
    return ESP_OK;
}

static esp_err_t ble_hid_init(bool keyboard)
{
    s_ds = false;
    s_keyboard = keyboard;
    return register_services(keyboard ? s_svcs_both : s_svcs_gamepad);
}

static esp_err_t ble_ds_init(bool keyboard)
{
    (void)keyboard;   // no keyboard in this mode (output_init says so)
    s_ds = true;
    s_keyboard = false;
    // Neutral state until the first input arrives: sticks centred, lying flat.
    memset(&s_latest, 0, sizeof(s_latest));
    s_latest.accel[1] = PAD_ACCEL_PER_G;
    return register_services(s_svcs_dualsense);
}

static esp_err_t ble_hid_start(void)
{
    return ESP_OK;   // advertising starts when the Bluetooth host is ready
}

static bool ble_hid_connected(void)
{
    if (s_conn == BLE_HS_CONN_HANDLE_NONE) {
        return false;
    }
    return s_ds ? (s_sub_ds_simple || s_sub_ds_full) : s_sub_gamepad;
}

static void ble_hid_status(char *buf, size_t len)
{
    char addr[18];
    const char *what = s_ds ? "Bluetooth DualSense Edge"
                            : (s_keyboard ? "Bluetooth gamepad + keyboard" : "Bluetooth gamepad");
    if (s_conn == BLE_HS_CONN_HANDLE_NONE) {
        snprintf(buf, len, "%s: advertising, waiting for a host", what);
        return;
    }
    const char *reports = !ble_hid_connected() ? "not subscribed yet"
                          : !s_ds              ? "receiving reports"
                          : s_ds_full          ? "full reports with motion"
                                               : "simple reports (motion starts when the host asks)";
    const int n = snprintf(buf, len, "%s: host %s, interval %.2f ms, %s, %s, %lu sent in %llds", what,
                           ble_addr_to_str(&s_peer, addr), s_itvl_us / 1000.0,
                           s_encrypted ? "encrypted" : "not encrypted", reports, (unsigned long)s_cur.sent,
                           (long long)((esp_timer_get_time() - s_cur.start_us) / 1000000));
    if (s_ds && (s_rumble_left || s_rumble_right) && n > 0 && (size_t)n < len) {
        snprintf(buf + n, len - (size_t)n, ", rumble %u/%u (not forwarded)", s_rumble_left, s_rumble_right);
    }
}

// The last host connection that ended: how long it lasted, why it ended and
// what the host did. False until a host has come and gone.
static bool ble_hid_history(char *buf, size_t len)
{
    portENTER_CRITICAL(&s_mux);
    const host_session_t h = s_prev;
    const uint32_t links = s_links;
    portEXIT_CRITICAL(&s_mux);
    if (!h.end_us) {
        return false;
    }
    char addr[18], code[16], what[256];
    code_text(h.reason, code, sizeof(code));
    session_text(&h, what, sizeof(what));
    snprintf(buf, len, "%s, %lu link%s since boot. The last one lasted %.1f s and ended %llds ago: %s (%s); %s",
             ble_addr_to_str(&h.peer, addr), (unsigned long)links, links == 1 ? "" : "s", (h.end_us - h.start_us) / 1e6,
             (long long)((esp_timer_get_time() - h.end_us) / 1000000), reason_text(h.reason), code, what);
    return true;
}

const output_backend_t out_ble_hid = {
    .name = "ble_hid",
    .motion = false,
    .keyboard = true,
    .init = ble_hid_init,
    .start = ble_hid_start,
    .send = ble_hid_send,
    .connected = ble_hid_connected,
    .status = ble_hid_status,
    .history = ble_hid_history,
};

const output_backend_t out_ble_dualsense = {
    .name = "ble_dualsense",
    .motion = true,
    .keyboard = false,
    .init = ble_ds_init,
    .start = ble_hid_start,
    .send = ble_hid_send,
    .connected = ble_hid_connected,
    .status = ble_hid_status,
    .history = ble_hid_history,
};
