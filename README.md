# AI Passport Mic

**Turn a FoloToy AI Passport or an Anker soundcore Work recorder (D3200 / Feishu AI Recording Bean) into a real-time wireless Mac microphone — works even in MacBook clamshell mode.**

[中文说明](README.zh-CN.md)

This repository has two parts:

- **AI Passport Mic app** (repository root): a macOS menu bar app that receives live audio from the device over Bluetooth and feeds it into the app's built-in virtual microphone, "AI Passport Mic".
- **AI Passport microphone firmware** ([`firmware/`](firmware/)): flash it onto a FoloToy AI Passport to use the device as the microphone for the app above.

The app derives from [BeanMic](https://github.com/forrestchang/beanmic) by Jiayuan Zhang, adding a built-in virtual microphone driver and AI Passport support.

## Why?

Apple Silicon and T2 MacBooks physically disconnect the built-in microphone when the lid is closed. Meanwhile, Bluetooth devices such as AI Passport and the soundcore Work recorder aren't exposed as standard macOS audio input devices.

The AI Passport Mic app bridges the device's encrypted BLE live audio stream into its **built-in virtual microphone, "AI Passport Mic"**, so any macOS voice input method (Chatterfly, Typeless, Wispr Flow, Superwhisper, Apple Dictation, etc.) or app can use it as a regular external microphone. **No separate BlackHole install is needed.**

## Features

- **Built-in virtual microphone**: The app ships its own virtual audio driver and installs it with a single admin prompt on first launch. Only one input device, `AI Passport Mic`, is added — nothing new appears in your speaker list.
- **Live virtual microphone**: Decrypts and decodes the BLE live audio stream via Apple AudioToolbox, with roughly 0.3–0.5 s end-to-end latency.
- **Two usage modes**:
  - **Always-On Mic Mode (Recommended)**: Keep the device streaming continuously and trigger your voice input method with your regular keyboard shortcut (e.g., `fn`). Zero cold-start latency.
  - **Button → Shortcut Mode**: Optionally bind the device's physical button to synthesize `fn`, `⌥ Space`, or `⌃ Space` on macOS (plus optional reverse sync when pressing keyboard `fn`).
- **Built for all-day use**:
  - Constant O(1) memory streaming (no unbounded frame accumulation).
  - Audio is pinned to the virtual device through a CoreAudio HALOutput unit, so switching speakers or plugging in headphones/displays can never route it to a physical speaker.
  - Auto-recovers when Bluetooth reconnects mid-recording or the Mac wakes from sleep.
  - Protects the virtual microphone against input-method audio ducking/muting.
  - Auto-cleans temporary recordings from the device when a session stops.
  - Native **Launch at Login** support.
- **No cloud**: Pure Swift using Apple frameworks (`CoreBluetooth`, `CryptoKit`, `AudioToolbox`, `AVFoundation`, `CoreAudio`).

## Download & Install (recommended)

1. Download the latest `AI-Passport-Mic-<version>-macOS.zip` from [GitHub Releases](https://github.com/lewangdev/aipassportmic/releases), unzip it, and drag `AI Passport Mic.app` into your Applications folder.
2. The app is not notarized by Apple, so macOS blocks the first launch. Allow it in either way:
   - Open **System Settings → Privacy & Security**, find the AI Passport Mic notice near the bottom, and click **Open Anyway**; or
   - Run in Terminal: `xattr -dr com.apple.quarantine "/Applications/AI Passport Mic.app"`
3. Open AI Passport Mic and follow [Setup](#setup) below.
4. For AI Passport, also flash the device firmware; see [AI Passport Firmware](#ai-passport-firmware).

To build from source instead, see the next two sections.

## Prerequisites

- macOS 14+ (Apple Silicon recommended)
- **Full Xcode** (not just the Command Line Tools) — the bundled driver is built with `xcodebuild`
- Network access on the first build: the script fetches a pinned version of the [BlackHole](https://github.com/ExistentialAudio/BlackHole) source to build the driver

## Build & Install

```bash
git clone https://github.com/lewangdev/aipassportmic.git
cd aipassportmic
./scripts/build-app.sh
open "$HOME/Applications/AI Passport Mic.app"
```

`build-app.sh` builds the app, builds the virtual audio driver via `scripts/build-driver.sh`, packages both into `~/Applications/AI Passport Mic.app`, and signs it (with your local Apple Development certificate if one exists, ad-hoc otherwise; set `AIPM_SIGN_IDENTITY=-` to force ad-hoc signing).

## Setup

1. On first launch the app shows an **administrator prompt** to install the virtual microphone driver (macOS only loads audio drivers from the system folder `/Library/Audio/Plug-Ins/HAL`, so this one-time authorization is unavoidable). System audio drops out for a second or two during the install.
   - If you cancel, install it later from the menu bar: **安装虚拟麦克风「AI Passport Mic」…** (Install virtual microphone).
2. Grant **Bluetooth** permission when macOS prompts.
3. In **System Settings → Sound → Input** (or inside your voice input app), select **`AI Passport Mic`**.
4. Start capturing on the device (press OK on AI Passport, or the button on the recorder), or click **开始收音** (Start Recording) in the menu bar.
   - **Recommended**: Keep button binding set to **Mic Only** and use your normal keyboard hotkey (`fn`, etc.) in your voice input app for instant zero-latency dictation.
   - **Optional**: If you want the device's button to trigger a macOS shortcut (`fn`, `⌥ Space`, `⌃ Space`), select it in the menu bar and grant **Accessibility** permission.

**Upgrading from BeanMic**: installing the new driver automatically removes the old `BeanMicAudio.driver`; afterwards, select `AI Passport Mic` again in System Settings or your voice input app. You can delete the old `BeanMic.app`.

## Virtual Microphone Driver

| Item | Details |
|---|---|
| Driver | `/Library/Audio/Plug-Ins/HAL/AIPassportMicAudio.driver` |
| Input device (select this in your app) | `AI Passport Mic`, 48 kHz, 2 channels |
| Output device | `AI Passport Mic Output`, hidden; only this app writes audio to it |
| Updates | If a newer app ships a changed driver, the app asks for authorization again on launch; the menu bar also shows **更新虚拟麦克风驱动…** (Update driver) |
| Uninstall | Menu bar **卸载虚拟麦克风驱动…** (Uninstall driver), or run the command below |

```bash
sudo rm -rf /Library/Audio/Plug-Ins/HAL/AIPassportMicAudio.driver && sudo killall coreaudiod
```

- Coexists with BlackHole: the driver uses its own plug-in ID and device UIDs, so it can be installed alongside your own BlackHole.
- Backward compatible: when the built-in driver isn't installed, the app falls back to an installed `BlackHole 2ch`.
- To build only the app without the driver: `AIPM_SKIP_DRIVER=1 ./scripts/build-app.sh`.

## AI Passport Firmware

The [`firmware/`](firmware/) directory contains the microphone firmware for FoloToy AI Passport. It speaks the soundcore Work (D3200) protocol, so the app treats it as a recorder. The device has a dark on-screen UI (mic, device status, and power-settings pages); press OK to open or close the mic. After a period of inactivity it turns the screen off and then deep-sleeps; any key wakes it.

Long-press ▲ to turn the three keys into a Bluetooth keyboard or, on the Motion variant, the device into an air mouse. Key mappings and mouse sensitivity are set in the app menu under "AI Passport 键鼠". See the [firmware README](firmware/README.md#keyboard-and-air-mouse-modes).

- **Download**: `AI-Passport-Mic-firmware-<version>.bin` from [GitHub Releases](https://github.com/lewangdev/aipassportmic/releases).
- **Flash**: it is a complete merged image; write it at address `0x0` (this replaces the firmware and settings on the device):

  ```bash
  pip install esptool
  python -m esptool --chip esp32c3 write_flash 0x0 AI-Passport-Mic-firmware-<version>.bin
  ```

  You can also open [ESP Web Flasher](https://espressif.github.io/esptool-js/) in a browser and write the same file at `0x0`.
- **Build from source**: `cd firmware && ./tools/validate.sh` (needs ESP-IDF 5.5.3); the output is `firmware/build/AI-Passport-Mic-full.bin`.
- **Keys, screens, and battery settings**: see [firmware/README.md](firmware/README.md).
- **Using it with upstream BeanMic**: to the Mac, the firmware looks like a recorder, and this app's Bluetooth protocol code is identical to upstream [BeanMic](https://github.com/forrestchang/beanmic), so upstream BeanMic should connect to it as well. The difference is that upstream needs BlackHole installed separately (`brew install blackhole-2ch && sudo killall coreaudiod`), and you select `BlackHole 2ch` as the input. This repository's app is recommended because it needs no separate driver. Don't run both apps at once, or they will compete for the same device.
- **Audio quality**: AI Passport streams 16 kHz wideband speech (Opus SILK) — plenty for dictation, but narrower than the recorder's full-band audio, whichever client you use.

## Known Limitations

- The device only streams live audio while capturing; otherwise the virtual microphone outputs silence.
- The recorder's physical button has ~0.5–1 s hardware startup latency (why Always-On Mic Mode is recommended when working at your desk).
- Installing, updating, or uninstalling the virtual microphone driver requires an administrator password (a macOS restriction).
- Recorder users: avoid updating official recorder firmware prematurely — newer firmware may alter BLE handshake/auth frames.

## Acknowledgements

- The app derives from [BeanMic](https://github.com/forrestchang/beanmic) by Jiayuan Zhang (Apache-2.0).
- Built on top of **OpenBeanKit** from [imraywang/openbean](https://github.com/imraywang/openbean) (Apache-2.0).
- BLE protocol reverse-engineering community notes from [tacshi/Soundcore](https://github.com/tacshi/Soundcore).
- The virtual microphone driver is built from [ExistentialAudio/BlackHole](https://github.com/ExistentialAudio/BlackHole) (GPL-3.0), customized only through build-time constants with no source changes.
- The AI Passport firmware builds on the [FoloToy/ai-passport](https://github.com/FoloToy/ai-passport) BSP (MIT).

## License

The app source code is licensed under the [Apache License 2.0](LICENSE) — see [NOTICE](NOTICE) for third-party attributions and disclaimers. The AI Passport firmware in `firmware/` is licensed under the [MIT License](firmware/LICENSE) (FoloToy).

The bundled virtual microphone driver, `AIPassportMicAudio.driver`, is a separate program built from BlackHole and is licensed under **GPL-3.0**. The driver bundle includes BlackHole's license (`LICENSE-BlackHole.txt`) and its source reference (`SOURCE.txt`); the exact build steps are in [`scripts/build-driver.sh`](scripts/build-driver.sh).
