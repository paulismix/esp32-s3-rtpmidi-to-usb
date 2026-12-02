// ============================================================
//  ui.h  —  display and button handling (GUI in ui_waveshare154.cpp)
//  All texts are shown in the selected language (lang.h).
// ============================================================
#pragma once
#include "board.h"
#include "lang.h"

// What main.cpp should do after a button press
enum class UiAction : uint8_t {
  None,
  PatchNext,
  PatchPrev,
  PowerOff,
  ReloadSd,          // menu: read config.ini again
  SaveSd,            // menu: save the current settings as config.ini
  FormatSd,          // menu: format the SD card and save the settings to it
  SettingsChanged,   // menu: a setting changed (store to NVS, apply)
  OtaCheck,          // update menu: check GitHub now
  OtaInstall,        // update menu: install the available version
  OtaRollback,       // update menu: back to the previous version
};

// Display init + splash screen (stays until uiSplashDone()).
void     uiBegin();
// End of splash → main screen (the display then turns off after the timeout).
void     uiSplashDone();
// Display housekeeping (redraw changes, turn off). Call from loop().
void     uiLoop();
// Button press. A dark display only wakes up.
UiAction uiButton(BoardButton b);
// Wake the display (and redraw the state).
void     uiWake();

// Full-screen alert (red background). Stays until the problem is solved (uiAlertClear)
// or the user closes it with a button. Several alerts → the newest one is shown.
// The texts follow the alert type and the GUI language; the battery alert shows the
// current battery state. A dark display is woken only with settings.wakeOnAlert.
enum class Alert : uint8_t { Zoom, Ableton, Wifi, Battery, Count };
void     uiAlert(Alert a);
void     uiAlertClear(Alert a);
// Green full-screen "ALL CONNECTED" with a check mark, for READY_SCREEN_MS (or until a button).
// Call when Wi-Fi, RTP-MIDI and USB HOST have all become OK. Red alerts have priority; it does
// not interrupt the menu. A dark display is woken only with settings.wakeOnAlert.
void     uiAllConnected();
// Short full-screen message (e.g. "Powering off...").
void     uiMessage(Str title, Str text);
// Turn the display off now.
void     uiSleep();
bool     uiAwake();
