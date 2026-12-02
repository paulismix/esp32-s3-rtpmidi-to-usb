# esp32-s3-rtpmidi-to-usb

**RTP-MIDI (Wi-Fi) → USB-MIDI host bridge on an ESP32-S3, on battery.** Built and tested to switch
**Zoom G5n** patches from Ableton.

An ESP32-S3 board shows up in macOS as a network MIDI port (RTP-MIDI / AppleMIDI) over Wi-Fi.
It forwards Program Change and Bank Select (CC0/CC32) from Ableton through **USB host** to a
**Zoom G5n**, so Ableton switches the patches. The board runs on its **built-in battery**.

```
 ┌──────────────┐  Wi-Fi / RTP-MIDI   ┌──────────────────┐  USB-MIDI (host)  ┌───────────┐
 │ Ableton Live │════════════════════▶│ ESP32-S3         │══════════════════▶│ Zoom G5n  │
 │   (macOS)    │  PC + CC0/CC32      │ Waveshare 1.54   │  PC + CC0/CC32    │ (9V AD-16)│
 └──────────────┘                     └──────────────────┘                   └───────────┘
```

**What it does not do (on purpose):** MIDI Clock, MTC, BPM and notes are not forwarded. The display
is off most of the time (it lights up after start, on a button press or on an alert).

**Languages:** the GUI on the display is **English or Czech** (menu → *Language*, or
`language = en | cz` in `config.ini`), including all alerts and error messages. Docs, logs and
`config.ini` are English.

Board (PlatformIO environment `waveshare154`):

| Board | Battery | Estimated runtime* |
|-------|---------|--------------------|
| Waveshare ESP32-S3-(Touch-)LCD-1.54 (WAV813), ESP32-S3R8, 16 MB | 1000 mAh | ~16–24 h |

\* Estimate only (battery mode: 160 MHz + modem sleep), not a measurement. Measure the real runtime as described in chapter 6.

---

## 1. Wiring

- Power the **Zoom G5n** from **its own 9 V adapter** (AD-16). It does not take power from USB.
- The Zoom has a **USB Type-B** port, the board a **USB-C** port.
- The board's USB-C is a **sink only** (schematic): on battery there is **0 V on VBUS**, and the
  Zoom does not enumerate without 5 V on VBUS. So the Zoom needs a **powered OTG adapter**.

**Verified setup:** OTG adapter **Vention CCA** (USB-C OTG with a USB-C power input) + a USB-C
power supply → the Zoom enumerates and everything works.

```
                    5 V USB-C power supply (pedalboard PSU / 9→5 V converter / power bank)
                          │
 ESP32 ◄─ USB-C ─ [powered OTG adapter, e.g. Vention CCA] ─ USB-A ─ cable A–B ─► Zoom G5n
```

> With 5 V on USB the battery is disconnected from the system (Q3) and gets charged. When USB is
> removed the board switches to the battery (the firmware keeps `BAT_EN` high).
> When mounting it in a box, put an **insulating film** between the battery and the board (Waveshare warning).

---

## 2. Settings

**Defaults** are in [`include/config.h`](include/config.h). After the first boot the settings are
kept in flash (NVS) and survive restarts and power-off.

### SSID and password: the `.env` file (not in git)
Credentials are **not in the sources**. At build time
[`scripts/env_secrets.py`](scripts/env_secrets.py) reads them from **`.env`** in the project root
(in `.gitignore`) or from environment variables and passes them to the firmware:

```bash
cp .env.example .env      # and fill it in
```

```ini
WIFI_SSID="YOUR_NETWORK"
WIFI_PASSWORD="YOUR_PASSWORD"
# optional
WIFI_SSID2=""
WIFI_PASSWORD2=""
RTP_REMOTE_IP=""
```

Or one-off: `WIFI_SSID="..." WIFI_PASSWORD="..." pio run -t upload`.
The build prints `env_secrets: WIFI_SSID, WIFI_PASSWORD`. Without credentials it prints a warning
and the firmware has an empty SSID (it can come from `config.ini` on the SD card).
Release binaries (chapter 9) are always built **without** credentials.

### SD card: `/config.ini`
A template with a description of every key is in [`sd/config.ini`](sd/config.ini). Copy it (and
optionally `sd/splash.png`) to the **root** of a FAT32 card.

- At power-on the board checks the **size and modification time** of `config.ini` and **reads it
  only when it has changed**. The loaded settings are stored to flash.
- **Without a card** (or with an unchanged file) the board runs with the **last loaded settings**,
  so the card does not have to stay inserted at a gig.
- If `config.ini` is missing on the card, the board **creates** it from the current settings.
- The file is the complete configuration: a missing key = the firmware default.
- Changes made in the on-screen menu apply until `config.ini` changes again.
- **Menu → Load config.ini** reads it at any time (the board restarts on a change).
- **Menu → Save config to SD** writes the current settings (incl. menu changes) as a commented
  `config.ini` you can then edit on a computer.
- **Menu → Format SD card** formats the card (FAT, also works on an unreadable card) and stores
  `config.ini` and the embedded `splash.png` on it. It has to be **confirmed by a second PWR press
  within 5 s** (the item shows "PWR again!"). **Erases everything on the card, incl. `/Logs`.**

| Key | Meaning |
|-----|---------|
| `ssid`, `password` | 2.4 GHz Wi-Fi, same subnet as the Mac |
| `ssid2`, `password2` | backup network (e.g. a hotspot at a gig); after 15 s without a connection the networks alternate |
| `static_ip`, `gateway`, `subnet`, `dns` | static IP = faster connection (empty = DHCP) |
| `hostname` | mDNS name (default `esp32zoom-ws`) |
| `tx_power` | battery mode: transmit power 2–20 dBm (default 8.5) |
| `wifi_sleep` | battery mode: 0 = no power save, 1 = modem sleep (+100–300 ms), 2 = max modem sleep |
| `session_name`, `rtp_port` | name and port of the RTP-MIDI session (Audio MIDI Setup) |
| `remote_ip`, `remote_port` | **where to connect**: IP of the Mac, the board invites it (every 20 s until connected). Empty = wait for Connect from the Mac |
| `zoom_channel` | MIDI channel for the Zoom (1–16) |
| `buttons_change_patch` | 0 (default) = buttons only wake the display, 1 = −/+ change PATCH / BANK / SUB (chapter 7) |
| `manual_send_bank` | patch change with the buttons: 1 = also send CC0/CC32, 0 = Program Change only |
| `language` | GUI language: `en` (default) / `cz` |
| `display_timeout` | display off after N s (0 = never) |
| `brightness` | brightness 5–100 % |
| `wake_on_alert` | light up the display when the Zoom / Ableton / Wi-Fi is lost and on low battery |
| `splash_ms` | how long the splash is shown |
| `beep_volume` | one beep on every patch / bank / sub change, volume 0–100 (default 50, 0 = off) |
| `power_profile` | `auto` (default) = performance mode on external power, battery mode otherwise; `battery`; `performance` (chapter 6) |
| `tx_power_powered` | performance mode: transmit power 2–20 dBm (default 12) |
| `debug` | where the log goes: `off` (default) / `sd` (`/Logs`) / `udp` (Wi-Fi to the Mac) / `both` |
| `ota` | firmware update over Wi-Fi: `off` / `notify` (default) / `auto` (chapter 3) |
| `ota_url` | manifest URL for testing (empty = the latest GitHub release) |
| `log_udp_port`, `battery_log_s` | UDP log port (default 5010; not 5004/5005 = RTP-MIDI ports), battery log interval |

SD card pins (schematic, SDMMC 4-bit): CLK 16, CMD 15, D0 17, D1 18, D2 13, D3 14.
Card detect is not wired, so the card is detected only by trying to mount it.

---

## 3. Flashing the firmware

### From source (PlatformIO)
The project uses the **pioarduino** platform (Arduino-ESP32 core 3.x, needed for the USB host).
It is downloaded automatically on the first build.

```bash
pio run -t upload
```

The native USB runs in **host mode** (the Zoom is there), so after flashing the board does not show
up as a serial port. For the next upload put the board into **download mode**: hold **BOOT**
(GPIO0) while plugging in USB, or hold BOOT and briefly press reset/PWR. Reset it after the upload.

### From a GitHub release (no build needed)
Every release has `esp32-s3-rtpmidi-to-usb-vX.Y.bin` (complete image) and `…-app.bin` (application only).
With the board in download mode:

```bash
esptool.py --chip esp32s3 write_flash 0x0 esp32-s3-rtpmidi-to-usb-vX.Y.bin        # complete image
# or only the application (keeps the bootloader / partitions):
esptool.py --chip esp32s3 write_flash 0x10000 esp32-s3-rtpmidi-to-usb-vX.Y-app.bin
```

Release binaries contain no Wi-Fi credentials → put them into `config.ini` on the SD card.
Settings stored in flash (NVS) are kept by both variants.

### Over Wi-Fi from GitHub (from FW 3.2)
Menu → **Update** opens the update menu (the title shows the running version):

| Item | What it does |
|------|--------------|
| **Check now** | asks GitHub right away; shows `up to date`, `v3.3 new`, `no internet`, … |
| **Install** | installs the found version – press PWR **twice within 5 s** |
| **Previous version** | back to the previous version (twice PWR); `SD` = from the backup on the card |
| **Auto check** | `notify` (default) / `auto` / `off` = `ota` in `config.ini` |

- **notify:** the board checks 60 s after Wi-Fi connects and then every 12 h. A new version is
  shown in the bottom line of the main screen (`update v3.3`) and in the menu; nothing is installed
  by itself. **auto** also installs – only on external power (or with the battery ≥ 90 %) and
  when there was no RTP-MIDI session for 10 min. Without internet (e.g. a gig network) the check just fails quietly.
- **Install** needs Wi-Fi with internet and **external power or the battery ≥ 30 %** (with a full
  battery the board cannot see the charger), otherwise the menu says why. After
  the confirmation the board **ends the RTP-MIDI session itself** (Ableton sees it leave) and does
  not invite the Mac until the update is over. It takes ~30–60 s, the progress is on the display;
  then the board restarts. Settings (NVS) and the SD card are kept.
- **No repeated download:** when the release version is already on the board (the second flash
  slot after *Previous version*, or the SD backup), it is installed from there in a few seconds.
  It is still checked against the SHA-256 of the signed manifest.
- **Security:** every update is **signed** (ECDSA P-256). The board checks the signature of the
  manifest and the SHA-256 of the firmware **before** switching to it – an unsigned or damaged
  firmware is never started. Downloaded over HTTPS (certificate checked).
- **Safe switch:** the firmware is written into the second flash slot, the running one stays
  untouched. If anything fails (Wi-Fi drop, power loss, checksum), the old version keeps running.
- **Automatic rollback:** a new version is confirmed after 20 s of running. If it crashes or
  restarts before that, the bootloader starts the previous version again.
  > Do not switch the board off in the first 20 s after an update – that would also roll back.
- **Backups on the SD card:** `/Firmware/esp32-s3-rtpmidi-to-usb-vX.Y-app.bin` + `.json`
  (signed manifest), the last 3 versions. *Previous version* uses the second flash slot, and when
  that one is not usable, the newest older backup from the card (signature checked again).
- Log lines start with `[OTA]`.

---

## 4. macOS and Ableton

### Audio MIDI Setup
1. **Audio MIDI Setup** → *Window* → **Show MIDI Studio** → double-click **Network**.
2. Create a session on the left (+) and enable it.
3. In **Directory** find the board → **Connect**. Default name: **Zoom G5n WS**
   (`esp32zoom-ws.local`). If it is not listed, add it manually: IP (on the display or in the log), port **5004**.
4. **Or automatically:** set `remote_ip` in `config.ini` to the IP of the Mac (ideally a fixed IP
   in the router). The board then connects to the session by itself. In Audio MIDI Setup the
   session must allow "Who may connect" = **Anyone**.

### Ableton Live
1. **Preferences → Link, Tempo & MIDI**, port **Output: Network Session**:
   **Track = On**, **Sync = Off**.
   > MIDI Clock **must not** be sent. Wi-Fi would never sleep and the runtime would drop to ~2 h.
2. Create a MIDI track, **MIDI To: Network Session**, channel = `zoom_channel`.
3. In a clip set **Program Change** (and Bank if needed) in Clip View → *Notes* → **Pgm / Bank / Sub**.
   When the clip starts, Ableton sends Bank Select + Program Change and the board forwards them to the Zoom.

---

## 5. Testing

1. **USB:** connect the Zoom through the powered OTG adapter. The **USB HOST** row on the display shows:
   - green `OK 1686:xxxx` → the Zoom is connected and can receive MIDI ✅ (1686 = Zoom VID)
   - amber `no MIDI` / `no OUT` / `claim err 0x…` → a device is there, but MIDI cannot be sent
   - red `not found` → nothing enumerated → missing 5 V on VBUS or a charge-only cable
   **Info** shows the MIDI endpoints (`USB ch1: IN81 OUT02`), the log `[USB] MIDI: …`.
2. **Buttons** (with `buttons_change_patch = 1`): −/+ switch the Zoom, the **OUT** LED blinks and its counter grows.
3. **Program Change** from Ableton → the Zoom switches the patch.
4. **Bank Select** / patches above 128 (chapter 7).
5. **Runtime** on battery (chapter 6).

---

## 6. Battery mode and runtime measurement

**Power profile** (`power_profile`, menu *Power mode*):

| Mode | Wi-Fi power save | TX power | When (`auto`) |
|------|------------------|----------|---------------|
| **performance** | off (fastest switching) | `tx_power_powered` (12 dBm) | external power: a USB device is connected or the battery is charging |
| **battery** | `wifi_sleep` (modem sleep) | `tx_power` (8.5 dBm) | 10 s after the external power is gone |

The board has no VBUS sense pin, but the Zoom only works with 5 V from the powered OTG adapter, so
"USB device connected" means external power. Info shows e.g. `Power: USB 5V -> performance`, the log
`[PWR] …`. The CPU runs at a fixed **160 MHz** (not switched at runtime; it does not sleep because
of the USB host). Further: **BLE off**, display off (backlight GPIO46 LOW + ST7789 sleep), speaker off
(ES8311 not initialised, NS4150B `PA_CTRL` = LOW).

**Log:** selected with `debug` (`off` / `sd` / `udp` / `both`, default `off`) or in the menu
(*Debug log*). The USB port is taken by the Zoom, so with `udp` the board sends text lines as a
**UDP broadcast** to `log_udp_port` (5010). The battery is logged every `battery_log_s` (60 s).
On a Mac in the same network:

```bash
nc -kul 5010 | tee runtime.log
```

Lines look like `[3600] BATT 3.912 V  80 %  BAT  eta=… min  rtp=1 usb=1 rssi=-58`. The last line
before the board died shows the runtime in seconds. (The log also goes to UART0, GPIO43/44.)

**`debug = sd` (or `both`):** all log lines incl. the battery voltage are stored on the SD card in
`/Logs/BOOT_nnnn.TXT` (number = boot counter). They are written in batches every 5 s, so at most
the last few seconds are lost when the battery dies. No Mac is needed to measure the runtime: let
it run flat and read the last line.
> Use `debug = off` at a gig. While logging, the card stays mounted and the writes cost some current.

### Tips for a long gig
- The display is the biggest consumer. Keep `display_timeout` short (15–30 s) and `brightness` 40–60 %.
- `wifi_sleep = 1`, `tx_power` as low as possible with RSSI better than −70 dBm (see Info).
- Static IP + `remote_ip` = fast connection without a manual Connect.
- Ableton: **Sync = Off** (no MIDI Clock), otherwise Wi-Fi never sleeps.
- `wake_on_alert = 1`: the display lights up when the Zoom, Ableton or Wi-Fi is lost, and at 10 % and 5 % battery.
- Measure the runtime before a gig (`debug = sd`); the estimate for 1000 mAh is ~16–24 h.

Voltage: `GPIO1 × 3` (ADC1, works with Wi-Fi on). Percent from a Li-Po discharge curve (linear
between points, 4.15 V = 100 %, 3.67 V = 20 %, 3.30 V = 0 %). The voltage is smoothed.

---

## 7. Display, buttons and Bank Select

### GUI (240×240)

```
┌──────────────────────────────┐
│ ▂▄▆█ MyWiFi    ~12h [█87%█]▌ │  Wi-Fi, remaining time estimate, battery with %
├──────────────────────────────┤
│ PATCH                 IN  ●  │  IN  = message from Ableton (blinks blue)
│           12                 │  big number = Pgm as in Ableton (1–128)
│                       OUT ●  │  OUT = sent to the Zoom (blinks green)
│ BANK 1  SUB 2             42 │  Bank/Sub as in Ableton, number of sent messages
├──────────────────────────────┤
│ ● Wi-Fi        192.168.1.50  │  green = OK, amber = connecting / waiting,
│ ● Ableton          MacBook   │  red = missing
│ ● Zoom       OK 1686:xxxx    │
├──────────────────────────────┤
│           1:23:45            │  uptime
└──────────────────────────────┘
```

**Full-screen alerts (red background):** loss of the **USB HOST** device (Zoom), the **RTP-MIDI** session (Ableton),
**Wi-Fi** and **low battery** (10 % and 5 %) are shown over the whole screen: a warning triangle,
a title (e.g. "USB HOST / OFFLINE") and a detail. An alert **disappears by itself when the problem is
solved** (Zoom reconnected, Ableton connected, Wi-Fi back, charging / battery above 15 %) or is
closed by any button. With several alerts the newest is shown, the next one after closing. A dark
display is woken when `wake_on_alert` is on (otherwise the alert shows after a button press).
The alert texts follow the selected language, also when the language is changed later.

**All connected (green background):** when Wi-Fi, RTP-MIDI and USB HOST all become OK, a green
full-screen "ALL CONNECTED" with a check mark is shown for 10 s (any button closes it sooner). It does
not interrupt the menu, red alerts have priority, and a dark display is woken only with the menu item *Alerts* = yes.

**Battery and time estimate:** the percentage is inside the battery icon, the remaining time left
of it (`~5:20`, from 10 h `~12h`; "charging" while charging). For the first ~15 min it is computed
from the capacity and the average current (`BATTERY_MAH`, `EST_CURRENT_MA` in `config.h`) and shown
**grey**, then from the **measured drop** over the last 30 min and shown **white**. Info shows
"(estimate)" or "(measured)", the log `BATT … eta=… min`.

After start a **splash** is shown (`/splash.png` from SD, otherwise the embedded `splash.png`,
240×240 PNG) with `www.theshifters.cz  vX.Y.Z` at the bottom, then the main screen, which turns off after `display_timeout`.

**Menu** (PWR short, scrolls): Display off (15 s … 10 min / never), Brightness, Buttons −/+
(patch / wake only), Alerts, Beep (off / 25 / 50 / 75 / 100 %, plays a sample), Debug log
(off → SD → UDP → SD+UDP), **Language** (English / Cestina), Save config to SD, Load config.ini,
Info, **Back**, and **below the line** the dangerous items: **Format SD card** (confirm with PWR
twice) and **Power off**. Changes are stored to flash.

> The display fonts are 7-bit ASCII, so the Czech GUI is written without diacritics.

### Beep
**Every change = one beep (one tone)**, whether patch, bank or sub. What Ableton sends at once
(Bank + Sub + Pgm for a clip) gives one beep. Default volume 50 %. The audio state is in **Info**
(row "Beep") and in the log (`[BEEP] …`).
- The board needs a **speaker in the speaker connector** (MX1.25 next to the amplifier). Without it
  the codec "beeps" (Info shows OK) but nothing is heard.
- Codec ES8311 + amplifier NS4150B are powered **only for the beep** (~0.2 s). Setting: menu or `beep_volume`.

**Info** shows the firmware version and free memory (`RAM free/largest block  PS` = PSRAM, in kB),
IP, RSSI, mDNS, RTP session, Mac, Zoom MIDI endpoints, MIDI message counts, battery, uptime,
SD state, boot number, debug and audio state (`I2S 2/0x102 <reason>` if the audio cannot start). Menu and Info close after 20 s
of inactivity.

### Buttons

Patch and bank are controlled **by Ableton**. The display shows what Ableton sent, numbered like
the clip in Ableton: **Pgm = Program Change + 1**, **Bank = CC0 + 1**, **Sub = CC32 + 1**
("-" = not received yet).

By default the buttons −/+ **do not** switch patches, they only wake the display. Manual
switching as a backup without Wi-Fi is enabled with `buttons_change_patch = 1` or in the menu
(Buttons −/+ → patch). A dark display is only woken by the first press.

**Manual switching:**
- **+ and − together** switch what the buttons change: **PATCH → BANK → SUB → PATCH**. The selected
  field is highlighted in blue.
- **+ / −** change the selected field by 1 (1–128 as in Ableton, wraps around).
- A **bank / sub** change sends CC0 + CC32 **and a Program Change right away** (the Zoom applies a bank only with a PC).
  A **patch** change sends CC0 + CC32 + PC (or PC only with `manual_send_bank = 0`).
- A beep confirms the change.

| Action | Button |
|---|---|
| wake the display | any |
| down in the menu / + of the selected field (when enabled) | PLUS (GPIO4) |
| up in the menu / − of the selected field (when enabled) | MINUS / BOOT (GPIO0) |
| switch field PATCH / BANK / SUB | PLUS + MINUS together |
| leave the menu (like "Back") | PLUS + MINUS together |
| menu / confirm | PWR short |
| power off | hold PWR 2 s (on battery only, on USB it keeps running) |

### Bank Select

**The G5n patch mapping is not verified.** Official sources do not say whether the G5n wants
Bank Select (CC0, CC32 or both) and how large the banks are. Messages from Ableton are forwarded
**unchanged**, so it can be tried directly in Ableton. Manual switching sends Bank (CC0),
Sub (CC32) and Pgm (PC) the same way as Ableton.

---

## 8. Troubleshooting

| Problem | Solution |
|---------|----------|
| The board turns off on battery when PWR is released | The firmware must set GPIO2 HIGH right after boot (`boardPowerHold()`). The Waveshare Arduino examples do not. |
| The board is not in Audio MIDI Setup | Same network / 2.4 GHz? Add the IP + port 5004 manually. Check the log (`debug = udp`, `nc -kul 5010`). |
| USB HOST row: `not found` | The Zoom gets no 5 V on VBUS → powered OTG adapter (chapter 1). Check the cable (must be a data cable). |
| USB HOST row: `no MIDI` / `no OUT` / `claim err` | The Zoom enumerated, but its MIDI interface cannot be used. Send the log line `[USB] MIDI: …`. |
| Buttons change the number but the Zoom does not switch | Is the **OUT** LED blinking? No → see the USB HOST row. Yes → check `zoom_channel` and the bank mapping (chapter 7). |
| A different patch is selected | Channel `zoom_channel`, bank mapping (chapter 7). |
| Switching delay | On battery, modem sleep adds ~100–300 ms. With external power (`power_profile = auto`) power save is off. `wifi_sleep = 0` = faster on battery too, but ~3× shorter runtime. |
| A `config.ini` change has no effect | The card is read only at boot (or Menu → Load config.ini). Info → "SD:" shows the result. FAT32 card, file in the root. |
| The board does not connect to the Mac | `remote_ip` must be the IP of the Mac, the session must be enabled and allow "Anyone". |
| The display shows nothing | It turned off after `display_timeout` → press any button. |
| Runtime only ~2 h | Ableton sends MIDI Clock → **Sync = Off** on the Network Session. |
| Wi-Fi loss | The board does not restart, Wi-Fi reconnects in the background. The buttons keep working. |
| Upload fails | USB is in host mode → download mode (chapter 3). |

---

## 9. Releases

Every bigger change is released as a new firmware version (after approval) on GitHub:

1. bump `FW_VERSION` in [`include/config.h`](include/config.h) and add an entry to [`CHANGELOG.md`](CHANGELOG.md),
2. `scripts/release.sh` builds `release/vX.Y/` **without credentials** (all `.env` values are
   overridden with empty strings and the binary is checked for them),
3. commit, tag `vX.Y`, push and `gh release create vX.Y release/vX.Y/* --notes-file …`.

`release.sh` also writes **`manifest.json`** for the update over Wi-Fi: version, size, SHA-256,
firmware URL and an **ECDSA P-256 signature**. The private key is **never in git**:
`~/.config/esp32-s3-rtpmidi-to-usb/ota_signing_key.pem` (or `$OTA_SIGNING_KEY`); the script
refuses to sign when it does not match the public key in
[`include/ota_pubkey.h`](include/ota_pubkey.h). **Back the key up** – without it no update can be
published (boards would have to be flashed by cable with a new public key).
The board reads `releases/latest/download/manifest.json`, so a **pre-release** is never offered;
test builds: `FW_VERSION_OVERRIDE=x.y.z PLATFORMIO_BUILD_FLAGS='-DFW_VERSION=\"x.y.z\" -DOTA_TEST_URL=\"…\"'`.

---

## Project structure

```
platformio.ini               env waveshare154 (+ embedded splash.png)
splash.png                   splash 240×240 (embedded in the firmware)
sd/config.ini, sd/splash.png SD card template (config.ini describes every key)
include/config.h             defaults, FW_VERSION
include/settings.h           runtime settings (NVS + config.ini)
include/lang.h               GUI strings EN / CZ
include/storage.h            SD card, /Logs
include/ota.h, ota_pubkey.h  firmware update over Wi-Fi, public signing key
include/app_state.h          application state for the GUI
include/ui.h, board.h        GUI and board hardware
src/main.cpp                 Wi-Fi + RTP-MIDI → queue → USB host (Zoom), log, alerts
src/settings.cpp             NVS, config.ini parser / writer (read only when changed)
src/lang.cpp                 string table lookup
src/storage_sd.cpp           SDMMC 4-bit, debug log
src/ota.cpp                  update from GitHub: manifest, signature, OTA slot, SD backups, rollback
src/ui_waveshare154.cpp      GUI (LovyanGFX): splash, main screen, menu, info, alerts
src/audio_waveshare154.cpp   beep: ES8311 + NS4150B (powered only for the tone)
src/board_waveshare154.cpp   power, battery, buttons
scripts/env_secrets.py       SSID/password from .env into the build (.env is in .gitignore)
scripts/release.sh           release build without credentials + signed manifest.json → release/vX.Y/
docs/                        schematic, original specification
```

Notes:
- `USBConnection` handles only one outgoing USB transfer at a time (the next `send` returns
  `false`), but Bank Select + Program Change come right after each other, so `main.cpp` queues them.
- The `ESP32_Host_MIDI` library falls back to an IN-only endpoint when claiming the MIDI interface
  fails (it then reports "ready" but cannot send). `main.cpp` therefore parses the USB descriptors
  itself and uses an interface with an OUT endpoint (fixed in FW 2.1).
