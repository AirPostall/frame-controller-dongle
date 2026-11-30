#include "remap/profiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "nvs.h"

static const char *TAG = "profiles";
static const char *NS = "profiles";

#define SAVE_DELAY_MS 1500   // flash writes pause the CPU briefly, so batch them

static remap_profile_t s_prof[PROFILE_SLOTS];
static bool s_used[PROFILE_SLOTS];
static bool s_dirty[PROFILE_SLOTS];
static bool s_active_dirty;
static int s_active;
static uint32_t s_version;
static SemaphoreHandle_t s_lock;
static TimerHandle_t s_save_timer;
static char s_text[PROFILE_TEXT_MAX];   // used only by the saver, under s_save_lock
static SemaphoreHandle_t s_save_lock;

static void bump_version(void)
{
    __atomic_add_fetch(&s_version, 1, __ATOMIC_RELEASE);
}

uint32_t profiles_version(void)
{
    return __atomic_load_n(&s_version, __ATOMIC_ACQUIRE);
}

static void key_for(int slot, char *key)
{
    snprintf(key, 4, "p%d", slot);
}

static void schedule_save(void)
{
    if (s_save_timer) {
        xTimerReset(s_save_timer, 0);
    }
}

static void save_now(void)
{
    xSemaphoreTake(s_save_lock, portMAX_DELAY);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed");
        xSemaphoreGive(s_save_lock);
        return;
    }
    for (int i = 0; i < PROFILE_SLOTS; i++) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool dirty = s_dirty[i];
        const bool used = s_used[i];
        int n = -1;
        if (dirty && used) {
            n = remap_to_text(&s_prof[i], s_text, sizeof(s_text));
        }
        s_dirty[i] = false;
        xSemaphoreGive(s_lock);
        if (!dirty) {
            continue;
        }
        char key[4];
        key_for(i, key);
        if (used && n > 0) {
            // Text goes in as a blob: NVS strings are limited to 4000 bytes.
            esp_err_t err = nvs_set_blob(h, key, s_text, (size_t)n);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "saving slot %d failed: %s", i, esp_err_to_name(err));
            }
        } else if (!used) {
            nvs_erase_key(h, key);
        }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool active_dirty = s_active_dirty;
    const uint8_t active = (uint8_t)s_active;
    s_active_dirty = false;
    xSemaphoreGive(s_lock);
    if (active_dirty) {
        nvs_set_u8(h, "active", active);
    }
    nvs_commit(h);
    nvs_close(h);
    xSemaphoreGive(s_save_lock);
    ESP_LOGI(TAG, "saved");
}

static void save_timer_cb(TimerHandle_t t)
{
    (void)t;
    save_now();
}

void profiles_flush(void)
{
    if (s_save_timer) {
        xTimerStop(s_save_timer, 0);
    }
    save_now();
}

esp_err_t profiles_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_save_lock = xSemaphoreCreateMutex();
    s_save_timer = xTimerCreate("prof_save", pdMS_TO_TICKS(SAVE_DELAY_MS), pdFALSE, NULL, save_timer_cb);
    if (!s_lock || !s_save_lock || !s_save_timer) {
        return ESP_ERR_NO_MEM;
    }

    nvs_handle_t h;
    const bool have_nvs = nvs_open(NS, NVS_READONLY, &h) == ESP_OK;
    int loaded = 0;
    for (int i = 0; i < PROFILE_SLOTS && have_nvs; i++) {
        char key[4];
        key_for(i, key);
        size_t len = sizeof(s_text) - 1;
        if (nvs_get_blob(h, key, s_text, &len) != ESP_OK) {
            continue;
        }
        s_text[len] = '\0';
        char err[96];
        if (remap_from_text(&s_prof[i], s_text, err, sizeof(err)) != 0) {
            // Usually a profile written by a newer or older firmware.
            ESP_LOGW(TAG, "slot %d does not load (%s); using the default profile", i, err);
            remap_profile_default(&s_prof[i]);
        }
        s_used[i] = true;
        loaded++;
    }
    uint8_t active = 0;
    if (have_nvs) {
        nvs_get_u8(h, "active", &active);
        nvs_close(h);
    }
    if (loaded == 0) {
        remap_profile_default(&s_prof[0]);
        s_used[0] = true;
        s_dirty[0] = true;
        s_active_dirty = true;
        active = 0;
        schedule_save();
        ESP_LOGI(TAG, "created the default profile");
    }
    if (active >= PROFILE_SLOTS || !s_used[active]) {
        active = 0;
        while (active < PROFILE_SLOTS - 1 && !s_used[active]) active++;
    }
    s_active = active;
    bump_version();
    ESP_LOGI(TAG, "%d profile(s), active %d \"%s\"", loaded ? loaded : 1, s_active, s_prof[s_active].name);
    return ESP_OK;
}

int profiles_active_index(void)
{
    return s_active;
}

bool profiles_try_copy_active(remap_profile_t *dst, uint32_t *version)
{
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return false;
    }
    *dst = s_prof[s_active];
    *version = profiles_version();
    xSemaphoreGive(s_lock);
    return true;
}

bool profiles_slot_used(int slot)
{
    return slot >= 0 && slot < PROFILE_SLOTS && s_used[slot];
}

const char *profiles_slot_name(int slot, char *buf, size_t len)
{
    if (!profiles_slot_used(slot)) {
        return NULL;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(buf, len, "%s", s_prof[slot].name);
    xSemaphoreGive(s_lock);
    return buf;
}

int profiles_use(int slot)
{
    if (!profiles_slot_used(slot)) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (slot != s_active) {
        s_active = slot;
        s_active_dirty = true;
        bump_version();
    }
    xSemaphoreGive(s_lock);
    schedule_save();
    ESP_LOGI(TAG, "active profile %d \"%s\"", slot, s_prof[slot].name);
    return 0;
}

int profiles_step(int dir)
{
    int next = s_active;
    for (int i = 0; i < PROFILE_SLOTS; i++) {
        next = (next + (dir >= 0 ? 1 : PROFILE_SLOTS - 1)) % PROFILE_SLOTS;
        if (s_used[next]) {
            break;
        }
    }
    profiles_use(next);
    return s_active;
}

int profiles_apply_line(const char *line, char *err, size_t err_len)
{
    static remap_profile_t tmp;   // guarded by s_lock; too big for small task stacks
    xSemaphoreTake(s_lock, portMAX_DELAY);
    tmp = s_prof[s_active];
    const int rc = remap_parse_line(&tmp, line, err, err_len);
    if (rc == 0) {
        s_prof[s_active] = tmp;
        s_dirty[s_active] = true;
        bump_version();
    }
    xSemaphoreGive(s_lock);
    if (rc == 0) {
        schedule_save();
    }
    return rc;
}

int profiles_get_text(int slot, char *buf, size_t len)
{
    if (!profiles_slot_used(slot)) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const int n = remap_to_text(&s_prof[slot], buf, len);
    xSemaphoreGive(s_lock);
    return n;
}

int profiles_set_text(int slot, const char *text, char *err, size_t err_len)
{
    if (slot < 0 || slot >= PROFILE_SLOTS) {
        snprintf(err, err_len, "slot must be 0 to %d", PROFILE_SLOTS - 1);
        return -1;
    }
    remap_profile_t *tmp = malloc(sizeof(*tmp));
    if (!tmp) {
        snprintf(err, err_len, "out of memory");
        return -1;
    }
    const int rc = remap_from_text(tmp, text, err, err_len);
    if (rc == 0) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_prof[slot] = *tmp;
        s_used[slot] = true;
        s_dirty[slot] = true;
        if (slot == s_active) {
            bump_version();
        }
        xSemaphoreGive(s_lock);
        schedule_save();
    }
    free(tmp);
    return rc;
}

int profiles_reset(int slot)
{
    if (slot < 0 || slot >= PROFILE_SLOTS) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    char name[REMAP_NAME_LEN];
    snprintf(name, sizeof(name), "%s", s_prof[slot].name);
    const bool was_used = s_used[slot];
    remap_profile_default(&s_prof[slot]);
    if (was_used) {
        snprintf(s_prof[slot].name, sizeof(s_prof[slot].name), "%s", name);
    } else {
        snprintf(s_prof[slot].name, sizeof(s_prof[slot].name), "Profile %d", slot + 1);
    }
    s_used[slot] = true;
    s_dirty[slot] = true;
    if (slot == s_active) {
        bump_version();
    }
    xSemaphoreGive(s_lock);
    schedule_save();
    return 0;
}

int profiles_copy(int from, int to)
{
    if (!profiles_slot_used(from) || to < 0 || to >= PROFILE_SLOTS || from == to) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_prof[to] = s_prof[from];
    snprintf(s_prof[to].name, sizeof(s_prof[to].name), "Profile %d", to + 1);
    s_used[to] = true;
    s_dirty[to] = true;
    if (to == s_active) {
        bump_version();
    }
    xSemaphoreGive(s_lock);
    schedule_save();
    return 0;
}

int profiles_rename(int slot, const char *name)
{
    if (!profiles_slot_used(slot) || !name || !name[0]) {
        return -1;
    }
    char line[REMAP_NAME_LEN + 8];
    snprintf(line, sizeof(line), "name %s", name);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    char err[32];
    const int rc = remap_parse_line(&s_prof[slot], line, err, sizeof(err));
    s_dirty[slot] = true;
    if (slot == s_active) {
        bump_version();
    }
    xSemaphoreGive(s_lock);
    schedule_save();
    return rc;
}

int profiles_delete(int slot)
{
    if (!profiles_slot_used(slot) || slot == s_active) {
        return -1;
    }
    int used = 0;
    for (int i = 0; i < PROFILE_SLOTS; i++) used += s_used[i];
    if (used <= 1) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_used[slot] = false;
    s_dirty[slot] = true;
    xSemaphoreGive(s_lock);
    schedule_save();
    return 0;
}
