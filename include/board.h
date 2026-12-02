// ============================================================
//  board.h  —  hardware of the Waveshare ESP32-S3-LCD-1.54 (board_waveshare154.cpp)
//  The display is handled by ui_waveshare154.cpp.
// ============================================================
#pragma once
#include <Arduino.h>

// Button events (returned by boardButtons(), once per press)
enum BoardButton : uint8_t {
  BTN_NONE = 0,
  BTN_NEXT,      // + (PLUS)
  BTN_PREV,      // − (MINUS)
  BTN_MENU,      // PWR short press
  BTN_POWEROFF,  // long press → power off
  BTN_BOTH,      // + and − together (PLUS + MINUS) → switch field PATCH / BANK / SUB
};

// Audio state (for diagnostics)
enum class AudioStatus : uint8_t { None, Ok, I2sError, NotFound };

// Very first thing in setup(): keeps the battery power on (GPIO2 HIGH).
void  boardPowerHold();
// Hardware init (pins).
void  boardBegin();
// Battery voltage in volts (0 = unknown).
float boardBatteryVoltage();
// State of charge in % (0–100, fractional for the time estimate; -1 = unknown).
float boardBatteryPercent(float volts);
// true = charging right now.
bool  boardIsCharging();
// Handles the buttons, returns an event (call from loop()).
BoardButton boardButtons();
// Beep: up to 3 tones (Hz, ms), volume 1–100 %. Non-blocking (own task; codec ES8311
// and the amplifier are powered only for the duration of the beep).
void  boardBeep(const uint16_t* freqHz, const uint16_t* durMs, uint8_t count, uint8_t volume);
// Audio housekeeping (call from loop()).
void  boardAudioTask();
// Audio state + I2C address of the codec (0 = not found yet).
AudioStatus boardAudioStatus();
// Last I2S error (diagnostics): esp_err_t + stage (1 new channel, 2 init, 3 enable).
uint16_t    boardAudioErr();
uint8_t     boardAudioErrStage();
const char* boardAudioErrText();   // driver error message ("" = none)
uint8_t     boardAudioAddr();
// Powers the board off (GPIO2 LOW; stays on when powered from USB).
void  boardPowerOff();
// Board name for the log.
const char* boardName();
