# Changelog

## v3.2.1 — 2026-12-02
- Splash screen: the bottom line shows `www.theshifters.cz` and the firmware version.

## v3.2 — 2026-12-02
- **Firmware update over Wi-Fi from GitHub.** Menu → *Update*: *Check now*, *Install*,
  *Previous version*, *Auto check* (`ota = off | notify | auto`, default `notify`). A new version
  is shown on the main screen (`update vX.Y`).
- Updates are **signed** (ECDSA P-256, `manifest.json` in every release); the signature and the
  SHA-256 are checked before the new firmware is activated. Downloaded over HTTPS.
- Written into the second flash slot; **automatic rollback** if the new version does not run for
  20 s; *Previous version* = the other slot or a **backup on the SD card** (`/Firmware`, last 3).
- Install with external power or the battery ≥ 30 % (auto mode: ≥ 90 %); a version that is
  already on the board (second slot after a rollback, SD backup) is installed without downloading.
- After the confirmation the board ends the RTP-MIDI session itself (auto mode installs only
  after 10 min without a session). An interrupted download is retried (3×).
- `scripts/release.sh` creates the signed `manifest.json`.
- **PSRAM enabled** (8 MB, ESP32-S3R8): TLS buffers and big allocations go there, the internal RAM
  stays free for Wi-Fi, USB host and audio. Info shows the free memory in the first line.
- Beep: I2S over the ESP-IDF driver, channel created once in internal RAM (works with PSRAM);
  Info shows the driver error if the audio cannot start.
- The green "ALL CONNECTED" screen stays 10 s (was 3 s).

## v3.1 — 2026-12-02
- **Power profile** `power_profile = auto | battery | performance` (menu *Power mode*), default `auto`:
  with external power (USB device connected or charging) the board switches to **performance
  mode** – Wi-Fi power save off (faster, steadier switching) and transmit power
  `tx_power_powered` (default 12 dBm). 10 s after the power is gone it returns to battery mode
  (`wifi_sleep`, `tx_power`). Info shows the source and the active mode, the log `[PWR] …`.
- CPU clock fixed at **160 MHz** (was 80 MHz); the `cpu_mhz` key is ignored.
- Info: uptime moved to the boot line, the debug destination is shown only in the menu.

## v3.0 — 2026-12-02
- **GUI languages English / Czech**: menu item *Language*, `language = en | cz` in `config.ini`.
  The whole GUI follows it, incl. full-screen alerts, messages and error states (also alerts that
  are already shown). Default: English.
- Project renamed to **esp32-s3-rtpmidi-to-usb**.
- Status screen rows renamed to **Wi-Fi / RTP-MIDI / USB HOST** (were Wi-Fi / Ableton / Zoom); alert
  titles and the Info line follow (`RTP-MIDI OFFLINE`, `USB HOST OFFLINE`, `USB ch1: …`).
- **Green full-screen "ALL CONNECTED"** with a check mark when Wi-Fi, RTP-MIDI and USB HOST all
  become OK. Closes by itself after 3 s or with any button; red alerts have priority.
- **Fix: USB device not detected again after unplug / replug** (needed a reboot). The USB library
  never released the claimed MIDI interface, so the old device could not be closed and the port did
  not enumerate a new one. The interface is now released on disconnect (log `[USB] Disconnect cleanup: …`).
- Firmware, logs, `config.ini` and documentation are now in English.
- `debug` values are `off` / `sd` / `udp` / `both` (the old Czech values are still accepted).
- M5StickS3 support removed – the project targets only the Waveshare ESP32-S3-LCD-1.54.
- `scripts/release.sh`: release build without credentials, merged flash image + SHA256 sums.
- Settings stored by older firmware are migrated (new fields get their defaults).

## v2.2 — 2026-12-02
- Debug log destination selectable: off / SD / UDP / both (`debug`, menu *Debug log*). Default off
  (the UDP log used to be always on).
- `config.ini` written by the board (and the template) describes every key.

## v2.1 — 2026-12-02
- **Fix: nothing was sent to the Zoom** although it showed "OK". The `ESP32_Host_MIDI` library fell
  back to an IN-only endpoint when claiming the MIDI interface failed. The firmware now parses the
  USB descriptors itself and uses a MIDI Streaming interface with an OUT endpoint.
- The Zoom row is green only when MIDI can really be sent; endpoints / errors in Info and in the log.
- Verified with the real Zoom G5n: manual PATCH / BANK / SUB switching works
  (powered OTG adapter Vention CCA).

## v2.0 — 2026-11-25
- First complete version: RTP-MIDI → USB host bridge, GUI with menu, SD `config.ini`, beep,
  full-screen alerts, battery time estimate.
