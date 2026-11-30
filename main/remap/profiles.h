// Keybind profiles: 8 slots stored in NVS as text (the same commands the
// serial console takes), one of them active. Edits apply to the running
// pipeline immediately and are written to flash shortly after.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "remap/remap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROFILE_SLOTS 8
#define PROFILE_TEXT_MAX 6144

esp_err_t profiles_init(void);

int profiles_active_index(void);
// Changes whenever the active profile or its contents change.
uint32_t profiles_version(void);
// Copies the active profile without waiting. Returns false if an edit is in
// progress (the caller keeps its current copy and tries again next update).
bool profiles_try_copy_active(remap_profile_t *dst, uint32_t *version);

bool profiles_slot_used(int slot);
// Name of a used slot, or NULL.
const char *profiles_slot_name(int slot, char *buf, size_t len);

int profiles_use(int slot);                       // 0 ok, -1 empty or bad slot
int profiles_step(int dir);                       // next (+1) / previous (-1) used slot; returns new index

// Edits the active profile with one text command ("bind a pad.b", "shift stick right to=dpad", ...).
int profiles_apply_line(const char *line, char *err, size_t err_len);

// Profile text for a slot. Returns the length, or -1 for an empty slot or small buffer.
int profiles_get_text(int slot, char *buf, size_t len);
// Creates or replaces a slot from text. The whole text must parse.
int profiles_set_text(int slot, const char *text, char *err, size_t err_len);
int profiles_reset(int slot);                     // replace with the default profile
int profiles_copy(int from, int to);
int profiles_rename(int slot, const char *name);
int profiles_delete(int slot);                    // not the active or the last profile

// Writes pending changes now (called before a reboot).
void profiles_flush(void);

#ifdef __cplusplus
}
#endif
