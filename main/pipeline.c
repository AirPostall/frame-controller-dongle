#include "pipeline.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "output/output.h"
#include "remap/profiles.h"
#include "remap/remap.h"

static const char *TAG = "pipeline";

#define IDLE_WAKE_MS 100    // keeps stats fresh when nothing happens
#define TAP_WAKE_MS 4       // while a shift-button tap is being held

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static input_state_t s_in;          // newest published state
static uint32_t s_seq;
static TaskHandle_t s_task;
static pipeline_action_fn s_on_actions;

static input_state_t s_live_in;     // last processed, for the UI
static pad_state_t s_live_out;
static latency_t s_lat;
static volatile uint32_t s_published;
static volatile uint32_t s_rate;

void input_publish(const input_state_t *st)
{
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_mux);
    s_in = *st;
    if (!s_in.t_rx_us) s_in.t_rx_us = now;
    s_in.seq = ++s_seq;
    portEXIT_CRITICAL(&s_mux);
    s_published++;
    if (s_task) xTaskNotifyGive(s_task);
}

static void pipeline_task(void *arg)
{
    (void)arg;
    static remap_profile_t prof;
    uint32_t prof_version = 0;
    bool have_prof = false;
    remap_ctx_t ctx;
    remap_ctx_reset(&ctx);
    uint32_t last_seq = 0;
    uint32_t rate_base = 0;
    int64_t rate_start = esp_timer_get_time();

    for (;;) {
        const TickType_t wait = remap_needs_tick(&ctx, esp_timer_get_time()) ? pdMS_TO_TICKS(TAP_WAKE_MS)
                                                                             : pdMS_TO_TICKS(IDLE_WAKE_MS);
        ulTaskNotifyTake(pdTRUE, wait);

        // Pick up profile edits. The remap context is kept, so buttons held
        // through a profile switch do not fire again.
        if (!have_prof || profiles_version() != prof_version) {
            uint32_t v;
            if (profiles_try_copy_active(&prof, &v)) {
                prof_version = v;
                have_prof = true;
            } else if (!have_prof) {
                continue;
            }
        }

        input_state_t in;
        portENTER_CRITICAL(&s_mux);
        in = s_in;
        portEXIT_CRITICAL(&s_mux);
        const bool fresh = in.seq != last_seq;
        last_seq = in.seq;

        pad_state_t out;
        remap_events_t ev;
        const int64_t now = esp_timer_get_time();
        remap_apply(&prof, &ctx, &in, now, &out, &ev);
        output_submit(&out);
        if (fresh && in.t_rx_us) {
            latency_add(&s_lat, (uint32_t)(esp_timer_get_time() - in.t_rx_us));
        }
        if (ev.actions && s_on_actions) {
            s_on_actions(ev.actions);
        }

        portENTER_CRITICAL(&s_mux);
        s_live_in = in;
        s_live_out = out;
        portEXIT_CRITICAL(&s_mux);

        if (now - rate_start >= 1000000) {
            const uint32_t count = s_published;
            s_rate = (uint32_t)((uint64_t)(count - rate_base) * 1000000 / (uint64_t)(now - rate_start));
            rate_base = count;
            rate_start = now;
        }
    }
}

void pipeline_start(pipeline_action_fn on_actions)
{
    s_on_actions = on_actions;
    latency_reset(&s_lat);
    if (xTaskCreatePinnedToCore(pipeline_task, "pipeline", 6144, NULL, PIPELINE_TASK_PRIO, &s_task,
                                PIPELINE_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "could not start the pipeline task");
    }
}

void pipeline_snapshot(input_state_t *in, pad_state_t *out)
{
    portENTER_CRITICAL(&s_mux);
    if (in) *in = s_live_in;
    if (out) *out = s_live_out;
    portEXIT_CRITICAL(&s_mux);
}

latency_t *pipeline_latency(void)
{
    return &s_lat;
}

uint32_t pipeline_input_rate(void)
{
    return s_rate;
}

uint32_t pipeline_input_count(void)
{
    return s_published;
}

void pipeline_reset_stats(void)
{
    latency_reset(&s_lat);
    latency_reset(output_host_latency());
}
