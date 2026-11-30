#include "input/coradio_proto.h"

#include <string.h>

uint16_t coradio_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

size_t cobs_encode(const uint8_t *in, size_t len, uint8_t *out)
{
    size_t code_pos = 0, o = 1;
    uint8_t code = 1;
    for (size_t i = 0; i < len; i++) {
        if (in[i] == 0) {
            out[code_pos] = code;
            code_pos = o++;
            code = 1;
        } else {
            out[o++] = in[i];
            if (++code == 0xFF) {
                out[code_pos] = code;
                code_pos = o++;
                code = 1;
            }
        }
    }
    out[code_pos] = code;
    return o;
}

int cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t out_max)
{
    size_t i = 0, o = 0;
    while (i < len) {
        const uint8_t code = in[i++];
        if (code == 0) return -1;
        for (uint8_t k = 1; k < code; k++) {
            if (i >= len || o >= out_max || in[i] == 0) return -1;
            out[o++] = in[i++];
        }
        if (code != 0xFF && i < len) {
            if (o >= out_max) return -1;
            out[o++] = 0;
        }
    }
    return (int)o;
}

size_t coradio_build(uint8_t type, uint8_t seq, const uint8_t *payload, size_t len, uint8_t *out, size_t out_max)
{
    uint8_t pkt[CORADIO_MAX_PACKET + 4];
    if (len > CORADIO_MAX_PACKET || out_max < len + 4 + (len + 4) / 254 + 2) {
        return 0;
    }
    pkt[0] = type;
    pkt[1] = seq;
    if (len) memcpy(&pkt[2], payload, len);
    const uint16_t crc = coradio_crc16(pkt, len + 2);
    pkt[len + 2] = (uint8_t)crc;
    pkt[len + 3] = (uint8_t)(crc >> 8);
    const size_t n = cobs_encode(pkt, len + 4, out);
    out[n] = 0x00;
    return n + 1;
}

int coradio_check(const uint8_t *pkt, size_t len)
{
    if (len < 4) return -1;
    const uint16_t want = (uint16_t)(pkt[len - 2] | (pkt[len - 1] << 8));
    if (coradio_crc16(pkt, len - 2) != want) return -1;
    return (int)(len - 4);
}

static int16_t get16(const uint8_t *p)
{
    return (int16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool coradio_parse_input(const uint8_t *payload, size_t len, input_state_t *st)
{
    if (len < CORADIO_INPUT_LEN) return false;
    st->connected = payload[0];
    st->buttons = get32(&payload[1]);
    st->touches = get32(&payload[5]);
    for (int i = 0; i < IN_AXIS_COUNT; i++) {
        st->axis[i] = get16(&payload[9 + 2 * i]);
    }
    return true;
}

size_t coradio_pack_input(const input_state_t *st, uint8_t *p)
{
    p[0] = st->connected;
    for (int b = 0; b < 4; b++) {
        p[1 + b] = (uint8_t)(st->buttons >> (8 * b));
        p[5 + b] = (uint8_t)(st->touches >> (8 * b));
    }
    for (int i = 0; i < IN_AXIS_COUNT; i++) {
        p[9 + 2 * i] = (uint8_t)st->axis[i];
        p[10 + 2 * i] = (uint8_t)((uint16_t)st->axis[i] >> 8);
    }
    return CORADIO_INPUT_LEN;
}
