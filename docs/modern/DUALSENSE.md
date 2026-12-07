# DualSense (PS5) in this port

Status: rumble works through Android's standard API; adaptive triggers,
HD haptics and lightbar do not (by design — see §3). No DualSense hardware
was available for this task; the table below is documentation-backed and
needs a user check with the real pad (§5).

## 1. What works

| Path | Buttons/sticks | Rumble |
|---|---|---|
| Bluetooth (pair: hold Create + PS) | Yes, as a standard gamepad (existing `dispatchKeyEvent` / `dispatchGenericMotionEvent` path) | Yes, via `InputDevice.getVibratorManager()` |
| USB cable | Yes, same path | Yes, same API |

- OS support for the DualSense (Bluetooth and USB) starts at **Android 12
  (API 31)** (PlayStation support: "Devices using the operating systems
  listed below or later support DualSense wireless controller Bluetooth and
  USB connections … Android 12"). Sony's kernel patches (rumble, independent
  left/right actuators, touchpad, LEDs) were merged in Linux 5.12 and ported
  to Android 12; on Android 11 the pad pairs but the extras do not work.
- This port only uses the official controller-haptics path
  (`developer.android.com …/game-controllers/controller-features`):
  `InputDevice.getVibratorManager()` → `getVibratorIds()` → one
  `VibrationEffect.createOneShot(ms, amp)` per device vibrator, guarded by
  `SDK_INT >= 31`. Below 31 there is no gamepad-vibrator API, so the phone
  vibrates instead. `Rumble.java` sends the same `(ms, amp)` to every
  device vibrator (left + right), because the game has a single strength
  (`ShakeFreq/255`, as GinputNext's `MirrorGameRumble` sends `s, s`).
  Requires `<uses-permission android:name="android.permission.VIBRATE"/>`.
- Since the game gates shakes on its own vibration preference and the port
  on `input.vibration` (both default on), a DualSense rumbles on crashes,
  shots, explosions, rough terrain and trains exactly like any other pad.

## 2. Game-event sources (from Alek's DualSense SA, MIT)

Alek's DualSense SA (PC 1.0 US, closed-… no: MIT,
https://github.com/Alexgg1014/aleks-dualsense-sa) reads, per its README,
weapon/vehicle state for adaptive-trigger profiles, explosions/crashes for
directional rumble and footsteps/engine for HD haptics. This port does not
need any of that: it reuses the game's own pad-shake fields
(`CPad::ShakeDur/ShakeFreq`, `host/src/input/rumble.*`), so every event the
game authors wired to the pad (including script `SHAKE_PAD` and train/lightning
shakes) already reaches the DualSense through the standard API above.

## 3. What does NOT work, and why (no root)

Adaptive triggers, HD haptics (the actuators fed from the pad's audio
endpoint) and lightbar/LED control need **HID output reports** (on Windows:
input report `0x01` / 64 B, output report `0x02` / 48 B carrying triggers,
lights and rumble — per Alek's README, "How it works").

- **Bluetooth: not viable in-app.** The OS owns the HID (hidp) connection;
  Android exposes paired gamepads only as keys/motions/vibrator. There is no
  public API for raw HID output reports over Bluetooth; raw nodes (`hidraw`)
  need root.
- **USB: technically possible, deliberately not done.** `UsbManager` +
  `claimInterface(intf, force=true)` asks the framework to detach the kernel
  driver on `EBUSY` (AOSP `android_hardware_UsbDeviceConnection.cpp`:
  `usb_device_connect_kernel_driver(..., false)` then retry), and
  `controlTransfer` can carry HID SET_REPORT. But holding the interface
  **detaches `hid`, killing the OS gamepad input the game itself reads** —
  the port would have to reimplement the whole pad over raw HID and forward
  it, plus a per-device permission dialog, plus the 48-byte output codec and
  continuous effect streaming from the game thread. Medium-large effort
  (weeks), system-wide side effects while held, untested. Standard rumble
  already covers the user's "vibration like the pad" wish on both buses.

Proposal (not implemented; orchestrator decides with the user): stay on the
standard vibrator API. Revisit USB HID only with a dedicated task, a test
pad on the bench, and acceptance that OS gamepad input is suspended while
effects stream.

## 4. Behaviour spec

GInput (Silent, https://silentsblog.com/mods/gta-sa/#ginput, closed source)
is the feel reference (PS2-like vibration, PS2-style controls); it is used
as a specification only, nothing is copied. The concrete formula reference is
GinputNext (`GTAAdapter::MirrorGameRumble`, MIT): fire iff
`ShakeDur > 0 && ShakeFreq > 0` at strength `ShakeFreq/255` — see
`THIRD_PARTY_NOTICES.md` and `host/src/input/rumble.*` for how the port
adapts it (consume-per-present instead of fixed 60 ms re-fires, because the
PC build never clears the fields).

## 5. Pending user check

With a real DualSense on the V2244: pair (BT) or plug (USB), drive into
traffic / fire a weapon, and confirm `[RUMBLE] … (gamepad)` in logcat plus
felt rumble. If the OS reports no device vibrators (`getVibratorIds()`
empty), the loop falls back to the phone and logs `(phone)` — that line
tells us the pad needs an OS-level quirk, not an app fix.
