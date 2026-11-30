// Minimal HID report descriptor parser: finds where each input control sits in
// a report, so reports from any HID gamepad can be decoded. Pure C (unit-tested
// on a computer in tools/host_test).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HID_MAX_FIELDS 80
#define HP_USAGE(page, id) (((uint32_t)(page) << 16) | (uint16_t)(id))

typedef struct {
    uint8_t  report_id;      // 0 when the descriptor uses no report IDs
    uint16_t bit_offset;     // first value, counted from the byte after the report ID
    uint8_t  bit_size;
    uint8_t  count;          // 1 for variable items; number of slots for arrays
    bool     is_array;
    uint32_t usage;          // HP_USAGE(page, id); arrays: first usage of the range
    uint32_t usage_max;      // arrays: last usage of the range
    int32_t  logical_min;
    int32_t  logical_max;
} hid_field_t;

typedef struct {
    hid_field_t fields[HID_MAX_FIELDS];
    int  count;
    bool uses_report_ids;
    bool truncated;          // more fields than HID_MAX_FIELDS
} hid_desc_t;

// Returns 0, or -1 for a malformed descriptor.
int hid_parse(const uint8_t *desc, size_t len, hid_desc_t *out);

// Index of the first input field with this usage, or -1.
int hid_find(const hid_desc_t *d, uint32_t usage);

// Raw value of a variable field (or array slot `index`), sign-extended when
// logical_min < 0. `report` starts after the report ID byte.
int32_t hid_get(const hid_field_t *f, const uint8_t *report, size_t len, int index);

// Writes a value into a report (used by tests and by the HID output self-check).
void hid_put(const hid_field_t *f, uint8_t *report, size_t len, int index, int32_t value);

#ifdef __cplusplus
}
#endif
