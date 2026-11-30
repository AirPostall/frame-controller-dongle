#include "input/hid_parse.h"

#include <string.h>

#define MAX_USAGES 32
#define STACK_DEPTH 4

typedef struct {
    uint16_t usage_page;
    int32_t logical_min;
    int32_t logical_max;
    uint32_t logical_max_raw;
    uint8_t logical_max_size;
    uint8_t report_size;
    uint8_t report_count;
    uint8_t report_id;
} globals_t;

typedef struct {
    uint8_t id;
    uint16_t bits;
} report_bits_t;

static int32_t sign_extend(uint32_t v, int size)
{
    switch (size) {
    case 1: return (int8_t)v;
    case 2: return (int16_t)v;
    default: return (int32_t)v;
    }
}

static uint16_t *bits_for(report_bits_t *tab, int *n, uint8_t id)
{
    for (int i = 0; i < *n; i++) {
        if (tab[i].id == id) return &tab[i].bits;
    }
    if (*n >= 16) return NULL;
    tab[*n].id = id;
    tab[*n].bits = 0;
    return &tab[(*n)++].bits;
}

static void add_field(hid_desc_t *out, const hid_field_t *f)
{
    if (out->count >= HID_MAX_FIELDS) {
        out->truncated = true;
        return;
    }
    out->fields[out->count++] = *f;
}

int hid_parse(const uint8_t *desc, size_t len, hid_desc_t *out)
{
    memset(out, 0, sizeof(*out));
    globals_t g = {0};
    globals_t stack[STACK_DEPTH];
    int sp = 0;
    uint32_t usages[MAX_USAGES];
    int n_usages = 0;
    uint32_t usage_min = 0, usage_max = 0;
    bool have_min = false, have_max = false;
    report_bits_t bits_tab[16];
    int n_bits = 0;

    size_t i = 0;
    while (i < len) {
        const uint8_t prefix = desc[i++];
        if (prefix == 0xFE) {   // long item: skip
            if (i + 1 >= len) return -1;
            const uint8_t size = desc[i];
            i += 2 + size;
            continue;
        }
        int size = prefix & 0x03;
        if (size == 3) size = 4;
        if (i + (size_t)size > len) return -1;
        uint32_t data = 0;
        for (int b = 0; b < size; b++) {
            data |= (uint32_t)desc[i + b] << (8 * b);
        }
        i += size;
        const uint8_t type = (prefix >> 2) & 0x03;
        const uint8_t tag = prefix >> 4;

        if (type == 1) {   // global
            switch (tag) {
            case 0x0: g.usage_page = (uint16_t)data; break;
            case 0x1: g.logical_min = sign_extend(data, size); break;
            case 0x2:
                g.logical_max = sign_extend(data, size);
                g.logical_max_raw = data;
                g.logical_max_size = (uint8_t)size;
                break;
            case 0x7: g.report_size = (uint8_t)data; break;
            case 0x8:
                g.report_id = (uint8_t)data;
                out->uses_report_ids = true;
                break;
            case 0x9: g.report_count = (uint8_t)data; break;
            case 0xA:   // push
                if (sp < STACK_DEPTH) stack[sp++] = g;
                break;
            case 0xB:   // pop
                if (sp > 0) g = stack[--sp];
                break;
            default: break;   // physical min/max, units: not needed
            }
        } else if (type == 2) {   // local
            uint32_t u = (size == 4) ? data : HP_USAGE(g.usage_page, data);
            switch (tag) {
            case 0x0:
                if (n_usages < MAX_USAGES) usages[n_usages++] = u;
                break;
            case 0x1:
                usage_min = u;
                have_min = true;
                break;
            case 0x2:
                usage_max = u;
                have_max = true;
                break;
            default: break;
            }
        } else if (type == 0) {   // main
            if (tag == 0x8) {   // input
                uint16_t *bits = bits_for(bits_tab, &n_bits, g.report_id);
                if (!bits) return -1;
                const bool constant = data & 0x01;
                const bool variable = data & 0x02;
                // With a non-negative minimum, a "negative" maximum is really unsigned.
                int32_t lmax = g.logical_max;
                if (g.logical_min >= 0 && lmax < g.logical_min) {
                    lmax = (int32_t)g.logical_max_raw;
                }
                if (!constant && g.report_size > 0 && g.report_size <= 32) {
                    if (variable) {
                        for (int k = 0; k < g.report_count; k++) {
                            uint32_t u;
                            if (k < n_usages) {
                                u = usages[k];
                            } else if (have_min && have_max) {
                                u = usage_min + (uint32_t)(k - n_usages);
                                if (u > usage_max) u = usage_max;
                            } else if (n_usages > 0) {
                                u = usages[n_usages - 1];
                            } else {
                                u = 0;
                            }
                            const hid_field_t f = {
                                .report_id = g.report_id,
                                .bit_offset = (uint16_t)(*bits + k * g.report_size),
                                .bit_size = g.report_size,
                                .count = 1,
                                .is_array = false,
                                .usage = u,
                                .usage_max = u,
                                .logical_min = g.logical_min,
                                .logical_max = lmax,
                            };
                            if (u) add_field(out, &f);
                        }
                    } else {
                        const hid_field_t f = {
                            .report_id = g.report_id,
                            .bit_offset = *bits,
                            .bit_size = g.report_size,
                            .count = g.report_count,
                            .is_array = true,
                            .usage = have_min ? usage_min : (n_usages ? usages[0] : 0),
                            .usage_max = have_max ? usage_max : (n_usages ? usages[n_usages - 1] : 0),
                            .logical_min = g.logical_min,
                            .logical_max = lmax,
                        };
                        add_field(out, &f);
                    }
                }
                *bits = (uint16_t)(*bits + g.report_size * g.report_count);
            }
            // Output, feature and collection items only end the local state.
            n_usages = 0;
            have_min = have_max = false;
            usage_min = usage_max = 0;
        }
    }
    return 0;
}

int hid_find(const hid_desc_t *d, uint32_t usage)
{
    for (int i = 0; i < d->count; i++) {
        if (!d->fields[i].is_array && d->fields[i].usage == usage) return i;
    }
    return -1;
}

int32_t hid_get(const hid_field_t *f, const uint8_t *report, size_t len, int index)
{
    const uint32_t start = f->bit_offset + (uint32_t)index * f->bit_size;
    uint32_t v = 0;
    for (int b = 0; b < f->bit_size; b++) {
        const uint32_t bit = start + (uint32_t)b;
        if (bit / 8 >= len) break;
        if (report[bit / 8] & (1u << (bit % 8))) v |= 1u << b;
    }
    if (f->logical_min < 0 && f->bit_size < 32 && (v & (1u << (f->bit_size - 1)))) {
        v |= ~((1u << f->bit_size) - 1);   // sign-extend
    }
    return (int32_t)v;
}

void hid_put(const hid_field_t *f, uint8_t *report, size_t len, int index, int32_t value)
{
    const uint32_t start = f->bit_offset + (uint32_t)index * f->bit_size;
    for (int b = 0; b < f->bit_size; b++) {
        const uint32_t bit = start + (uint32_t)b;
        if (bit / 8 >= len) break;
        if ((uint32_t)value & (1u << b)) {
            report[bit / 8] |= (uint8_t)(1u << (bit % 8));
        } else {
            report[bit / 8] &= (uint8_t)~(1u << (bit % 8));
        }
    }
}
