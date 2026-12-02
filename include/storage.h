// ============================================================
//  storage.h  —  SD card (config.ini, splash.png, debug logs)
//
//  Waveshare ESP32-S3-LCD-1.54: slot TF-07F, SDMMC 4-bit (from the schematic):
//    CLK=GPIO16, CMD=GPIO15, D0=GPIO17, D1=GPIO18, D2=GPIO13, D3=GPIO14
//    Card detect (CD) is not wired → presence is detected by mounting.
// ============================================================
#pragma once
#include <Arduino.h>
#include <FS.h>

// Mounts the card (if not mounted yet). false = no card / error.
bool   sdMount();
// Unmounts the card (when it is not needed for logging). Not while it is held (sdHold).
void   sdUnmount();
bool   sdMounted();
// Keep the card mounted while another task uses it (firmware update). false = no card.
bool   sdHold();
void   sdRelease();
// File system of the card (valid while mounted)
fs::FS& sdFs();

// File info: size and last-modified time. false = does not exist.
bool   sdStat(const char* path, uint32_t& size, uint32_t& mtime);
// Reads the whole file into a buffer (malloc, the caller frees it). nullptr = error.
uint8_t* sdReadAll(const char* path, size_t& len, size_t maxLen);
// Writes (overwrites) a text file.
bool   sdWriteText(const char* path, const String& text);
// Writes (overwrites) a binary file.
bool   sdWriteBin(const char* path, const uint8_t* data, size_t len);
// Formats the card (FAT) and leaves it mounted. Works on an unreadable card too.
// A running debug log is stopped (the caller may restart it after the format).
bool   sdFormat();

// Debug log to /Logs/BOOT_nnnn.TXT (RAM buffer, written in batches).
void   sdLogBegin(uint32_t bootNo);
void   sdLogLine(const char* line);
void   sdLogFlush();
// Periodic buffer write (call from loop()).
void   sdLogTask();
void   sdLogEnd();
bool   sdLogActive();
