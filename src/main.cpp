// ============================================================
//  esp32-s3-rtpmidi-to-usb  —  Ableton (RTP-MIDI over Wi-Fi) → USB-MIDI device (Zoom G5n), on battery
//
//  Ableton Live ── Wi-Fi / RTP-MIDI ──►  ESP32-S3  ── USB host (USB-MIDI) ──►  Zoom G5n
//
//  Forwards only Program Change and Bank Select (CC0/CC32). Nothing else
//  (no MIDI Clock, MTC, BPM, notes) – to save battery.
//
//  Board: Waveshare ESP32-S3-LCD-1.54 (see board.h, platformio.ini)
//  Settings: config.h (defaults) → NVS → /config.ini on SD (when changed)
//
//  Libraries:
//    - Arduino-AppleMIDI-Library (lathoub) → RTP-MIDI over Wi-Fi
//    - MIDI Library (FortySevenEffects)    → callbacks
//    - ESP32_Host_MIDI (sauloverissimo)    → USB host to the Zoom
// ============================================================

#include <Arduino.h>
#include "board.h"
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <stdarg.h>

#include <AppleMIDI.h>            // RTP-MIDI over Wi-Fi (APPLEMIDI_INITIATOR in platformio.ini)
#include <ESP32_Host_MIDI.h>     // USB host hub
#include <USBConnection.h>       // USB host transport

#include "config.h"
#include "settings.h"
#include "storage.h"
#include "app_state.h"
#include "ui.h"
#include "ota.h"

AppState app;

// SD sync result → GUI string
static Str sdSyncStr(SdSync r) {
  switch (r) {
    case SdSync::NoCard:    return Str::SD_NO_CARD;
    case SdSync::NoFile:    return Str::SD_CREATED;
    case SdSync::Unchanged: return Str::SD_UNCHANGED;
    case SdSync::Loaded:    return Str::SD_LOADED;
  }
  return Str::SD_NONE;
}

// splash.png embedded in the firmware (written to the SD card after a format)
extern const uint8_t splash_png_start[] asm("_binary_splash_png_start");
extern const uint8_t splash_png_end[]   asm("_binary_splash_png_end");

// ------------------------------------------------------------
//  RTP-MIDI session  (creates the global objects `MIDI` and `AppleMIDI`)
//  Name and port are overridden from the settings before MIDI.begin().
// ------------------------------------------------------------
APPLEMIDI_CREATE_INSTANCE(WiFiUDP, MIDI, SESSION_NAME, DEFAULT_CONTROL_PORT);

// ------------------------------------------------------------
//  USB host (Zoom) – extended with VID/PID and own MIDI interface setup
// ------------------------------------------------------------
class ZoomUSB : public USBConnection {
public:
  volatile uint16_t vid = 0, pid = 0;
  volatile bool     hasMidiIf = false;    // does the device have an Audio/MIDI Streaming interface?
  volatile bool     diagNew = false;      // new diagnostics to log (written on core 0)
  char              diag[48] = "";        // what was found: interface, IN/OUT endpoints, errors (log)
  volatile UsbDiag  diagCode = UsbDiag::None;   // the same as a code (GUI)
  volatile uint8_t  diagIn = 0, diagOut = 0;    // endpoint addresses
  volatile int      diagErr = 0;                // esp_err_t of a failed claim
  volatile int      lastOutStatus = -1;   // usb_transfer_status_t of the last OUT transfer
  volatile uint32_t outSubmitMs = 0;      // when the last OUT transfer was submitted

  char              teardownMsg[64] = "";  // result of the disconnect cleanup (log)
  volatile bool     teardownNew = false;

  bool hasOut() const { return _outTransfer != nullptr; }

  // Finish a disconnect that could not be cleaned up inside the USB event callback
  // (an endpoint still had a transfer in flight). Called from loop().
  void serviceTeardown() {
    if (!_pend.dev) return;
    uint32_t now = millis();
    if (_pend.releasedMs == 0) {
      if (now - _pend.lastTryMs < 50) return;
      _pend.lastTryMs = now;
      esp_err_t e = usb_host_interface_release(clientHandle, _pend.dev, _pend.ifNum);
      if (e != ESP_OK && e != ESP_ERR_NOT_FOUND) {
        if (++_pend.tries < 100) return;           // keep trying for ~5 s
        snprintf(teardownMsg, sizeof(teardownMsg), "release failed: %s - giving up", esp_err_to_name(e));
        teardownNew = true;
      }
      _pend.releasedMs = now ? now : 1;
      return;
    }
    // the last transfer callback may still be returning on core 0 → free a moment later
    if (now - _pend.releasedMs < 100) return;
    usb_host_transfer_free(_pend.in);
    usb_host_transfer_free(_pend.out);
    esp_err_t e = usb_host_device_close(clientHandle, _pend.dev);
    snprintf(teardownMsg, sizeof(teardownMsg), "device closed late (%d tries): %s", _pend.tries, esp_err_to_name(e));
    teardownNew = true;
    _pend = Pending{};
  }
  bool outBusy() const { return _outTransferBusy; }

  bool send(const uint8_t* data, size_t len) {
    if (!sendMidiMessage(data, len)) return false;
    outSubmitMs = millis();
    return true;
  }

protected:
  // Own descriptor parsing instead of the library's: when the claim fails, the library
  // falls back to an IN-only endpoint (isReady=true but no OUT → nothing can be sent)
  // and looks for OUT only in the same alt setting as IN. Here all MIDI Streaming
  // interfaces (class 1 / subclass 3, every alt setting) are scanned and the first one
  // with an OUT endpoint is used (we send to the Zoom; receiving is secondary).
  struct Cand { uint8_t ifNum, alt; uint8_t inEp, outEp; uint16_t inMps, outMps; uint8_t inAttr, outAttr, inIval; };

  void _processConfig(const usb_config_desc_t* config_desc) override {
    const usb_device_desc_t* dev;
    if (usb_host_get_device_descriptor(deviceHandle, &dev) == ESP_OK) {
      vid = dev->idVendor;
      pid = dev->idProduct;
    }
    const uint8_t* p = (const uint8_t*)config_desc;
    uint16_t total = config_desc->wTotalLength;

    Cand cands[6];
    int nc = 0;
    Cand* cur = nullptr;
    for (uint16_t i = 0; i + 1 < total && p[i] >= 2 && i + p[i] <= total; i += p[i]) {
      uint8_t len = p[i], type = p[i + 1];
      if (type == 0x04 && len >= 9) {                       // Interface
        cur = nullptr;
        if (p[i + 5] == 0x01 && p[i + 6] == 0x03 && nc < 6) {
          cur = &cands[nc++];
          *cur = Cand{p[i + 2], p[i + 3], 0, 0, 0, 0, 0, 0, 0};
        }
      } else if (type == 0x05 && len >= 7 && cur) {         // Endpoint
        uint8_t ep = p[i + 2], attr = p[i + 3] & 0x03;
        uint16_t mps = (p[i + 4] | (p[i + 5] << 8)) & 0x7FF;
        if (attr != 0x02 && attr != 0x03) continue;         // bulk / interrupt only
        if (mps == 0 || mps > 64) mps = 64;                  // S3 = full-speed
        if (ep & 0x80) { if (!cur->inEp)  { cur->inEp = ep;  cur->inMps = mps;  cur->inAttr = attr; cur->inIval = p[i + 6]; } }
        else           { if (!cur->outEp) { cur->outEp = ep; cur->outMps = mps; cur->outAttr = attr; } }
      }
    }
    hasMidiIf = nc > 0;

    // order: interfaces with IN and OUT first, then OUT only
    int order[6], no = 0;
    for (int k = 0; k < nc; k++) if (cands[k].outEp && cands[k].inEp)  order[no++] = k;
    for (int k = 0; k < nc; k++) if (cands[k].outEp && !cands[k].inEp) order[no++] = k;

    esp_err_t lastErr = ESP_OK;
    for (int o = 0; o < no; o++) {
      Cand& c = cands[order[o]];
      lastErr = usb_host_interface_claim(clientHandle, deviceHandle, c.ifNum, c.alt);
      if (lastErr != ESP_OK) continue;
      _claimed = true;
      _claimedIf = c.ifNum;
      _claimedIn = c.inEp;
      _claimedOut = c.outEp;

      if (usb_host_transfer_alloc(c.outMps, 0, &_outTransfer) != ESP_OK) { _outTransfer = nullptr; }
      if (_outTransfer) {
        _outTransfer->device_handle = deviceHandle;
        _outTransfer->bEndpointAddress = c.outEp;
        _outTransfer->callback = _onOutDone;
        _outTransfer->context = this;
        _outTransfer->num_bytes = 4;
      }
      if (c.inEp && usb_host_transfer_alloc(c.inMps, 0, &midiTransfer) == ESP_OK) {
        midiTransfer->device_handle = deviceHandle;
        midiTransfer->bEndpointAddress = c.inEp;
        midiTransfer->callback = _onReceive;
        midiTransfer->context = this;
        midiTransfer->num_bytes = c.inMps;
        interval = c.inIval ? c.inIval : 1;
      } else {
        midiTransfer = nullptr;
      }
      _outTransferBusy = false;
      isReady = _outTransfer != nullptr;
      snprintf(diag, sizeof(diag), "if%u alt%u IN %02X/%u%s OUT %02X/%u%s %s",
               c.ifNum, c.alt, c.inEp, c.inMps, c.inAttr == 3 ? "i" : "b",
               c.outEp, c.outMps, c.outAttr == 3 ? "i" : "b", isReady ? "OK" : "alloc error");
      diagIn = c.inEp;
      diagOut = c.outEp;
      diagCode = isReady ? UsbDiag::Ok : UsbDiag::AllocErr;
      diagNew = true;
      return;
    }
    isReady = false;
    if (!nc)      { snprintf(diag, sizeof(diag), "no MIDI interface"); diagCode = UsbDiag::NoMidi; }
    else if (!no) { snprintf(diag, sizeof(diag), "MIDI interface (%d) without OUT endpoint", nc); diagCode = UsbDiag::NoOut; }
    else          { snprintf(diag, sizeof(diag), "claim failed: %s (0x%x)", esp_err_to_name(lastErr), lastErr);
                    diagErr = lastErr; diagCode = UsbDiag::ClaimErr; }
    diagNew = true;
  }

  static void _onOutDone(usb_transfer_t* t) {
    ZoomUSB* self = static_cast<ZoomUSB*>(t->context);
    self->lastOutStatus = t->status;
    self->_outTransferBusy = false;
  }

  // The library frees the transfers and closes the device after this, but it never releases
  // the claimed interface → usb_host_device_close() fails, the device is never freed and the
  // port does not enumerate the next device (replug needed a reboot). Release it here.
  void _onDeviceGone() override {
    isReady = false;                       // no more IN resubmits
    if (_claimed) {
      _claimed = false;
      for (uint8_t ep : {_claimedIn, _claimedOut}) {
        if (!ep) continue;
        usb_host_endpoint_halt(deviceHandle, ep);    // errors ignored: usually halted already
        usb_host_endpoint_flush(deviceHandle, ep);
      }
      esp_err_t e = usb_host_interface_release(clientHandle, deviceHandle, _claimedIf);
      if (e == ESP_OK) {
        snprintf(teardownMsg, sizeof(teardownMsg), "interface %u released", _claimedIf);
      } else {
        // a transfer is still in flight → finish in serviceTeardown(); the library must not
        // free in-flight transfers, so take them over (its device_close then fails harmlessly)
        _pend = Pending{deviceHandle, midiTransfer, _outTransfer, _claimedIf, 0, 0, 0};
        midiTransfer = nullptr;
        _outTransfer = nullptr;
        snprintf(teardownMsg, sizeof(teardownMsg), "release deferred: %s", esp_err_to_name(e));
      }
      teardownNew = true;
    }
    vid = pid = 0;
    hasMidiIf = false;
    diag[0] = 0;
    diagCode = UsbDiag::None;
    lastOutStatus = -1;
  }

private:
  bool    _claimed = false;
  uint8_t _claimedIf = 0, _claimedIn = 0, _claimedOut = 0;
  struct Pending {
    usb_device_handle_t dev = nullptr;
    usb_transfer_t*     in = nullptr;
    usb_transfer_t*     out = nullptr;
    uint8_t             ifNum = 0;
    int                 tries = 0;
    uint32_t            lastTryMs = 0, releasedMs = 0;
  } _pend;
};

static ZoomUSB usbHost;

// ------------------------------------------------------------
//  Output queue to the Zoom
//  USBConnection handles only one OUT transfer at a time (the next send returns false),
//  but Bank Select + Program Change arrive right after each other → queue them.
// ------------------------------------------------------------
struct OutMsg { uint8_t data[3]; uint8_t len; };
static OutMsg   outQueue[16];
static uint8_t  outHead = 0, outTail = 0;   // filled only from loop() (MIDI.read callbacks)
static uint32_t outRetryMs = 0;

static void zoomSend(uint8_t status, uint8_t d1, int d2 = -1) {
  uint8_t next = (outHead + 1) % 16;
  if (next == outTail) return;              // full → drop
  OutMsg& m = outQueue[outHead];
  m.data[0] = status | ((settings.zoomChannel - 1) & 0x0F);
  m.data[1] = d1 & 0x7F;
  m.data[2] = d2 < 0 ? 0 : (d2 & 0x7F);
  m.len = d2 < 0 ? 2 : 3;
  outHead = next;
}

static void logf(const char* fmt, ...);
static bool rtpHold = false;            // RTP session closed for a firmware update (closeRtpForUpdate)
static void otaLog(const char* line) { logf("%s", line); }

static void drainOutQueue() {
  static int  lastStatusLogged = 0;      // USB_TRANSFER_STATUS_COMPLETED
  static bool failLogged = false;
  int st = usbHost.lastOutStatus;
  if (st > 0 && st != lastStatusLogged) {
    logf("[USB] OUT transfer ended with status %d (0=OK, 1=error, 2=timeout, 3=cancelled, 4=stall, 5=no device, 6=overflow)", st);
  }
  if (st >= 0) lastStatusLogged = st;

  while (outTail != outHead) {
    if (!usbHost.isConnected()) {        // no Zoom → drop
      logf("[USB] Zoom not ready (%s) - dropping %d messages",
           usbHost.diag[0] ? usbHost.diag : "not connected", (outHead - outTail + 16) % 16);
      outTail = outHead;
      return;
    }
    OutMsg& m = outQueue[outTail];
    if (!usbHost.send(m.data, m.len)) {
      if (outRetryMs == 0) outRetryMs = millis();
      if (millis() - outRetryMs > 500) {
        if (!failLogged) {
          logf("[USB] Send failed: OUT=%s busy=%d last status=%d %s",
               usbHost.hasOut() ? "yes" : "NO", usbHost.outBusy(), usbHost.lastOutStatus,
               usbHost.getLastError().c_str());
          failLogged = true;
        }
        outTail = (outTail + 1) % 16; outRetryMs = 0;
      }
      return;                               // OUT transfer still running → next time
    }
    failLogged = false;
    outTail = (outTail + 1) % 16;
    outRetryMs = 0;
    app.midiOutCount++;
    app.lastMidiOutMs = millis();
  }
}

// ------------------------------------------------------------
//  State
// ------------------------------------------------------------
static bool     midiStarted    = false;
static uint32_t splashUntil    = 0;
static uint32_t lastBattMs     = 0;
static uint32_t lastBattLogMs  = 0;
static uint32_t lastInviteMs   = 0;
static int      battAlertLevel = 100;  // last reported low-battery threshold

// Beep: every change (patch, bank, sub) = one beep, one tone. For a clip Ableton sends
// CC0 + CC32 + PC right after each other → merged into a single beep.
static constexpr uint8_t BEEP_PATCH = 1, BEEP_BANK = 2;
static uint8_t  beepPending = 0;
static uint32_t beepAtMs = 0;

// Wi-Fi: alternating between the main and the backup network
static bool     wifiUseSecond  = false;
static uint32_t wifiAttemptMs  = 0;
static bool     wifiWasUp      = false;
static constexpr uint32_t WIFI_ATTEMPT_MS = 15000;

// ------------------------------------------------------------
//  Log: Serial (UART0) + depending on `debug`: UDP broadcast and/or SD
//  The native USB port is taken by the Zoom.
// ------------------------------------------------------------
static WiFiUDP logUdp;

static void logf(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.println(buf);
  if (settings.debug & DBG_SD) sdLogLine(buf);
  if ((settings.debug & DBG_UDP) && settings.logUdpPort && WiFi.isConnected()) {
    logUdp.beginPacket(IPAddress(255, 255, 255, 255), settings.logUdpPort);
    logUdp.printf("[%lu] %s\n", (unsigned long)(millis() / 1000), buf);
    logUdp.endPacket();
  }
}

static void alert(Alert a) {
  static const char* const NAME[] = {"Zoom disconnected", "Ableton disconnected", "Wi-Fi lost", "low battery"};
  logf("[ALERT] %s", NAME[(int)a]);
  uiAlert(a);
}

// ------------------------------------------------------------
//  Battery (smoothed reading every 2 s)
// ------------------------------------------------------------
static void updateBattery(bool force = false) {
  if (!force && millis() - lastBattMs < 2000) return;
  lastBattMs = millis();
  float v = boardBatteryVoltage();
  if (v > 0.5f) app.battV = (app.battV < 0.5f || force) ? v : app.battV * 0.8f + v * 0.2f;
  app.battPctF = boardBatteryPercent(app.battV);
  app.battPct  = app.battPctF < 0 ? -1 : (int)(app.battPctF + 0.5f);
  app.charging = boardIsCharging();

  // low-battery alert (10 % and 5 %), once per threshold
  if (app.charging || app.battPct < 0 || app.battPct > 15) uiAlertClear(Alert::Battery);
  if (app.charging || app.battPct < 0) { battAlertLevel = 100; return; }
  for (int lvl : {10, 5}) {
    if (app.battPct <= lvl && battAlertLevel > lvl) {
      battAlertLevel = lvl;
      alert(Alert::Battery);
    }
  }
}

// ------------------------------------------------------------
//  Remaining battery time estimate
//  1 % sample per minute, linear regression over the last 30 min.
//  Until there are at least 15 min of data and a drop ≥ 1 %, estimate from capacity and current (config.h).
// ------------------------------------------------------------
static constexpr int ETA_SAMPLES = 31;
static float    etaPct[ETA_SAMPLES];
static float    etaT[ETA_SAMPLES];        // minutes since boot
static int      etaCount = 0, etaHead = 0;
static uint32_t lastEtaMs = 0;

static void updateEta() {
  if (app.charging || app.battPctF < 0) {  // charging → start measuring again
    etaCount = etaHead = 0;
    app.battEtaMin = -1;
    app.battEtaMeasured = false;
    return;
  }
  uint32_t now = millis();
  if (etaCount && now - lastEtaMs < 60000) return;
  lastEtaMs = now;
  etaPct[etaHead] = app.battPctF;
  etaT[etaHead] = now / 60000.0f;
  etaHead = (etaHead + 1) % ETA_SAMPLES;
  if (etaCount < ETA_SAMPLES) etaCount++;

  // default estimate from capacity and average current
  float eta = app.battPctF / 100.0f * BATTERY_MAH / EST_CURRENT_MA * 60.0f;
  bool measured = false;

  int first = (etaHead - etaCount + ETA_SAMPLES) % ETA_SAMPLES;
  int last  = (etaHead - 1 + ETA_SAMPLES) % ETA_SAMPLES;
  float span = etaT[last] - etaT[first];
  if (span >= 15.0f && etaPct[first] - etaPct[last] >= 1.0f) {
    float mt = 0, mp = 0;
    for (int i = 0; i < etaCount; i++) {
      int k = (first + i) % ETA_SAMPLES;
      mt += etaT[k]; mp += etaPct[k];
    }
    mt /= etaCount; mp /= etaCount;
    float num = 0, den = 0;
    for (int i = 0; i < etaCount; i++) {
      int k = (first + i) % ETA_SAMPLES;
      num += (etaT[k] - mt) * (etaPct[k] - mp);
      den += (etaT[k] - mt) * (etaT[k] - mt);
    }
    float slope = den > 0 ? num / den : 0;   // %/min (negative = discharging)
    if (slope < -0.005f) {
      eta = app.battPctF / -slope;
      measured = true;
    }
  }
  app.battEtaMin = (int)constrain(eta, 0.0f, 99.0f * 60);
  app.battEtaMeasured = measured;
}

static void logBattery() {
  logf("BATT %.3f V  %d %%  %s  eta=%d min (%s)  rtp=%d usb=%d rssi=%d",
       app.battV, app.battPct, app.charging ? "CHG" : "BAT",
       app.battEtaMin, app.battEtaMeasured ? "measured" : "estimate",
       app.rtpConnected, app.usb == UsbState::Ready, app.rssi);
}

// ============================================================
//  RTP-MIDI callbacks
// ============================================================
static void onAppleMidiConnected(const uint32_t&, const char* name) {
  app.rtpConnected = true;
  strlcpy(app.rtpPeer, name ? name : "", sizeof(app.rtpPeer));
  logf("[RTP] Connected: %s", app.rtpPeer);
  uiAlertClear(Alert::Ableton);
  if (uiAwake()) uiWake();
}
static void onAppleMidiDisconnected(const uint32_t&) {
  app.rtpConnected = false;
  app.rtpPeer[0] = 0;
  if (rtpHold) { logf("[RTP] Session ended (firmware update)"); return; }   // intended, no alert
  alert(Alert::Ableton);
}

static void midiIn() {
  app.midiInCount++;
  app.lastMidiInMs = millis();
}

static void requestBeep(uint8_t kind) {
  if (!settings.beepVolume) return;
  beepPending |= kind;
  beepAtMs = millis() + 60;              // wait for the rest of the batch (CC0/CC32/PC)
}

static void beepTask() {
  if (!beepPending || (int32_t)(millis() - beepAtMs) < 0) return;
  static const uint16_t f[] = {1320}, d[] = {90};
  static const char* const AUD[] = {"-", "OK", "I2S error", "ES8311 not found"};
  logf("[BEEP] %s%s, volume %u%%, audio: %s",
       beepPending & BEEP_BANK ? "bank " : "", beepPending & BEEP_PATCH ? "patch" : "",
       settings.beepVolume, AUD[(int)boardAudioStatus()]);
  boardBeep(f, d, 1, settings.beepVolume);
  beepPending = 0;
}

// Program Change → Zoom
static void onProgramChange(byte channel, byte program) {
  midiIn();
  zoomSend(0xC0, program);
  requestBeep(BEEP_PATCH);               // beep on every change from Ableton
  app.program = program;
  logf("[MIDI] ch%d PC %d (Pgm %d) -> Zoom", channel, program, program + 1);
}
// Bank Select only (CC0/CC32), other CCs are dropped
static void onControlChange(byte channel, byte number, byte value) {
  if (number != 0 && number != 32) return;
  midiIn();
  zoomSend(0xB0, number, value);
  if (number == 0) app.bankMsb = value;   // CC0 = Bank
  else             app.bankLsb = value;   // CC32 = Sub
  requestBeep(BEEP_BANK);
  logf("[MIDI] ch%d CC%d=%d -> Zoom", channel, number, value);
}

// Manual switching with the buttons −/+ (backup without Wi-Fi). Changes the field selected
// by pressing + and − together (app.editField): PATCH (PC), BANK (CC0) or SUB (CC32), range 0–127.
// The Zoom applies a bank only with a Program Change → a bank/sub change also sends PC.
static void manualStep(int dir) {
  int prog = app.program < 0 ? 0 : app.program;
  int msb  = app.bankMsb < 0 ? 0 : app.bankMsb;
  int lsb  = app.bankLsb < 0 ? 0 : app.bankLsb;
  auto wrap = [](int v) { return (v + 128) % 128; };
  bool bankChange = app.editField != 0;
  if      (app.editField == 1) msb  = wrap(msb + dir);
  else if (app.editField == 2) lsb  = wrap(lsb + dir);
  else                         prog = wrap(prog + dir);

  if (bankChange || settings.manualSendBank) {
    zoomSend(0xB0, 0, msb);
    zoomSend(0xB0, 32, lsb);
    app.bankMsb = msb;
    app.bankLsb = lsb;
  }
  zoomSend(0xC0, prog);
  app.program = prog;
  requestBeep(bankChange ? BEEP_BANK | BEEP_PATCH : BEEP_PATCH);
  logf("[BTN] Bank %d Sub %d Pgm %d (CC0=%d CC32=%d PC=%d)", msb + 1, lsb + 1, prog + 1, msb, lsb, prog);
}

// ============================================================
//  Power mode
//  Performance (external power): Wi-Fi power save off + tx_power_powered.
//  Battery: wifi_sleep + tx_power. The Zoom only works with 5 V on VBUS from the powered
//  OTG adapter, so "USB device present or charging" = external power (the board has no
//  VBUS sense pin, and the charge pin goes off when the battery is full).
// ============================================================
static void applyWifiPower() {
  float dbm = app.perfMode ? settings.txPowerPoweredDbm : settings.txPowerDbm;
  WiFi.setTxPower((wifi_power_t)(int)(dbm * 4));
  WiFi.setSleep(app.perfMode ? WIFI_PS_NONE :
                settings.wifiSleep == 0 ? WIFI_PS_NONE :
                settings.wifiSleep == 1 ? WIFI_PS_MIN_MODEM : WIFI_PS_MAX_MODEM);
}

static void powerTask(bool force = false) {
  static uint32_t noPowerSinceMs = 0;
  uint32_t now = millis();
  app.extPower = app.charging || app.usb != UsbState::None;
  bool want;
  if (settings.powerProfile == PWR_PERFORMANCE)  want = true;
  else if (settings.powerProfile == PWR_BATTERY) want = false;
  else if (app.extPower) { want = true; noPowerSinceMs = 0; }
  else {
    if (!noPowerSinceMs) noPowerSinceMs = now ? now : 1;
    want = app.perfMode && now - noPowerSinceMs < POWER_LOSS_DELAY_MS;   // keep it a while
  }
  if (want == app.perfMode && !force) return;
  app.perfMode = want;
  applyWifiPower();
  if (want) logf("[PWR] %s -> performance: Wi-Fi power save off, %.1f dBm",
                 app.extPower ? "external power" : "profile", settings.txPowerPoweredDbm);
  else      logf("[PWR] %s -> battery mode: wifi_sleep %u, %.1f dBm",
                 app.extPower ? "profile" : "no external power", settings.wifiSleep, settings.txPowerDbm);
}

// ============================================================
//  Wi-Fi (no restart on loss – manual switching must keep working)
// ============================================================
static void wifiBegin(bool second) {
  const char* ssid = second ? settings.wifiSsid2 : settings.wifiSsid;
  const char* pass = second ? settings.wifiPass2 : settings.wifiPass;
  wifiUseSecond = second;
  wifiAttemptMs = millis();
  strlcpy(app.ssid, ssid, sizeof(app.ssid));
  app.wifi = WifiState::Connecting;
  WiFi.disconnect(false, false);
  WiFi.begin(ssid, pass);
  applyWifiPower();
  logf("[WiFi] Connecting \"%s\" ...", ssid);
}

static void wifiSetup() {
  WiFi.persistent(false);
  WiFi.setHostname(settings.hostname);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (settings.staticIp) {
    IPAddress gw(settings.gateway), dns(settings.dns ? settings.dns : settings.gateway);
    IPAddress mask(settings.subnet ? settings.subnet : (uint32_t)IPAddress(255, 255, 255, 0));
    WiFi.config(IPAddress(settings.staticIp), gw, mask, dns);
  }
  wifiBegin(false);
}

static void onWifiUp() {
  uiAlertClear(Alert::Wifi);
  app.wifi = WifiState::Connected;
  app.ip = (uint32_t)WiFi.localIP();
  applyWifiPower();
  logf("[WiFi] OK \"%s\"  IP %s  RSSI %d", app.ssid, WiFi.localIP().toString().c_str(), WiFi.RSSI());

  static bool mdnsStarted = false;
  if (!mdnsStarted && MDNS.begin(settings.hostname)) {
    // Bonjour — so the board shows up in Audio MIDI Setup → Network (Directory)
    MDNS.addService("apple-midi", "udp", settings.rtpPort);
    mdnsStarted = true;
  }
  if (!midiStarted) {
    MIDI.begin(MIDI_CHANNEL_OMNI);
    MIDI.turnThruOff();
    midiStarted = true;
    logf("[RTP] Session \"%s\" port %u", settings.sessionName, settings.rtpPort);
  }
  lastInviteMs = 0;   // invite the Mac right away
}

static void wifiTask() {
  uint32_t now = millis();
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiWasUp) { wifiWasUp = true; onWifiUp(); }
    static uint32_t lastRssiMs = 0;
    if (now - lastRssiMs > 3000) { lastRssiMs = now; app.rssi = WiFi.RSSI(); }
    return;
  }
  if (wifiWasUp) {
    wifiWasUp = false;
    app.wifi = WifiState::Connecting;
    app.ip = 0;
    wifiAttemptMs = now;
    alert(Alert::Wifi);
  }
  // after 15 s without a connection try the other network (if set)
  if (now - wifiAttemptMs > WIFI_ATTEMPT_MS) {
    bool haveSecond = settings.wifiSsid2[0] != 0;
    wifiBegin(haveSecond ? !wifiUseSecond : false);
  }
}

// RTP-MIDI: the board invites the Mac (remote_ip) until it connects
// Firmware update confirmed in the menu: the board ends the RTP-MIDI session itself and
// does not invite the Mac until the update is over (the board restarts after it anyway)

static void closeRtpForUpdate() {
  rtpHold = true;
  if (app.rtpConnected) {
    logf("[RTP] Ending the session for the firmware update");
    AppleMIDI.sendEndSession();          // BY to the Mac, the disconnect callback follows
    app.rtpConnected = false;
    app.rtpPeer[0] = 0;
  }
}

static void inviteTask() {
  if (rtpHold) {                         // update over (failed / refused) → invite again
    OtaState st = otaInfo().state;
    if (st == OtaState::Checking || st == OtaState::Downloading || st == OtaState::Flashing ||
        st == OtaState::Done) return;
    rtpHold = false;
    lastInviteMs = 0;
  }
  if (!settings.remoteIp || !midiStarted || app.rtpConnected || app.wifi != WifiState::Connected) return;
  if (lastInviteMs && millis() - lastInviteMs < 20000) return;
  lastInviteMs = millis();
  IPAddress ip(settings.remoteIp);
  bool ok = AppleMIDI.sendInvite(ip, settings.remotePort);
  logf("[RTP] Invitation -> %s:%u %s", ip.toString().c_str(), settings.remotePort, ok ? "" : "(queue full)");
}

// ============================================================
//  USB state
// ============================================================
static void usbTask() {
  usbHost.serviceTeardown();
  if (usbHost.teardownNew) {
    usbHost.teardownNew = false;
    logf("[USB] Disconnect cleanup: %s", usbHost.teardownMsg);
  }
  if (usbHost.diagNew) {
    usbHost.diagNew = false;
    app.usbDiag  = usbHost.diagCode;
    app.usbInEp  = usbHost.diagIn;
    app.usbOutEp = usbHost.diagOut;
    app.usbErr   = usbHost.diagErr;
    logf("[USB] MIDI: %s", usbHost.diag);
  }
  // Ready = MIDI interface claimed and OUT endpoint ready (messages can be sent to the Zoom)
  UsbState st = usbHost.isConnected() ? UsbState::Ready
              : usbHost.vid ? UsbState::NoMidi : UsbState::None;
  if (st == app.usb) return;
  UsbState prev = app.usb;
  app.usb = st;
  app.usbVid = usbHost.vid;
  app.usbPid = usbHost.pid;
  if (st != UsbState::None)
    logf("[USB] Device %04X:%04X, MIDI interface: %s, sending: %s", app.usbVid, app.usbPid,
         usbHost.hasMidiIf ? "YES" : "NO", usbHost.isConnected() ? "OK" : "NO");
  if (st == UsbState::Ready) uiAlertClear(Alert::Zoom);
  if (prev == UsbState::Ready && st != UsbState::Ready) alert(Alert::Zoom);
  else if (uiAwake()) uiWake();
}

// ============================================================
//  Debug log on SD
// ============================================================
static void applyDebug() {
  bool sd = settings.debug & DBG_SD;
  if (sd && !sdLogActive()) {
    sdLogBegin(app.bootNo);
    app.sdPresent = sdMounted();
    logf("[LOG] debug log on SD %s", sdLogActive() ? "on" : "- no card");
  } else if (!sd && sdLogActive()) {
    logf("[LOG] SD debug log off");
    sdLogEnd();
    sdUnmount();
  }
}

// ============================================================
//  UI actions
// ============================================================
static void powerOff() {
  logf("[PWR] Powering off (%.2f V)", app.battV);
  uiMessage(Str::MSG_POWER_OFF, Str::MSG_RELEASE);
  sdLogEnd();
  delay(600);
  uiSleep();
  boardPowerOff();
  // we only get here when powered from USB
  uiMessage(Str::MSG_CANT_OFF, Str::MSG_USB_POWER);
  logf("[PWR] Powered from USB - still running");
}

static void reloadSd() {
  SdSync r = settingsSyncFromSD(true);
  app.sdPresent = sdMounted();
  app.sdStatus = sdSyncStr(r);
  logf("[CFG] %s", sdSyncName(r));
  if (r == SdSync::Loaded) {
    uiMessage(Str::MSG_LOADED, Str::MSG_RESTARTING);
    sdLogEnd();
    delay(1200);
    ESP.restart();
  }
  uiMessage(Str::MSG_CONFIG, app.sdStatus);
  if (!(settings.debug & DBG_SD)) sdUnmount();
}

static void saveSd() {
  bool ok = settingsWriteToSD();
  app.sdPresent = sdMounted();
  if (ok) app.sdStatus = Str::SD_SAVED;
  logf("[CFG] saving config.ini to SD: %s", ok ? "OK" : "no SD card");
  uiMessage(Str::MSG_CONFIG, ok ? Str::MSG_SAVED : Str::SD_NO_CARD);
  if (!(settings.debug & DBG_SD)) sdUnmount();
}

// Format SD + save the current settings (config.ini) and splash.png for editing
static void formatSd() {
  logf("[SD] Formatting the card...");
  sdLogFlush();
  uint32_t t0 = millis();
  bool ok = sdFormat();
  bool cfgOk = false;
  if (ok) {
    cfgOk = settingsWriteToSD();
    sdWriteBin("/splash.png", splash_png_start, splash_png_end - splash_png_start);
  }
  app.sdPresent = ok;
  app.sdStatus = ok ? Str::SD_FORMATTED : Str::SD_FORMAT_FAIL;
  applyDebug();                  // debug → new log in /Logs on the clean card
  logf("[SD] Format %s (%lu ms), config.ini %s", ok ? "OK" : "FAILED",
       (unsigned long)(millis() - t0), cfgOk ? "saved" : "-");
  if (ok) uiMessage(Str::SD_FORMATTED, cfgOk ? Str::SD_SAVED : Str::SD_SAVE_ERR);
  else    uiMessage(Str::MSG_FORMAT_FAIL, Str::MSG_CARD_IN);
  if (!(settings.debug & DBG_SD)) sdUnmount();
}

// ============================================================
//  setup()
// ============================================================
void setup() {
  boardPowerHold();              // GPIO2 HIGH – the very first thing!
  boardBegin();                  // pins
  Serial.begin(115200);
  btStop();                      // BLE off

  // --- settings: NVS → SD /config.ini (only when changed) ---
  settingsBegin();
  {
    Preferences p;
    p.begin("zoomsys", false);
    app.bootNo = p.getUInt("boot", 0) + 1;
    p.putUInt("boot", app.bootNo);
    p.end();
  }
  SdSync sync = settingsSyncFromSD();
  otaBegin();                    // slot bookkeeping, SD backups (card still mounted here)
  app.sdPresent = sdMounted();
  app.sdStatus = sdSyncStr(sync);
  setCpuFrequencyMhz(CPU_MHZ);    // fixed, never switched at runtime

  updateBattery(true);
  uiBegin();                     // splash (from SD /splash.png or the embedded one)
  splashUntil = millis() + settings.splashMs;

  applyDebug();                  // debug → log to SD in /Logs
  if (!(settings.debug & DBG_SD)) sdUnmount();

  logf("=== esp32-s3-rtpmidi-to-usb v%s (%s) %lu MHz, boot #%lu ===",
       FW_VERSION, boardName(), (unsigned long)getCpuFrequencyMhz(), (unsigned long)app.bootNo);
  logf("[CFG] %s, GUI language %s", sdSyncName(sync), languageName(settings.language));
  if (otaInfo().justUpdated) logf("[OTA] first start after the update to v%s%s", FW_VERSION,
                                  otaInfo().pendingVerify ? " - confirmed after 20 s of running" : "");
  logf("[OTA] mode %s, previous version: %s%s", otaModeName(settings.otaMode),
       otaInfo().prev[0] ? otaInfo().prev : "none", otaInfo().prevOnSd ? " (SD backup)" : "");

  // --- RTP-MIDI (MIDI.begin only after Wi-Fi is up) ---
  AppleMIDI.setName(settings.sessionName);
  AppleMIDI.setPort(settings.rtpPort);
  AppleMIDI.setHandleConnected(onAppleMidiConnected);
  AppleMIDI.setHandleDisconnected(onAppleMidiDisconnected);
  MIDI.setHandleProgramChange(onProgramChange);
  MIDI.setHandleControlChange(onControlChange);

  // --- USB host (Zoom) ---
  midiHandler.addTransport(&usbHost);
  usbHost.begin();
  midiHandler.begin();
  logf("[USB] Host started, waiting for the Zoom");

  wifiSetup();                   // non-blocking – connects in the background (splash)
  logBattery();
  lastBattLogMs = millis();
}

// ============================================================
//  loop()  –  the CPU does not sleep (USB host), modem sleep is done by the Wi-Fi stack
// ============================================================
void loop() {
  if (midiStarted) MIDI.read();  // RTP-MIDI from Ableton → callbacks
  midiHandler.task();            // USB host (incoming data from the Zoom is ignored)
  drainOutQueue();

  wifiTask();
  inviteTask();
  usbTask();
  updateBattery();
  powerTask();
  updateEta();
  beepTask();
  boardAudioTask();

  // Wi-Fi + RTP-MIDI + USB HOST just became all OK → green full-screen confirmation
  static bool allOk = false;
  const bool nowOk = app.wifi == WifiState::Connected && app.rtpConnected && app.usb == UsbState::Ready;
  if (nowOk && !allOk) {
    logf("[READY] Wi-Fi + RTP-MIDI + USB HOST connected");
    uiAllConnected();
  }
  allOk = nowOk;

  if (splashUntil && (int32_t)(millis() - splashUntil) > 0) {
    splashUntil = 0;
    uiSplashDone();
  }

  switch (uiButton(boardButtons())) {
    case UiAction::PatchNext:       manualStep(+1); break;
    case UiAction::PatchPrev:       manualStep(-1); break;
    case UiAction::PowerOff:        powerOff(); break;
    case UiAction::ReloadSd:        reloadSd(); break;
    case UiAction::SaveSd:          saveSd(); break;
    case UiAction::FormatSd:        formatSd(); break;
    case UiAction::SettingsChanged: settingsSave(); applyDebug(); powerTask(true); break;
    case UiAction::OtaCheck:        if (!otaCheckNow()) logf("[OTA] check refused: %s", tr(otaInfo().result)); break;
    // settings to NVS first: the new firmware (release build, no compiled-in Wi-Fi) starts from them
    case UiAction::OtaInstall:      settingsSave(); closeRtpForUpdate(); if (!otaInstall())  logf("[OTA] install refused: %s", tr(otaInfo().result)); break;
    case UiAction::OtaRollback:     settingsSave(); closeRtpForUpdate(); if (!otaRollback()) logf("[OTA] rollback refused: %s", tr(otaInfo().result)); break;
    default: break;
  }
  uiLoop();

  otaLoop(otaLog);
  if (otaRestartPending()) {     // new boot slot set → restart (the progress screen shows "Done")
    static uint32_t doneMs = 0;
    if (!doneMs) doneMs = millis();
    if (millis() - doneMs > 1500) {
      logf("[OTA] restarting");
      sdLogEnd();
      delay(200);
      ESP.restart();
    }
  }

  if (millis() - lastBattLogMs > settings.batteryLogS * 1000UL) {
    lastBattLogMs = millis();
    logBattery();
  }
  sdLogTask();

  delay(1);                      // let the idle task run (watchdog)
}
