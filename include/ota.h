// ============================================================
//  ota.h  —  firmware update over Wi-Fi from GitHub Releases
//
//  Source: <manifest URL> (default: the latest GitHub release, asset manifest.json)
//    { "project": "esp32-s3-rtpmidi-to-usb", "version": "3.2", "size": 1376508,
//      "sha256": "<hex>", "url": "<firmware -app.bin>", "sig": "<hex DER ECDSA P-256>" }
//  The signature covers "esp32-s3-rtpmidi-to-usb\n<version>\n<size>\n<sha256>\n"
//  and is checked with the public key in ota_pubkey.h BEFORE anything is written.
//
//  Install: the firmware is streamed into the inactive OTA slot (and to the SD card
//  as a backup, /Firmware), SHA-256 is checked, only then the boot slot is switched.
//  Rollback protection: a new version is confirmed after OTA_CONFIRM_MS of running;
//  if it crashes / restarts earlier, the bootloader returns to the previous version.
//  Previous version (menu): the other OTA slot, otherwise the newest older backup on SD.
//
//  The network / flash work runs in its own task, the main loop (MIDI) keeps running.
// ============================================================
#pragma once
#include <Arduino.h>
#include "lang.h"

enum class OtaState : uint8_t {
  Idle,          // nothing running (see result for the last outcome)
  Checking,      // downloading the manifest
  Downloading,   // firmware → OTA slot (+ SD)
  Flashing,      // SD backup → OTA slot (previous version)
  Done,          // new boot slot set → the main loop restarts
  Failed,        // install / rollback failed (result = reason)
};

// Update check / install mode (settings.otaMode)
static constexpr uint8_t OTA_OFF = 0, OTA_NOTIFY = 1, OTA_AUTO = 2;
const char* otaModeName(uint8_t m);

struct OtaInfo {
  OtaState state = OtaState::Idle;
  Str      result = Str::OTA_V_NEVER;   // last check / install outcome (GUI text)
  int      httpCode = 0;                // last HTTP status (detail for errors)
  char     detail[24] = "";             // connection error detail: "DNS", "TCP", "TLS -0x2700", ...
  bool     available = false;           // a newer signed version was found
  char     latest[12] = "";             // its version
  char     target[12] = "";             // version being installed / restored
  uint8_t  progress = 0;                // 0–100 %
  char     prev[12] = "";               // previous version for rollback ("" = none)
  bool     prevOnSd = false;            // previous version comes from the SD backup (not the slot)
  bool     justUpdated = false;         // this boot is the first one after an update
  bool     pendingVerify = false;       // new version not confirmed yet
};

// Boot: slot bookkeeping, rollback confirmation state, SD backup scan.
// Call after the SD card was mounted (settingsSyncFromSD).
void otaBegin();
// Main loop: logs from the OTA task, periodic check, confirmation, auto install.
// log = logging function of the main loop.
void otaLoop(void (*log)(const char*));
const OtaInfo& otaInfo();

// Start actions (asynchronous). false = refused, otaInfo().result says why.
bool otaCheckNow();
bool otaInstall();
bool otaRollback();
// Restart is needed (state Done).
bool otaRestartPending();
