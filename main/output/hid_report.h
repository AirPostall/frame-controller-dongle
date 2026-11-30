// HID report formats shared by the USB and Bluetooth gamepad outputs.
//
// The gamepad uses the layout of Xbox controllers in Bluetooth mode, which
// Android, Linux, Windows and Steam all understand without extra drivers:
//   buttons 1 A, 2 B, 4 X, 5 Y, 7 LB, 8 RB, 9 LT (digital), 10 RT (digital),
//           11 Back/View, 12 Start/Menu, 13 Home/Guide, 14 LS, 15 RS,
//           17-24 extra buttons (paddles)
//   hat switch for the D-pad
//   X/Y left stick, Z/Rz right stick, Brake = left trigger, Accelerator = right trigger
#pragma once

#include <stdint.h>

#include "output/pad_state.h"

#ifdef __cplusplus
extern "C" {
#endif

// USB IDs for the generic HID mode. 0x303A is Espressif's vendor ID and 0x4004
// the product ID its TinyUSB examples use for HID devices; no host ships a
// special driver for it. Change these if you publish your own device.
#define DONGLE_USB_VID 0x303A
#define DONGLE_USB_PID 0x4004

// Xbox 360 wired controller IDs: Windows only loads its XInput driver for these.
#define XINPUT_USB_VID 0x045E
#define XINPUT_USB_PID 0x028E

#define HID_REPORT_ID_GAMEPAD 1    // Bluetooth report map only (USB uses one interface per report)
#define HID_REPORT_ID_KEYBOARD 2

typedef struct __attribute__((packed)) {
    uint8_t  buttons[3];   // HID buttons 1..24, bit 0 of byte 0 = button 1
    uint8_t  hat;          // 0 = up, clockwise to 7 = up-left; 8 = centered
    int16_t  x, y;         // left stick, -32767..32767, +y down
    int16_t  z, rz;        // right stick
    uint16_t brake;        // left trigger 0..32767
    uint16_t accel;        // right trigger 0..32767
} dongle_gamepad_report_t;

_Static_assert(sizeof(dongle_gamepad_report_t) == 16, "gamepad report must be 16 bytes");

#define HID_KEYBOARD_REPORT_LEN 8
#define XINPUT_REPORT_LEN 20

// ---- Report descriptor bytes (macros so each user gets a sized array) ----

#define HID_DESC_GAMEPAD_BODY                                                         \
    0x05, 0x09,       /*   Usage Page (Button)                 */                     \
    0x19, 0x01,       /*   Usage Minimum (1)                   */                     \
    0x29, 0x18,       /*   Usage Maximum (24)                  */                     \
    0x15, 0x00,       /*   Logical Minimum (0)                 */                     \
    0x25, 0x01,       /*   Logical Maximum (1)                 */                     \
    0x75, 0x01,       /*   Report Size (1)                     */                     \
    0x95, 0x18,       /*   Report Count (24)                   */                     \
    0x81, 0x02,       /*   Input (Data,Var,Abs)                */                     \
    0x05, 0x01,       /*   Usage Page (Generic Desktop)        */                     \
    0x09, 0x39,       /*   Usage (Hat switch)                  */                     \
    0x15, 0x00,       /*   Logical Minimum (0)                 */                     \
    0x25, 0x07,       /*   Logical Maximum (7)                 */                     \
    0x35, 0x00,       /*   Physical Minimum (0)                */                     \
    0x46, 0x3B, 0x01, /*   Physical Maximum (315)              */                     \
    0x65, 0x14,       /*   Unit (Degrees)                      */                     \
    0x75, 0x04,       /*   Report Size (4)                     */                     \
    0x95, 0x01,       /*   Report Count (1)                    */                     \
    0x81, 0x42,       /*   Input (Data,Var,Abs,Null)           */                     \
    0x65, 0x00,       /*   Unit (None)                         */                     \
    0x45, 0x00,       /*   Physical Maximum (0)                */                     \
    0x75, 0x04,       /*   Report Size (4)                     */                     \
    0x95, 0x01,       /*   Report Count (1)                    */                     \
    0x81, 0x03,       /*   Input (Const) padding               */                     \
    0x09, 0x30,       /*   Usage (X)                           */                     \
    0x09, 0x31,       /*   Usage (Y)                           */                     \
    0x09, 0x32,       /*   Usage (Z)                           */                     \
    0x09, 0x35,       /*   Usage (Rz)                          */                     \
    0x16, 0x01, 0x80, /*   Logical Minimum (-32767)            */                     \
    0x26, 0xFF, 0x7F, /*   Logical Maximum (32767)             */                     \
    0x75, 0x10,       /*   Report Size (16)                    */                     \
    0x95, 0x04,       /*   Report Count (4)                    */                     \
    0x81, 0x02,       /*   Input (Data,Var,Abs)                */                     \
    0x05, 0x02,       /*   Usage Page (Simulation Controls)    */                     \
    0x09, 0xC5,       /*   Usage (Brake)                       */                     \
    0x09, 0xC4,       /*   Usage (Accelerator)                 */                     \
    0x15, 0x00,       /*   Logical Minimum (0)                 */                     \
    0x26, 0xFF, 0x7F, /*   Logical Maximum (32767)             */                     \
    0x75, 0x10,       /*   Report Size (16)                    */                     \
    0x95, 0x02,       /*   Report Count (2)                    */                     \
    0x81, 0x02,       /*   Input (Data,Var,Abs)                */

// Pass "0x85, <id>," for a report ID, or nothing.
#define HID_DESC_GAMEPAD(...)                                                         \
    0x05, 0x01,       /* Usage Page (Generic Desktop)          */                     \
    0x09, 0x05,       /* Usage (Game Pad)                      */                     \
    0xA1, 0x01,       /* Collection (Application)              */                     \
    __VA_ARGS__                                                                       \
    HID_DESC_GAMEPAD_BODY                                                             \
    0xC0              /* End Collection                        */

#define HID_DESC_KEYBOARD(...)                                                        \
    0x05, 0x01,       /* Usage Page (Generic Desktop)          */                     \
    0x09, 0x06,       /* Usage (Keyboard)                      */                     \
    0xA1, 0x01,       /* Collection (Application)              */                     \
    __VA_ARGS__                                                                       \
    0x05, 0x07,       /*   Usage Page (Keyboard)               */                     \
    0x19, 0xE0,       /*   Usage Minimum (Left Control)        */                     \
    0x29, 0xE7,       /*   Usage Maximum (Right GUI)           */                     \
    0x15, 0x00,       /*   Logical Minimum (0)                 */                     \
    0x25, 0x01,       /*   Logical Maximum (1)                 */                     \
    0x75, 0x01,       /*   Report Size (1)                     */                     \
    0x95, 0x08,       /*   Report Count (8)                    */                     \
    0x81, 0x02,       /*   Input (Data,Var,Abs) modifiers      */                     \
    0x75, 0x08,       /*   Report Size (8)                     */                     \
    0x95, 0x01,       /*   Report Count (1)                    */                     \
    0x81, 0x01,       /*   Input (Const) reserved              */                     \
    0x05, 0x08,       /*   Usage Page (LEDs)                   */                     \
    0x19, 0x01,       /*   Usage Minimum (Num Lock)            */                     \
    0x29, 0x05,       /*   Usage Maximum (Kana)                */                     \
    0x75, 0x01,       /*   Report Size (1)                     */                     \
    0x95, 0x05,       /*   Report Count (5)                    */                     \
    0x91, 0x02,       /*   Output (Data,Var,Abs) LEDs          */                     \
    0x75, 0x03,       /*   Report Size (3)                     */                     \
    0x95, 0x01,       /*   Report Count (1)                    */                     \
    0x91, 0x01,       /*   Output (Const) padding              */                     \
    0x05, 0x07,       /*   Usage Page (Keyboard)               */                     \
    0x19, 0x00,       /*   Usage Minimum (0)                   */                     \
    0x2A, 0xFF, 0x00, /*   Usage Maximum (255)                 */                     \
    0x15, 0x00,       /*   Logical Minimum (0)                 */                     \
    0x26, 0xFF, 0x00, /*   Logical Maximum (255)               */                     \
    0x75, 0x08,       /*   Report Size (8)                     */                     \
    0x95, 0x06,       /*   Report Count (6)                    */                     \
    0x81, 0x00,       /*   Input (Data,Array) keys             */                     \
    0xC0              /* End Collection                        */

void hid_pack_gamepad(const pad_state_t *pad, dongle_gamepad_report_t *r);
void hid_pack_keyboard(const pad_state_t *pad, uint8_t r[HID_KEYBOARD_REPORT_LEN]);
void xinput_pack(const pad_state_t *pad, uint8_t r[XINPUT_REPORT_LEN]);

#ifdef __cplusplus
}
#endif
