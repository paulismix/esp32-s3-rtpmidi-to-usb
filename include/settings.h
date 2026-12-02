// ============================================================
//  settings.h  —  runtime settings
//
//  Defaults live in config.h. The current settings are kept in NVS (flash),
//  so they survive a restart and a missing SD card.
//  At boot /config.ini on the SD card is checked. It is read only when it has
//  changed (size + last-modified time). Without a card the last loaded
//  settings stay in effect.
// ============================================================
#pragma once
#include <Arduino.h>

struct Settings {
  // --- Wi-Fi ---
  char     wifiSsid[33];
  char     wifiPass[65];
  char     wifiSsid2[33];      // backup network (empty = none)
  char     wifiPass2[65];
  uint32_t staticIp;           // 0 = DHCP
  uint32_t gateway;
  uint32_t subnet;
  uint32_t dns;
  char     hostname[32];       // mDNS (without .local)
  float    txPowerDbm;         // 2–20 dBm
  uint8_t  wifiSleep;          // 0 = off, 1 = modem sleep, 2 = max modem sleep

  // --- RTP-MIDI ---
  char     sessionName[25];    // max 24 characters (AppleMIDI)
  uint16_t rtpPort;
  uint32_t remoteIp;           // 0 = wait for the Mac to connect; otherwise invite this IP
  uint16_t remotePort;

  // --- Zoom ---
  uint8_t  zoomChannel;        // 1–16
  uint16_t patchCount;         // unused (old manual mapping), keeps the NVS layout
  uint16_t bankSize;           // unused
  bool     manualSendBank;
  bool     buttonsChangePatch; // buttons −/+ switch patches

  // --- Display ---
  uint16_t displayTimeoutS;    // 0 = never turn off
  uint8_t  brightness;         // 5–100 %
  bool     wakeOnAlert;        // turn the display on for connection loss / low battery
  uint16_t splashMs;
  uint8_t  beepVolume;         // beep on patch/bank/sub change, 0 = off

  // --- Power / debugging ---
  uint16_t cpuMhz;             // unused since FW 3.1 (fixed CPU_MHZ), keeps the NVS layout
  uint8_t  debug;              // where the log goes: DBG_SD | DBG_UDP (0 = off)
  uint16_t logUdpPort;
  uint16_t batteryLogS;

  // --- added in FW 3.0 (keep new fields at the end: older NVS blobs are shorter) ---
  uint8_t  language;           // GUI language: LANG_EN / LANG_CZ (lang.h)

  // --- added in FW 3.1 ---
  uint8_t  powerProfile;       // PWR_AUTO / PWR_BATTERY / PWR_PERFORMANCE
  float    txPowerPoweredDbm;  // transmit power in performance mode, 2–20 dBm

  // --- added in FW 3.2 ---
  uint8_t  otaMode;            // OTA_OFF / OTA_NOTIFY / OTA_AUTO (ota.h)
  char     otaUrl[128];        // manifest URL ("" = latest GitHub release)
};

extern Settings settings;

// Debug log destinations (bit mask in settings.debug)
static constexpr uint8_t DBG_OFF = 0, DBG_SD = 1, DBG_UDP = 2, DBG_BOTH = 3;
// config.ini value: "off" / "sd" / "udp" / "both"
const char* debugName(uint8_t d);
// Power profile (settings.powerProfile)
static constexpr uint8_t PWR_AUTO = 0, PWR_BATTERY = 1, PWR_PERFORMANCE = 2;
// config.ini value: "auto" / "battery" / "performance"
const char* powerProfileName(uint8_t p);
// config.ini value: "en" / "cz"
const char* languageName(uint8_t l);

enum class SdSync : uint8_t {
  NoCard,       // no card → NVS settings kept
  NoFile,       // card present, config.ini missing → created from the current settings
  Unchanged,    // config.ini unchanged since it was last read
  Loaded,       // config.ini read and stored to NVS
};

// Loads the settings from NVS (or the config.h defaults).
void   settingsBegin();
// Stores the current settings to NVS.
void   settingsSave();
// Checks /config.ini on the SD card and reads it if it has changed.
// force = read it even if unchanged.
SdSync settingsSyncFromSD(bool force = false);
// Writes the current settings as /config.ini to the SD card (and remembers it,
// so it is not read again at the next boot). false = no card / write error.
bool   settingsWriteToSD();
// Short English description of the result (for the log).
const char* sdSyncName(SdSync r);
