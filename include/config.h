// ============================================================
//  config.h  —  DEFAULT settings (first boot / no SD card)
//
//  Everything can be overridden by /config.ini on the SD card (see sd/config.ini).
//  The settings are then kept in NVS and the card does not have to stay inserted.
// ============================================================
#pragma once
#include <Arduino.h>

#ifndef FW_VERSION                       // test builds: -DFW_VERSION=\"x.y.z\"
#define FW_VERSION         "3.2.1"
#endif

// ---------- Wi-Fi ----------
// 2.4 GHz network, board and Mac on the same router/subnet.
// SSID and password are NOT in the sources (the project is in git): put them into .env
// (template .env.example) or environment variables – scripts/env_secrets.py passes them
// as -D WIFI_SSID=... They can also be set in config.ini on the SD card.
#ifndef WIFI_SSID
#define WIFI_SSID          ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD      ""            // WPA2 Personal
#endif
#ifndef WIFI_SSID2
#define WIFI_SSID2         ""            // backup network (e.g. a phone hotspot at a gig)
#endif
#ifndef WIFI_PASSWORD2
#define WIFI_PASSWORD2     ""
#endif
// mDNS name (without .local)
#define MDNS_NAME          "esp32zoom-ws"
// Battery mode: transmit power in dBm (2–20). Less = longer battery life, shorter range.
#define WIFI_TX_DBM        8.5f
// Battery mode: 0 = no power save (fastest, ~3× shorter battery life), 1 = modem sleep (+100–300 ms), 2 = max modem sleep
#define WIFI_SLEEP_MODE    1
// Performance mode (external power): Wi-Fi power save off + this transmit power
#define WIFI_TX_DBM_POWERED 12.0f
// Power profile: 0 = auto (performance on external power, battery mode otherwise),
//                1 = always battery mode, 2 = always performance
#define POWER_PROFILE      0
// Auto: switch to battery mode only after this long without external power (no flapping)
#define POWER_LOSS_DELAY_MS 10000

// ---------- RTP-MIDI ----------
// Name shown in macOS Audio MIDI Setup → Network (max 24 characters).
#define SESSION_NAME       "Zoom G5n WS"
#define RTP_PORT           5004
// IP of the Mac the board connects to by itself ("" = wait for Connect from the Mac).
#ifndef RTP_REMOTE_IP
#define RTP_REMOTE_IP      ""            // can also be set in .env
#endif
#define RTP_REMOTE_PORT    5004

// ---------- Zoom ----------
// MIDI channel used for Program Change / Bank Select sent to the Zoom (1–16).
#define ZOOM_CHANNEL       1
// Manual switching with the buttons (backup when Wi-Fi is down): + and − together select
// the field PATCH / BANK / SUB, −/+ change it (1–128 as in Ableton). A bank/sub change sends CC0 + CC32 + PC.
#define BUTTONS_CHANGE_PATCH 0           // 1 = buttons −/+ switch, 0 = they only wake the display
#define MANUAL_SEND_BANK   1             // patch change: 1 = also send CC0/CC32, 0 = Program Change only
// (unused – only kept for compatibility of the stored settings)
#define ZOOM_PATCH_COUNT   128
#define ZOOM_BANK_SIZE     128

// ---------- Display ----------
#define DISPLAY_TIMEOUT_S  30            // display off after (s), 0 = never
#define DISPLAY_BRIGHTNESS 60            // %
#define WAKE_ON_ALERT      1             // turn on for Zoom/Ableton/Wi-Fi loss and low battery
#define SPLASH_MS          1500
#define SPLASH_TEXT        "www.theshifters.cz"   // bottom line of the splash, followed by the version
// Green full-screen "ALL CONNECTED" when Wi-Fi + RTP-MIDI + USB HOST are all OK (closes by itself)
#define READY_SCREEN_MS    10000
// GUI language: 0 = English, 1 = Czech (lang.h)
#define GUI_LANGUAGE       0

// ---------- Beep ----------
// Beep on every Program Change / Bank Select. Volume 0–100 %, 0 = off.
// Every change (patch / bank / sub) = one beep; what Ableton sends at once = one beep.
#define BEEP_VOLUME        50

// ---------- Battery (remaining time estimate) ----------
// Until a drop has been measured (first ~15 min on battery), the estimate comes from
// the capacity and average current. Then from the real % drop over the last 30 min.
#define BATTERY_MAH        1000
#define EST_CURRENT_MA     60            // average current: 160 MHz, modem sleep, display mostly off

// ---------- Power ----------
// Fixed CPU clock (not switched at runtime: USB host + Wi-Fi keep running). The CPU must not sleep.
#define CPU_MHZ            160

// ---------- Firmware update (GitHub Releases) ----------
// 0 = off, 1 = notify (check, install from the menu), 2 = auto (installs by itself on external
// power when there was no RTP session for 10 min)
#define OTA_MODE           1

// ---------- Log ----------
// Where the log goes: 0 = off, 1 = SD (/Logs), 2 = UDP (Wi-Fi to the Mac), 3 = both.
#define DEBUG_LOG          0
// Port for the UDP log (broadcast of text lines). On the Mac: nc -kul 5010.
#define LOG_UDP_PORT       5010          // NOT 5004/5005 – those are the RTP-MIDI ports
#define BATTERY_LOG_S      60
