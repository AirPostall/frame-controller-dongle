# Frame Dongle

Firmware that turns an ESP32-S3 into a gamepad dongle for the Steam Frame Controllers. It takes controller input in, remaps it with profiles you can edit while it runs, and shows up on the host as a USB gamepad, a USB Xbox 360 controller or a Bluetooth gamepad.

> **Read this first.** The Frame controllers speak Bluetooth LE, and the dongle connects to both of them directly: no pairing, no extra radio. Their report format was decoded from guided captures of a real pair ([docs/protocol-notes.md](docs/protocol-notes.md)). The Frame link has run on one pair of controllers so far, so check it with `frame` and `frame live` on the console first.

**Status (30 November 2026):** builds for the ESP32-S3 with ESP-IDF 6.1.1 with no warnings. The remap engine, the HID parser, the DualSense reports, the Frame report decoder (on real packets from the captures) and the co-radio protocol pass 1,681 unit checks on a computer, and the web page was tested in a browser against a mock of the dongle. Probe mode, the captures, the Frame link (both controllers), the USB gamepad output and the Bluetooth DualSense Edge output with an iPad have run on real hardware; the other outputs haven't been tried on a host yet.

## What you need

* An ESP32-S3 board with 4 MB of flash or more and the native USB pins (GPIO19/20) on a USB connector. The **ESP32-S3-DevKitC-1** is the reference: its "USB" port becomes the gamepad, its "UART" port is for flashing and the console.
* To build it yourself: **ESP-IDF 6.x** (built with 6.1.1), from Espressif's installer or the VS Code ESP-IDF extension. A release only needs esptool or a browser ([below](#flash-a-release)).
* Optional: a Bluetooth LE gamepad as a stand-in controller (an Xbox Wireless Controller with Bluetooth, an 8BitDo pad in its Bluetooth mode, and so on).
* Not needed for the Frame controllers: an nRF52840 board, for controllers that only use their own 2.4 GHz radio ([docs/protocol-notes.md](docs/protocol-notes.md)).

## Flash a release

Each [release](../../releases) has one file, `frame-dongle-<version>-esp32s3.bin`: the bootloader, partition table and firmware in one image for any ESP32-S3 with 4 MB of flash or more. Write it at address 0x0 with [esptool](https://github.com/espressif/esptool) (`pip install esptool`):

```sh
esptool --chip esp32s3 --port /dev/cu.usbserial-XXXX write-flash 0x0 frame-dongle-0.1.0-esp32s3.bin
```

Or, in Chrome or Edge, use Espressif's web flasher at <https://espressif.github.io/esptool-js/>: Connect, choose the file at address 0x0, Program. The ports are the same as below. Writing the image resets the dongle's settings, profiles and Bluetooth pairings, so download your profiles from the web page first when you update.

## Build and flash

```sh
cd frame-controller-dongle
idf.py set-target esp32s3     # once
idf.py build                  # the first build downloads esp_tinyusb from the component registry
idf.py -p /dev/cu.usbserial-XXXX flash monitor
```

Use the board's **UART** port. On a Mac it shows up as `/dev/cu.usbserial-*`, `/dev/cu.SLAB_USBtoUART` or `/dev/cu.wchusbserial*` (`ls /dev/cu.*` lists them). Ctrl+] leaves the monitor.

To flash through the native USB port instead, hold BOOT, tap RESET, release BOOT, then flash to `/dev/cu.usbmodem*`. You need that trick once the firmware runs as a gamepad, because the native port is then the gamepad and no longer a serial port.

Board options are in `idf.py menuconfig` → **Frame Dongle**:

| Option | Default | Notes |
|---|---|---|
| Status LED GPIO | 48 | DevKitC-1 v1.0 uses 48, v1.1 uses 38; -1 for none |
| Status LED type | WS2812 | or a plain LED |
| Button GPIO | 0 | the BOOT button; a press toggles the config hotspot |
| Co-radio UART TX / RX / baud | 17 / 18 / 2,000,000 | co-radio only |
| Default hotspot password | `framedongle` | 8 to 63 characters |
| Bluetooth name | `Frame Dongle` | what hosts see in Bluetooth mode |

## First run: connect the controllers

The dongle starts with the Frame link (`link frame` switches to it if you used probe mode before; it restarts).

1. Turn the Steam Frame headset off, so the controllers don't connect to it, and wake both controllers.
2. The dongle finds them by itself, connects to both and remembers which is left and which is right. The log says `left controller ready` and `right controller ready`.
3. `frame` shows both controllers: address, reports per second, connection interval, battery. `status` shows the rate and interval in one line, such as `left 133/s at 7.5 ms`. `frame live` prints what they send for 5 seconds (`frame live 20` for longer): raw buttons, sticks, trigger, grab, motion and touch levels.

If the hands come out swapped, `frame swap` fixes it. `frame forget` drops both, and the next controllers found are used; `frame left <address>` and `frame right <address>` set one by hand. The addresses survive restarts and firmware updates.

**If a controller doesn't connect,** type `frame`. For each missing controller it says when the dongle last saw it advertising and why connecting failed. The log says the same after 15 seconds of searching.

* *Not seen since the dongle started* or *isn't advertising*: the controller is asleep or connected to the headset. Turn the headset off and wake the controller.
* *Advertising but not taking connections*: it may be waiting for the headset. Turn the headset off, then turn the controller off and on.
* *Connection tries failed*: a busy radio or a weak signal. The dongle keeps trying; move closer.

**If a controller reports slowly** (33 a second means a 30 ms interval), look at `frame`. The dongle asks each controller for 7.5 ms, and if that is refused it tries 10, 11.25, 15 and 22.5 ms in turn and keeps the fastest that works. The dongle's own radio refuses intervals it can't fit next to its other links: with an iPad connected over Bluetooth it refused 7.5 ms, so expect a slower interval in the Bluetooth outputs than over USB. `frame` says when that happened (`the dongle's radio refused 7.5 ms`). A rate that dips below what the interval allows (17 a second at 30 ms) means reports are lost to a busy radio.

Before it restarts (changing the output, the link or the keyboard option, or `reboot`), the dongle hangs up on both controllers, so they advertise again straight away and reconnect a few seconds after the dongle is back. After a restart from the web page, the hotspot waits until the controllers are back (10 seconds at most), because new Bluetooth connections start unreliably while the hotspot is busy.

The console and its log are on the native USB port in the Bluetooth outputs. In the USB outputs that port is the gamepad, so use the UART port for the console, or start with `output bluetooth`.

**Probe mode** (`link probe`) is how the controllers were decoded: it logs every Bluetooth LE device nearby, `explore <address> 30` dumps one device's services and notifications, and `capture left|right <address>` walks through every control. The steps are in [docs/protocol-notes.md](docs/protocol-notes.md).

## Try it without the Frame controllers

* **Test pattern:** type `link test`. The dongle restarts as a USB gamepad whose sticks circle, triggers ramp and buttons take turns (in the DualSense modes the gyro also sways left and right). Plug the board's native USB port into a computer and open any browser gamepad tester, or `joy.cpl` on Windows. The pattern goes through the remapping, so binding changes show up in it.
* **Stand-in gamepad:** type `link ble_gamepad` and put a Bluetooth LE gamepad in pairing mode. The dongle pairs with it, remembers it and reconnects to it after that. `pair` forgets it and pairs the next one.

`link frame` goes back to the Frame controllers. Changing the link, the output or the keyboard option restarts the dongle.

## Pick an output

| Host | Command | What it looks like |
|---|---|---|
| Windows games | `output usb_xinput` | An Xbox 360 controller, which every Windows game accepts. This mode has no keyboard and no extra buttons. |
| Steam on any OS, Linux, Android, ChromeOS, emulators, Mac games that use SDL | `output usb_hid` (default) | A standard USB gamepad polled every 1 ms. Steam asks you to name its buttons once. |
| Steam, SDL games, Linux, Android, with gyro, over a cable | `output usb_dualsense` | A DualSense Edge (Sony's IDs, 054C:0DF2), so hosts that know PlayStation controllers read its gyro, paddles and Fn buttons. Polled every 1 ms. |
| The same, without a cable | `output ble_dualsense` (also `output bluetooth`) | A DualSense Edge over Bluetooth LE. Pair "DualSense Edge" in the host's Bluetooth settings. It starts with the short report a plain gamepad driver reads, and switches to the full report with motion once the host asks for it, as a real one does. |
| Phones, tablets, TVs, computers without a cable | `output ble_hid` | A plain Bluetooth gamepad. Pair "Frame Dongle" in the host's Bluetooth settings. The host picks the update rate, usually every 7.5 to 15 ms. |

Some hosts won't take it by their own design: PlayStation and Xbox consoles only accept licensed controllers (a PS5 won't take the DualSense mode either: it pairs over Bluetooth Classic and checks the controller is genuine), the Nintendo Switch pairs over Bluetooth Classic (which the ESP32-S3 doesn't have), and iPhone, iPad and Apple TV only accept a short list of known controllers. The DualSense Edge is on that list: an iPad pairs with `ble_dualsense`, lists it under Settings › General › Game Controller and asks for its full reports. `ble_hid` isn't on the list.

When you switch between `ble_hid` and `ble_dualsense`, remove the dongle from the host's Bluetooth list and pair it again, because the host remembers the old mode's layout.

**If a Bluetooth host loses the dongle,** `status` shows a `last host:` line: how long the last link lasted, why it ended (such as *the link timed out (busy radio or out of range)* or *the host hung up*), and how far the host got (encrypted, read the map, subscribed, read features, reports sent). The log prints the same line when it happens. The dongle advertises again at once; if the host doesn't come back by itself, turn its Bluetooth off and on, or tap the dongle in its Bluetooth list.

`set keyboard 1` adds a keyboard next to the gamepad (USB gamepad and Bluetooth gamepad modes), so buttons can also send keys. The Xbox 360 and DualSense modes have no keyboard.

## Gyro

In the two DualSense modes, one controller's gyro and accelerometer go to the host as the DualSense's (the right controller by default). Steam Input can turn it into mouse or stick movement, and SDL games, Linux and Android read it as the DualSense's motion sensors. The other outputs have no way to send motion.

* `gyro right`, `gyro left` or `gyro off` picks the controller; `gyro scale=1.5` makes it faster; `gyro invert_yaw=1` flips left and right (also `invert_pitch`, `invert_roll`). The web page has the same settings in a Gyro card on the Sticks & triggers tab, with a live readout.
* Bind any control to `action.gyro_off` to stop the gyro while you hold it, for example to re-center: `bind r_grip_click action.gyro_off`. It works from either layer, and on the web page it's "Gyro off while held".

The Frame link sends both controllers' motion. Its gyro scale and the direction of pitch and roll are best guesses from the captures: if aiming is slow or fast, change `scale`, and if tilting up turns the view down, set `invert_pitch=1` (the same for roll). The test pattern (`link test`) sends a swaying motion if you want to try the host side alone.

## Change keybinds while it runs

Changes apply from the next input packet, with nothing to reconnect, and are saved to flash 1.5 seconds after the last one.

**Web page (the main way).** Press BOOT on the board, or hold left Steam and press Menu on the controller. The LED flashes purple every 2 seconds while the hotspot is on. Join the Wi-Fi network `FrameDongle-XXXX` (password `framedongle`) and open <http://192.168.4.1>; most phones open it by themselves. Use a normal browser tab for downloading profiles, because the pop-up sign-in window some phones show can't save files.

* **Buttons:** what each control sends, up to three things at once, for the normal and the shift layer. Rows light up as you press controls, and "Find a button" jumps to the next control you press.
* **Sticks & triggers:** deadzone, full-output point, anti-deadzone, response curve, inversion, stick as D-pad, trigger click point, with a live view of the stick, and the gyro settings.
* **Text:** the whole profile as text, with download and load.
* **Device:** output, link, keyboard and hotspot settings, latency numbers, restart.

The hotspot turns itself off after 10 idle minutes. Turn it off before you play (Device → Turn hotspot off), because Wi-Fi shares the radio with Bluetooth.

**Serial console.** Click into the monitor (in VS Code, the ESP-IDF terminal panel) and type; the dongle echoes what you type. It works on the board's UART port (115200 baud) and, in probe mode and the Bluetooth outputs, also on the native USB port. In the USB outputs the native port is the gamepad, so type on the UART port:

```
dongle> bind a pad.b                      # A sends B
dongle> bind r_bumper pad.rb key.space    # RB and Space (needs `set keyboard 1`)
dongle> shift bind x action.profile_next  # shift + X: next profile
dongle> stick left deadzone=10 curve=1.5
dongle> trigger r_trigger threshold=80
dongle> gyro right scale=1.5              # DualSense modes
dongle> frame                             # both Frame controllers: connected, rate, battery
dongle> frame live 10                     # what they send, for 10 seconds
dongle> bind r_grip_click action.gyro_off # no gyro while the right grip is clicked
dongle> profile list
dongle> targets                           # every input and target name
dongle> help
```

**Profiles.** There are 8 slots. Hold left Steam and press D-pad up or down to switch; the LED blinks blue N times for profile N. The format and every option are in [docs/profile-format.md](docs/profile-format.md).

The default profile maps each control to the gamepad button of the same name, with View as Back, Menu as Start, right Steam as Home and the grip clicks as extra buttons 1 and 2. Left Steam is the shift button: hold it for the shift layer, tap it for Home. On the shift layer, D-pad up and down switch profiles and Menu toggles the hotspot.

## LED

| LED | Meaning |
|---|---|
| White | Starting |
| Cyan, mostly on | Probe mode |
| Blue, blinking | Waiting for the controller |
| Orange, blinking | Controller connected, waiting for the host |
| Green | Ready |
| Red, blinking fast | Error, see the console |
| Purple flash every 2 s | Hotspot on |
| N blue blinks | Switched to profile N |

## Latency

How the firmware keeps the added delay small:

* One pipeline task on core 1 at high priority; Bluetooth and Wi-Fi run on core 0. A controller packet wakes it directly, and it remaps and hands the report to USB in the same wake-up.
* No queues: only the newest state is kept, so a backlog can't build up.
* USB polling every 1 ms. A report goes out as soon as the host has collected the previous one.
* Remapping takes tens of microseconds (estimate), with no memory allocation and no logging on the input path.
* Bluetooth input: the dongle asks the controller for a 7.5 ms connection interval with no skipped events. Bluetooth output: 5 seconds after a host connects, the dongle asks it for 7.5 to 15 ms (exactly 15 ms if that is refused, as Apple devices and the dongle's own radio do) with a 5 second timeout, and sends the newest state at most twice per interval. It waits because a request the host leaves unanswered makes the Bluetooth stack hang up after 30 seconds.
* CPU fixed at 240 MHz with power saving off.

Measure it with `stats` on the console or on the web page's Device tab. "Dongle delay" runs from packet arrival to report ready; "Waiting for host" runs until the host collects it, up to 1 ms over USB; it isn't measured over Bluetooth. `stats reset` starts over.

USB output is several milliseconds faster than Bluetooth output, so use USB when it matters.

## Project layout

```
frame-controller-dongle/
├── README.md, CMakeLists.txt, sdkconfig.defaults, partitions.csv
├── main/
│   ├── app_main.c, app.h        startup, actions, restart
│   ├── pipeline.c               controller packet → remap → host report, latency stats
│   ├── settings.c               output, link, keyboard and hotspot settings (NVS)
│   ├── Kconfig.projbuild        board pins (menuconfig → Frame Dongle)
│   ├── input/                   controller links: frame (+ frame_proto: the report decoder),
│   │                            probe, ble_gamepad, coradio (+ coradio_proto), test; HID parser
│   ├── remap/                   remap engine, names, 8 profiles stored as text
│   ├── output/                  USB HID gamepad + keyboard, USB Xbox 360, Bluetooth HID,
│   │                            DualSense Edge over USB and Bluetooth (dualsense.c: reports)
│   ├── ble/                     NimBLE setup and blocking GATT client helpers
│   ├── config/                  hotspot, web API, captive-portal DNS, serial console
│   └── util/                    latency histogram, status LED
├── web/                         the editor page, built into the firmware
├── docs/
│   ├── profile-format.md        every profile command and option
│   ├── protocol-notes.md        the Frame controllers' Bluetooth reports, probe steps, co-radio
│   └── steam-frame-input-map.md the input map the button bits come from
└── tools/host_test/             unit tests that run on a computer
```

## Tests on a computer

```sh
make -C tools/host_test -f tests.mk
```

This needs only a C compiler. It runs the remap engine and profile format tests (457 checks) and the HID parser, report packing (including the DualSense reports and their CRCs), Frame report decoder and co-radio protocol tests (1,224 checks).

## Design notes

* Profiles are stored as text in NVS instead of JSON files in LittleFS. The text uses the same commands as the console, and the web page downloads and loads it.
* The web page is built into the firmware, so there is no file system image to flash.
* There is no mDNS name: use <http://192.168.4.1>.
* Board pins are in menuconfig instead of a `board.h` file.
* The keyboard is off by default (`set keyboard 1` turns it on), so the dongle is a plain gamepad unless you need keys.
* USB output stays off in probe mode, so the native USB port can show the log.
* Bluetooth links don't ask for the 2M PHY yet; it would save about 0.1 ms per packet.
* The `test` link sends a test pattern, so the outputs can be tried without controllers.
* `output bluetooth` means the DualSense Edge mode, with gyro passthrough and `action.gyro_off`; the plain Bluetooth gamepad is `ble_hid`.
* Rumble isn't forwarded yet. Rumble requests from the host (Xbox 360 and DualSense modes) are received and shown in `status`.

## Known limits

* The Frame link works with the pair it was decoded from (both connect; 133 reports a second at 7.5 ms). Rumble isn't sent to them (their haptics format is unknown), and the capacitive touch levels only show on the web page's live view for now.
* Bluetooth output serves one host at a time; the stand-in link uses one gamepad at a time.
* The DualSense modes are built from the Linux and SDL drivers' descriptions. An iPad pairs with the Bluetooth one and asks for its full reports, and a game on it saw the controller; other hosts haven't been checked yet. The touchpad, light bar, player lights and adaptive triggers aren't emulated, and the battery always reads full.
* Profile switching from the controller needs a button bound to `action.shift`. If you rebind left Steam, put the shift action on another button, or switch profiles on the web page or console.
