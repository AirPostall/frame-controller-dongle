// The input pipeline: newest controller state -> remap -> output.
//
// Links call input_publish() from any task. A high-priority task pinned to
// core 1 wakes on each new state, runs the active profile's remap and hands
// the result to the output backend. Only the newest state is kept, so a burst
// of packets never queues up behind a slow consumer.
#pragma once

#include <stdint.h>

#include "input/input_state.h"
#include "output/pad_state.h"
#include "util/latency.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PIPELINE_TASK_PRIO 20
#define PIPELINE_TASK_CORE 1

typedef void (*pipeline_action_fn)(uint32_t actions);

void pipeline_start(pipeline_action_fn on_actions);

// Latest input and output, for the console and the web page.
void pipeline_snapshot(input_state_t *in, pad_state_t *out);

// Time from a packet arriving at the dongle to its report being handed to the output.
latency_t *pipeline_latency(void);
uint32_t pipeline_input_rate(void);    // packets per second
uint32_t pipeline_input_count(void);
void pipeline_reset_stats(void);

#ifdef __cplusplus
}
#endif
