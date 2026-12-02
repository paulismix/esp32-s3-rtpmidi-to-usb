// ============================================================
//  settings.cpp  —  NVS + /config.ini on the SD card
// ============================================================
#include <Preferences.h>
#include <stddef.h>
#include "settings.h"
#include "storage.h"
#include "config.h"
#include "lang.h"
#include "ota.h"

Settings settings;

static constexpr uint16_t SETTINGS_VERSION = 3;
static const char* CONFIG_PATH = "/config.ini";

// ------------------------------------------------------------
//  Defaults (config.h)
// ------------------------------------------------------------
static uint32_t parseIp(const char* s) {
  IPAddress ip;
  return (s && *s && ip.fromString(s)) ? (uint32_t)ip : 0;
}

static void setDefaults(Settings& s) {
  memset(&s, 0, sizeof(s));
  strlcpy(s.wifiSsid,  WIFI_SSID,      sizeof(s.wifiSsid));
  strlcpy(s.wifiPass,  WIFI_PASSWORD,  sizeof(s.wifiPass));
  strlcpy(s.wifiSsid2, WIFI_SSID2,     sizeof(s.wifiSsid2));
  strlcpy(s.wifiPass2, WIFI_PASSWORD2, sizeof(s.wifiPass2));
  strlcpy(s.hostname,  MDNS_NAME,      sizeof(s.hostname));
  s.txPowerDbm   = WIFI_TX_DBM;
  s.wifiSleep    = WIFI_SLEEP_MODE;
  strlcpy(s.sessionName, SESSION_NAME, sizeof(s.sessionName));
  s.rtpPort      = RTP_PORT;
  s.remoteIp     = parseIp(RTP_REMOTE_IP);
  s.remotePort   = RTP_REMOTE_PORT;
  s.zoomChannel  = ZOOM_CHANNEL;
  s.patchCount   = ZOOM_PATCH_COUNT;
  s.bankSize     = ZOOM_BANK_SIZE;
  s.manualSendBank     = MANUAL_SEND_BANK;
  s.buttonsChangePatch = BUTTONS_CHANGE_PATCH;
  s.displayTimeoutS = DISPLAY_TIMEOUT_S;
  s.brightness   = DISPLAY_BRIGHTNESS;
  s.wakeOnAlert  = WAKE_ON_ALERT;
  s.splashMs     = SPLASH_MS;
  s.beepVolume   = BEEP_VOLUME;
  s.cpuMhz       = CPU_MHZ;
  s.debug        = DEBUG_LOG;
  s.logUdpPort   = LOG_UDP_PORT;
  s.batteryLogS  = BATTERY_LOG_S;
  s.language     = GUI_LANGUAGE;
  s.powerProfile = POWER_PROFILE;
  s.txPowerPoweredDbm = WIFI_TX_DBM_POWERED;
  s.otaMode      = OTA_MODE;
  s.otaUrl[0]    = 0;
}

// Value ranges, so that a bad value in config.ini cannot break anything
static void sanitize(Settings& s) {
  s.txPowerDbm  = constrain(s.txPowerDbm, 2.0f, 20.0f);
  if (!(s.txPowerPoweredDbm >= 2.0f && s.txPowerPoweredDbm <= 20.0f)) s.txPowerPoweredDbm = WIFI_TX_DBM_POWERED;
  if (s.powerProfile > PWR_PERFORMANCE) s.powerProfile = POWER_PROFILE;
  if (s.otaMode > OTA_AUTO) s.otaMode = OTA_MODE;
  s.otaUrl[sizeof(s.otaUrl) - 1] = 0;
  if (s.wifiSleep > 2) s.wifiSleep = 1;
  if (s.rtpPort == 0) s.rtpPort = 5004;
  if (s.remotePort == 0) s.remotePort = 5004;
  s.zoomChannel = constrain(s.zoomChannel, 1, 16);
  if (s.bankSize == 0 || s.bankSize > 128) s.bankSize = 128;
  if (s.patchCount == 0) s.patchCount = 128;
  s.brightness  = constrain(s.brightness, 5, 100);
  if (s.beepVolume > 100) s.beepVolume = 100;
  s.cpuMhz = CPU_MHZ;                      // fixed since FW 3.1
  if (s.batteryLogS < 5) s.batteryLogS = 5;
  if (s.debug > DBG_BOTH) s.debug = DBG_OFF;
  if (s.language >= LANG_COUNT) s.language = LANG_EN;
  // the log must not use the RTP-MIDI ports (control = rtp_port, data = rtp_port + 1),
  // otherwise text lines would end up in the MIDI session on the Mac
  if (s.logUdpPort && (s.logUdpPort == s.rtpPort || s.logUdpPort == s.rtpPort + 1 ||
                       s.logUdpPort == s.remotePort || s.logUdpPort == s.remotePort + 1))
    s.logUdpPort = 5010;
  if (s.splashMs > 10000) s.splashMs = 10000;
  if (!s.hostname[0]) strlcpy(s.hostname, MDNS_NAME, sizeof(s.hostname));
  if (!s.sessionName[0]) strlcpy(s.sessionName, SESSION_NAME, sizeof(s.sessionName));
}

// ------------------------------------------------------------
//  NVS
// ------------------------------------------------------------
void settingsBegin() {
  setDefaults(settings);
  Preferences p;
  if (p.begin("zoomcfg", true)) {
    size_t len = p.getBytesLength("s");
    // Older firmware stored a shorter struct (new fields are appended at the end):
    // read what is there, the new fields keep their defaults.
    if (p.getUShort("ver", 0) == SETTINGS_VERSION &&
        len >= offsetof(Settings, language) && len <= sizeof(Settings)) {
      Settings stored;
      setDefaults(stored);
      p.getBytes("s", &stored, len);
      if (len < offsetof(Settings, language) + sizeof(stored.language)) stored.language = GUI_LANGUAGE;
      if (len < offsetof(Settings, txPowerPoweredDbm) + sizeof(float)) {   // FW < 3.1
        stored.powerProfile = POWER_PROFILE;
        stored.txPowerPoweredDbm = WIFI_TX_DBM_POWERED;
      }
      if (len < offsetof(Settings, otaUrl) + sizeof(stored.otaUrl)) {   // FW < 3.2
        stored.otaMode = OTA_MODE;
        stored.otaUrl[0] = 0;
      }
      settings = stored;
    }
    p.end();
  }
  sanitize(settings);
}

void settingsSave() {
  Preferences p;
  if (!p.begin("zoomcfg", false)) return;
  p.putUShort("ver", SETTINGS_VERSION);
  p.putBytes("s", &settings, sizeof(Settings));
  p.end();
}

static void saveSdSignature(uint32_t size, uint32_t mtime) {
  Preferences p;
  if (!p.begin("zoomcfg", false)) return;
  p.putUInt("sdsize", size);
  p.putUInt("sdtime", mtime);
  p.end();
}

static bool sdSignatureMatches(uint32_t size, uint32_t mtime) {
  Preferences p;
  if (!p.begin("zoomcfg", true)) return false;
  bool same = p.isKey("sdsize") && p.getUInt("sdsize", 0) == size && p.getUInt("sdtime", 0) == mtime;
  p.end();
  return same;
}

const char* sdSyncName(SdSync r) {
  switch (r) {
    case SdSync::NoCard:    return "no SD card";
    case SdSync::NoFile:    return "config.ini created";
    case SdSync::Unchanged: return "config.ini unchanged";
    case SdSync::Loaded:    return "config.ini loaded";
  }
  return "?";
}

const char* debugName(uint8_t d) {
  switch (d) {
    case DBG_SD:   return "sd";
    case DBG_UDP:  return "udp";
    case DBG_BOTH: return "both";
    default:       return "off";
  }
}

const char* languageName(uint8_t l) { return l == LANG_CZ ? "cz" : "en"; }

const char* powerProfileName(uint8_t p) {
  return p == PWR_BATTERY ? "battery" : p == PWR_PERFORMANCE ? "performance" : "auto";
}

// power_profile = auto / battery / performance
static uint8_t parsePowerProfile(String v) {
  v.toLowerCase();
  if (v == "battery" || v == "baterie" || v == "1")                       return PWR_BATTERY;
  if (v == "performance" || v == "perf" || v == "vykon" || v == "výkon" || v == "2") return PWR_PERFORMANCE;
  return PWR_AUTO;
}

// ------------------------------------------------------------
//  config.ini  —  lines "key = value", comments # or ;, [sections] are ignored
// ------------------------------------------------------------
static bool toBool(const String& v) {
  return v == "1" || v.equalsIgnoreCase("true") || v.equalsIgnoreCase("on") ||
         v.equalsIgnoreCase("yes") || v.equalsIgnoreCase("ano");
}

// debug = off / sd / udp / both (also 0–3; the old Czech values still work)
static uint8_t parseDebug(String v) {
  v.toLowerCase();
  if (v == "sd" || v == "1" || v == "ano" || v == "on" || v == "true" || v == "yes") return DBG_SD;
  if (v == "udp" || v == "2")                                                         return DBG_UDP;
  if (v == "both" || v == "3" || v == "sd+udp" || v == "oboji" || v == "obojí")      return DBG_BOTH;
  return DBG_OFF;
}

// language = en / cz
static uint8_t parseLanguage(String v) {
  v.toLowerCase();
  if (v == "cz" || v == "cs" || v == "czech" || v == "cestina" || v == "čeština" || v == "1") return LANG_CZ;
  return LANG_EN;
}

// ota = off / notify / auto
static uint8_t parseOtaMode(String v) {
  v.toLowerCase();
  if (v == "off" || v == "0" || v == "no" || v == "ne")     return OTA_OFF;
  if (v == "auto" || v == "2")                               return OTA_AUTO;
  return OTA_NOTIFY;
}

static void applyKey(Settings& s, String key, const String& v) {
  key.toLowerCase();
  const char* c = v.c_str();
  if      (key == "ssid")                 strlcpy(s.wifiSsid,  c, sizeof(s.wifiSsid));
  else if (key == "password")             strlcpy(s.wifiPass,  c, sizeof(s.wifiPass));
  else if (key == "ssid2")                strlcpy(s.wifiSsid2, c, sizeof(s.wifiSsid2));
  else if (key == "password2")            strlcpy(s.wifiPass2, c, sizeof(s.wifiPass2));
  else if (key == "static_ip")            s.staticIp = parseIp(c);
  else if (key == "gateway")              s.gateway  = parseIp(c);
  else if (key == "subnet")               s.subnet   = parseIp(c);
  else if (key == "dns")                  s.dns      = parseIp(c);
  else if (key == "hostname")             strlcpy(s.hostname, c, sizeof(s.hostname));
  else if (key == "tx_power")             s.txPowerDbm = v.toFloat();
  else if (key == "wifi_sleep")           s.wifiSleep  = v.toInt();
  else if (key == "session_name")         strlcpy(s.sessionName, c, sizeof(s.sessionName));
  else if (key == "rtp_port")             s.rtpPort    = v.toInt();
  else if (key == "remote_ip")            s.remoteIp   = parseIp(c);
  else if (key == "remote_port")          s.remotePort = v.toInt();
  else if (key == "zoom_channel")         s.zoomChannel = v.toInt();
  else if (key == "patch_count" || key == "bank_size") {}   // old keys – ignored
  else if (key == "manual_send_bank")     s.manualSendBank     = toBool(v);
  else if (key == "buttons_change_patch") s.buttonsChangePatch = toBool(v);
  else if (key == "display_timeout")      s.displayTimeoutS = v.toInt();
  else if (key == "brightness")           s.brightness   = v.toInt();
  else if (key == "wake_on_alert")        s.wakeOnAlert  = toBool(v);
  else if (key == "splash_ms")            s.splashMs     = v.toInt();
  else if (key == "beep_volume")          s.beepVolume   = v.toInt();
  else if (key == "language")             s.language     = parseLanguage(v);
  else if (key == "cpu_mhz") {}                                   // fixed since FW 3.1 – ignored
  else if (key == "power_profile")        s.powerProfile = parsePowerProfile(v);
  else if (key == "tx_power_powered")     s.txPowerPoweredDbm = v.toFloat();
  else if (key == "ota")                  s.otaMode = parseOtaMode(v);
  else if (key == "ota_url")              strlcpy(s.otaUrl, c, sizeof(s.otaUrl));
  else if (key == "debug")                s.debug        = parseDebug(v);
  else if (key == "log_udp_port")         s.logUdpPort   = v.toInt();
  else if (key == "battery_log_s")        s.batteryLogS  = v.toInt();
  else Serial.printf("[CFG] unknown key: %s\n", key.c_str());
}

static void parseIni(Settings& s, const char* text, size_t len) {
  String line;
  for (size_t i = 0; i <= len; i++) {
    char ch = i < len ? text[i] : '\n';
    if (ch != '\n' && ch != '\r') { line += ch; continue; }
    line.trim();
    if (line.length() && line[0] != '#' && line[0] != ';' && line[0] != '[') {
      int eq = line.indexOf('=');
      if (eq > 0) {
        String key = line.substring(0, eq);
        String val = line.substring(eq + 1);
        key.trim();
        val.trim();
        if (val.length() >= 2 && val[0] == '"' && val[val.length() - 1] == '"')
          val = val.substring(1, val.length() - 1);
        applyKey(s, key, val);
      }
    }
    line = "";
  }
}

static String ipStr(uint32_t ip) { return ip ? IPAddress(ip).toString() : String(""); }

// Builds config.ini from the current settings, with descriptions
// (same text as sd/config.ini in the repository)
static String buildIni(const Settings& s) {
  String t;
  t.reserve(7000);
  t += "# ============================================================\n";
  t += "#  esp32-s3-rtpmidi-to-usb - settings (config.ini in the root of the SD card)\n";
  t += "# ============================================================\n";
  t += "# WHEN IT IS READ:\n";
  t += "#   - at power-on, but only if the file has changed (size / modification time)\n";
  t += "#   - any time from the menu: \"Load config.ini\" (reads it and restarts)\n";
  t += "#   - menu \"Save config to SD\" writes the current board settings here\n";
  t += "# Without an SD card the board runs with the last loaded settings (kept in flash).\n";
  t += "# Missing key = firmware default.\n";
  t += "# Syntax: key = value   comments start with # or ;   [sections] are just for clarity\n\n";

  t += "# ------------------------------------------------------------\n";
  t += "[wifi]\n";
  t += "# ------------------------------------------------------------\n";
  t += "# Main Wi-Fi network (2.4 GHz) - the board and the Mac running Ableton must be\n";
  t += "# on the same network\n";
  t += "ssid = " + String(s.wifiSsid) + "\n";
  t += "password = " + String(s.wifiPass) + "\n";
  t += "# Backup network (e.g. a phone hotspot at a gig). If the board cannot connect\n";
  t += "# to the main network within 15 s, it tries the backup one and keeps alternating.\n";
  t += "# Empty = none.\n";
  t += "ssid2 = " + String(s.wifiSsid2) + "\n";
  t += "password2 = " + String(s.wifiPass2) + "\n";
  t += "# Static IP address of the board = faster connection after power-on.\n";
  t += "# Empty = the router assigns an address (DHCP). Empty subnet = 255.255.255.0,\n";
  t += "# empty dns = same as gateway.\n";
  t += "static_ip = " + ipStr(s.staticIp) + "\n";
  t += "gateway = " + ipStr(s.gateway) + "\n";
  t += "subnet = " + ipStr(s.subnet) + "\n";
  t += "dns = " + ipStr(s.dns) + "\n";
  t += "# Network name of the board (reachable as <hostname>.local on the Mac)\n";
  t += "hostname = " + String(s.hostname) + "\n";
  t += "# BATTERY MODE (see power_profile below):\n";
  t += "# Wi-Fi transmit power 2-20 dBm. Less = longer battery life, shorter range.\n";
  t += "tx_power = " + String(s.txPowerDbm, 1) + "\n";
  t += "# Wi-Fi power saving:\n";
  t += "#   0 = none (fastest response, ~3x shorter battery life)\n";
  t += "#   1 = modem sleep (switching 100-300 ms later, good battery life)\n";
  t += "#   2 = max modem sleep (longest battery life, largest delay)\n";
  t += "wifi_sleep = " + String(s.wifiSleep) + "\n\n";

  t += "# ------------------------------------------------------------\n";
  t += "[rtpmidi]\n";
  t += "# ------------------------------------------------------------\n";
  t += "# Connection to Ableton over Wi-Fi (network MIDI / RTP-MIDI)\n";
  t += "# Board name in Audio MIDI Setup -> Network (max 24 characters)\n";
  t += "session_name = " + String(s.sessionName) + "\n";
  t += "# Port the board listens on (5004 by default, no need to change it)\n";
  t += "rtp_port = " + String(s.rtpPort) + "\n";
  t += "# IP address of the Mac the board connects to BY ITSELF (an invitation every\n";
  t += "# 20 s until the Mac answers). Empty = the board waits for Connect from the Mac.\n";
  t += "# Away from the network with this Mac the board shows \"RTP-MIDI OFFLINE\" - that is OK.\n";
  t += "remote_ip = " + ipStr(s.remoteIp) + "\n";
  t += "# Network MIDI port on the Mac (usually 5004)\n";
  t += "remote_port = " + String(s.remotePort) + "\n\n";

  t += "# ------------------------------------------------------------\n";
  t += "[zoom]\n";
  t += "# ------------------------------------------------------------\n";
  t += "# MIDI channel the board sends to the Zoom on (1-16). Must match the Zoom.\n";
  t += "# The channel of the messages from Ableton is ignored - this one is always used.\n";
  t += "zoom_channel = " + String(s.zoomChannel) + "\n";
  t += "# Buttons -/+ on the board:\n";
  t += "#   1 = switch the Zoom (backup without Ableton). + and - together select\n";
  t += "#       what they change: PATCH -> BANK -> SUB -> PATCH (highlighted on the display)\n";
  t += "#   0 = only wake the display (nothing gets switched by accident)\n";
  t += "buttons_change_patch = " + String(s.buttonsChangePatch) + "\n";
  t += "# Patch change with the buttons:\n";
  t += "#   1 = also send the bank (CC0 + CC32) -> the Zoom is always in the right bank\n";
  t += "#   0 = send only the patch number (Program Change)\n";
  t += "# (a BANK / SUB change always sends the bank)\n";
  t += "manual_send_bank = " + String(s.manualSendBank) + "\n\n";

  t += "# ------------------------------------------------------------\n";
  t += "[display]\n";
  t += "# ------------------------------------------------------------\n";
  t += "# GUI language: en = English, cz = Czech (can also be changed in the menu)\n";
  t += "language = " + String(languageName(s.language)) + "\n";
  t += "# Display off after X seconds without a button press (saves battery), 0 = never\n";
  t += "display_timeout = " + String(s.displayTimeoutS) + "\n";
  t += "# Display brightness 5-100 %\n";
  t += "brightness = " + String(s.brightness) + "\n";
  t += "# 1 = on a problem (Zoom / Ableton / Wi-Fi lost, low battery) the display turns\n";
  t += "#     on by itself and shows a red alert. 0 = stay dark.\n";
  t += "wake_on_alert = " + String(s.wakeOnAlert) + "\n";
  t += "# How long the start-up picture is shown (ms). Picture = /splash.png on the SD card.\n";
  t += "splash_ms = " + String(s.splashMs) + "\n";
  t += "# Beep on every patch / bank / sub change (one change = one tone).\n";
  t += "# Volume 0-100, 0 = off.\n";
  t += "beep_volume = " + String(s.beepVolume) + "\n\n";

  t += "# ------------------------------------------------------------\n";
  t += "[power]\n";
  t += "# ------------------------------------------------------------\n";
  t += "# Power profile (can also be changed in the menu):\n";
  t += "#   auto        = performance mode while externally powered (USB device connected or\n";
  t += "#                 charging), battery mode otherwise (after 10 s without power)\n";
  t += "#   battery     = always battery mode (tx_power + wifi_sleep from [wifi])\n";
  t += "#   performance = always performance mode\n";
  t += "power_profile = " + String(powerProfileName(s.powerProfile)) + "\n";
  t += "# Performance mode: Wi-Fi power saving off (fastest switching) and this transmit\n";
  t += "# power in dBm (2-20)\n";
  t += "tx_power_powered = " + String(s.txPowerPoweredDbm, 1) + "\n";
  t += "# The CPU runs at a fixed 160 MHz (the old key cpu_mhz is ignored).\n\n";

  t += "# ------------------------------------------------------------\n";
  t += "[debug]\n";
  t += "# ------------------------------------------------------------\n";
  t += "# Where the debug log goes (connections, sent messages, battery):\n";
  t += "#   off  = nowhere (for normal playing)\n";
  t += "#   sd   = SD card, folder /Logs (files BOOT_nnnn.TXT)\n";
  t += "#   udp  = over Wi-Fi to the Mac (in Terminal: nc -kul 5010)\n";
  t += "#   both = SD and UDP\n";
  t += "debug = " + String(debugName(s.debug)) + "\n";
  t += "# Port for the UDP log (not 5004/5005 - those are the network MIDI ports)\n";
  t += "log_udp_port = " + String(s.logUdpPort) + "\n";
  t += "# How often the battery state is logged (seconds, min. 5)\n";
  t += "battery_log_s = " + String(s.batteryLogS) + "\n\n";

  t += "# ------------------------------------------------------------\n";
  t += "[update]\n";
  t += "# ------------------------------------------------------------\n";
  t += "# Firmware update over Wi-Fi from GitHub (menu \"Update\"):\n";
  t += "#   off    = never check\n";
  t += "#   notify = check after start and every 12 h, install from the menu (default)\n";
  t += "#   auto   = also install by itself - on external power (or battery >= 90 %) if there was\n";
  t += "#            no RTP-MIDI session for 10 min\n";
  t += "# Updates are signed; a firmware without a valid signature is never installed.\n";
  t += "# Backups go to /Firmware on the SD card (last 3 versions).\n";
  t += "ota = " + String(otaModeName(s.otaMode)) + "\n";
  t += "# Manifest URL for testing (empty = the latest GitHub release)\n";
  t += "ota_url = " + String(s.otaUrl) + "\n";
  return t;
}

bool settingsWriteToSD() {
  if (!sdMount()) return false;
  uint32_t size = 0, mtime = 0;
  if (!sdWriteText(CONFIG_PATH, buildIni(settings)) || !sdStat(CONFIG_PATH, size, mtime)) return false;
  saveSdSignature(size, mtime);
  return true;
}

SdSync settingsSyncFromSD(bool force) {
  if (!sdMount()) return SdSync::NoCard;

  uint32_t size = 0, mtime = 0;
  if (!sdStat(CONFIG_PATH, size, mtime)) {
    settingsWriteToSD();
    return SdSync::NoFile;
  }
  if (!force && sdSignatureMatches(size, mtime)) return SdSync::Unchanged;

  size_t len = 0;
  uint8_t* buf = sdReadAll(CONFIG_PATH, len, 16384);
  if (!buf) return SdSync::NoCard;

  // The file is the complete configuration: defaults + what is in the file
  Settings s;
  setDefaults(s);
  parseIni(s, (const char*)buf, len);
  free(buf);
  sanitize(s);
  settings = s;
  settingsSave();
  saveSdSignature(size, mtime);
  return SdSync::Loaded;
}
