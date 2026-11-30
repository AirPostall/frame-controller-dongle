# Protocol notes

How the Steam Frame Controllers talk to the dongle, as decoded from guided captures of a left and a right controller and the input map in [steam-frame-input-map.md](steam-frame-input-map.md) (30 November 2026). The `frame` link is written from this: `main/input/frame_proto.c` decodes the reports (with tests on real packets in `tools/host_test/test_io.c`), and `main/input/link_frame.c` connects to the controllers.

## Connection

| What | Value | How sure |
|---|---|---|
| Advertising | Name "Frame Controller", connectable, Valve's company ID 0x055D in the manufacturer data, service UUID `75c276c3-8f97-20bc-a143-b354244886d4` | Confirmed on one pair |
| Which hand | The first manufacturer data byte after the company ID: `05` left, `04` right | Seen on one pair; the link uses it only to place a controller it doesn't know yet |
| Addresses | Static random, the same after power cycles | Confirmed |
| Pairing | Not needed, and no start command: connect, exchange the MTU (247), subscribe | Confirmed |
| Services | 0x1801 (Generic Attribute), 0x1800 (Generic Access, device name "Roy Controller"), and the report service | Confirmed |
| Report characteristic | `d3d46a35-4394-e9aa-5a43-e7921120aaed` [read write notify], value handle 0x0010, its CCCD at 0x0011. Reading it fails (ATT error 2, read not permitted) | Confirmed |
| Report rate | One notification per connection event: about 133 a second at a 7.5 ms interval, 66 at 15 ms, 33 at 30 ms. The firmware asks for 7.5 ms and steps down (10, 11.25, 15, 22.5 ms) when that is refused | Confirmed (133/s seen on the left controller) |
| Interval refusals | The ESP32-S3's own radio refused 7.5 ms (HCI error 0x12, Invalid HCI Command Parameters, on LE Connection Update) whenever it also served an iPad link at 15 ms. An earlier boot left the right controller on 30 ms while the left had 7.5 ms and the dongle was advertising, probably the same refusal. The controllers themselves haven't refused an interval yet | Seen 2026-11-30 |
| Headset | Keep it off: the controllers then advertise to anyone | Likely |
| After the dongle hangs up | The controllers advertise again straight away and take a new connection (every probe capture ended this way) | Confirmed |
| After a dropped link | Unknown. When the dongle restarted without hanging up, they didn't reconnect (reported once, on an output mode switch). The firmware now hangs up before every restart | Open |

## Reports

Each notification is a list of records, `[type][length][payload]`, at most about 50 bytes in all. The motion record is in every notification; the others are left out when they haven't changed or don't fit, so a missing record keeps its last value. That means an input change can arrive one notification (15 ms) after the next motion sample.

| Type | Length | Payload |
|---|---|---|
| `0x14` | 8 | Input. Bytes 0–1: button bits (below). Bytes 2–3: stick X, 4–5: stick Y (signed 16-bit, +X right, +Y up, ±32767). Byte 6: grab squeeze, 0–255. Byte 7: trigger travel, 0–255. |
| `0x1e` | 22 | Motion. Accel X, Y, Z, then gyro X, Y, Z, each signed 24-bit little-endian (the low 4 bits are always 0). Bytes 18–21: sample time in 16 MHz ticks. |
| `0x19` | 14 | Touch levels, 0–255 (below). |
| `0x03` | 6 | 32-bit time in 16 MHz ticks, then a 16-bit packet counter. About every 1.25 s. |
| `0x23` | 3 | Battery: one byte (always 0 so far), then the AA cell's millivolts (1,368 to 1,398 seen). |
| `0x24` | 1 | Signal strength, probably dBm (−17 to −57 seen). |

Button bits (bytes 0–1 of `0x14`), the same positions on both controllers. Bits 0–3, 5, 6, 8 and 9 come from the input map; bit 4 and byte 6 come from the captures, where both turned on while squeezing the grab.

| Bit | Left | Right |
|---|---|---|
| 0 | D-pad down | A |
| 1 | D-pad right | B |
| 2 | D-pad left | X |
| 3 | D-pad up | Y |
| 4 | Grab, full click (once the squeeze reaches 255) | Grab, full click |
| 5 | Bumper | Bumper |
| 6 | Stick click | Stick click |
| 7 | Trigger touch flag, per the input map (see below) | Same |
| 8 | Steam | Steam |
| 9 | View | Menu |
| 10–15 | Not seen | Not seen |

Touch levels (`0x19`, from the input map; the captures agree for the grab and trigger bytes): 0 ring finger on the grip, 1 D-pad (one level for all four directions), 2 stick, 3 bumper, 4 View or Menu, 5 Steam, 6 grab, 7 trigger, 8 little finger on the grip, 10–13 A, B, X and Y (right controller). A held controller reads about 0x40–0x85 on the grab byte and 0xff when squeezed; the firmware counts 128 or more as a touch.

## Motion

* **Accel:** 16,384 per g. At rest the vector length is 16,390 on average.
* **Axes:** right-handed. Z comes out of the controller's face (it reads +0.94 g when held normally), Y runs along the controller (+0.33 g when held normally, so it points a little up), X runs across it. Turning left and right shows on gyro Z, tilting up and down on gyro X, rolling on gyro Y. The firmware takes +X as right and +Y as forward and sends (X, Z, −Y) as the DualSense's (x right, y up, z toward the player). If pitch or roll turn the wrong way in a game, `gyro invert_pitch=1` or `invert_roll=1` fixes it; if that happens, flip the sign in `frame_motion()`.
* **Gyro scale:** the firmware uses 131.072 per deg/s, which is a ±4000 deg/s sensor at 20-bit resolution and fits the accel's ±32 g at 16,384 per g. Comparing the gyro with the accel's tilt in the captures (at 4 samples a second) gave about 100 per deg/s, so the real value may be a bit lower; if aiming feels slow, raise `gyro scale=`.

## Still open

* **Bit 7.** The input map calls it the trigger's touch flag, but it never turned on in the captures, even with a finger on the trigger (touch level 255) and during a full pull. The firmware reports it as a touch of the trigger, not as a button; L2 and R2 come from trigger travel.
* **Left touch bytes 9–13.** On the left controller bytes 10–13 always hold the same value, which changes with D-pad presses; byte 9 is unknown.
* **Rumble.** The report characteristic can be written, so haptics may go through it; nothing is known about the format.
* **Which intervals the dongle's radio accepts** next to an iPad link: 7.5 ms is refused (see the Connection table); the firmware now logs each step it tries, so the next log shows which one sticks.
* **Record 0x09.** Both controllers send it once after connecting (8 bytes on the left, 16 on the right); its meaning is unknown.
* **Reconnecting after a dropped link.** See the Connection table. If a controller stays missing, `frame` says whether it is advertising, whether it takes connections, and why the last attempts failed.

## How this was found: probe mode and the guided capture

Probe mode (`link probe`) logs every Bluetooth LE device nearby and flags Valve devices; `scan` lists them and `explore <address> 30` connects to one, lists its services and prints its notifications for 30 seconds.

`capture left|right <address>` connects the same way, then walks through every control of one controller (about 2 minutes) and lists, after each step, the bytes that changed as `[byte] before>after ^changed bits`. Movement steps also print the newest packet every 250 ms. Because the records come and go, the byte offsets in those lists shift from packet to packet, so only the printed packets decode reliably; that is why the button bits came from the input map.

To save a capture: in the monitor, press **Ctrl+T** then **Ctrl+L** before starting (the monitor writes everything to a `log.*.txt` file in the folder you ran `idf.py` from), and press them again afterwards. The file stays empty until the second press, and flashing restarts the monitor with saving turned off.

## The co-radio (not needed for the Frame controllers)

The Frame controllers speak Bluetooth LE, so this isn't needed for them. It stays for controllers that only use a proprietary 2.4 GHz link. An nRF52840 board (Nordic's dongle, a Seeed XIAO nRF52840, an nRF52840 DK, roughly $10 to $25) can send and receive Nordic's proprietary 2.4 GHz formats. It joins the dongle as the controller-side radio:

```
nRF52840 TX  ->  ESP32-S3 GPIO18 (UART1 RX)
nRF52840 RX  <-  ESP32-S3 GPIO17 (UART1 TX)
GND          --  GND
3V3          --  3V3 (or power the nRF board from its own USB)
```

Pins and speed are in `idf.py menuconfig` → Frame Dongle. Select the link with `link coradio`.

The nRF52840 firmware is not part of this project yet. Its jobs, in order:

1. **Sniff.** Listen to the headset and a controller while they pair and play: find the channels, the addresses, the bit rate and the packet layout. Forward raw packets to the ESP32-S3 as `CR_RAW` frames, and turn that on with `coradio raw on` on the console.
2. **Decide.** If the payloads look random from packet to packet even when nothing changes on the controller, they are encrypted, and this path ends here.
3. **Replace the headset.** Pair with the controllers in the headset's place, decode their input packets, and send `CR_INPUT` frames.

## Co-radio UART protocol

UART at 2,000,000 baud, 8N1, no flow control. Every packet is COBS-encoded and ends with one `0x00` byte, so either side can resynchronize after noise by waiting for the next `0x00`.

Decoded packet:

```
[type][seq][payload ...][crc lo][crc hi]
```

* `seq` counts up by one per packet from each side (wraps at 255) so dropped packets can be noticed.
* `crc` is CRC-16/CCITT-FALSE (polynomial 0x1021, initial value 0xFFFF, no reflection, no final XOR) over type, seq and payload. The check value for "123456789" is 0x29B1.
* Decoded packets are at most 96 bytes.

| Type | Direction | Payload |
|---|---|---|
| `0x01` HELLO | nRF → S3 | protocol version (1), then the nRF firmware name as text |
| `0x02` INPUT | nRF → S3 | 25 bytes, below |
| `0x03` LOG | nRF → S3 | text, printed on the dongle's console |
| `0x04` RAW | nRF → S3 | side (0 left, 1 right), then a raw radio packet |
| `0x81` PING | S3 → nRF | none; answer with HELLO |
| `0x82` RUMBLE | S3 → nRF | side mask (bit 0 left, bit 1 right), strength 0–255, duration in ms (u16) |
| `0x83` RAW_MODE | S3 → nRF | 1 = forward raw radio packets, 0 = stop |

INPUT payload, little endian:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | connected halves: bit 0 left controller, bit 1 right controller |
| 1 | 4 | buttons: bit n = `input_button_t` n (`main/input/input_state.h`) |
| 5 | 4 | capacitive touches, same bit numbering |
| 9 | 16 | 8 × int16 axes in `input_axis_t` order: left stick X, Y, right stick X, Y (−32767…32767, +Y down), left trigger, right trigger, left grip, right grip (0…32767) |

The dongle pings every second and treats the co-radio as gone after 3 seconds without a packet, which releases every input. Send an INPUT packet as soon as a controller packet arrives, so the UART adds about 0.15 ms at most.

`main/input/coradio_proto.c` implements all of this in plain C (unit-tested in `tools/host_test/test_io.c`), so the nRF side can compile the same file.
