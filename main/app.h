// App-level helpers shared by the console and the web page.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DONGLE_FW_VERSION "0.1.0"

// Handles remap actions (profile switching, hotspot) on the app task.
// Bits are remap_action_t values, plus the app-only bits below.
void app_post_actions(uint32_t actions);
#define APP_ACT_HOTSPOT_OFF (1u << 31)

// Saves pending profile edits and restarts after delay_ms. If the Wi-Fi
// hotspot is on at that moment, it comes back on after the restart.
void app_request_reboot(int delay_ms);

// Erases settings, profiles and Bluetooth bonds, then restarts.
void app_factory_reset(void);

#ifdef __cplusplus
}
#endif
