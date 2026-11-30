// USB HID output through TinyUSB, in two personalities:
//   usb_hid        a generic gamepad (+ optional keyboard)
//   usb_dualsense  a DualSense Edge, with gyro, for Steam, SDL games, Linux and Android
//
// Latency: the host polls each interrupt endpoint every 1 ms (bInterval = 1 at
// full speed). A new state is queued on the endpoint at once if it is free;
// if the previous report is still waiting for its poll, the newest state is
// sent from the completion callback instead. At most one report is in flight
// per endpoint, so the host never reads a stale backlog.
#include <stdio.h>
#include <string.h>

#include "class/hid/hid_device.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "output/dualsense.h"
#include "output/hid_report.h"
#include "output/output.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"

static const char *TAG = "usb_hid";

enum { ITF_GAMEPAD = 0, ITF_KEYBOARD, ITF_COUNT };

#define EP_GAMEPAD 0x81
#define EP_KEYBOARD 0x82
#define EP_DS_OUT 0x02     // DualSense mode: output reports from the host (rumble, lights)
#define DS_EP_SIZE 64
#define USB_TASK_PRIO 18   // just below the pipeline task (20), both on core 1
#define USB_TASK_CORE 1

static const uint8_t s_gamepad_desc[] = {HID_DESC_GAMEPAD()};
static const uint8_t s_keyboard_desc[] = {HID_DESC_KEYBOARD()};

#define CFG_LEN_GAMEPAD (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN)
#define CFG_LEN_BOTH (TUD_CONFIG_DESC_LEN + 2 * TUD_HID_DESC_LEN)

static const uint8_t s_cfg_gamepad[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, CFG_LEN_GAMEPAD, 0, 100),
    TUD_HID_DESCRIPTOR(ITF_GAMEPAD, 4, HID_ITF_PROTOCOL_NONE, sizeof(s_gamepad_desc), EP_GAMEPAD,
                       sizeof(dongle_gamepad_report_t), 1),
};

static const uint8_t s_cfg_both[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, CFG_LEN_BOTH, 0, 100),
    TUD_HID_DESCRIPTOR(ITF_GAMEPAD, 4, HID_ITF_PROTOCOL_NONE, sizeof(s_gamepad_desc), EP_GAMEPAD,
                       sizeof(dongle_gamepad_report_t), 1),
    TUD_HID_DESCRIPTOR(ITF_KEYBOARD, 5, HID_ITF_PROTOCOL_NONE, sizeof(s_keyboard_desc), EP_KEYBOARD,
                       HID_KEYBOARD_REPORT_LEN, 1),
};

// DualSense mode: one HID interface with an IN and an OUT endpoint (Linux
// sends its output reports on the OUT endpoint). Filled in at init, because
// the report map's length is not a compile-time constant.
#define CFG_LEN_DS (TUD_CONFIG_DESC_LEN + TUD_HID_INOUT_DESC_LEN)
static uint8_t s_cfg_ds[CFG_LEN_DS];

static tusb_desc_device_t s_dev_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0x00,
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = DONGLE_USB_VID,
    .idProduct = DONGLE_USB_PID,
    .bcdDevice = 0x0100,   // 0x0101 with the keyboard, so hosts re-read the descriptors
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static const char *s_strings[] = {
    (const char[]){0x09, 0x04},   // English (US)
    "Frame Dongle",
    "Frame Dongle Gamepad",
    NULL,                         // serial number: filled in from the chip's MAC address
    "Gamepad",
    "Keyboard",
};

static const char *s_strings_ds[] = {
    (const char[]){0x09, 0x04},
    "Frame Dongle",
    "DualSense Edge Wireless Controller",
    NULL,
    "DualSense Edge",
};

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static pad_state_t s_latest;
static uint8_t s_pending;         // bit per interface
static bool s_keyboard;
static bool s_ds;                 // DualSense personality
static uint8_t s_ds_counter;
static uint8_t s_rumble_left, s_rumble_right;
static uint8_t s_mac[6];          // reported in the pairing feature report
static int64_t s_sent_at;
static volatile bool s_mounted;
static volatile bool s_suspended;

static uint32_t ds_sensor_ts(void)
{
    return (uint32_t)(esp_timer_get_time() * 3);   // 1/3 us units, like the real controller
}

static void try_send(uint8_t itf)
{
    if (!tud_hid_n_ready(itf)) {
        return;   // busy: the completion callback sends the newest state
    }
    portENTER_CRITICAL(&s_mux);
    if (!(s_pending & (1u << itf))) {
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    s_pending &= (uint8_t)~(1u << itf);
    const pad_state_t pad = s_latest;
    portEXIT_CRITICAL(&s_mux);

    bool ok;
    if (itf == ITF_GAMEPAD && s_ds) {
        uint8_t r[DS_USB_IN_LEN];
        ds_pack_state(&pad, s_ds_counter, ds_sensor_ts(), r);
        ok = tud_hid_n_report(itf, DS_ID_SIMPLE, r, sizeof(r));
        if (ok) {
            s_ds_counter++;
            s_sent_at = esp_timer_get_time();
        }
    } else if (itf == ITF_GAMEPAD) {
        dongle_gamepad_report_t r;
        hid_pack_gamepad(&pad, &r);
        ok = tud_hid_n_report(itf, 0, &r, sizeof(r));
        if (ok) {
            s_sent_at = esp_timer_get_time();
        }
    } else {
        uint8_t r[HID_KEYBOARD_REPORT_LEN];
        hid_pack_keyboard(&pad, r);
        ok = tud_hid_n_report(itf, 0, r, sizeof(r));
    }
    if (!ok) {
        portENTER_CRITICAL(&s_mux);
        s_pending |= (uint8_t)(1u << itf);
        portEXIT_CRITICAL(&s_mux);
    }
}

static void usb_hid_send(const pad_state_t *pad)
{
    uint8_t pend = 0;
    portENTER_CRITICAL(&s_mux);
    if (pad->buttons != s_latest.buttons || memcmp(pad->axis, s_latest.axis, sizeof(pad->axis)) != 0 ||
        (s_ds && (memcmp(pad->gyro, s_latest.gyro, sizeof(pad->gyro)) != 0 ||
                  memcmp(pad->accel, s_latest.accel, sizeof(pad->accel)) != 0))) {
        pend |= 1u << ITF_GAMEPAD;
    }
    if (s_keyboard &&
        (pad->modifiers != s_latest.modifiers || memcmp(pad->keys, s_latest.keys, sizeof(pad->keys)) != 0)) {
        pend |= 1u << ITF_KEYBOARD;
    }
    s_latest = *pad;
    s_pending |= pend;
    portEXIT_CRITICAL(&s_mux);
    if (pend & (1u << ITF_GAMEPAD)) {
        try_send(ITF_GAMEPAD);
    }
    if (pend & (1u << ITF_KEYBOARD)) {
        try_send(ITF_KEYBOARD);
    }
}

// ---- TinyUSB HID callbacks (also linked in Xbox 360 mode, where they are unused) ----

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    if (s_ds) {
        return ds_report_map_usb;
    }
    return instance == ITF_KEYBOARD ? s_keyboard_desc : s_gamepad_desc;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen)
{
    portENTER_CRITICAL(&s_mux);
    const pad_state_t pad = s_latest;
    portEXIT_CRITICAL(&s_mux);
    if (s_ds) {
        // Hosts read the calibration, pairing (MAC) and firmware reports when
        // they open the controller; TinyUSB adds the report ID in front.
        if (report_type == HID_REPORT_TYPE_FEATURE) {
            return (uint16_t)ds_feature(report_id, s_mac, buffer, reqlen);
        }
        if (report_type == HID_REPORT_TYPE_INPUT && report_id == DS_ID_SIMPLE && reqlen >= DS_USB_IN_LEN) {
            ds_pack_state(&pad, s_ds_counter, ds_sensor_ts(), buffer);
            return DS_USB_IN_LEN;
        }
        return 0;
    }
    (void)report_id;
    if (report_type != HID_REPORT_TYPE_INPUT) {
        return 0;
    }
    if (instance == ITF_GAMEPAD && reqlen >= sizeof(dongle_gamepad_report_t)) {
        hid_pack_gamepad(&pad, (dongle_gamepad_report_t *)buffer);
        return sizeof(dongle_gamepad_report_t);
    }
    if (instance == ITF_KEYBOARD && reqlen >= HID_KEYBOARD_REPORT_LEN) {
        hid_pack_keyboard(&pad, buffer);
        return HID_KEYBOARD_REPORT_LEN;
    }
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize)
{
    (void)instance;
    if (!s_ds) {
        return;   // keyboard LED state from the host: not used
    }
    // DualSense output report (rumble, lights). From the OUT endpoint it
    // arrives with report ID 0 and the ID as the first byte.
    if (report_id == 0 && bufsize > 0) {
        report_id = buffer[0];
        buffer++;
        bufsize--;
    }
    if (report_type == HID_REPORT_TYPE_OUTPUT && report_id == DS_ID_USB_OUT) {
        ds_parse_output(buffer, bufsize, false, &s_rumble_left, &s_rumble_right);
    }
}

void tud_hid_report_complete_cb(uint8_t instance, uint8_t const *report, uint16_t len)
{
    (void)report;
    (void)len;
    if (instance == ITF_GAMEPAD && s_sent_at) {
        latency_add(output_host_latency(), (uint32_t)(esp_timer_get_time() - s_sent_at));
    }
    try_send(instance);
}

static void usb_event_cb(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        s_mounted = true;
        s_suspended = false;
        ESP_LOGI(TAG, "host connected");
        portENTER_CRITICAL(&s_mux);
        s_pending = (uint8_t)((1u << ITF_GAMEPAD) | (s_keyboard ? (1u << ITF_KEYBOARD) : 0));
        portEXIT_CRITICAL(&s_mux);
        try_send(ITF_GAMEPAD);
        break;
    case TINYUSB_EVENT_DETACHED:
        s_mounted = false;
        ESP_LOGI(TAG, "host disconnected");
        break;
    case TINYUSB_EVENT_SUSPENDED:
        s_suspended = true;
        break;
    case TINYUSB_EVENT_RESUMED:
        s_suspended = false;
        portENTER_CRITICAL(&s_mux);
        s_pending |= 1u << ITF_GAMEPAD;
        portEXIT_CRITICAL(&s_mux);
        try_send(ITF_GAMEPAD);
        break;
    default:
        break;
    }
}

static esp_err_t usb_hid_init(bool keyboard)
{
    s_ds = false;
    s_keyboard = keyboard;
    s_dev_desc.bcdDevice = keyboard ? 0x0101 : 0x0100;
    // Neutral state until the first input arrives.
    memset(&s_latest, 0, sizeof(s_latest));
    return ESP_OK;
}

static esp_err_t usb_ds_init(bool keyboard)
{
    (void)keyboard;   // no keyboard in this mode (output_init says so)
    s_ds = true;
    s_keyboard = false;
    s_dev_desc.idVendor = DS_VID;
    s_dev_desc.idProduct = DS_PID_EDGE;
    s_dev_desc.bcdDevice = 0x0100;
    esp_read_mac(s_mac, ESP_MAC_BT);
    const uint8_t cfg[] = {
        TUD_CONFIG_DESCRIPTOR(1, 1, 0, CFG_LEN_DS, 0, 100),
        TUD_HID_INOUT_DESCRIPTOR(ITF_GAMEPAD, 4, HID_ITF_PROTOCOL_NONE, ds_report_map_usb_len, EP_DS_OUT, EP_GAMEPAD,
                                 DS_EP_SIZE, 1),
    };
    _Static_assert(sizeof(cfg) == CFG_LEN_DS, "DualSense configuration descriptor length");
    memcpy(s_cfg_ds, cfg, sizeof(cfg));
    // Neutral state until the first input arrives: sticks centred, lying flat.
    memset(&s_latest, 0, sizeof(s_latest));
    s_latest.accel[1] = PAD_ACCEL_PER_G;
    return ESP_OK;
}

static esp_err_t usb_hid_start(void)
{
    tinyusb_config_t cfg = TINYUSB_DEFAULT_CONFIG(usb_event_cb);
    cfg.task = TINYUSB_TASK_CUSTOM(4096, USB_TASK_PRIO, USB_TASK_CORE);
    cfg.descriptor.device = &s_dev_desc;
    if (s_ds) {
        cfg.descriptor.string = s_strings_ds;
        cfg.descriptor.string_count = sizeof(s_strings_ds) / sizeof(s_strings_ds[0]);
        cfg.descriptor.full_speed_config = s_cfg_ds;
    } else {
        cfg.descriptor.string = s_strings;
        cfg.descriptor.string_count = sizeof(s_strings) / sizeof(s_strings[0]);
        cfg.descriptor.full_speed_config = s_keyboard ? s_cfg_both : s_cfg_gamepad;
    }
    const esp_err_t err = tinyusb_driver_install(&cfg);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "USB %s started (%04x:%04x)",
                 s_ds ? "DualSense Edge" : (s_keyboard ? "gamepad + keyboard" : "gamepad"), s_dev_desc.idVendor,
                 s_dev_desc.idProduct);
    }
    return err;
}

static bool usb_hid_connected(void)
{
    return s_mounted && !s_suspended;
}

static void usb_hid_status(char *buf, size_t len)
{
    const char *what = s_ds ? "USB DualSense Edge" : (s_keyboard ? "USB gamepad + keyboard" : "USB gamepad");
    const char *state = !s_mounted ? "waiting for a host" : (s_suspended ? "host asleep" : "connected");
    if (s_ds && s_mounted && (s_rumble_left || s_rumble_right)) {
        snprintf(buf, len, "%s: %s, rumble %u/%u (not forwarded)", what, state, s_rumble_left, s_rumble_right);
    } else {
        snprintf(buf, len, "%s: %s", what, state);
    }
}

const output_backend_t out_usb_hid = {
    .name = "usb_hid",
    .motion = false,
    .keyboard = true,
    .init = usb_hid_init,
    .start = usb_hid_start,
    .send = usb_hid_send,
    .connected = usb_hid_connected,
    .status = usb_hid_status,
};

const output_backend_t out_usb_dualsense = {
    .name = "usb_dualsense",
    .motion = true,
    .keyboard = false,
    .init = usb_ds_init,
    .start = usb_hid_start,
    .send = usb_hid_send,
    .connected = usb_hid_connected,
    .status = usb_hid_status,
};
