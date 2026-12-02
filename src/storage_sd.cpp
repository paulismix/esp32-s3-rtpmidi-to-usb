// ============================================================
//  storage_sd.cpp  —  SD card over SDMMC, logs to /Logs
// ============================================================
#include "storage.h"

#include <FS.h>
#include <SD_MMC.h>
#include <esp_vfs_fat.h>

static constexpr int PIN_SD_CLK = 16;
static constexpr int PIN_SD_CMD = 15;
static constexpr int PIN_SD_D0  = 17;
static constexpr int PIN_SD_D1  = 18;
static constexpr int PIN_SD_D2  = 13;
static constexpr int PIN_SD_D3  = 14;

static bool mounted = false;
static volatile int holds = 0;

bool sdMount() {
  if (mounted) return true;
  SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0, PIN_SD_D1, PIN_SD_D2, PIN_SD_D3);
  mounted = SD_MMC.begin("/sdcard", false /* 4bit */, false, SDMMC_FREQ_DEFAULT, 5);
  return mounted;
}

void sdUnmount() {
  if (!mounted || holds > 0) return;
  SD_MMC.end();
  mounted = false;
}

bool sdMounted() { return mounted; }

bool sdHold() {
  if (!sdMount()) return false;
  holds++;
  return true;
}

void sdRelease() { if (holds > 0) holds--; }

fs::FS& sdFs() { return SD_MMC; }

// SDMMCFS::_card is protected → accessed via a member pointer from a derived class
struct SdCardAccess : fs::SDMMCFS {
  static sdmmc_card_t* card(fs::SDMMCFS& fs) {
    sdmmc_card_t* fs::SDMMCFS::*p = &SdCardAccess::_card;
    return fs.*p;
  }
};

bool sdFormat() {
  sdLogEnd();
  if (!sdMount()) {
    // unreadable / unformatted card → mount with format
    SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0, PIN_SD_D1, PIN_SD_D2, PIN_SD_D3);
    mounted = SD_MMC.begin("/sdcard", false, true /* format_if_mount_failed */, SDMMC_FREQ_DEFAULT, 5);
    return mounted;
  }
  esp_vfs_fat_mount_config_t cfg = {};
  cfg.format_if_mount_failed = false;
  cfg.max_files = 5;
  cfg.allocation_unit_size = 32 * 1024;
  esp_err_t err = esp_vfs_fat_sdcard_format_cfg("/sdcard", SdCardAccess::card(SD_MMC), &cfg);
  if (err != ESP_OK) {
    Serial.printf("[SD] format error %d\n", err);
    sdUnmount();
    return false;
  }
  return true;
}

bool sdStat(const char* path, uint32_t& size, uint32_t& mtime) {
  if (!mounted) return false;
  File f = SD_MMC.open(path, FILE_READ);
  if (!f || f.isDirectory()) return false;
  size  = f.size();
  mtime = (uint32_t)f.getLastWrite();
  f.close();
  return true;
}

uint8_t* sdReadAll(const char* path, size_t& len, size_t maxLen) {
  if (!mounted) return nullptr;
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) return nullptr;
  len = f.size();
  if (len == 0 || len > maxLen) { f.close(); return nullptr; }
  uint8_t* buf = (uint8_t*)malloc(len + 1);
  if (buf) {
    len = f.read(buf, len);
    buf[len] = 0;
  }
  f.close();
  return buf;
}

bool sdWriteText(const char* path, const String& text) {
  if (!mounted) return false;
  File f = SD_MMC.open(path, FILE_WRITE);
  if (!f) return false;
  size_t n = f.print(text);
  f.close();
  return n == text.length();
}

bool sdWriteBin(const char* path, const uint8_t* data, size_t len) {
  if (!mounted) return false;
  File f = SD_MMC.open(path, FILE_WRITE);
  if (!f) return false;
  size_t n = f.write(data, len);
  f.close();
  return n == len;
}

// ------------------------------------------------------------
//  Debug log: lines are collected in RAM and written in batches
//  (every 5 s or at 2 kB), the file is closed every time → when the
//  battery dies, at most the last few seconds are lost.
// ------------------------------------------------------------
static char     logPath[32];
static String   logBuf;
static bool     logOn = false;
static uint32_t logLastFlush = 0;

void sdLogBegin(uint32_t bootNo) {
  if (!sdMount()) return;
  SD_MMC.mkdir("/Logs");
  snprintf(logPath, sizeof(logPath), "/Logs/BOOT_%04lu.TXT", (unsigned long)(bootNo % 10000));
  logBuf.reserve(2304);
  logOn = true;
  logLastFlush = millis();
}

void sdLogLine(const char* line) {
  if (!logOn) return;
  uint32_t s = millis() / 1000;
  char ts[16];
  snprintf(ts, sizeof(ts), "%02lu:%02lu:%02lu ", s / 3600, (s / 60) % 60, s % 60);
  logBuf += ts;
  logBuf += line;
  logBuf += '\n';
  if (logBuf.length() > 2048) sdLogFlush();
}

void sdLogFlush() {
  if (!logOn) return;
  logLastFlush = millis();
  if (!logBuf.length()) return;
  File f = SD_MMC.open(logPath, FILE_APPEND);
  if (f) {
    f.print(logBuf);
    f.close();
  }
  logBuf = "";
}

void sdLogEnd() {
  sdLogFlush();
  logOn = false;
}

void sdLogTask() {
  if (logOn && millis() - logLastFlush > 5000) sdLogFlush();
}

bool sdLogActive() { return logOn; }
