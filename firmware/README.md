<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# AI Passport Mic Firmware

This firmware turns a FoloToy AI Passport into a **wireless microphone for a Mac**. On the
Mac, the [AI Passport Mic app](https://github.com/lewangdev/aipassportmic) receives live Opus
audio over BLE, decodes it, and feeds its built-in virtual microphone, `AI Passport Mic`. Any dictation
tool or meeting app that selects `AI Passport Mic` can then use it, even with the MacBook lid
closed. No separate BlackHole install is needed.

The Mac app derives from BeanMic, which was written for the Anker soundcore Work (D3200)
recorder. This firmware advertises as a D3200 and speaks the same BLE protocol and encryption,
so the app needs no device-specific changes.

## Usage

1. Flash the firmware (see **Flashing** below). On the Mac, install and start the AI Passport Mic app, enter
   your administrator password once when it offers to install the virtual microphone, then
   select `AI Passport Mic` as the input in System Settings or your dictation tool.
2. The app scans for and connects to **AI Passport Mic**. The top-left status turns blue
   (已连接, "connected").
3. Press **OK** to open the mic: the disk turns red, its outer ring follows the input level,
   and the screen shows a timer and whether audio is reaching the Mac. If a button shortcut
   is configured in the app, it also triggers the dictation tool.
4. Press **OK** again to close the mic. The app deletes the temporary recording.

The app's menu bar item or the keyboard `fn` key can also open/close the mic from the Mac;
the screen follows.

| Key | Action |
| --- | --- |
| OK click | Open / close the mic (works with the screen off); confirm a pairing request |
| ▼ / ▲ click | Mic page → device status → power settings |
| On the settings page ▲ / ▼ / OK | Select / change; long-press OK returns to the mic page |

While the screen is off or dimmed, ▲/▼ only wake it.

## Keyboard and air-mouse modes

Long-press **▲** to cycle microphone → keyboard → air mouse → microphone. Air mouse appears
only on the Motion variant (its gyroscope is detected at boot). The mode persists in NVS.

Both modes use standard Bluetooth HID. Connect **AI Passport Mic** once in macOS System
Settings → Bluetooth, or choose "配对为蓝牙键鼠…" in the app menu. After pairing they work
without the app; the app is needed only for the microphone and for changing settings.

Default keyboard mapping (change it in the app menu "AI Passport 键鼠"):

| Key | Click | Double-click | Hold |
| --- | --- | --- | --- |
| ▲ | Up | – | Switch mode (fixed) |
| ▼ | Down | – | Backspace (repeats) |
| OK | Return | Esc | Open / close the mic |

A key with only a click mapping is sent on press with no gesture delay. The three keys share
one ADC pin, so they cannot be pressed together.

Air mouse controls: turn the device to move the pointer.

| Key | Action |
| --- | --- |
| OK | Left button (hold to drag) |
| ▲ click / hold | Right click / switch mode |
| ▼ hold | Scroll by tilting or turning |
| ▼ click | Pause / resume the pointer |

The pointer follows angular velocity, not tilt, and is gravity-compensated, so it stays
correct when the device is held at an angle. Gyro bias is learned while the device is still;
leave it still for a second after first entering the mode. Pressing a key briefly freezes the
pointer so the click does not shift it. The algorithm is in `main/air_mouse.c`.

## Screens

The UI is dark and shows one thing per page. Every page has Bluetooth status at the top left
and battery at the top right (with a bolt when powered over USB). UI text is Chinese.

- **Mic page**: the large disk is the microphone — grey when closed, red with a timer while
  live, amber when paused — and its outer ring moves with the sound. Below it is the delivery
  status; the bottom line shows key hints, replaced by short amber notices.
- **Device status**: link, encryption and MTU, RSSI and connection interval, battery and
  voltage, power source, total mic time since boot, MAC, firmware version.
- **Power settings**: screen-on time, sleep when disconnected, sleep when connected but idle,
  sleep now; the footer shows when the device will sleep. Settings persist in NVS.
- **Pairing request** and **sleep notice** overlays. A key press during the two-second sleep
  notice cancels it (except for an empty battery).

Other pages return to the mic page after 20 s without input.

## Battery life and low power

| State | Behaviour |
| --- | --- |
| Screen on | On for 15 s (default) after input or a state change, then dimmed for 10 s |
| Screen off | Backlight off; panel Sleep In; LVGL paused; keys polled every 100 ms instead of 5 ms; with the mic closed no PM lock is held, so the CPU scales down and light-sleeps automatically; BLE modem sleep, 90–120 ms connection interval requested when idle, advertising slowed to 500–700 ms after 60 s disconnected |
| Mic live | ES8311 and the Opus encoder run only now, with the CPU locked to maximum frequency; 15–30 ms connection interval requested; audio stays in a few seconds of RAM and is never written to flash |
| Deep sleep | After 5 min disconnected, 30 min connected but idle (15/30/60 min or never), or at ≤2 % battery; any key wakes it, and that key press does not open the mic |

It never deep-sleeps while the mic is live, while a pairing confirmation is pending, or while
connected to a computer's USB port. If the mic is open but no Mac is receiving it, it closes
automatically after 60 s.

Connection and advertising intervals are requests; macOS makes the final choice. After waking
from deep sleep the device advertises again and the app reconnects (its retry back-off is at
most 15 s).

## Protocol behaviour expected by the Mac app

- OK opens the mic: push `18 82 01` and `1A 06 <fileId>`; the app requests a `1A 07`
  realtime stream.
- OK closes the mic: end the recording, push `18 82 00` with its duration, and send `1A 0A`
  after the remaining frames. The app then reads device info (no longer recording) and deletes
  the temporary file with `1A 10`.
- `18 82 01 / 02 / 00` from the Mac start, pause, and end.
- If a realtime request starts more than 1.5 s behind the newest audio (taking over a live
  session after reconnecting), only the newest 200 ms are sent, so stale audio never reaches
  the Mac.
- Audio is 16 kHz mono Opus (SILK wideband, 20 ms frames, 16 kbps), AES-CTR encrypted per
  frame when an ECDH session exists — the same as the reference firmware.
- Not supported: OTA, Wi-Fi bulk export (`1A 05` fails because nothing is stored), and offline
  download of finished recordings.

## Layout

| File | Role |
| --- | --- |
| `main/main.c` | Boot, key routing, screen on/dim/off state machine, PM locks, deep sleep, settings persistence |
| `main/mic_core.*` | D3200 command dispatch, mic state machine, realtime streaming task, link-parameter switching, orphan auto-close |
| `main/mic_store.*` | RAM-only recording table and realtime start policy (plain C, host-tested) |
| `main/mic_policy.*` | Screen and sleep policy plus setting options (plain C, host-tested) |
| `main/mic_ui.*` | LVGL UI |
| `main/sc_*` | D3200 protocol, crypto, BLE peripheral and Opus capture from the reference firmware |
| `components/bsp` | Adds `bsp_button_set_idle_poll()` (slow key polling while the screen is off) and `bsp_display_set_sleep()` (recoverable panel sleep) |
| `assets/fonts/mic_font_*.c` | Alibaba PuHuiTi 3.0 UI subsets generated by `tools/gen_mic_fonts.py` |

## Flashing

Download `AI-Passport-Mic-firmware-<version>.bin` from
[GitHub Releases](https://github.com/lewangdev/aipassportmic/releases). It is a complete merged
image: **write it at `0x0`**. This replaces the firmware and settings already on the device.
Connect AI Passport with a USB data cable, then run:

```bash
pip install esptool
python -m esptool --chip esp32c3 write_flash 0x0 AI-Passport-Mic-firmware-<version>.bin
```

With several serial devices attached, add `-p <port>` (usually `/dev/cu.usbmodem*` on macOS).
Without a command-line tool, open [ESP Web Flasher](https://espressif.github.io/esptool-js/) in
a browser, connect the device, and write the same file at address `0x0`.

## Building from source

The firmware source lives in this repository's `firmware/` directory and needs ESP-IDF 5.5.3:

```bash
cd firmware
. ~/esp/esp-idf-v5.5.3/export.sh
./tools/validate.sh            # static checks, host tests, firmware build, merged-image check
```

The merged image is `firmware/build/AI-Passport-Mic-full.bin`; flash it at `0x0` as well.

The default UI is Chinese. The English edition is the same source plus a patch that only
replaces UI strings. Apply it from the repository root, then build as above:

```bash
git apply firmware/patches/english-ui.patch
```

## Verification status

- Host tests: `mic_store`, `mic_policy`, BSP slow key polling, `sc_proto`, `sc_ring`.
  `tests/test_sc_client_compat.py` cross-checks device crypto against the client logic when
  Python `cryptography` is installed.
- The firmware builds and the merged image passes `tools/verify_firmware.py`.
- Verified on hardware: flashing and boot (display, fuel gauge, ES8311, Opus encoder and BLE
  all initialize); the app scans, connects, completes the ECDH handshake, and reads the
  firmware version and battery level.
- **Not yet verified on hardware**: audio capture through the Mac app and audio quality, key and screen
  behaviour, BLE stability with the screen off and light sleep enabled, measured current per
  state, deep-sleep wake and reconnect time.

Use only with hardware you own, for interoperability. soundcore and Anker are trademarks of
their respective owners; this project is not affiliated with them.
