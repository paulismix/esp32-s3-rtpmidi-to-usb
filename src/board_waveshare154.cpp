// ============================================================
//  board_waveshare154.cpp  —  Waveshare ESP32-S3-(Touch-)LCD-1.54 (ESP32-S3R8)
//
//  Pins verified from the factory FW (bsp_power_manager.c) and the GPIO table in the schematic:
//    GPIO2  BAT_EN   keeps the battery power on (HIGH right after boot!)
//    GPIO1  BAT_ADC  ADC1_CH0, VBAT = U_adc × 3 (divider 200k/100k)
//    GPIO3  CHG      charging state (pull-up, LOW = charging)
//    GPIO0  KEY_MINUS / BOOT, GPIO4 KEY_PLUS, GPIO5 KEY_PWR (active LOW)
//    GPIO7  PA_CTRL of the NS4150B amplifier → LOW
//  The display (GPIO46 backlight, SPI 38/39/21/45/40) is in ui_waveshare154.cpp,
//  the SD card in storage_sd.cpp.
// ============================================================

#include "board.h"

static constexpr int PIN_BAT_EN    = 2;
static constexpr int PIN_BAT_ADC   = 1;
static constexpr int PIN_CHG       = 3;
static constexpr int PIN_KEY_MINUS = 0;
static constexpr int PIN_KEY_PLUS  = 4;
static constexpr int PIN_KEY_PWR   = 5;
static constexpr int PIN_PA_CTRL   = 7;

// ------------------------------------------------------------
//  Buttons (active LOW): event on release, PWR long = power off,
//  PLUS + MINUS together = BTN_BOTH (the single presses are then not reported)
// ------------------------------------------------------------
struct Key {
  int      pin;
  bool     down;
  bool     armed;      // false until first released (the user holds PWR at power-on)
  bool     longFired;
  uint32_t t0;
};
static Key keys[3] = {
  {PIN_KEY_PLUS,  false, true,  false, 0},
  {PIN_KEY_MINUS, false, true,  false, 0},
  {PIN_KEY_PWR,   false, false, false, 0},
};

void boardPowerHold() {
  // Without this the board turns off on battery when PWR is released.
  pinMode(PIN_BAT_EN, OUTPUT);
  digitalWrite(PIN_BAT_EN, HIGH);
}

void boardBegin() {
  pinMode(PIN_PA_CTRL, OUTPUT);
  digitalWrite(PIN_PA_CTRL, LOW);       // amplifier off (ES8311 not initialised)

  pinMode(PIN_CHG, INPUT_PULLUP);
  pinMode(PIN_KEY_MINUS, INPUT_PULLUP);
  pinMode(PIN_KEY_PLUS, INPUT_PULLUP);
  pinMode(PIN_KEY_PWR, INPUT_PULLUP);

  // The user holds PWR when powering on from battery → ignore the first release.
  // When started from USB (PWR not held) the button reacts immediately.
  keys[2].armed = digitalRead(PIN_KEY_PWR) == HIGH;

  analogReadResolution(12);
  analogSetPinAttenuation(PIN_BAT_ADC, ADC_11db);
}

float boardBatteryVoltage() {
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) sum += analogReadMilliVolts(PIN_BAT_ADC);
  return (sum / 8) * 3 / 1000.0f;      // divider 200k/100k
}

float boardBatteryPercent(float v) {
  // Li-Po discharge curve at low current (finer than the 20 % steps of the factory FW)
  static const float tbl[][2] = {
    {4.15f, 100}, {4.05f, 90}, {3.97f, 80}, {3.90f, 70}, {3.84f, 60}, {3.79f, 50},
    {3.75f, 40},  {3.71f, 30}, {3.67f, 20}, {3.61f, 10}, {3.50f, 5},  {3.30f, 0},
  };
  if (v <= 0.5f) return -1;
  if (v >= tbl[0][0]) return 100;
  for (size_t i = 1; i < sizeof(tbl) / sizeof(tbl[0]); i++) {
    if (v >= tbl[i][0]) {
      float f = (v - tbl[i][0]) / (tbl[i - 1][0] - tbl[i][0]);
      return tbl[i][1] + f * (tbl[i - 1][1] - tbl[i][1]);
    }
  }
  return 0;
}

bool boardIsCharging() {
  return digitalRead(PIN_CHG) == LOW;
}

static bool chord = false;   // PLUS and MINUS were pressed together

BoardButton boardButtons() {
  uint32_t now = millis();
  for (int i = 0; i < 3; i++) {
    Key& k = keys[i];
    bool pressed = digitalRead(k.pin) == LOW;
    bool plusMinus = i < 2;            // keys[0] = PLUS, keys[1] = MINUS
    if (pressed && !k.down) {
      if (now - k.t0 < 30) continue;   // debounce
      k.down = true;
      k.longFired = false;
      k.t0 = now;
      if (plusMinus && keys[1 - i].down) chord = true;
    } else if (!pressed && k.down) {
      k.down = false;
      uint32_t held = now - k.t0;
      k.t0 = now;
      if (!k.armed) { k.armed = true; continue; }
      if (plusMinus && chord) {        // chord: report only after both are released
        if (keys[1 - i].down) continue;
        chord = false;
        return BTN_BOTH;
      }
      if (held < 30 || k.longFired) continue;
      if (k.pin == PIN_KEY_PLUS)  return BTN_NEXT;
      if (k.pin == PIN_KEY_MINUS) return BTN_PREV;
      if (k.pin == PIN_KEY_PWR)   return BTN_MENU;
    } else if (pressed && k.down && k.armed && !k.longFired &&
               k.pin == PIN_KEY_PWR && now - k.t0 > 2000) {
      k.longFired = true;
      return BTN_POWEROFF;             // hold PWR for 2 s
    }
  }
  return BTN_NONE;
}

void boardPowerOff() {
  digitalWrite(PIN_BAT_EN, LOW);       // turns off on battery (keeps running on USB 5 V)
  delay(1500);
}

const char* boardName() { return "Waveshare-S3-LCD-1.54"; }

