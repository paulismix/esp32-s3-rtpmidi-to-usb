# Original specification: "ESP32-S3 → Zoom G5n" (Ableton → guitar multi-effect, on battery)

> **Historical document** (translated from Czech). Current state: the M5StickS3 was dropped on
> 2026-12-02, the project targets only the Waveshare 1.54. Open questions from this spec are
> answered in the README and the CHANGELOG (e.g. the Zoom needs 5 V on VBUS → powered OTG adapter).
>
> **Two target boards** (both bought): **M5StickS3** and **Waveshare ESP32-S3-(Touch-)LCD-1.54**.
> One code base, two PlatformIO environments.

## Context
A stand-alone project, separate from `ESP32-RTPMIDI` (USB-MIDI keyboard → Ableton) and from
`ESP32-C3-Banky` (Ableton → keyboard over DIN). This one only does **Ableton → Zoom G5n**:
switching sounds (patches) through **USB host** on an ESP32-S3 board powered from its
**built-in battery**.

The project lived in the folder `ESP32-S3-Zoom-G5n` (renamed to `esp32-s3-rtpmidi-to-usb` in v3.0).

## Goal
1. The board appears in macOS as a network MIDI port over Wi-Fi (RTP-MIDI / AppleMIDI).
2. It receives **Program Change** and **Bank Select (CC0/CC32)** from Ableton and forwards them
   through **USB host (USB-MIDI)** to the Zoom G5n → patch switch.
3. **Nothing else**: no MIDI Clock, no MTC, no BPM, no notes.
4. Run on battery as long as possible → **battery mode** (see below).

## Hardware

### Board A – M5StickS3 (K150)
- ESP32-S3-PICO-1-N8R8, PMIC **M5PM1**, battery **250 mAh**, 1.14" ST7789 display.
- Power/peripherals through **M5Unified** (`M5.begin()`).
- 5 V output: `M5.Power.setExtOutput(true)` – **verify whether it also reaches VBUS of the USB-C**.

### Board B – Waveshare ESP32-S3-Touch-LCD-1.54 (WAV813)
- ESP32-S3R8 (8 MB PSRAM, 16 MB flash), battery **1000 mAh** (MX1.25), 1.54" ST7789 240×240,
  touch CST816, charger **ETA6098**, buck 3V3 TMI3112H, 3 buttons: BOOT/MINUS (GPIO0), PLUS (GPIO4), PWR (GPIO5).
- USB-C is a **sink only** per the schematic (CC1/CC2 via R24/R29 5.1 kΩ to GND). VBUS goes only to
  the ETA6098 input and through Schottky **D4 (VBUS → VSYS)** to the system; D4 blocks the reverse
  direction → **on battery VBUS is 0 V** (verified in `docs/ESP32-S3-LCD-1.54-Schematic.pdf`).
- **Battery – VERIFIED** (factory FW `bsp_power_manager.c` **and** the GPIO table in the schematic):
  - **GPIO2 = keep battery power on (`BAT_EN`)** – `OUTPUT` + `HIGH` right after boot, otherwise the
    board turns off on battery when PWR is released. `LOW` = power off (factory FW: long PWR press).
  - **GPIO1 = `BAT_ADC`** (ADC1_CH0, 12 dB attenuation), **VBAT = U_adc × 3** (divider 200k/100k).
    ADC1 → works with Wi-Fi on.
  - **GPIO3 = charging state** (input with pull-up, `LOW` = charging).
  - Factory FW % table: <3.52 V → ~0 %, <3.64 → 20 %, <3.76 → 40 %, <3.88 → 60 %, <4.0 → 80 %, else 100 %.
  - Note: the Waveshare Arduino examples do not set GPIO2 → on battery they turn off when PWR is released.
- Other pins (factory FW + schematic): backlight **GPIO46** (PWM), buttons **BOOT/KEY_MINUS=GPIO0,
  PWR=GPIO5, PLUS=GPIO4** (active LOW), LCD SPI: MOSI 39, SCLK 38, CS 21, DC 45, RST 40; I2C SDA 42 / SCL 41.
- **Power path (schematic):** the PWR button (Key3) or `BAT_EN` via T1 (8050) opens Q2 (AO3401)
  → VBAT → Q3 (AO3401) → VSYS. The gate of Q3 is on VBUS (R25 100k to GND): **with 5 V on USB the
  battery is disconnected from the system**, the board runs from VBUS via D4 and the ETA6098 charges
  the battery. When USB is removed Q3 opens and the board switches to the battery — **only if the
  firmware keeps GPIO2 HIGH** → keep it high also when running from USB. Verify a seamless switch by testing.
- KEY_PWR (GPIO5) can be read at run time (D3/D5 separate the button from the latch).
- Off-state current: the BAT_ADC divider 300 kΩ permanently on VBAT (~13 µA) → negligible.
- PA_CTRL of the NS4150B amplifier = **GPIO7** → keep LOW (amplifier off).
- When mounting the battery in a box **insert an insulating PC film** between the battery and the board (Waveshare warning).
- **No M5Unified** → display through LovyanGFX / Arduino_GFX (or just turn off the `LCD_BL` backlight).

### Common
- **Zoom G5n** powered by **its own 9 V adapter** (AD-16), it takes no power from USB.
- The Zoom has **USB Type-B** → cable **USB-C (male) → USB-B (male)**,
  or a USB-C OTG adapter (C → A female) + a normal USB A–B cable.
- **OPEN QUESTION – verify first:** does the Zoom enumerate **without 5 V on VBUS**?
  (A self-powered device connects per the USB spec only with 5 V on VBUS.)
  - If YES → both boards run purely from battery (Waveshare ~16–24 h, StickS3 ~4.5–6 h, estimate).
  - If NO → StickS3 only if it provides 5 V on USB-C; otherwise (and always for the Waveshare) a
    **powered OTG Y-cable** + 5 V from the USB output of the pedalboard PSU / a 9→5 V converter.
    The battery is then a backup.

## Architecture / libraries
- `lathoub/Arduino-AppleMIDI-Library` (RTP-MIDI over WiFiUDP) + `fortyseveneffects/MIDI Library`.
- `sauloverissimo/ESP32_Host_MIDI` (`USBConnection`) — USB host towards the Zoom (as in ESP32-RTPMIDI).
- `m5stack/M5Unified` — **StickS3 env only** (power, display, buttons).
- Waveshare: display/backlight and buttons directly via GPIO (or LovyanGFX), no M5Unified.
- **Board abstraction**: `include/board.h` + `src/board_m5sticks3.cpp` / `src/board_waveshare154.cpp`
  (`boardBegin()`, `boardDisplayOff()`, `boardBatteryVoltage()`, `boardIsCharging()`, `boardButtons()`,
  `boardPowerHold()` = Waveshare GPIO2 HIGH as the very first thing in `setup()`, `boardPowerOff()`),
  selected with the build flag `-D BOARD_M5STICKS3` / `-D BOARD_WAVESHARE_154`.
- Arduino-ESP32 core >= 3.0 (USB host), `-D ARDUINO_USB_MODE=0`.

## Functional details
- RTP callbacks:
  - `setHandleProgramChange` → send the Program Change to the Zoom over USB host.
  - `setHandleControlChange` → forward only CC **0** and **32** (Bank Select), drop the rest.
  - Do **not** handle MIDI Clock / Start / Stop.
- `ZOOM_CHANNEL` (1–16) in `config.h`.
- StickS3 buttons (optional): manual patch +/- as a backup when Wi-Fi is down.

## Battery mode (requirement)
- `setCpuFrequencyMhz(80);` (minimum for Wi-Fi; the CPU must not sleep because of the USB host).
- `WiFi.setSleep(true);` (modem sleep) — a patch change delay of ~100–300 ms is OK.
- `WiFi.setTxPower(WIFI_POWER_8_5dBm);` (configurable in `config.h`).
- Display off (StickS3: `M5.Display.setBrightness(0); M5.Display.sleep();`,
  Waveshare: GPIO46 LOW + ST7789 sleep command) — no redrawing in `loop()`.
  Optionally a short status flash after a button press.
- Speaker/codec off (StickS3 `M5.Speaker.end()`, Waveshare: leave ES8311/NS4150B uninitialised),
  Wi-Fi stays on, BLE off (`btStop()`).
- Expected runtime (estimate, not a measurement), 80 MHz + modem sleep:
  StickS3 (250 mAh) ~4.5–6 h · Waveshare (1000 mAh) ~16–24 h.
  At 240 MHz about a third less; without modem sleep about 1/3 of the runtime.
- Log the battery voltage (StickS3 `M5.Power.getBatteryVoltage()`, Waveshare GPIO1 × 3)
  to measure the real runtime.

## macOS / Ableton (for the README)
- Audio MIDI Setup → Network → session → find the board (SESSION_NAME) → Connect.
- Ableton Preferences → MIDI, **Output → Network Session**: **Track = On**, **Sync = Off**
  (MIDI Clock is NOT sent — otherwise Wi-Fi never sleeps and the runtime drops to ~2 h).
- Send Program/Bank from a MIDI track (MIDI To: Network Session) – clip envelopes / Program Change in the clip.

## To verify (from real sources, not from memory)
- Does the G5n react to **Program Change over USB-MIDI**? How does it map patches (the G5n has more
  than 128 patches) → is Bank Select needed or is PC enough? (Zoom manual / firmware notes.)
- The Zoom is a **composite USB device (audio + MIDI)** – does `ESP32_Host_MIDI` find the MIDI
  interface? Speed: the ESP32-S3 host supports Full-Speed only.
- **Wi-Fi + USB host on the ESP32-S3** at the same time (known contention) – verify stability with modem sleep.
- VBUS 5 V on the StickS3 USB-C (see Hardware).

## Test procedure
1. **VBUS test** (StickS3 and Waveshare): connect the Zoom without a powered Y-cable → does it enumerate?
   A test firmware only shows on the display/serial whether the USB host found a MIDI device (VID/PID).
2. Program Change from Ableton → does the Zoom switch the patch?
3. Bank Select / patches above 128.
4. Battery runtime measurement (voltage log).

## Key decisions (do not revisit)
- Patch switching only, **no MIDI Clock / MTC / BPM**.
- Display **off** while running on battery.
- Power from the **built-in battery**; a Y-cable with 5 V only as a backup.

## Deliverables
- `platformio.ini` with **two envs**: `[env:m5sticks3]` and `[env:waveshare154]`,
  `include/config.h` (WIFI_SSID/PASSWORD, SESSION_NAME, ZOOM_CHANNEL, TX power, CPU MHz),
  `src/main.cpp`, `README.md` **in Czech** (wiring, macOS, Ableton, battery mode, troubleshooting).
  *(Superseded: since v3.0 all docs are in English.)*

## Reference
`ESP32-RTPMIDI/src/main.cpp` – the finished **Wi-Fi + RTP-MIDI + USB host (`USBConnection`)** part.
Take it over, drop MIDI Clock/BPM and the display, reverse the data direction: RTP → USB host (Zoom).
