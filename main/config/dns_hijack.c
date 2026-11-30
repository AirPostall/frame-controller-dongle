// Tiny DNS server for the config hotspot: answers every name with the
// dongle's address, so phones show the "sign in to network" page, which is the
// keybind editor.
#include <string.h>

#include "config/config_mode.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "dns";

static volatile bool s_run;
static TaskHandle_t s_task;
static int s_sock = -1;

static void dns_task(void *arg)
{
    (void)arg;
    static const uint8_t ip[4] = {192, 168, 4, 1};
    uint8_t buf[512];
    while (s_run) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        const int n = recvfrom(s_sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&from, &from_len);
        if (n < 12) continue;
        // Header: keep the ID, set QR + AA + RA, one question, one answer.
        const uint16_t qdcount = (uint16_t)(buf[4] << 8 | buf[5]);
        if ((buf[2] & 0x80) || qdcount != 1) continue;
        // Walk the question name to find its end.
        int p = 12;
        while (p < n && buf[p] != 0) p += buf[p] + 1;
        p += 5;   // zero byte, QTYPE, QCLASS
        if (p > n) continue;
        const uint16_t qtype = (uint16_t)(buf[p - 4] << 8 | buf[p - 3]);
        buf[2] = 0x84 | (buf[2] & 0x01);   // response, authoritative, keep RD
        buf[3] = 0x80;                     // recursion available, no error
        buf[6] = 0;
        buf[7] = (qtype == 1) ? 1 : 0;     // answer A queries only
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        int len = p;
        if (qtype == 1) {
            const uint8_t answer[16] = {0xC0, 0x0C,           // name: pointer to the question
                                        0x00, 0x01, 0x00, 0x01, // type A, class IN
                                        0x00, 0x00, 0x00, 0x3C, // TTL 60 s
                                        0x00, 0x04, ip[0], ip[1], ip[2], ip[3]};
            memcpy(buf + p, answer, sizeof(answer));
            len += sizeof(answer);
        }
        sendto(s_sock, buf, len, 0, (struct sockaddr *)&from, from_len);
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t dns_hijack_start(void)
{
    if (s_run) return ESP_OK;
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock < 0) return ESP_FAIL;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(s_sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGW(TAG, "bind failed");
        close(s_sock);
        s_sock = -1;
        return ESP_FAIL;
    }
    struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(s_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    s_run = true;
    xTaskCreate(dns_task, "dns", 3072, NULL, 3, &s_task);
    return ESP_OK;
}

void dns_hijack_stop(void)
{
    if (!s_run) return;
    s_run = false;
    // The task leaves its loop within the 1 s receive timeout.
    for (int i = 0; i < 30 && s_task; i++) vTaskDelay(pdMS_TO_TICKS(50));
    if (s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
    }
}
