// ============================================================
//  ui_waveshare154.cpp  —  GUI for the Waveshare ESP32-S3-LCD-1.54 (ST7789 240x240)
//
//  Screens:
//    Splash  – splash.png (from SD /splash.png, otherwise the one embedded in the firmware)
//    Main    – Wi-Fi + battery | big patch number + MIDI IN/OUT LEDs |
//              Wi-Fi / RTP-MIDI / USB HOST state | uptime
//    Menu    – display off, brightness, buttons, alerts, beep, debug, language, save / load
//              config.ini, info, back | below the line: format SD card, power off
//    Info    – details (IP, RSSI, RTP, USB endpoints, battery, SD, ...)
//    Alarm   – full-screen alert on a red background (Zoom / Ableton / Wi-Fi / battery)
//    Ready   – green full-screen "ALL CONNECTED"
//    UpdMenu – firmware update submenu (check now, install, previous version, auto check)
//    Updating – update / rollback progress
//
//  All texts come from lang.h (tr()) → English or Czech, as selected in the menu.
//
//  Controls: a dark display → any button only wakes it.
//    Main: + / − patch (can be disabled), PWR short = menu, PWR 2 s = power off
//    Menu: + down, − up, PWR = change / confirm, + and − together = Back
//
//  Only changed regions are redrawn through a sprite (no flicker), a dark display
//  is not redrawn at all.
// ============================================================

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <WiFi.h>
#include "ui.h"
#include "app_state.h"
#include "settings.h"
#include "storage.h"
#include "config.h"
#include "lang.h"
#include "ota.h"

// splash.png embedded in the firmware (platformio.ini: board_build.embed_files)
extern const uint8_t splash_png_start[] asm("_binary_splash_png_start");
extern const uint8_t splash_png_end[]   asm("_binary_splash_png_end");

static constexpr int PIN_LCD_BL = 46;

// ------------------------------------------------------------
//  ST7789 240x240 display (LovyanGFX)
// ------------------------------------------------------------
class LGFX_WS154 : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;
  lgfx::Bus_SPI      _bus;
public:
  LGFX_WS154() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.pin_sclk   = 38;
      cfg.pin_mosi   = 39;
      cfg.pin_miso   = -1;
      cfg.pin_dc     = 45;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs        = 21;
      cfg.pin_rst       = 40;
      cfg.pin_busy      = -1;
      cfg.panel_width   = 240;
      cfg.panel_height  = 240;
      cfg.memory_width  = 240;
      cfg.memory_height = 320;
      cfg.invert        = true;
      cfg.readable      = false;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};

static LGFX_WS154  lcd;
static LGFX_Sprite spr(&lcd);

// ------------------------------------------------------------
//  Colours and fonts
// ------------------------------------------------------------
static uint16_t C_BG, C_CARD, C_LINE, C_TEXT, C_DIM, C_GREEN, C_AMBER, C_RED, C_ACCENT, C_OFF;

static const lgfx::IFont* F_SMALL = &fonts::FreeSans9pt7b;
static const lgfx::IFont* F_BOLD  = &fonts::FreeSansBold9pt7b;
static const lgfx::IFont* F_TITLE = &fonts::FreeSansBold12pt7b;
static const lgfx::IFont* F_BIG   = &fonts::Font7;           // 7-segment, 48 px

// Main screen regions
enum Region { R_HEADER, R_PATCH, R_STATUS, R_FOOTER, R_COUNT };
static const int16_t REG_Y[R_COUNT] = {0, 32, 126, 212};
static const int16_t REG_H[R_COUNT] = {30, 92, 84, 28};
static uint32_t regSig[R_COUNT];

// ------------------------------------------------------------
//  UI state
// ------------------------------------------------------------
enum class Screen : uint8_t { Splash, Main, Menu, Info, Message, Alarm, Ready, UpdMenu, Updating };
static Screen   screen = Screen::Splash;
static bool     awake = false;
static uint32_t lastInputMs = 0;
static uint32_t lastDrawMs = 0;
// Active alerts (index = Alert), the newest one is shown
struct AlertInfo {
  bool     active;
  uint32_t seq;
};
static AlertInfo alerts[(int)Alert::Count];
static uint32_t  alertSeq = 0;
static uint32_t  readyUntilMs = 0;   // green "all connected" screen shown until
static bool      readyPending = false;   // arrived during the splash

static int      menuSel = 0;
static uint32_t formatArmedMs = 0;   // SD format waits for confirmation (second PWR press)
static bool     menuDirty = true;
static bool     menuChanged = false;
static int      updSel = 0;
static int      updArmed = -1;            // install / rollback waits for the second PWR press
static uint32_t updArmedMs = 0;
static uint32_t updSig = 0;               // last drawn state of the update menu / progress screen

// ------------------------------------------------------------
//  Helpers
// ------------------------------------------------------------
static void backlight(uint8_t pct) {
  // quadratic curve – low values are still well readable
  uint32_t duty = pct ? (uint32_t)pct * pct * 255 / 10000 : 0;
  if (pct && duty < 3) duty = 3;
  ledcWrite(PIN_LCD_BL, duty);
}

static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static uint32_t mixStr(uint32_t h, const char* s) { while (*s) h = mix(h, (uint8_t)*s++); return h; }

static void fmtUptime(char* out, size_t n) {
  uint32_t s = millis() / 1000;
  snprintf(out, n, "%lu:%02lu:%02lu", s / 3600, (s / 60) % 60, s % 60);
}

static bool ledIn()  { return app.lastMidiInMs  && millis() - app.lastMidiInMs  < 180; }
static bool ledOut() { return app.lastMidiOutMs && millis() - app.lastMidiOutMs < 180; }

static uint16_t battColor() {
  if (app.charging) return C_ACCENT;
  if (app.battPct >= 30) return C_GREEN;
  if (app.battPct >= 15) return C_AMBER;
  return C_RED;
}

// USB-MIDI setup result for the status row / info ("IN81 OUT02", "no OUT", ...)
static void fmtUsbDiag(char* out, size_t n) {
  switch (app.usbDiag) {
    case UsbDiag::Ok:       snprintf(out, n, "IN%02X OUT%02X", app.usbInEp, app.usbOutEp); break;
    case UsbDiag::AllocErr: snprintf(out, n, "%s", tr(Str::USB_ALLOC_ERR)); break;
    case UsbDiag::NoMidi:   strlcpy(out, tr(Str::USB_NO_MIDI), n); break;
    case UsbDiag::NoOut:    strlcpy(out, tr(Str::USB_NO_OUT), n); break;
    case UsbDiag::ClaimErr: snprintf(out, n, "%s 0x%x", tr(Str::USB_CLAIM_ERR), app.usbErr); break;
    default:                strlcpy(out, "-", n); break;
  }
}

// Debug log destination in the current language
static const char* debugLabel() {
  switch (settings.debug) {
    case DBG_SD:   return "SD";
    case DBG_UDP:  return "UDP";
    case DBG_BOTH: return "SD+UDP";
    default:       return tr(Str::V_OFF);
  }
}

// Audio state ("OK (ES8311 0x18)", "ES8311 not found", ...)
static void fmtAudio(char* out, size_t n) {
  switch (boardAudioStatus()) {
    case AudioStatus::Ok:       snprintf(out, n, "%s (ES8311 0x%02X)", tr(Str::AUD_OK), boardAudioAddr()); break;
    case AudioStatus::I2sError: snprintf(out, n, "%s %u/0x%x", tr(Str::AUD_I2S_ERR), boardAudioErrStage(), boardAudioErr()); break;
    case AudioStatus::NotFound: strlcpy(out, tr(Str::AUD_NOT_FOUND), n); break;
    default:                    strlcpy(out, tr(Str::AUD_NONE), n); break;
  }
}

// Right-aligned text, clipped to maxW (a shortened text ends with "..")
static void drawRight(LGFX_Sprite& s, const char* txt, int xRight, int y, int maxW) {
  char buf[48];
  strlcpy(buf, txt, sizeof(buf));
  if (s.textWidth(buf) > maxW) {
    size_t l = strlen(buf);
    while (l > 1) {
      buf[--l] = 0;
      char tmp[52];
      snprintf(tmp, sizeof(tmp), "%s..", buf);
      if (s.textWidth(tmp) <= maxW) { strlcpy(buf, tmp, sizeof(buf)); break; }
    }
  }
  s.drawString(buf, xRight - s.textWidth(buf), y);
}

// Top h rows of the sprite (width 240) to the display at y
static void pushPart(int y, int h) {
  lcd.pushImage(0, y, 240, h, (const lgfx::swap565_t*)spr.getBuffer());
}

// ------------------------------------------------------------
//  Main screen – regions
// ------------------------------------------------------------
static uint32_t sigHeader() {
  uint32_t h = 1;
  h = mix(h, (uint32_t)app.wifi);
  h = mix(h, app.rssi / 8);
  h = mixStr(h, app.ssid);
  h = mix(h, app.battPct);
  h = mix(h, app.charging);
  h = mix(h, app.battEtaMin);
  h = mix(h, settings.language);
  return h;
}

static void drawWifiIcon(LGFX_Sprite& s, int x, int yBottom) {
  int bars = 0;
  if (app.wifi == WifiState::Connected) {
    bars = app.rssi > -55 ? 4 : app.rssi > -65 ? 3 : app.rssi > -75 ? 2 : 1;
  }
  uint16_t on = app.wifi == WifiState::Connected ? C_GREEN : C_AMBER;
  for (int i = 0; i < 4; i++) {
    int h = 5 + i * 4;
    s.fillRoundRect(x + i * 6, yBottom - h, 4, h, 1, i < bars ? on : C_OFF);
  }
  if (app.wifi != WifiState::Connected) {   // strike-through
    s.drawLine(x - 1, yBottom - 18, x + 23, yBottom + 1, C_RED);
    s.drawLine(x, yBottom - 18, x + 24, yBottom + 1, C_RED);
  }
}

// Remaining time estimate: "~5:20", from 10 h "~12h"
static void fmtEta(char* out, size_t n) {
  if (app.battEtaMin < 0) { strlcpy(out, "--:--", n); return; }
  int h = app.battEtaMin / 60, m = app.battEtaMin % 60;
  if (h >= 10) snprintf(out, n, "~%dh", h);
  else snprintf(out, n, "~%d:%02d", h, m);
}

// Battery with the percentage inside (48×20 px + terminal)
static void drawBattery(LGFX_Sprite& s, int x, int y) {
  const int w = 48, h = 20;
  uint16_t col = battColor();
  s.drawRoundRect(x, y, w, h, 4, C_TEXT);
  s.fillRect(x + w, y + 6, 3, h - 12, C_TEXT);
  int pct = app.battPct < 0 ? 0 : app.battPct;
  int fw = (w - 4) * pct / 100;
  if (fw > 0) s.fillRoundRect(x + 2, y + 2, fw, h - 4, 2, col);

  char t[8];
  if (app.battPct < 0) strcpy(t, "--");
  else snprintf(t, sizeof(t), "%d%%", app.battPct);
  s.setFont(&fonts::Font2);
  s.setTextDatum(lgfx::middle_center);
  int cx = x + w / 2, cy = y + h / 2 + 1;
  s.setTextColor(C_BG);                 // shadow, readable on colour and on dark
  s.drawString(t, cx + 1, cy + 1);
  s.setTextColor(C_TEXT);
  s.drawString(t, cx, cy);
  s.setTextDatum(lgfx::top_left);
}

static void drawHeader(LGFX_Sprite& s) {
  s.fillScreen(C_BG);
  drawWifiIcon(s, 8, 23);
  s.setFont(F_BOLD);
  s.setTextColor(app.wifi == WifiState::Connected ? C_TEXT : C_DIM);
  const char* name = app.wifi == WifiState::Off ? tr(Str::WIFI_OFF) : (app.ssid[0] ? app.ssid : "Wi-Fi");
  char buf[34];
  strlcpy(buf, name, sizeof(buf));
  while (strlen(buf) > 1 && s.textWidth(buf) > 74) buf[strlen(buf) - 1] = 0;
  s.drawString(buf, 38, 7);

  // remaining time estimate left of the battery ("charging" while charging)
  char eta[12];
  if (app.charging) strlcpy(eta, tr(Str::CHARGING), sizeof(eta));
  else fmtEta(eta, sizeof(eta));
  s.setFont(F_SMALL);
  s.setTextColor(app.charging ? C_ACCENT : (app.battEtaMeasured ? C_TEXT : C_DIM));
  s.drawString(eta, 178 - s.textWidth(eta), 7);
  drawBattery(s, 182, 5);
  s.drawFastHLine(0, 29, 240, C_LINE);
}

static uint32_t sigPatch() {
  uint32_t h = 2;
  h = mix(h, app.program);
  h = mix(h, app.bankMsb);
  h = mix(h, app.bankLsb);
  h = mix(h, app.midiOutCount);
  h = mix(h, app.editField);
  h = mix(h, settings.buttonsChangePatch);
  h = mix(h, ledIn());
  h = mix(h, ledOut());
  return h;
}

static void drawLed(LGFX_Sprite& s, int x, int y, bool on, uint16_t col, const char* label) {
  s.fillCircle(x, y, 8, on ? col : C_OFF);
  if (on) s.drawCircle(x, y, 10, col);
  s.setFont(F_SMALL);
  s.setTextColor(on ? C_TEXT : C_DIM);
  s.drawString(label, x - 14 - s.textWidth(label), y - 8);
}

// Field label; the field selected for the buttons −/+ is highlighted (blue background)
static int drawField(LGFX_Sprite& s, const char* txt, int x, int y, bool selected) {
  int w = s.textWidth(txt);
  if (selected) {
    s.fillRoundRect(x - 5, y - 3, w + 10, 19, 4, C_ACCENT);
    s.setTextColor(C_BG);
  } else {
    s.setTextColor(C_DIM);
  }
  s.drawString(txt, x, y);
  return x + w;
}

static void drawPatch(LGFX_Sprite& s) {
  s.fillScreen(C_BG);
  s.fillRoundRect(4, 0, 232, 90, 8, C_CARD);
  bool edit = settings.buttonsChangePatch;   // highlight only when the buttons switch
  s.setFont(F_BOLD);
  drawField(s, "PATCH", 16, 8, edit && app.editField == 0);

  // Big number = Pgm as Ableton shows it (1–128 = Program Change 0–127)
  char num[8];
  if (app.program < 0) strcpy(num, "--");
  else snprintf(num, sizeof(num), "%d", app.program + 1);
  s.setFont(F_BIG);
  s.setTextColor(app.program < 0 ? C_DIM : (edit && app.editField == 0 ? C_ACCENT : C_TEXT));
  int w = s.textWidth(num);
  s.drawString(num, 104 - w / 2, 18);

  // Bank as in Ableton: Bank = CC0 + 1, Sub = CC32 + 1 ("-" = not received yet)
  s.setFont(F_SMALL);
  char t[16];
  if (app.bankMsb < 0) strcpy(t, "BANK -"); else snprintf(t, sizeof(t), "BANK %d", app.bankMsb + 1);
  int x = drawField(s, t, 16, 70, edit && app.editField == 1);
  if (app.bankLsb < 0) strcpy(t, "SUB -"); else snprintf(t, sizeof(t), "SUB %d", app.bankLsb + 1);
  drawField(s, t, x + 16, 70, edit && app.editField == 2);

  // MIDI activity: IN = from Ableton, OUT = sent to the Zoom
  drawLed(s, 214, 24, ledIn(),  C_ACCENT, "IN");
  drawLed(s, 214, 56, ledOut(), C_GREEN,  "OUT");
  char cnt[16];
  snprintf(cnt, sizeof(cnt), "%lu", (unsigned long)app.midiOutCount);
  s.setTextColor(C_DIM);
  s.drawString(cnt, 226 - s.textWidth(cnt), 70);
}

static uint32_t sigStatus() {
  uint32_t h = 3;
  h = mix(h, (uint32_t)app.wifi);
  h = mix(h, app.ip);
  h = mix(h, app.rtpConnected);
  h = mixStr(h, app.rtpPeer);
  h = mix(h, (uint32_t)app.usb);
  h = mix(h, app.usbVid);
  h = mix(h, app.usbPid);
  h = mix(h, (uint32_t)app.usbDiag);
  h = mix(h, settings.language);
  return h;
}

static void drawStatusRow(LGFX_Sprite& s, int y, uint16_t col, const char* label, const char* value) {
  s.fillCircle(14, y + 13, 6, col);
  s.setFont(F_BOLD);
  s.setTextColor(C_TEXT);
  s.drawString(label, 28, y + 5);
  const int valueX = 28 + s.textWidth(label) + 8;  // value may use the space right of the label
  s.setFont(F_SMALL);
  s.setTextColor(col == C_GREEN ? C_TEXT : col);
  drawRight(s, value, 232, y + 5, 232 - valueX);
}

static void drawStatus(LGFX_Sprite& s) {
  s.fillScreen(C_BG);
  char v[40];

  uint16_t c = app.wifi == WifiState::Connected ? C_GREEN : app.wifi == WifiState::Connecting ? C_AMBER : C_RED;
  if (app.wifi == WifiState::Connected) strlcpy(v, IPAddress(app.ip).toString().c_str(), sizeof(v));
  else strlcpy(v, tr(app.wifi == WifiState::Connecting ? Str::CONNECTING : Str::OFF), sizeof(v));
  drawStatusRow(s, 0, c, "Wi-Fi", v);
  s.drawFastHLine(8, 27, 224, C_LINE);

  if (app.rtpConnected) { c = C_GREEN; strlcpy(v, app.rtpPeer[0] ? app.rtpPeer : tr(Str::CONNECTED), sizeof(v)); }
  else if (app.wifi == WifiState::Connected) { c = C_AMBER; strlcpy(v, tr(settings.remoteIp ? Str::INVITING_MAC : Str::WAITING_MAC), sizeof(v)); }
  else { c = C_RED; strlcpy(v, tr(Str::NO_NETWORK), sizeof(v)); }
  drawStatusRow(s, 28, c, "RTP-MIDI", v);
  s.drawFastHLine(8, 55, 224, C_LINE);

  if (app.usb == UsbState::Ready)       { c = C_GREEN; snprintf(v, sizeof(v), "OK %04X:%04X", app.usbVid, app.usbPid); }
  else if (app.usb == UsbState::NoMidi) { c = C_AMBER; fmtUsbDiag(v, sizeof(v)); }
  else                                  { c = C_RED;   strlcpy(v, tr(Str::NOT_FOUND), sizeof(v)); }
  drawStatusRow(s, 56, c, "USB HOST", v);
}

static uint32_t sigFooter() {
  uint32_t h = 4;
  h = mix(h, millis() / 1000);
  h = mix(h, otaInfo().available);
  h = mixStr(h, otaInfo().latest);
  h = mix(h, settings.language);
  return h;
}

static void drawFooter(LGFX_Sprite& s) {
  s.fillScreen(C_BG);
  s.drawFastHLine(0, 0, 240, C_LINE);
  // the uptime, centred; with an available update: uptime left, "update v3.3" right
  char up[16];
  fmtUptime(up, sizeof(up));
  s.setFont(F_SMALL);
  s.setTextColor(C_DIM);
  if (!otaInfo().available || settings.otaMode == OTA_OFF) {
    s.drawString(up, 120 - s.textWidth(up) / 2, 7);
    return;
  }
  s.drawString(up, 8, 7);
  char u[32];
  snprintf(u, sizeof(u), "%s v%s", tr(Str::FOOT_UPDATE), otaInfo().latest);
  s.setTextColor(C_ACCENT);
  s.drawString(u, 232 - s.textWidth(u), 7);
}

typedef uint32_t (*SigFn)();
typedef void (*DrawFn)(LGFX_Sprite&);
static const SigFn  SIG[R_COUNT]  = {sigHeader, sigPatch, sigStatus, sigFooter};
static const DrawFn DRAW[R_COUNT] = {drawHeader, drawPatch, drawStatus, drawFooter};

static void drawMain(bool force) {
  for (int r = 0; r < R_COUNT; r++) {
    uint32_t sig = SIG[r]();
    if (!force && sig == regSig[r]) continue;
    regSig[r] = sig;
    spr.setClipRect(0, 0, 240, REG_H[r]);
    DRAW[r](spr);
    spr.clearClipRect();
    pushPart(REG_Y[r], REG_H[r]);
  }
}

// ------------------------------------------------------------
//  Menu
// ------------------------------------------------------------
static const uint16_t TIMEOUTS[] = {15, 30, 60, 120, 300, 600, 0};
static const uint8_t  BRIGHT[]   = {20, 40, 60, 80, 100};
// Dangerous items (format, power off) are below the line, under "Back"
enum MenuItem { M_TIMEOUT, M_BRIGHT, M_BUTTONS, M_ALERT, M_BEEP, M_DEBUG, M_LANG, M_POWER, M_UPDATE, M_SAVE, M_RELOAD,
                M_INFO, M_BACK, M_FORMAT, M_OFF, M_COUNT };
static constexpr int MENU_SEPARATOR = M_FORMAT;   // line above this item
static const uint8_t BEEP_LEVELS[] = {0, 25, 50, 75, 100};
static constexpr int MENU_VISIBLE = 9;   // more rows do not fit → the menu scrolls

static bool formatArmed() { return formatArmedMs && millis() - formatArmedMs < 5000; }

static void menuValue(int i, char* v, size_t n) {
  v[0] = 0;
  switch (i) {
    case M_TIMEOUT:
      if (!settings.displayTimeoutS) strlcpy(v, tr(Str::V_NEVER), n);
      else if (settings.displayTimeoutS < 60) snprintf(v, n, "%u s", settings.displayTimeoutS);
      else snprintf(v, n, "%u min", settings.displayTimeoutS / 60);
      break;
    case M_BRIGHT:  snprintf(v, n, "%u %%", settings.brightness); break;
    case M_BUTTONS: strlcpy(v, tr(settings.buttonsChangePatch ? Str::V_PATCH : Str::V_WAKE_ONLY), n); break;
    case M_ALERT:   strlcpy(v, tr(settings.wakeOnAlert ? Str::V_YES : Str::V_NO), n); break;
    case M_BEEP:
      if (!settings.beepVolume) strlcpy(v, tr(Str::V_OFF), n);
      else snprintf(v, n, "%u %%", settings.beepVolume);
      break;
    case M_DEBUG:
      snprintf(v, n, "%s%s", debugLabel(), (settings.debug & DBG_SD) && !app.sdPresent ? tr(Str::V_NO_SD) : "");
      break;
    case M_LANG:    strlcpy(v, tr(Str::V_LANG_NAME), n); break;
    case M_POWER:
      strlcpy(v, tr(settings.powerProfile == PWR_BATTERY ? Str::V_BATTERY :
                    settings.powerProfile == PWR_PERFORMANCE ? Str::V_PERF : Str::V_AUTO), n);
      break;
    case M_UPDATE:  if (otaInfo().available) snprintf(v, n, "v%s!", otaInfo().latest); break;
    case M_FORMAT:  if (formatArmed()) strlcpy(v, tr(Str::V_PWR_AGAIN), n); break;
    default: break;
  }
}

static const Str MENU_LABEL[M_COUNT] = {
  Str::M_TIMEOUT, Str::M_BRIGHT, Str::M_BUTTONS, Str::M_ALERT, Str::M_BEEP, Str::M_DEBUG,
  Str::M_LANG, Str::M_POWER, Str::M_UPDATE, Str::M_SAVE, Str::M_RELOAD, Str::M_INFO, Str::M_BACK,
  Str::M_FORMAT, Str::M_OFF,
};

// A list menu: title bar + scrolling items (label left, value right)
struct MenuView {
  const char* title;
  const char* hint;
  int  count;
  int  sel;
  int  separator;                                // line above this item (-1 = none)
  void (*label)(int i, char* out, size_t n);
  void (*value)(int i, char* out, size_t n);
  bool (*danger)(int i);                         // red item
};

static void drawMenuView(const MenuView& m) {
  lcd.startWrite();
  // title
  spr.setClipRect(0, 0, 240, 32);
  spr.fillScreen(C_ACCENT);
  spr.setFont(F_TITLE);
  spr.setTextColor(C_BG);
  spr.drawString(m.title, 10, 5);
  spr.setFont(F_SMALL);
  spr.drawString(m.hint, 232 - spr.textWidth(m.hint), 8);
  pushPart(0, 32);

  // visible window of items (scrolls with the selection), drawn 4 rows at a time
  // (the sprite is 92 px high → 4 rows of 22 px)
  const int rowH = 22;
  const int visible = min(MENU_VISIBLE, m.count);
  int top = max(0, min(m.sel - visible / 2, m.count - visible));
  for (int first = 0; first < visible; first += 4) {
    int rows = min(4, visible - first);
    spr.setClipRect(0, 0, 240, rows * rowH);
    spr.fillScreen(C_BG);
    for (int k = 0; k < rows; k++) {
      int i = top + first + k, y = k * rowH;
      bool sel = i == m.sel;
      bool red = m.danger && m.danger(i);
      if (sel) spr.fillRoundRect(4, y + 1, 232, rowH - 2, 5, C_CARD);
      if (sel) spr.fillRect(4, y + 3, 3, rowH - 6, C_ACCENT);
      spr.setFont(sel ? F_BOLD : F_SMALL);
      spr.setTextColor(red ? C_RED : (sel ? C_TEXT : C_DIM));
      char l[32];
      m.label(i, l, sizeof(l));
      spr.drawString(l, 14, y + 3);
      char v[24];
      m.value(i, v, sizeof(v));
      if (v[0]) {
        spr.setTextColor(red ? C_RED : (sel ? C_ACCENT : C_DIM));
        spr.drawString(v, 228 - spr.textWidth(v), y + 3);
      }
      if (i == m.separator) spr.fillRect(8, y, 224, 2, C_DIM);   // line above the dangerous items
    }
    pushPart(34 + first * rowH, rows * rowH);
  }
  int used = 34 + visible * rowH;
  if (used < 240) lcd.fillRect(0, used, 240, 240 - used, C_BG);
  // scroll indicator
  if (top > 0) lcd.fillTriangle(232, 36, 228, 42, 236, 42, C_DIM);
  if (top + visible < m.count) lcd.fillTriangle(232, 230, 228, 224, 236, 224, C_DIM);
  spr.clearClipRect();
  lcd.endWrite();
}

static void mainLabel(int i, char* o, size_t n) { strlcpy(o, tr(MENU_LABEL[i]), n); }
static bool mainDanger(int i) { return i == M_OFF || i == M_FORMAT; }

static void drawMenu() {
  MenuView m{tr(Str::MENU_TITLE), tr(Str::MENU_HINT), M_COUNT, menuSel, MENU_SEPARATOR,
             mainLabel, menuValue, mainDanger};
  drawMenuView(m);
  menuDirty = false;
}

// ------------------------------------------------------------
//  Update menu
// ------------------------------------------------------------
enum UpdItem { U_CHECK, U_INSTALL, U_ROLLBACK, U_MODE, U_BACK, U_COUNT };

static bool updIsArmed(int i) { return updArmed == i && millis() - updArmedMs < 5000; }

static void updLabel(int i, char* o, size_t n) {
  static const Str L[U_COUNT] = {Str::U_CHECK, Str::U_INSTALL, Str::U_ROLLBACK, Str::U_MODE, Str::M_BACK};
  strlcpy(o, tr(L[i]), n);
}

static void updValue(int i, char* v, size_t n) {
  const OtaInfo& o = otaInfo();
  v[0] = 0;
  switch (i) {
    case U_CHECK:
      if (o.state == OtaState::Checking) strlcpy(v, tr(Str::OTA_V_CHECKING), n);
      else if (o.result == Str::OTA_V_NEW) snprintf(v, n, "v%s %s", o.latest, tr(Str::OTA_V_NEW));
      else if (o.result == Str::OTA_E_HTTP && o.httpCode > 0) snprintf(v, n, "HTTP %d", o.httpCode);
      else if (o.result == Str::OTA_E_NET && o.detail[0]) strlcpy(v, o.detail, n);   // DNS / TCP / TLS -0x…
      else strlcpy(v, tr(o.result), n);
      break;
    case U_INSTALL:
      if (updIsArmed(i)) strlcpy(v, tr(Str::V_PWR_AGAIN), n);
      else if (o.available) snprintf(v, n, "v%s", o.latest);
      else strlcpy(v, tr(Str::V_NONE), n);
      break;
    case U_ROLLBACK:
      if (updIsArmed(i)) strlcpy(v, tr(Str::V_PWR_AGAIN), n);
      else if (o.prev[0]) snprintf(v, n, "v%s%s", o.prev, o.prevOnSd ? tr(Str::U_SD) : "");
      else strlcpy(v, tr(Str::V_NONE), n);
      break;
    case U_MODE:
      strlcpy(v, tr(settings.otaMode == OTA_OFF ? Str::V_OFF :
                    settings.otaMode == OTA_AUTO ? Str::V_AUTO : Str::V_NOTIFY), n);
      break;
    default: break;
  }
}

static bool updDanger(int i) { return updIsArmed(i); }

static uint32_t sigUpd() {
  const OtaInfo& o = otaInfo();
  uint32_t h = 7;
  h = mix(h, (uint32_t)o.state);
  h = mix(h, (uint32_t)o.result);
  h = mix(h, o.available);
  h = mix(h, o.progress);
  h = mix(h, o.httpCode);
  h = mixStr(h, o.detail);
  h = mixStr(h, o.latest);
  h = mixStr(h, o.prev);
  h = mix(h, updIsArmed(updArmed));
  h = mix(h, settings.otaMode);
  h = mix(h, updSel);
  h = mix(h, settings.language);
  return h;
}

static void drawUpdMenu() {
  char hint[16];
  snprintf(hint, sizeof(hint), "FW %s", FW_VERSION);
  MenuView m{tr(Str::UPD_TITLE), hint, U_COUNT, updSel, -1, updLabel, updValue, updDanger};
  drawMenuView(m);
  updSig = sigUpd();
}

static void showUpdMenu() {
  screen = Screen::UpdMenu;
  updArmed = -1;
  drawUpdMenu();
}

// Progress / result of an install or rollback
static void drawUpdating() {
  const OtaInfo& o = otaInfo();
  lcd.startWrite();
  lcd.fillScreen(C_BG);
  lcd.fillRect(0, 0, 240, 30, C_ACCENT);
  lcd.setFont(F_TITLE);
  lcd.setTextColor(C_BG);
  lcd.drawString(tr(Str::UPD_TITLE), 10, 4);
  lcd.setTextDatum(lgfx::top_center);

  bool failed = o.state == OtaState::Failed;
  Str title = failed ? Str::OTA_FAILED
            : o.state == OtaState::Done ? Str::OTA_DONE
            : o.state == OtaState::Flashing ? Str::OTA_FLASHING
            : o.state == OtaState::Checking ? Str::OTA_CHECKING
            : Str::OTA_DOWNLOADING;
  lcd.setFont(F_BOLD);
  lcd.setTextColor(failed ? C_RED : C_TEXT);
  lcd.drawString(tr(title), 120, 52);

  char ver[40];
  snprintf(ver, sizeof(ver), "v%s  ->  v%s", FW_VERSION, o.target[0] ? o.target : "?");
  lcd.setFont(F_SMALL);
  lcd.setTextColor(C_DIM);
  lcd.drawString(ver, 120, 80);

  if (failed) {
    char why[40];
    if (o.result == Str::OTA_E_HTTP && o.httpCode > 0) snprintf(why, sizeof(why), "%s (HTTP %d)", tr(o.result), o.httpCode);
    else strlcpy(why, tr(o.result), sizeof(why));
    lcd.setFont(F_BOLD);
    lcd.setTextColor(C_TEXT);
    lcd.drawString(why, 120, 130);
    if (o.result == Str::OTA_E_NET && o.detail[0]) {      // DNS / TLS -0x… / 1200/1554 kB
      lcd.setFont(F_SMALL);
      lcd.setTextColor(C_DIM);
      lcd.drawString(o.detail, 120, 162);
    }
    lcd.setFont(&fonts::Font2);
    lcd.setTextColor(C_DIM);
    lcd.drawString(tr(Str::AL_HINT), 120, 210);
  } else {
    // progress bar
    lcd.drawRoundRect(20, 118, 200, 22, 6, C_DIM);
    int w = 196 * o.progress / 100;
    if (w > 0) lcd.fillRoundRect(22, 120, w, 18, 5, o.state == OtaState::Done ? C_GREEN : C_ACCENT);
    char pct[8];
    snprintf(pct, sizeof(pct), "%u %%", o.progress);
    lcd.setFont(F_BOLD);
    lcd.setTextColor(C_TEXT);
    lcd.drawString(pct, 120, 150);
    lcd.setFont(&fonts::Font2);
    lcd.setTextColor(C_AMBER);
    lcd.drawString(tr(Str::OTA_KEEP_POWER), 120, 210);
  }
  lcd.setTextDatum(lgfx::top_left);
  lcd.endWrite();
  updSig = sigUpd();
}

// ------------------------------------------------------------
//  Info
// ------------------------------------------------------------
static void drawInfo() {
  char l[14][44];
  int n = 0;
  char up[16];
  fmtUptime(up, sizeof(up));
  snprintf(l[n++], 44, "FW %s  RAM %uk/%uk  PS %uk", FW_VERSION,           // free / largest block
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
  snprintf(l[n++], 44, "SSID: %s", app.ssid[0] ? app.ssid : "-");
  snprintf(l[n++], 44, "IP: %s  %d dBm", app.ip ? IPAddress(app.ip).toString().c_str() : "-", app.rssi);
  snprintf(l[n++], 44, "mDNS: %s.local", settings.hostname);
  snprintf(l[n++], 44, "RTP: %s :%u", settings.sessionName, settings.rtpPort);
  snprintf(l[n++], 44, "Mac: %s", settings.remoteIp ? IPAddress(settings.remoteIp).toString().c_str() : tr(Str::I_WAIT_CONNECT));
  char usb[32];
  fmtUsbDiag(usb, sizeof(usb));
  snprintf(l[n++], 44, "USB ch%u: %s", settings.zoomChannel, usb);
  snprintf(l[n++], 44, "MIDI in/out: %lu / %lu", (unsigned long)app.midiInCount, (unsigned long)app.midiOutCount);
  char eta[12];
  fmtEta(eta, sizeof(eta));
  if (app.charging) snprintf(l[n++], 44, "Bat: %.2f V %d%% %s", app.battV, app.battPct, tr(Str::CHARGING));
  else snprintf(l[n++], 44, "Bat: %.2f V %d%% %s %s", app.battV, app.battPct, eta,
                tr(app.battEtaMeasured ? Str::I_MEASURED : Str::I_ESTIMATE));
  snprintf(l[n++], 44, "%s: %s -> %s", tr(Str::I_POWER), tr(app.extPower ? Str::I_EXT : Str::V_BATTERY),
           tr(app.perfMode ? Str::V_PERF : Str::V_BATTERY));
  snprintf(l[n++], 44, "SD: %s", tr(app.sdStatus));
  snprintf(l[n++], 44, "#%lu  %s %s  %luMHz", (unsigned long)app.bootNo, tr(Str::I_UPTIME), up,
           (unsigned long)getCpuFrequencyMhz());
  char aud[24];
  fmtAudio(aud, sizeof(aud));
  if (boardAudioStatus() == AudioStatus::I2sError && boardAudioErrText()[0])
    snprintf(l[n++], 44, "I2S %u/0x%x %s", boardAudioErrStage(), boardAudioErr(), boardAudioErrText());
  else
    snprintf(l[n++], 44, "%s %u%%: %s", tr(Str::I_BEEP), settings.beepVolume, aud);

  lcd.startWrite();
  lcd.fillScreen(C_BG);
  lcd.fillRect(0, 0, 240, 30, C_ACCENT);
  lcd.setFont(F_TITLE);
  lcd.setTextColor(C_BG);
  lcd.drawString("INFO", 10, 4);
  lcd.setFont(&fonts::Font2);      // smaller font, so more rows fit
  for (int i = 0; i < n; i++) {
    lcd.setTextColor(i % 2 ? C_DIM : C_TEXT);
    lcd.drawString(l[i], 6, 34 + i * 15);
  }
  lcd.endWrite();
}

// ------------------------------------------------------------
//  Splash
// ------------------------------------------------------------
static void drawSplash() {
  lcd.fillScreen(TFT_BLACK);
  bool ok = false;
  if (sdMounted()) {   // custom splash from the SD card
    size_t len = 0;
    uint8_t* buf = sdReadAll("/splash.png", len, 120 * 1024);
    if (buf) {
      ok = lcd.drawPng(buf, len, 0, 0, 240, 240);
      free(buf);
    }
  }
  if (!ok) lcd.drawPng(splash_png_start, splash_png_end - splash_png_start, 0, 0, 240, 240);
  lcd.setFont(&fonts::Font2);
  lcd.setTextColor(0x8C71, TFT_BLACK);
  char v[48];
  snprintf(v, sizeof(v), "%s  v%s", SPLASH_TEXT, FW_VERSION);
  lcd.drawString(v, 120 - lcd.textWidth(v) / 2, 220);
}

// ============================================================
//  API
// ============================================================
void uiBegin() {
  ledcAttach(PIN_LCD_BL, 20000, 8);
  ledcWrite(PIN_LCD_BL, 0);
  lcd.init();
  lcd.setRotation(0);

  C_BG     = lcd.color565(8, 10, 14);
  C_CARD   = lcd.color565(30, 34, 44);
  C_LINE   = lcd.color565(40, 44, 54);
  C_TEXT   = lcd.color565(240, 242, 246);
  C_DIM    = lcd.color565(140, 148, 165);
  C_GREEN  = lcd.color565(46, 204, 113);
  C_AMBER  = lcd.color565(245, 166, 35);
  C_RED    = lcd.color565(231, 76, 60);
  C_ACCENT = lcd.color565(59, 167, 255);
  C_OFF    = lcd.color565(50, 54, 64);

  spr.setColorDepth(16);
  spr.createSprite(240, 92);
  spr.setTextWrap(false);
  spr.setTextDatum(lgfx::top_left);

  drawSplash();
  backlight(settings.brightness);
  awake = true;
  screen = Screen::Splash;
  lastInputMs = millis();
}

static void leaveMenu() {
  if (menuChanged) settingsSave();   // display off, brightness, buttons, alerts, language
  menuChanged = false;
}

static bool inMenu() { return screen == Screen::Menu || screen == Screen::Info || screen == Screen::UpdMenu; }

static void showMain() {
  if (inMenu()) leaveMenu();
  screen = Screen::Main;
  lcd.fillScreen(C_BG);
  drawMain(true);
}

// ------------------------------------------------------------
//  Full-screen alert
// ------------------------------------------------------------
static int currentAlert() {
  int best = -1;
  for (int i = 0; i < (int)Alert::Count; i++)
    if (alerts[i].active && (best < 0 || alerts[i].seq > alerts[best].seq)) best = i;
  return best;
}

static void drawAlarm(int i) {
  // texts per alert type, in the current language
  static const Str L1[] = {Str::AL_ZOOM_1, Str::AL_ABLETON_1, Str::AL_WIFI_1, Str::AL_BATT_1};
  static const Str L2[] = {Str::AL_ZOOM_2, Str::AL_ABLETON_2, Str::AL_WIFI_2, Str::AL_BATT_2};
  static const Str LD[] = {Str::AL_ZOOM_D, Str::AL_ABLETON_D, Str::AL_WIFI_D, Str::AL_BATT_LEFT};
  char detail[40];
  if ((Alert)i == Alert::Battery) {
    char pct[24];
    snprintf(pct, sizeof(pct), tr(Str::AL_BATT_LEFT), app.battPct < 0 ? 0 : app.battPct);
    if (app.battEtaMin >= 0)
      snprintf(detail, sizeof(detail), "%s (~%d:%02d)", pct, app.battEtaMin / 60, app.battEtaMin % 60);
    else strlcpy(detail, pct, sizeof(detail));
  } else {
    strlcpy(detail, tr(LD[i]), sizeof(detail));
  }
  const uint16_t bg = lcd.color565(200, 24, 24);
  screen = Screen::Alarm;
  lcd.startWrite();
  lcd.fillScreen(bg);
  // warning triangle with an exclamation mark
  lcd.fillTriangle(120, 14, 74, 92, 166, 92, C_TEXT);
  lcd.fillRoundRect(115, 38, 10, 32, 4, bg);
  lcd.fillCircle(120, 81, 6, bg);
  // title on two lines
  lcd.setFont(&fonts::FreeSansBold18pt7b);
  lcd.setTextColor(C_TEXT);
  lcd.setTextDatum(lgfx::top_center);
  lcd.drawString(tr(L1[i]), 120, 102);
  lcd.drawString(tr(L2[i]), 120, 138);
  // detail + hint
  lcd.setFont(F_BOLD);
  lcd.drawString(detail, 120, 182);
  lcd.setFont(&fonts::Font2);
  lcd.setTextColor(lcd.color565(255, 190, 190));
  lcd.drawString(tr(Str::AL_HINT), 120, 216);
  lcd.setTextDatum(lgfx::top_left);
  lcd.endWrite();
}

// After solving / closing: the next active alert, otherwise the main screen
static void showAlarmOrMain() {
  int i = currentAlert();
  if (i >= 0) drawAlarm(i);
  else showMain();
}

void uiAlert(Alert a) {
  AlertInfo& al = alerts[(int)a];
  al.active = true;
  al.seq = ++alertSeq;
  if (screen == Screen::Splash) return;          // shown after the splash
  if (screen == Screen::Updating) return;        // shown after the update screen
  if (!awake) {
    if (!settings.wakeOnAlert) return;           // shown after waking with a button
    lcd.wakeup();
    awake = true;
  } else if (inMenu()) {
    leaveMenu();
  }
  lastInputMs = millis();
  drawAlarm((int)a);
  backlight(settings.brightness);
}

void uiAlertClear(Alert a) {
  AlertInfo& al = alerts[(int)a];
  if (!al.active) return;
  al.active = false;
  if (awake && screen == Screen::Alarm) showAlarmOrMain();
}

// Green full-screen "ALL CONNECTED" with a check mark
static void drawReady() {
  const uint16_t bg = lcd.color565(20, 150, 60);
  screen = Screen::Ready;
  readyUntilMs = millis() + READY_SCREEN_MS;
  lcd.startWrite();
  lcd.fillScreen(bg);
  lcd.fillCircle(120, 52, 40, C_TEXT);
  lcd.drawWideLine(98, 53, 113, 68, 5, bg);
  lcd.drawWideLine(113, 68, 143, 37, 5, bg);
  lcd.setFont(&fonts::FreeSansBold18pt7b);
  lcd.setTextColor(C_TEXT);
  lcd.setTextDatum(lgfx::top_center);
  lcd.drawString(tr(Str::OK_1), 120, 102);
  lcd.drawString(tr(Str::OK_2), 120, 138);
  lcd.setFont(F_BOLD);
  lcd.drawString(tr(Str::OK_D), 120, 182);
  lcd.setFont(&fonts::Font2);
  lcd.setTextColor(lcd.color565(190, 255, 205));
  lcd.drawString("Wi-Fi  RTP-MIDI  USB HOST", 120, 216);
  lcd.setTextDatum(lgfx::top_left);
  lcd.endWrite();
}

void uiAllConnected() {
  if (screen == Screen::Splash) { readyPending = true; return; }   // shown after the splash
  if (currentAlert() >= 0) return;                                  // a red alert has priority
  if (inMenu() || screen == Screen::Message || screen == Screen::Updating) return;
  if (!awake) {
    if (!settings.wakeOnAlert) return;
    lcd.wakeup();
    awake = true;
  }
  lastInputMs = millis();
  drawReady();
  backlight(settings.brightness);
}

void uiSplashDone() {
  lastInputMs = millis();
  const bool stillOk = app.wifi == WifiState::Connected && app.rtpConnected && app.usb == UsbState::Ready;
  if (readyPending && stillOk && currentAlert() < 0) { readyPending = false; drawReady(); return; }
  readyPending = false;
  showAlarmOrMain();
}

void uiWake() {
  lastInputMs = millis();
  if (!awake) {
    lcd.wakeup();
    awake = true;
    screen = Screen::Main;
    showAlarmOrMain();          // draw first, then light up; an active alert has priority
    backlight(settings.brightness);
  } else if (screen == Screen::Main) {
    drawMain(false);
  }
}

void uiSleep() {
  if (screen == Screen::Updating) return;       // stays on during an update
  if (inMenu()) leaveMenu();
  backlight(0);
  lcd.sleep();                  // ST7789 SLPIN
  awake = false;
  screen = Screen::Main;
}

bool uiAwake() { return awake; }

void uiMessage(Str titleId, Str textId) {
  const char* title = tr(titleId);
  const char* text = tr(textId);
  if (!awake) { lcd.wakeup(); awake = true; }
  screen = Screen::Message;
  lcd.fillScreen(C_BG);
  lcd.setFont(F_TITLE);
  lcd.setTextColor(C_TEXT);
  lcd.drawString(title, 120 - lcd.textWidth(title) / 2, 90);
  lcd.setFont(F_SMALL);
  lcd.setTextColor(C_DIM);
  lcd.drawString(text, 120 - lcd.textWidth(text) / 2, 125);
  backlight(settings.brightness);
  lastInputMs = millis();
}

void uiLoop() {
  if (!awake) return;
  uint32_t now = millis();

  // an update in progress keeps the display on
  if (screen == Screen::Updating) lastInputMs = now;
  // menu / info return to the main screen after 20 s of inactivity
  if (inMenu() && now - lastInputMs > 20000) {
    showMain();
  }
  if (screen != Screen::Splash && settings.displayTimeoutS &&
      now - lastInputMs > settings.displayTimeoutS * 1000UL) {
    uiSleep();
    return;
  }

  if (screen == Screen::Ready && (int32_t)(now - readyUntilMs) >= 0) showAlarmOrMain();

  if (now - lastDrawMs < 40) return;   // max ~25 fps
  lastDrawMs = now;
  if (screen == Screen::Main) drawMain(false);
  else if (screen == Screen::UpdMenu || screen == Screen::Updating) {
    if (updArmed >= 0 && !updIsArmed(updArmed)) updArmed = -1;   // confirmation expired
    if (sigUpd() != updSig) {
      if (screen == Screen::UpdMenu) drawUpdMenu();
      else drawUpdating();
    }
  }
  else if (screen == Screen::Menu) {
    if (formatArmedMs && !formatArmed()) { formatArmedMs = 0; menuDirty = true; }   // confirmation expired
    if (menuDirty) drawMenu();
  }
}

UiAction uiButton(BoardButton b) {
  if (b == BTN_NONE) return UiAction::None;
  if (b == BTN_POWEROFF) return UiAction::PowerOff;
  if (!awake) { uiWake(); return UiAction::None; }   // the first press only wakes
  lastInputMs = millis();

  switch (screen) {
    case Screen::Main:
      if (b == BTN_MENU) {
        screen = Screen::Menu;
        menuSel = 0;
        menuChanged = false;
        drawMenu();
        return UiAction::None;
      }
      if (!settings.buttonsChangePatch) return UiAction::None;
      if (b == BTN_BOTH) {                  // + and − together: PATCH → BANK → SUB → PATCH
        app.editField = (app.editField + 1) % 3;
        drawMain(false);
        return UiAction::None;
      }
      return b == BTN_NEXT ? UiAction::PatchNext : UiAction::PatchPrev;

    case Screen::Info:
      if (b == BTN_BOTH) { showMain(); return UiAction::None; }   // + and − together = leave the menu
      screen = Screen::Menu;
      drawMenu();
      return UiAction::None;

    case Screen::Menu: {
      if (b == BTN_BOTH) { showMain(); return UiAction::None; }   // + and − together = Back
      if (b == BTN_NEXT) { menuSel = (menuSel + 1) % M_COUNT; formatArmedMs = 0; menuDirty = true; return UiAction::None; }
      if (b == BTN_PREV) { menuSel = (menuSel + M_COUNT - 1) % M_COUNT; formatArmedMs = 0; menuDirty = true; return UiAction::None; }
      menuDirty = true;
      switch (menuSel) {
        case M_TIMEOUT: {
          size_t i = 0, n = sizeof(TIMEOUTS) / sizeof(TIMEOUTS[0]);
          while (i < n && TIMEOUTS[i] != settings.displayTimeoutS) i++;
          settings.displayTimeoutS = TIMEOUTS[(i + 1) % n];
          menuChanged = true;
          break;
        }
        case M_BRIGHT: {
          size_t i = 0, n = sizeof(BRIGHT);
          while (i < n && BRIGHT[i] < settings.brightness) i++;
          settings.brightness = BRIGHT[(i + 1) % n];
          backlight(settings.brightness);
          menuChanged = true;
          break;
        }
        case M_BUTTONS: settings.buttonsChangePatch = !settings.buttonsChangePatch; menuChanged = true; break;
        case M_ALERT:   settings.wakeOnAlert = !settings.wakeOnAlert; menuChanged = true; break;
        case M_BEEP: {
          size_t i = 0, n = sizeof(BEEP_LEVELS);
          while (i < n && BEEP_LEVELS[i] < settings.beepVolume) i++;
          settings.beepVolume = BEEP_LEVELS[(i + 1) % n];
          menuChanged = true;
          static const uint16_t f[] = {1320}, d[] = {90};   // sample of the new volume (patch tone)
          boardBeep(f, d, 1, settings.beepVolume);
          break;
        }
        case M_DEBUG:   settings.debug = (settings.debug + 1) % 4; menuChanged = true; break;   // off → SD → UDP → SD+UDP
        case M_LANG:    settings.language = (settings.language + 1) % LANG_COUNT; menuChanged = true; break;
        case M_POWER:   settings.powerProfile = (settings.powerProfile + 1) % 3; menuChanged = true; break;   // auto → battery → performance
        case M_SAVE:    uiMessage(Str::MSG_CONFIG, Str::MSG_SAVING); return UiAction::SaveSd;
        case M_RELOAD:  uiMessage(Str::MSG_CONFIG, Str::MSG_LOADING); return UiAction::ReloadSd;
        case M_FORMAT:
          if (!formatArmed()) { formatArmedMs = millis(); return UiAction::None; }   // 1st press
          formatArmedMs = 0;
          uiMessage(Str::MSG_FORMATTING, Str::MSG_KEEP_CARD);
          return UiAction::FormatSd;
        case M_INFO:    screen = Screen::Info; drawInfo(); return UiAction::None;
        case M_UPDATE:  updSel = 0; showUpdMenu(); return UiAction::None;
        case M_OFF:     return UiAction::PowerOff;
        case M_BACK:    showMain(); return UiAction::None;
      }
      // debug / language / power → main.cpp stores it and applies it right away
      return menuSel == M_DEBUG || menuSel == M_LANG || menuSel == M_POWER ? UiAction::SettingsChanged : UiAction::None;
    }

    case Screen::Message:
    case Screen::Ready:
      showAlarmOrMain();
      return UiAction::None;

    case Screen::UpdMenu: {
      auto backToMenu = [&]() {
        screen = Screen::Menu;
        menuSel = M_UPDATE;
        drawMenu();
      };
      if (b == BTN_BOTH) { backToMenu(); return UiAction::None; }
      if (b == BTN_NEXT) { updSel = (updSel + 1) % U_COUNT; updArmed = -1; drawUpdMenu(); return UiAction::None; }
      if (b == BTN_PREV) { updSel = (updSel + U_COUNT - 1) % U_COUNT; updArmed = -1; drawUpdMenu(); return UiAction::None; }
      const OtaInfo& o = otaInfo();
      switch (updSel) {
        case U_CHECK:
          if (o.state == OtaState::Checking) return UiAction::None;
          return UiAction::OtaCheck;
        case U_INSTALL:
        case U_ROLLBACK: {
          bool possible = updSel == U_INSTALL ? o.available : o.prev[0] != 0;
          if (!possible) return UiAction::None;
          if (!updIsArmed(updSel)) { updArmed = updSel; updArmedMs = millis(); drawUpdMenu(); return UiAction::None; }
          updArmed = -1;
          screen = Screen::Updating;
          updSig = 0;                       // draw on the next uiLoop
          return updSel == U_INSTALL ? UiAction::OtaInstall : UiAction::OtaRollback;
        }
        case U_MODE:
          settings.otaMode = (settings.otaMode + 1) % 3;   // notify → auto → off → notify
          menuChanged = true;
          drawUpdMenu();
          return UiAction::SettingsChanged;
        case U_BACK:
          backToMenu();
          return UiAction::None;
      }
      return UiAction::None;
    }

    case Screen::Updating: {
      OtaState st = otaInfo().state;
      if (st == OtaState::Failed || st == OtaState::Idle) showUpdMenu();   // close the result
      return UiAction::None;
    }

    case Screen::Alarm: {        // a button closes the shown alert
      int i = currentAlert();
      if (i >= 0) alerts[i].active = false;
      showAlarmOrMain();
      return UiAction::None;
    }

    default:
      return UiAction::None;
  }
}

