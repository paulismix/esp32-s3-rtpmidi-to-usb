// ============================================================
//  app_state.h  —  application state (filled by main.cpp, read by the GUI)
//
//  Status values are stored as codes, not text, so the GUI can show them
//  in the selected language.
// ============================================================
#pragma once
#include <Arduino.h>
#include "lang.h"

enum class WifiState : uint8_t { Off, Connecting, Connected };
enum class UsbState  : uint8_t { None, NoMidi, Ready };

// Result of the USB-MIDI interface setup (see ZoomUSB in main.cpp)
enum class UsbDiag : uint8_t { None, Ok, AllocErr, NoMidi, NoOut, ClaimErr };

struct AppState {
  // Wi-Fi
  WifiState wifi = WifiState::Off;
  char      ssid[33] = "";
  uint32_t  ip = 0;
  int8_t    rssi = 0;

  // RTP-MIDI (Ableton)
  bool      rtpConnected = false;
  char      rtpPeer[25] = "";

  // USB (Zoom)
  UsbState  usb = UsbState::None;
  uint16_t  usbVid = 0, usbPid = 0;
  UsbDiag   usbDiag = UsbDiag::None;
  uint8_t   usbInEp = 0, usbOutEp = 0;   // endpoint addresses (usbDiag Ok / AllocErr)
  int       usbErr = 0;                  // esp_err_t (usbDiag ClaimErr)

  // MIDI
  int       program = -1;       // last PC (-1 = none yet)
  int       bankMsb = -1;       // CC0
  int       bankLsb = -1;       // CC32
  uint8_t   editField = 0;      // what the buttons −/+ change: 0 = patch, 1 = bank, 2 = sub
  uint32_t  midiInCount = 0;    // messages from Ableton
  uint32_t  midiOutCount = 0;   // messages sent to the Zoom
  uint32_t  lastMidiInMs = 0;
  uint32_t  lastMidiOutMs = 0;

  // Battery
  float     battV = 0;
  int       battPct = -1;
  float     battPctF = -1;        // finer % for the time estimate
  bool      charging = false;
  bool      extPower = false;     // external power: USB device connected or charging
  bool      perfMode = false;     // performance mode active (Wi-Fi power save off, higher TX)
  int       battEtaMin = -1;      // remaining time estimate in minutes (-1 = unknown / charging)
  bool      battEtaMeasured = false;   // true = from the measured drop, false = from capacity and current

  // SD / settings
  bool      sdPresent = false;
  Str       sdStatus = Str::SD_NONE;
  uint32_t  bootNo = 0;
};

extern AppState app;
