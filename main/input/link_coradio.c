// Co-radio link: an nRF52840 board on UART1 that receives the controllers'
// proprietary 2.4 GHz packets and forwards decoded input states. The ESP32-S3
// radio cannot receive those links itself (it only does Wi-Fi and Bluetooth LE).
// The nRF52840 firmware is future work; this side is ready for it and can also
// print raw radio packets for reverse engineering (`coradio raw on`).
#include <stdio.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "input/coradio_proto.h"
#include "input/input_state.h"
#include "input/link.h"
#include "sdkconfig.h"

static const char *TAG = "coradio";

#define CR_UART UART_NUM_1
#define TASK_PRIO 19
#define TASK_CORE 0
#define RX_BUF 2048

static QueueHandle_t s_queue;
static uint8_t s_frame[2 * CORADIO_MAX_PACKET];
static size_t s_frame_len;
static bool s_frame_overflow;
static uint8_t s_tx_seq;
static volatile int64_t s_last_rx_us;
static volatile int64_t s_last_hello_us;
static char s_fw[32];
static volatile uint32_t s_inputs, s_bad;
static volatile bool s_raw_print;
static input_state_t s_state;

static void send_packet(uint8_t type, const uint8_t *payload, size_t len)
{
    uint8_t out[CORADIO_MAX_PACKET + 8];
    const size_t n = coradio_build(type, s_tx_seq++, payload, len, out, sizeof(out));
    if (n) uart_write_bytes(CR_UART, out, n);
}

static void handle_packet(const uint8_t *pkt, size_t len, int64_t now)
{
    const int plen = coradio_check(pkt, len);
    if (plen < 0) {
        s_bad++;
        return;
    }
    const uint8_t type = pkt[0];
    const uint8_t *payload = pkt + 2;
    s_last_rx_us = now;
    switch (type) {
    case CR_INPUT:
        if (coradio_parse_input(payload, (size_t)plen, &s_state)) {
            s_state.t_rx_us = now;
            input_publish(&s_state);
            s_inputs++;
        } else {
            s_bad++;
        }
        break;
    case CR_HELLO: {
        const int n = plen > 1 ? plen - 1 : 0;
        snprintf(s_fw, sizeof(s_fw), "%.*s", n < (int)sizeof(s_fw) - 1 ? n : (int)sizeof(s_fw) - 1,
                 (const char *)payload + 1);
        if (!s_last_hello_us) {
            ESP_LOGI(TAG, "co-radio online: \"%s\", protocol %u", s_fw, plen ? payload[0] : 0);
        }
        s_last_hello_us = now;
        break;
    }
    case CR_LOG:
        ESP_LOGI(TAG, "nrf: %.*s", plen, (const char *)payload);
        break;
    case CR_RAW:
        if (s_raw_print && plen > 1) {
            printf("raw side %u [%d]:", payload[0], plen - 1);
            for (int i = 1; i < plen; i++) printf(" %02x", payload[i]);
            printf("\n");
        }
        break;
    default:
        break;
    }
}

static void feed(const uint8_t *data, size_t n, int64_t now)
{
    for (size_t i = 0; i < n; i++) {
        if (data[i] == 0x00) {
            if (s_frame_len && !s_frame_overflow) {
                uint8_t pkt[CORADIO_MAX_PACKET + 4];
                const int len = cobs_decode(s_frame, s_frame_len, pkt, sizeof(pkt));
                if (len > 0) handle_packet(pkt, (size_t)len, now);
                else s_bad++;
            }
            s_frame_len = 0;
            s_frame_overflow = false;
        } else if (s_frame_len < sizeof(s_frame)) {
            s_frame[s_frame_len++] = data[i];
        } else {
            s_frame_overflow = true;
        }
    }
}

static void rx_task(void *arg)
{
    (void)arg;
    static uint8_t buf[256];
    int64_t last_ping = 0;
    for (;;) {
        uart_event_t ev;
        if (xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(500)) == pdTRUE) {
            switch (ev.type) {
            case UART_DATA: {
                const int64_t now = esp_timer_get_time();
                size_t avail = ev.size;
                while (avail) {
                    const int n = uart_read_bytes(CR_UART, buf, avail < sizeof(buf) ? avail : sizeof(buf), 0);
                    if (n <= 0) break;
                    feed(buf, (size_t)n, now);
                    avail -= (size_t)n;
                }
                break;
            }
            case UART_FIFO_OVF:
            case UART_BUFFER_FULL:
                ESP_LOGW(TAG, "UART overflow");
                uart_flush_input(CR_UART);
                xQueueReset(s_queue);
                s_frame_len = 0;
                break;
            default:
                break;
            }
        }
        const int64_t now = esp_timer_get_time();
        if (now - last_ping > 1000000) {
            send_packet(CR_PING, NULL, 0);
            last_ping = now;
            if (s_last_hello_us && now - s_last_rx_us > 3000000) {
                ESP_LOGW(TAG, "co-radio stopped answering");
                s_last_hello_us = 0;
                memset(&s_state, 0, sizeof(s_state));
                s_state.t_rx_us = now;
                input_publish(&s_state);
            }
        }
    }
}

void coradio_set_raw(bool on)
{
    s_raw_print = on;
    const uint8_t v = on ? 1 : 0;
    send_packet(CR_RAW_MODE, &v, 1);
}

static esp_err_t cr_init(void)
{
    const uart_config_t cfg = {
        .baud_rate = CONFIG_DONGLE_CORADIO_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_RETURN_ON_ERROR(uart_driver_install(CR_UART, RX_BUF, 512, 32, &s_queue, 0), TAG, "uart install");
    ESP_RETURN_ON_ERROR(uart_param_config(CR_UART, &cfg), TAG, "uart config");
    ESP_RETURN_ON_ERROR(uart_set_pin(CR_UART, CONFIG_DONGLE_CORADIO_UART_TX, CONFIG_DONGLE_CORADIO_UART_RX,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE),
                        TAG, "uart pins");
    // Report data as soon as the line goes quiet for 2 characters (10 us at 2 Mbaud).
    uart_set_rx_timeout(CR_UART, 2);
    uart_set_rx_full_threshold(CR_UART, 64);
    if (xTaskCreatePinnedToCore(rx_task, "coradio", 4096, NULL, TASK_PRIO, NULL, TASK_CORE) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "listening on UART1 (TX GPIO%d, RX GPIO%d, %d baud)", CONFIG_DONGLE_CORADIO_UART_TX,
             CONFIG_DONGLE_CORADIO_UART_RX, CONFIG_DONGLE_CORADIO_BAUD);
    return ESP_OK;
}

static bool cr_connected(void)
{
    return s_last_hello_us != 0 && s_state.connected != 0;
}

static void cr_status(char *buf, size_t len)
{
    if (!s_last_hello_us) {
        snprintf(buf, len, "co-radio: no answer on UART1 (is the nRF52840 wired and flashed?)");
    } else {
        snprintf(buf, len, "co-radio \"%s\": controllers %s%s, %lu inputs, %lu bad packets", s_fw,
                 (s_state.connected & INPUT_SIDE_LEFT) ? "L" : "-", (s_state.connected & INPUT_SIDE_RIGHT) ? "R" : "-",
                 (unsigned long)s_inputs, (unsigned long)s_bad);
    }
}

const link_driver_t link_coradio = {
    .name = "coradio",
    .needs_ble = false,
    .init = cr_init,
    .connected = cr_connected,
    .status = cr_status,
};
