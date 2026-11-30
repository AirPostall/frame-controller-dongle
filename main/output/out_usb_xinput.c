// USB Xbox 360 controller (XInput) through a small custom TinyUSB class driver.
//
// Windows loads its built-in XInput driver for 045E:028E with a vendor
// interface of class FF/5D/01, and Linux's xpad driver does the same, so games
// see a normal Xbox 360 pad. Reports are 20 bytes on interrupt endpoint 0x81,
// polled every 1 ms; rumble and LED commands arrive on endpoint 0x01.
#include <stdio.h>
#include <string.h>

#include "device/usbd_pvt.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "output/hid_report.h"
#include "output/output.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"

static const char *TAG = "usb_xinput";

#define XINPUT_EP_IN 0x81
#define XINPUT_EP_OUT 0x01
#define XINPUT_CFG_LEN (9 + 9 + 17 + 7 + 7)
#define USB_TASK_PRIO 18
#define USB_TASK_CORE 1

static const tusb_desc_device_t s_dev_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0xFF,
    .bDeviceSubClass = 0xFF,
    .bDeviceProtocol = 0xFF,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = XINPUT_USB_VID,
    .idProduct = XINPUT_USB_PID,
    .bcdDevice = 0x0114,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static const uint8_t s_cfg_desc[] = {
    // Configuration: 1 interface, bus powered, 500 mA
    9, TUSB_DESC_CONFIGURATION, U16_TO_U8S_LE(XINPUT_CFG_LEN), 1, 1, 0, 0x80, 0xFA,
    // Interface 0: vendor class FF, subclass 5D, protocol 01 (XInput gamepad)
    9, TUSB_DESC_INTERFACE, 0, 0, 2, 0xFF, 0x5D, 0x01, 0,
    // XInput class descriptor (type 0x21) as sent by the original controller
    17, 0x21, 0x00, 0x01, 0x01, 0x25, XINPUT_EP_IN, 0x14, 0x00, 0x00, 0x00, 0x00, 0x13, XINPUT_EP_OUT, 0x08, 0x00,
    0x00,
    // Endpoint IN: interrupt, 32 bytes, every 1 ms
    7, TUSB_DESC_ENDPOINT, XINPUT_EP_IN, TUSB_XFER_INTERRUPT, U16_TO_U8S_LE(32), 1,
    // Endpoint OUT: interrupt, 32 bytes, every 8 ms (rumble, LEDs)
    7, TUSB_DESC_ENDPOINT, XINPUT_EP_OUT, TUSB_XFER_INTERRUPT, U16_TO_U8S_LE(32), 8,
};

_Static_assert(sizeof(s_cfg_desc) == XINPUT_CFG_LEN, "XInput configuration descriptor length");

static const char *s_strings[] = {
    (const char[]){0x09, 0x04},
    "Frame Dongle",
    "Controller (XInput)",
    NULL,   // serial number from the MAC address
};

static bool s_enabled;
static uint8_t s_rhport;
static uint8_t s_ep_in;
static uint8_t s_ep_out;
static volatile bool s_mounted;
static volatile bool s_suspended;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static pad_state_t s_latest;
static bool s_pending;
static int64_t s_sent_at;
static uint8_t s_rumble[2];
static uint8_t s_led;

TU_ATTR_ALIGNED(4) static uint8_t s_in_buf[XINPUT_REPORT_LEN];
TU_ATTR_ALIGNED(4) static uint8_t s_out_buf[32];

static void try_send(void)
{
    if (!s_ep_in || !tud_ready()) {
        return;
    }
    if (!usbd_edpt_claim(s_rhport, s_ep_in)) {
        return;   // busy: the completion callback sends the newest state
    }
    portENTER_CRITICAL(&s_mux);
    if (!s_pending) {
        portEXIT_CRITICAL(&s_mux);
        usbd_edpt_release(s_rhport, s_ep_in);
        return;
    }
    s_pending = false;
    const pad_state_t pad = s_latest;
    portEXIT_CRITICAL(&s_mux);
    xinput_pack(&pad, s_in_buf);
    if (usbd_edpt_xfer(s_rhport, s_ep_in, s_in_buf, XINPUT_REPORT_LEN, false)) {
        s_sent_at = esp_timer_get_time();
    } else {
        portENTER_CRITICAL(&s_mux);
        s_pending = true;
        portEXIT_CRITICAL(&s_mux);
    }
}

static void xinput_send(const pad_state_t *pad)
{
    portENTER_CRITICAL(&s_mux);
    s_latest = *pad;
    s_pending = true;
    portEXIT_CRITICAL(&s_mux);
    try_send();
}

// ---- Class driver ----

static void drv_init(void)
{
    s_ep_in = s_ep_out = 0;
}

static bool drv_deinit(void)
{
    return true;
}

static void drv_reset(uint8_t rhport)
{
    (void)rhport;
    s_ep_in = s_ep_out = 0;
}

static uint16_t drv_open(uint8_t rhport, tusb_desc_interface_t const *itf, uint16_t max_len)
{
    if (itf->bInterfaceClass != 0xFF || itf->bInterfaceSubClass != 0x5D || itf->bInterfaceProtocol != 0x01) {
        return 0;
    }
    uint8_t const *p = (uint8_t const *)itf;
    uint16_t len = tu_desc_len(p);
    p = tu_desc_next(p);
    while (len < max_len && tu_desc_type(p) != TUSB_DESC_INTERFACE &&
           tu_desc_type(p) != TUSB_DESC_INTERFACE_ASSOCIATION) {
        if (tu_desc_type(p) == TUSB_DESC_ENDPOINT) {
            tusb_desc_endpoint_t const *ep = (tusb_desc_endpoint_t const *)p;
            if (!usbd_edpt_open(rhport, ep)) {
                return 0;
            }
            if (tu_edpt_dir(ep->bEndpointAddress) == TUSB_DIR_IN) {
                s_ep_in = ep->bEndpointAddress;
            } else {
                s_ep_out = ep->bEndpointAddress;
            }
        }
        len += tu_desc_len(p);
        p = tu_desc_next(p);
    }
    s_rhport = rhport;
    if (s_ep_out) {
        usbd_edpt_xfer(rhport, s_ep_out, s_out_buf, sizeof(s_out_buf), false);
    }
    portENTER_CRITICAL(&s_mux);
    s_pending = true;   // send the current state as soon as the host is ready
    portEXIT_CRITICAL(&s_mux);
    return len;
}

static bool drv_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    (void)rhport;
    (void)stage;
    (void)request;
    return false;   // no class requests needed on a PC: stall them
}

static bool drv_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (ep_addr == s_ep_out) {
        if (result == XFER_RESULT_SUCCESS && xferred_bytes >= 3) {
            if (s_out_buf[0] == 0x00 && xferred_bytes >= 5) {
                s_rumble[0] = s_out_buf[3];   // left (large) motor
                s_rumble[1] = s_out_buf[4];   // right (small) motor
            } else if (s_out_buf[0] == 0x01) {
                s_led = s_out_buf[2];         // player LED pattern
            }
        }
        usbd_edpt_xfer(rhport, s_ep_out, s_out_buf, sizeof(s_out_buf), false);
    } else if (ep_addr == s_ep_in) {
        if (s_sent_at) {
            latency_add(output_host_latency(), (uint32_t)(esp_timer_get_time() - s_sent_at));
        }
        try_send();
    }
    return true;
}

static const usbd_class_driver_t s_driver = {
    .name = "XINPUT",
    .init = drv_init,
    .deinit = drv_deinit,
    .reset = drv_reset,
    .open = drv_open,
    .control_xfer_cb = drv_control_xfer_cb,
    .xfer_cb = drv_xfer_cb,
    .xfer_isr = NULL,
    .sof = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = s_enabled ? 1 : 0;
    return &s_driver;
}

static void usb_event_cb(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        s_mounted = true;
        s_suspended = false;
        ESP_LOGI(TAG, "host connected");
        try_send();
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
        s_pending = true;
        portEXIT_CRITICAL(&s_mux);
        try_send();
        break;
    default:
        break;
    }
}

static esp_err_t xinput_init(bool keyboard)
{
    (void)keyboard;   // no keyboard in this mode (output_init says so)
    s_enabled = true;
    return ESP_OK;
}

static esp_err_t xinput_start(void)
{
    tinyusb_config_t cfg = TINYUSB_DEFAULT_CONFIG(usb_event_cb);
    cfg.task = TINYUSB_TASK_CUSTOM(4096, USB_TASK_PRIO, USB_TASK_CORE);
    cfg.descriptor.device = &s_dev_desc;
    cfg.descriptor.string = s_strings;
    cfg.descriptor.string_count = sizeof(s_strings) / sizeof(s_strings[0]);
    cfg.descriptor.full_speed_config = s_cfg_desc;
    const esp_err_t err = tinyusb_driver_install(&cfg);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "USB Xbox 360 controller started");
    }
    return err;
}

static bool xinput_connected(void)
{
    return s_mounted && !s_suspended;
}

static void xinput_status(char *buf, size_t len)
{
    snprintf(buf, len, "USB Xbox 360: %s (rumble %u/%u)",
             !s_mounted ? "waiting for a host" : (s_suspended ? "host asleep" : "connected"), s_rumble[0],
             s_rumble[1]);
}

const output_backend_t out_usb_xinput = {
    .name = "usb_xinput",
    .motion = false,
    .keyboard = false,
    .init = xinput_init,
    .start = xinput_start,
    .send = xinput_send,
    .connected = xinput_connected,
    .status = xinput_status,
};
