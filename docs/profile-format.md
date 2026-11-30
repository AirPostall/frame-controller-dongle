# Profile format

A profile is plain text, one command per line. The same commands work in three places:

* the **Text** tab of the web page (whole profile at once),
* the **serial console** (one line at a time, applied instantly to the active profile),
* `POST /api/line` on the web API.

Every change is live: the next controller packet already uses it. Profiles are saved to flash 1.5 seconds after the last change, so a burst of edits costs one flash write.

There are 8 profile slots. Each profile has a **normal layer** and a **shift layer**. The shift layer is active while you hold the button bound to `action.shift` (by default the left Steam button), and it only changes the inputs it overrides.

```
# Lines starting with # are comments.
name Racing
bind a pad.a
bind r_bumper pad.rb key.space          # up to 3 targets at once
bind l_steam action.shift pad.home      # hold = shift layer, tap = Home
stick left to=left deadzone=8 outer=95 curve=1.5
trigger r_trigger to=rt deadzone=3 threshold=90 press=pad.rt_button
shift bind dpad_up action.profile_next
shift stick right to=dpad
```

## Commands

| Command | Meaning |
|---|---|
| `name <text>` | Profile name (up to 23 characters). |
| `bind <input> <target> [<target> [<target>]]` | What a button sends. `bind <input> none` clears it. |
| `stick <left\|right> key=value ...` | Stick settings; only the keys you give change. |
| `trigger <l_trigger\|r_trigger\|l_grip\|r_grip> key=value ...` | Trigger and grip settings. |
| `gyro [left\|right\|off] key=value ...` | Gyro settings for the DualSense modes. They apply to the whole profile, so there is no `shift gyro`. |
| `shift bind ...`, `shift stick ...`, `shift trigger ...` | Same, for the shift layer. |
| `shift bind <input> inherit` (also `stick`, `trigger`) | Remove the override: the shift layer uses the normal binding again. |

The first edit of a stick or trigger in the shift layer starts from the normal layer's settings, so `shift stick right to=dpad` keeps your deadzone and curve.

A file loaded through the Text tab or `PUT /api/profile` replaces the whole profile. Anything it does not mention is unbound (buttons) or off (sticks, triggers), so export a profile first and edit that.

## Inputs (what you press)

Buttons: `a b x y dpad_up dpad_down dpad_left dpad_right l_bumper r_bumper l_trigger_click r_trigger_click l_grip_click r_grip_click l_stick_click r_stick_click view menu l_steam r_steam extra_1 extra_2 extra_3 extra_4`

The names follow the Steam Frame Controllers. A stand-in Bluetooth gamepad maps its own buttons onto them: Share or the extra buttons become `extra_1` to `extra_4`, and the Xbox or Home button becomes `l_steam`.

Analog: sticks `left` and `right`, triggers and grips `l_trigger r_trigger l_grip r_grip`.

## Targets (what the host sees)

**Gamepad buttons:** `pad.a pad.b pad.x pad.y pad.lb pad.rb pad.back pad.start pad.home pad.ls pad.rs pad.dpad_up pad.dpad_down pad.dpad_left pad.dpad_right pad.lt_button pad.rt_button pad.extra_1` … `pad.extra_8`

* `pad.lt_button` and `pad.rt_button` are digital trigger buttons for the HID modes. Xbox 360 mode ignores them, because XInput triggers are analog only.
* `pad.extra_*` are HID buttons 17 to 24 (paddles). Xbox 360 mode has no such buttons.

In the DualSense Edge modes the host sees PlayStation buttons: `pad.a` is Cross, `pad.b` Circle, `pad.x` Square, `pad.y` Triangle, `pad.lb`/`pad.rb` L1/R1, `pad.back` Create, `pad.start` Options, `pad.home` the PS button, `pad.ls`/`pad.rs` L3/R3. The digital L2 and R2 bits turn on with `pad.lt_button`/`pad.rt_button` or once a trigger passes about 10 %. The extra buttons become the Edge's own:

| Target | DualSense Edge button |
|---|---|
| `pad.extra_1`, `pad.extra_2` | Left and right back paddles |
| `pad.extra_3`, `pad.extra_4` | Left and right Fn buttons |
| `pad.extra_5` | Touchpad click |
| `pad.extra_6` | Mute button |
| `pad.extra_7`, `pad.extra_8` | Nothing |

**Stick and trigger directions** (a button that moves an axis fully): `pad.lt pad.rt pad.lstick_up pad.lstick_down pad.lstick_left pad.lstick_right pad.rstick_up pad.rstick_down pad.rstick_left pad.rstick_right`

**Keyboard keys** (only when keyboard output is on: `set keyboard 1`, or Device → Settings; the USB gamepad and Bluetooth gamepad modes only): `key.a` … `key.z`, `key.0` … `key.9`, `key.enter key.esc key.backspace key.tab key.space key.minus key.equal key.lbracket key.rbracket key.backslash key.semicolon key.quote key.grave key.comma key.period key.slash key.capslock key.f1` … `key.f12`, `key.printscreen key.scrolllock key.pause key.insert key.home key.pageup key.delete key.end key.pagedown key.right key.left key.down key.up key.lctrl key.lshift key.lalt key.lgui key.rctrl key.rshift key.ralt key.rgui`. Up to 6 keys plus modifiers at once.

**Dongle actions:**

| Target | Effect |
|---|---|
| `action.shift` | Hold for the shift layer. If you tap it without using the shift layer, it sends its second target for 60 ms (`bind l_steam action.shift pad.home` makes a tap press Home). |
| `action.profile_next`, `action.profile_prev` | Switch profile. The LED blinks blue N times for slot N. |
| `action.hotspot` | Turn the Wi-Fi config hotspot on or off. |
| `action.gyro_off` | While held, the gyro sends no rotation, for example to re-center your aim. The accelerometer keeps sending, so the host still knows which way is down. Works from either layer. |

`action.shift` and `action.gyro_off` work while held; the others fire once when the button goes down. Type `targets` on the console for the full list.

## Stick options

| Key | Range | Default | Meaning |
|---|---|---|---|
| `to` | `left right dpad none` | same stick | Which output stick (or D-pad) it drives. |
| `deadzone` | 0–50 % | 6 | Radial deadzone. |
| `outer` | 50–100 % | 98 | Deflection that already gives full output. |
| `anti` | 0–50 % | 0 | Anti-deadzone: smallest output once outside the deadzone, for games with their own deadzone. |
| `curve` | 0.2–5.0 | 1.0 | Response exponent. Above 1 gives finer control near the center; below 1 is more sensitive. |
| `invert_x`, `invert_y` | 0/1 | 0 | Flip an axis. |
| `dpad_threshold` | 10–95 % | 50 | With `to=dpad`, how far to push before a direction presses. |

Both sticks can point at the same output; their values add up and are clamped.

## Trigger and grip options

| Key | Range | Default | Meaning |
|---|---|---|---|
| `to` | `lt rt none` | triggers: same side, grips: none | Analog output. |
| `deadzone` | 0–50 % | 2 | Travel ignored at the start. |
| `curve` | 0.2–5.0 | 1.0 | Response exponent. |
| `threshold` | 0–100 % | triggers 90, grips 0 | Pull at which `press` fires. 0 turns it off. It releases 5 % lower, so it does not chatter. |
| `press` | 1 or 2 targets, comma separated | triggers: `pad.lt_button` / `pad.rt_button` | What the click point sends, for example `press=pad.rt_button,key.r`. |

## Gyro options

One controller's motion sensors become the DualSense's gyro and accelerometer. Only the DualSense Edge outputs send motion to the host; the other outputs ignore these settings.

| Key | Range | Default | Meaning |
|---|---|---|---|
| `source` | `left right off` | `right` | Which controller's motion to send. `gyro left` is short for `gyro source=left`. |
| `scale` | 0.1–4.0 | 1.0 | Multiplies the rotation speed. Games and Steam have their own sensitivity too, so leave it at 1.0 unless one of them runs out of range. |
| `invert_pitch`, `invert_yaw`, `invert_roll` | 0/1 | 0 | Flip tilting up and down, turning left and right, or rolling. |

Without motion data from the chosen controller the pad reports lying still and flat.

## Default profile

The first boot creates this profile:

```
name Default
bind a pad.a
bind b pad.b
bind x pad.x
bind y pad.y
bind dpad_up pad.dpad_up
bind dpad_down pad.dpad_down
bind dpad_left pad.dpad_left
bind dpad_right pad.dpad_right
bind l_bumper pad.lb
bind r_bumper pad.rb
bind l_grip_click pad.extra_1
bind r_grip_click pad.extra_2
bind l_stick_click pad.ls
bind r_stick_click pad.rs
bind view pad.back
bind menu pad.start
bind l_steam action.shift pad.home
bind r_steam pad.home
bind extra_1 pad.extra_3
bind extra_2 pad.extra_4
bind extra_3 pad.extra_5
bind extra_4 pad.extra_6
stick left to=left deadzone=6 outer=98 anti=0 curve=1.0 invert_x=0 invert_y=0 dpad_threshold=50
stick right to=right deadzone=6 outer=98 anti=0 curve=1.0 invert_x=0 invert_y=0 dpad_threshold=50
trigger l_trigger to=lt deadzone=2 curve=1.0 threshold=90 press=pad.lt_button
trigger r_trigger to=rt deadzone=2 curve=1.0 threshold=90 press=pad.rt_button
trigger l_grip to=none deadzone=2 curve=1.0 threshold=0 press=none
trigger r_grip to=none deadzone=2 curve=1.0 threshold=0 press=none
gyro source=right scale=1.00 invert_pitch=0 invert_yaw=0 invert_roll=0
shift bind dpad_up action.profile_next
shift bind dpad_down action.profile_prev
shift bind menu action.hotspot
```

So out of the box: hold left Steam and press D-pad up or down to change profile, hold left Steam and press Menu for the config hotspot, and tap left Steam for Home.

## Examples

Grips as extra buttons that also work in Xbox 360 mode:

```
bind l_grip_click pad.ls
bind r_grip_click pad.rs
```

Racing: right trigger on the right grip, gentler throttle, a horn key at full pull:

```
trigger r_grip to=rt deadzone=4 curve=1.6 threshold=97 press=key.h
```

Gyro aiming from the right controller, paused while the right grip is clicked (to re-center), and a bit faster:

```
gyro right scale=1.5
bind r_grip_click action.gyro_off
```

A D-pad on the right stick only while shift is held:

```
shift stick right to=dpad dpad_threshold=40
```
