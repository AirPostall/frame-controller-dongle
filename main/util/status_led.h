// Status LED: one glance tells what the dongle is waiting for.
//   white          starting up
//   cyan, slow     probe mode (scanning, no gamepad output)
//   blue blink     waiting for the controllers
//   yellow blink   controllers OK, waiting for a host (USB or Bluetooth)
//   green          everything connected
//   red blink      error (see the serial log)
//   purple pulse   config hotspot is on (on top of the above)
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LED_BOOT = 0,
    LED_PROBE,
    LED_NO_CONTROLLER,
    LED_NO_HOST,
    LED_READY,
    LED_ERROR,
} led_state_t;

void status_led_init(void);
void status_led_set(led_state_t state);
void status_led_hotspot(bool on);
// Short feedback blinks, e.g. N blinks for profile N.
void status_led_blink(uint8_t r, uint8_t g, uint8_t b, int times);

#ifdef __cplusplus
}
#endif
