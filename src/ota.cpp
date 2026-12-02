// ============================================================
//  ota.cpp  —  firmware update over Wi-Fi from GitHub Releases (see ota.h)
// ============================================================
#include "ota.h"

#include <WiFi.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <FS.h>
#include <esp_ota_ops.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include <mbedtls/pk.h>
#include <mbedtls/platform.h>

#include "app_state.h"
#include "config.h"
#include "settings.h"
#include "storage.h"
#include "ota_pubkey.h"

// Default source: manifest.json of the latest GitHub release (pre-releases are not "latest")
static const char* DEFAULT_MANIFEST_URL =
  "https://github.com/paulismix/esp32-s3-rtpmidi-to-usb/releases/latest/download/manifest.json";
static const char* PROJECT = "esp32-s3-rtpmidi-to-usb";
static const char* FW_DIR  = "/Firmware";
static constexpr int    SD_KEEP_VERSIONS  = 3;                  // backups kept on the SD card
static constexpr uint32_t FIRST_CHECK_MS  = 60UL * 1000;        // after Wi-Fi comes up
static constexpr uint32_t CHECK_EVERY_MS  = 12UL * 3600 * 1000;
static constexpr uint32_t RETRY_MS        = 3600UL * 1000;      // after a failed check
static constexpr uint32_t CONFIRM_MS      = 20UL * 1000;        // new version runs this long → confirmed
static constexpr uint32_t AUTO_IDLE_MS    = 10UL * 60 * 1000;   // auto install: no RTP session this long
// Power: the board cannot see USB power once the battery is full (the charge pin goes off),
// so a well charged battery counts as enough power as well.
static constexpr int      DL_ATTEMPTS       = 3;                  // download tries per install
static constexpr int      MIN_BATT_PCT      = 30;                 // manual install / SD rollback
static constexpr int      AUTO_MIN_BATT_PCT = 90;                 // auto install
static bool powerOk(int minPct) { return app.extPower || app.battPct >= minPct; }

// CA bundle compiled into ESP-IDF (CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[]   asm("_binary_x509_crt_bundle_end");

// Arduino core: do not confirm a new OTA image automatically at start – we do it after
// CONFIRM_MS of running (otaLoop). A crash / restart before that → bootloader rollback.
extern "C" bool verifyRollbackLater() { return true; }

const char* otaModeName(uint8_t m) { return m == OTA_OFF ? "off" : m == OTA_AUTO ? "auto" : "notify"; }

// ------------------------------------------------------------
//  State
// ------------------------------------------------------------
struct Manifest {
  char     version[12];
  uint32_t size;
  char     sha[65];
  char     url[320];
  uint8_t  sig[80];
  size_t   sigLen;
};

static OtaInfo  info;
static Manifest latest;                 // last verified manifest
static bool     haveLatest = false;
static char     latestText[1024];       // its JSON (stored next to the SD backup)
static char     manifestUrl[160];

enum Job : uint8_t { J_NONE, J_CHECK, J_INSTALL, J_ROLLBACK };
static volatile Job job = J_NONE;
static volatile Job queued = J_NONE;    // install / rollback asked for while a check was running
static TaskHandle_t taskHandle = nullptr;

static uint32_t nextCheckMs = 0;
static uint32_t lastRtpMs = 0;
static bool     checkWasAuto = false;
static char     skipVersion[12] = "";   // rolled back from this one → auto mode does not reinstall it

// log lines from the OTA task → main loop
static constexpr int LOGQ = 8;
static char         logQ[LOGQ][120];
static volatile int logHead = 0, logTail = 0;
static portMUX_TYPE logMux = portMUX_INITIALIZER_UNLOCKED;

static void olog(const char* fmt, ...) {
  char tmp[120];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(tmp, sizeof(tmp), fmt, ap);
  va_end(ap);
  portENTER_CRITICAL(&logMux);
  int next = (logHead + 1) % LOGQ;
  if (next != logTail) { memcpy(logQ[logHead], tmp, sizeof(tmp)); logHead = next; }
  portEXIT_CRITICAL(&logMux);
}

const OtaInfo& otaInfo() { return info; }
bool otaRestartPending() { return info.state == OtaState::Done; }

// ------------------------------------------------------------
//  Helpers
// ------------------------------------------------------------
// "3.2.1" → comparable number (3 parts × 1000)
static uint32_t verNum(const char* v) {
  uint32_t parts[3] = {0, 0, 0};
  int i = 0;
  if (*v == 'v' || *v == 'V') v++;
  while (*v && i < 3) {
    if (isdigit((unsigned char)*v)) parts[i] = parts[i] * 10 + (*v - '0');
    else if (*v == '.') i++;
    else break;
    v++;
  }
  return parts[0] * 1000000 + parts[1] * 1000 + parts[2];
}
static int verCmp(const char* a, const char* b) {
  uint32_t x = verNum(a), y = verNum(b);
  return x < y ? -1 : x > y ? 1 : 0;
}

static void hexOf(const uint8_t* d, size_t n, char* out) {
  static const char* H = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) { out[i * 2] = H[d[i] >> 4]; out[i * 2 + 1] = H[d[i] & 15]; }
  out[n * 2] = 0;
}

static size_t unhex(const char* s, uint8_t* out, size_t max) {
  size_t n = 0;
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
  };
  while (s[0] && s[1] && n < max) {
    int a = nib(s[0]), b = nib(s[1]);
    if (a < 0 || b < 0) return 0;
    out[n++] = (a << 4) | b;
    s += 2;
  }
  return s[0] ? 0 : n;   // trailing garbage / too long → invalid
}

// Minimal JSON value lookup: "key": "string" or "key": 123
static bool jsonVal(const char* j, const char* key, char* out, size_t n) {
  char pat[24];
  snprintf(pat, sizeof(pat), "\"%s\"", key);
  const char* p = strstr(j, pat);
  if (!p) return false;
  p += strlen(pat);
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  if (*p++ != ':') return false;
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  size_t i = 0;
  if (*p == '"') {
    p++;
    while (*p && *p != '"' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
    return *p == '"';
  }
  while (isdigit((unsigned char)*p) && i + 1 < n) out[i++] = *p++;
  out[i] = 0;
  return i > 0;
}

static bool parseManifest(const char* j, Manifest& m) {
  char tmp[200], proj[40];
  if (jsonVal(j, "project", proj, sizeof(proj)) && strcmp(proj, PROJECT) != 0) return false;
  if (!jsonVal(j, "version", m.version, sizeof(m.version))) return false;
  if (!jsonVal(j, "size", tmp, sizeof(tmp))) return false;
  m.size = strtoul(tmp, nullptr, 10);
  if (!jsonVal(j, "sha256", m.sha, sizeof(m.sha)) || strlen(m.sha) != 64) return false;
  for (char* c = m.sha; *c; c++) *c = tolower(*c);
  if (!jsonVal(j, "url", m.url, sizeof(m.url))) m.url[0] = 0;
  if (!jsonVal(j, "sig", tmp, sizeof(tmp))) return false;
  m.sigLen = unhex(tmp, m.sig, sizeof(m.sig));
  return m.sigLen > 0 && m.size > 0;
}

// ECDSA P-256 over SHA-256 of "<project>\n<version>\n<size>\n<sha256>\n"
static bool verifySignature(const Manifest& m) {
  char msg[160];
  int len = snprintf(msg, sizeof(msg), "%s\n%s\n%lu\n%s\n", PROJECT, m.version, (unsigned long)m.size, m.sha);
  uint8_t hash[32];
  mbedtls_sha256((const unsigned char*)msg, len, hash, 0);
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  int r = mbedtls_pk_parse_public_key(&pk, (const unsigned char*)OTA_PUBKEY_PEM, sizeof(OTA_PUBKEY_PEM));
  if (r == 0) r = mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), m.sig, m.sigLen);
  mbedtls_pk_free(&pk);
  if (r != 0) olog("[OTA] signature check failed (-0x%04x)", -r);
  return r == 0;
}

static String slotKey(const esp_partition_t* p) { return String("v_") + p->label; }

static void setSlotVersion(const esp_partition_t* p, const char* v) {
  Preferences pr;
  if (!pr.begin("ota", false)) return;
  pr.putString(slotKey(p).c_str(), v);
  pr.end();
}

static void setPref(const char* key, const char* v) {
  Preferences pr;
  if (!pr.begin("ota", false)) return;
  pr.putString(key, v);
  pr.end();
}

static bool quietFail = false;           // trying a local copy: a failure is not the outcome yet
static void fail(Str why) {
  info.result = why;
  if (!quietFail) info.state = OtaState::Failed;
}

// ------------------------------------------------------------
//  HTTP(S)
// ------------------------------------------------------------
struct Http {
  NetworkClientSecure tls;
  NetworkClient       plain;
  HTTPClient          http;
};

// Why a connection failed: DNS / TCP / TLS (mbedTLS code) → info.detail + log
static void diagnose(Http& h, const char* url, bool https) {
  char host[96] = "";
  const char* p = strstr(url, "://");
  p = p ? p + 3 : url;
  size_t i = 0;
  while (*p && *p != '/' && *p != ':' && i + 1 < sizeof(host)) host[i++] = *p++;
  host[i] = 0;
  IPAddress ip;
  bool dns = WiFi.hostByName(host, ip) == 1 && (uint32_t)ip != 0;
  char tlsMsg[80] = "";
  int tlsErr = https ? h.tls.lastError(tlsMsg, sizeof(tlsMsg)) : 0;
  size_t heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  size_t block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  if (!dns) snprintf(info.detail, sizeof(info.detail), "DNS");
  else if (tlsErr == -0x7F00) snprintf(info.detail, sizeof(info.detail), "TLS no mem");
  else if (tlsErr) snprintf(info.detail, sizeof(info.detail), "TLS -0x%04x %u/%uk", -tlsErr,
                            (unsigned)(heap / 1024), (unsigned)(block / 1024));   // free / largest block
  else snprintf(info.detail, sizeof(info.detail), "TCP %d", info.httpCode);
  olog("[OTA] %s failed: HTTP %d (%s)", host, info.httpCode, HTTPClient::errorToString(info.httpCode).c_str());
  olog("[OTA]   DNS %s -> %s, TLS %d %s", dns ? "OK" : "FAILED", ip.toString().c_str(), tlsErr, tlsMsg);
  olog("[OTA]   heap %u, largest block %u, RSSI %d", (unsigned)heap, (unsigned)block, WiFi.RSSI());
}

// GET url; true = 200 OK. info.httpCode = status / negative client error.
// Redirects (github.com → release asset CDN) are followed here, not by HTTPClient:
// NetworkClientSecure::stop() wipes the SSL context incl. the CA bundle reference, so the
// redirected connection would run without root certificates (MBEDTLS_ERR_SSL_CA_CHAIN_REQUIRED).
// The bundle is therefore attached again before every connection.
static bool httpGet(Http& h, const char* url0) {
  String url = url0;
  static const char* HEADERS[] = {"Location"};
  info.detail[0] = 0;
  for (int hop = 0; hop < 6; hop++) {
    bool https = url.startsWith("https://");
    if (https) {
      h.tls.setCACertBundle(x509_bundle_start, x509_bundle_end - x509_bundle_start);
      h.tls.setHandshakeTimeout(20);
    }
    h.http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    h.http.setReuse(false);
    h.http.setUserAgent(String(PROJECT) + "/" FW_VERSION);
    h.http.setConnectTimeout(10000);
    h.http.setTimeout(20000);
    if (!h.http.begin(https ? (NetworkClient&)h.tls : h.plain, url)) {
      info.httpCode = -1;
      snprintf(info.detail, sizeof(info.detail), "URL");
      return false;
    }
    h.http.collectHeaders(HEADERS, 1);
    info.httpCode = h.http.GET();
    int c = info.httpCode;
    if (c == 301 || c == 302 || c == 303 || c == 307 || c == 308) {
      String loc = h.http.header("Location");
      h.http.end();
      if (loc.length() == 0) return false;
      url = loc;
      continue;
    }
    if (c < 0) diagnose(h, url.c_str(), https);
    return c == 200;
  }
  snprintf(info.detail, sizeof(info.detail), "redirects");
  return false;
}

static Str netError() {
  return info.httpCode < 0 ? Str::OTA_E_NET : Str::OTA_E_HTTP;
}

// Firmware URL from the manifest: absolute, or relative to the manifest
static void resolveUrl(const char* rel, char* out, size_t n) {
  if (!strncmp(rel, "http://", 7) || !strncmp(rel, "https://", 8)) { strlcpy(out, rel, n); return; }
  strlcpy(out, manifestUrl, n);
  char* slash = strrchr(out, '/');
  if (slash) slash[1] = 0;
  strlcat(out, rel[0] ? rel : "firmware.bin", n);
}

// ------------------------------------------------------------
//  Writing a firmware image into the inactive OTA slot (+ optional SD copy)
// ------------------------------------------------------------
class OtaWriter : public Stream {
public:
  bool begin(const Manifest& m, File* sd) {
    _m = &m;
    _sd = sd;
    _got = 0;
    _err = Str::OTA_V_NEVER;
    _part = esp_ota_get_next_update_partition(nullptr);
    if (!_part || m.size > _part->size) { _err = Str::OTA_E_SIZE; return false; }
    setSlotVersion(_part, "");                     // the slot content is going away
    if (esp_ota_begin(_part, OTA_WITH_SEQUENTIAL_WRITES, &_h) != ESP_OK) { _err = Str::OTA_E_FLASH; return false; }
    _open = true;
    mbedtls_sha256_init(&_sha);
    mbedtls_sha256_starts(&_sha, 0);
    return true;
  }
  size_t write(const uint8_t* d, size_t n) override {
    if (!_open || _got + n > _m->size) { _err = Str::OTA_E_SIZE; return 0; }
    mbedtls_sha256_update(&_sha, d, n);
    if (esp_ota_write(_h, d, n) != ESP_OK) { _err = Str::OTA_E_FLASH; return 0; }
    if (_sd && *_sd && _sd->write(d, n) != n) {   // SD problem → no backup, the install goes on
      olog("[OTA] SD write failed - continuing without a backup");
      _sd->close();
      _sd = nullptr;
    }
    _got += n;
    info.progress = (uint8_t)((uint64_t)_got * 100 / _m->size);
    // The download loop never blocks while data keeps coming (TLS decrypt + flash write)
    // → let IDLE0 run, otherwise the task watchdog restarts the board.
    vTaskDelay(1);
    return n;
  }
  size_t write(uint8_t b) override { return write(&b, 1); }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}

  // Checks size + SHA-256, then switches the boot slot. false → slot discarded.
  bool finish(const char* version) {
    if (!_open) return false;
    _open = false;
    uint8_t d[32];
    char hex[65];
    mbedtls_sha256_finish(&_sha, d);
    mbedtls_sha256_free(&_sha);
    hexOf(d, 32, hex);
    if (_got != _m->size) { esp_ota_abort(_h); _err = Str::OTA_E_SIZE; olog("[OTA] got %lu of %lu bytes", (unsigned long)_got, (unsigned long)_m->size); return false; }
    if (strcmp(hex, _m->sha) != 0) { esp_ota_abort(_h); _err = Str::OTA_E_HASH; olog("[OTA] SHA-256 mismatch"); return false; }
    esp_err_t e = esp_ota_end(_h);                 // also validates the image
    if (e == ESP_OK) e = esp_ota_set_boot_partition(_part);
    if (e != ESP_OK) { _err = Str::OTA_E_FLASH; olog("[OTA] activation failed: %s", esp_err_to_name(e)); return false; }
    setSlotVersion(_part, version);
    return true;
  }
  void abort() {
    if (_open) { esp_ota_abort(_h); mbedtls_sha256_free(&_sha); _open = false; }
  }
  Str error() const { return _err; }
  uint32_t received() const { return _got; }
  File* sd() const { return _sd; }
  const esp_partition_t* partition() const { return _part; }

private:
  const Manifest* _m = nullptr;
  File* _sd = nullptr;
  const esp_partition_t* _part = nullptr;
  esp_ota_handle_t _h = 0;
  mbedtls_sha256_context _sha;
  uint32_t _got = 0;
  bool _open = false;
  Str _err = Str::OTA_V_NEVER;
};

// ------------------------------------------------------------
//  SD backups: /Firmware/esp32-s3-rtpmidi-to-usb-v<ver>-app.bin + -v<ver>.json
// ------------------------------------------------------------
static String backupBin(const char* v)  { return String(FW_DIR) + "/" + PROJECT + "-v" + v + "-app.bin"; }
static String backupJson(const char* v) { return String(FW_DIR) + "/" + PROJECT + "-v" + v + ".json"; }

// Versions that have a complete backup (bin + json), newest first
static int listBackups(char vers[][12], int max) {
  int n = 0;
  if (!sdMounted()) return 0;
  File dir = sdFs().open(FW_DIR);
  if (!dir || !dir.isDirectory()) return 0;
  String pre = String(PROJECT) + "-v";
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    String name = f.name();
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    f.close();
    if (!name.startsWith(pre) || !name.endsWith(".json")) continue;
    String v = name.substring(pre.length(), name.length() - 5);
    if (v.length() == 0 || v.length() >= 12 || !sdFs().exists(backupBin(v.c_str()))) continue;
    if (n < max) strlcpy(vers[n++], v.c_str(), 12);
  }
  dir.close();
  for (int i = 0; i < n; i++)              // sort, newest first
    for (int k = i + 1; k < n; k++)
      if (verCmp(vers[k], vers[i]) > 0) { char t[12]; strcpy(t, vers[i]); strcpy(vers[i], vers[k]); strcpy(vers[k], t); }
  return n;
}

static void pruneBackups() {
  char vers[16][12];
  int n = listBackups(vers, 16);
  for (int i = SD_KEEP_VERSIONS; i < n; i++) {
    sdFs().remove(backupBin(vers[i]));
    sdFs().remove(backupJson(vers[i]));
    olog("[OTA] SD backup v%s removed (keeping %d)", vers[i], SD_KEEP_VERSIONS);
  }
}

// Previous version for the menu: the other slot if it holds an older, valid image,
// otherwise the newest SD backup older than the running version.
static void findPrevious() {
  info.prev[0] = 0;
  info.prevOnSd = false;
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  if (other) {
    Preferences pr;
    String v;
    if (pr.begin("ota", true)) { v = pr.getString(slotKey(other).c_str(), ""); pr.end(); }
    esp_app_desc_t d;
    esp_ota_img_states_t st;
    bool bad = esp_ota_get_state_partition(other, &st) == ESP_OK &&
               (st == ESP_OTA_IMG_INVALID || st == ESP_OTA_IMG_ABORTED);
    if (v.length() && verCmp(v.c_str(), FW_VERSION) < 0 && !bad &&
        esp_ota_get_partition_description(other, &d) == ESP_OK) {
      strlcpy(info.prev, v.c_str(), sizeof(info.prev));
      return;
    }
  }
  char vers[16][12];
  int n = listBackups(vers, 16);
  for (int i = 0; i < n; i++) {
    if (verCmp(vers[i], FW_VERSION) < 0) {
      strlcpy(info.prev, vers[i], sizeof(info.prev));
      info.prevOnSd = true;
      return;
    }
  }
}

// ------------------------------------------------------------
//  Jobs (OTA task)
// ------------------------------------------------------------
static bool fetchManifest(Manifest& m) {
  Http h;
  if (!httpGet(h, manifestUrl)) {
    olog("[OTA] manifest: HTTP %d (%s)", info.httpCode, manifestUrl);
    info.result = netError();
    return false;
  }
  int len = h.http.getSize();
  String body = (len < 0 || len < (int)sizeof(latestText)) ? h.http.getString() : String();
  h.http.end();
  if (body.length() == 0 || body.length() >= sizeof(latestText) || !parseManifest(body.c_str(), m)) {
    olog("[OTA] manifest invalid (%u bytes)", body.length());
    info.result = Str::OTA_E_MANIFEST;
    return false;
  }
  if (!verifySignature(m)) { info.result = Str::OTA_E_SIG; return false; }
  strlcpy(latestText, body.c_str(), sizeof(latestText));
  return true;
}

static void doCheck() {
  info.state = OtaState::Checking;
  Manifest m;
  if (WiFi.status() != WL_CONNECTED) { info.result = Str::OTA_E_WIFI; info.state = OtaState::Idle; return; }
  if (!fetchManifest(m)) {
    if (info.httpCode == 404) {                 // the latest release has no manifest.json (older than
      info.available = false;                   // FW 3.2, or not uploaded yet) → nothing newer to install
      info.result = Str::OTA_V_UPTODATE;
      olog("[OTA] no manifest in the latest release -> up to date");
    }
    info.state = OtaState::Idle;
    return;
  }
  latest = m;
  haveLatest = true;
  info.available = verCmp(m.version, FW_VERSION) > 0;
  strlcpy(info.latest, m.version, sizeof(info.latest));
  info.result = info.available ? Str::OTA_V_NEW : Str::OTA_V_UPTODATE;
  olog("[OTA] latest v%s, running v%s -> %s", m.version, FW_VERSION, info.available ? "update available" : "up to date");
  info.state = OtaState::Idle;
}

static bool flashFromSd(const char* ver, const char* wantSha);

// SHA-256 of the first `size` bytes of a partition
static bool partitionSha(const esp_partition_t* p, uint32_t size, char* hex) {
  static constexpr uint32_t BUF = 4096;
  uint8_t* buf = (uint8_t*)malloc(BUF);          // heap only while hashing (TLS needs the RAM later)
  if (!buf) return false;
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  bool ok = true;
  for (uint32_t off = 0; off < size; off += BUF) {
    uint32_t n = size - off < BUF ? size - off : BUF;
    if (esp_partition_read(p, off, buf, n) != ESP_OK) { ok = false; break; }
    mbedtls_sha256_update(&c, buf, n);
    info.progress = (uint8_t)((uint64_t)(off + n) * 100 / size);
    if ((off & 0xFFFF) == 0) vTaskDelay(1);
  }
  free(buf);
  uint8_t d[32];
  mbedtls_sha256_finish(&c, d);
  mbedtls_sha256_free(&c);
  hexOf(d, 32, hex);
  return ok;
}

// The release version is already on the board → install it without downloading:
// 1) the other OTA slot (left there by a rollback), 2) the SD backup.
// Both are checked against the SHA-256 of the signed manifest.
static bool installLocal(const Manifest& m) {
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  if (other && m.size <= other->size) {
    Preferences pr;
    String v;
    if (pr.begin("ota", true)) { v = pr.getString(slotKey(other).c_str(), ""); pr.end(); }
    esp_ota_img_states_t st;
    bool bad = esp_ota_get_state_partition(other, &st) == ESP_OK &&
               (st == ESP_OTA_IMG_INVALID || st == ESP_OTA_IMG_ABORTED);
    if (v == m.version && !bad) {
      info.state = OtaState::Flashing;
      info.progress = 0;
      char hex[65];
      if (partitionSha(other, m.size, hex) && strcmp(hex, m.sha) == 0) {
        esp_err_t e = esp_ota_set_boot_partition(other);   // also validates the image
        if (e == ESP_OK) { olog("[OTA] v%s already in slot %s - no download", m.version, other->label); return true; }
        olog("[OTA] slot %s: activation failed: %s", other->label, esp_err_to_name(e));
      } else {
        olog("[OTA] slot %s does not match v%s - downloading", other->label, m.version);
      }
    }
  }
  if (sdMounted() && sdFs().exists(backupBin(m.version)) && sdFs().exists(backupJson(m.version))) {
    olog("[OTA] installing v%s from the SD backup - no download", m.version);
    quietFail = true;
    bool ok = flashFromSd(m.version, m.sha);
    quietFail = false;
    if (ok) return true;
    olog("[OTA] SD backup failed - downloading");
  }
  return false;
}

static void doInstall() {
  info.progress = 0;
  doCheck();                                    // always the current manifest (fresh signature check)
  if (!info.available) {
    if (info.result == Str::OTA_V_UPTODATE) info.result = Str::OTA_V_UPTODATE;
    info.state = OtaState::Failed;
    return;
  }
  Manifest m = latest;
  strlcpy(info.target, m.version, sizeof(info.target));
  if (installLocal(m)) {                        // already on the board (other slot / SD backup)
    setPref("to", m.version);
    setPref("skip", "");
    skipVersion[0] = 0;
    info.progress = 100;
    info.state = OtaState::Done;
    return;
  }
  info.result = Str::OTA_V_NEW;                  // a failed local attempt is not the outcome
  info.state = OtaState::Downloading;
  info.progress = 0;
  char url[sizeof(m.url)];
  resolveUrl(m.url, url, sizeof(url));
  olog("[OTA] downloading v%s (%lu bytes) from %s", m.version, (unsigned long)m.size, url);

  // SD backup alongside (optional)
  bool sdOk = sdHold();
  File sdFile;
  String tmpPath = String(FW_DIR) + "/tmp.bin";
  if (sdOk) {
    if (!sdFs().exists(FW_DIR)) sdFs().mkdir(FW_DIR);
    sdFile = sdFs().open(tmpPath, FILE_WRITE);
  }

  // An interrupted download is retried (the slot is rewritten from the start).
  OtaWriter w;
  bool ok = false;
  quietFail = true;                              // the screen stays on "downloading" between tries
  for (int attempt = 1; attempt <= DL_ATTEMPTS && !ok; attempt++) {
    if (attempt > 1) {
      olog("[OTA] retry %d/%d", attempt, DL_ATTEMPTS);
      info.state = OtaState::Downloading;
      info.progress = 0;
      vTaskDelay(pdMS_TO_TICKS(2000));
      if (sdFile) { sdFile.close(); sdFile = sdFs().open(tmpPath, FILE_WRITE); }
    }
    if (!w.begin(m, sdFile ? &sdFile : nullptr)) { fail(w.error()); break; }
    Http h;
    if (!httpGet(h, url)) {
      olog("[OTA] firmware: HTTP %d", info.httpCode);
      w.abort();
      fail(netError());
      if (info.result == Str::OTA_E_HTTP) break;     // the server said no → no point retrying
      continue;
    }
    int len = h.http.getSize();
    if (len > 0 && (uint32_t)len != m.size) {
      olog("[OTA] size %d != manifest %lu", len, (unsigned long)m.size);
      h.http.end();
      w.abort();
      fail(Str::OTA_E_SIZE);
      break;
    }
    int r = h.http.writeToStream(&w);
    h.http.end();
    if (w.received() != m.size) {                // interrupted → network problem, not a bad file
      olog("[OTA] download stopped at %lu of %lu bytes (%d %s, heap %u)", (unsigned long)w.received(),
           (unsigned long)m.size, r, r < 0 ? HTTPClient::errorToString(r).c_str() : "",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
      snprintf(info.detail, sizeof(info.detail), "%lu/%lu kB", (unsigned long)(w.received() / 1024),
               (unsigned long)(m.size / 1024));
      w.abort();
      if (w.error() != Str::OTA_V_NEVER && w.error() != Str::OTA_E_SIZE) { fail(w.error()); break; }   // flash error
      fail(Str::OTA_E_NET);
      continue;
    }
    ok = w.finish(m.version);
    if (!ok) { fail(w.error() == Str::OTA_V_NEVER ? Str::OTA_E_NET : w.error()); break; }
  }
  quietFail = false;
  if (!ok) info.state = OtaState::Failed;

  File* sdf = w.sd();
  if (sdFile) sdFile.close();
  if (sdOk) {
    if (ok && sdf) {                             // keep the backup
      sdFs().remove(backupBin(m.version));
      sdFs().rename(tmpPath, backupBin(m.version));
      String json = latestText;
      File j = sdFs().open(backupJson(m.version), FILE_WRITE);
      if (j) { j.print(json); j.close(); }
      olog("[OTA] backup %s", backupBin(m.version).c_str());
      pruneBackups();
    } else {
      sdFs().remove(tmpPath);
    }
    sdRelease();
  }
  if (!ok) return;

  setPref("to", m.version);
  setPref("skip", "");
  skipVersion[0] = 0;
  info.progress = 100;
  olog("[OTA] v%s installed in %s - restarting", m.version, w.partition()->label);
  info.state = OtaState::Done;
}

// Install a backup from the SD card (signature + SHA-256 checked again)
static bool flashFromSd(const char* ver, const char* wantSha = nullptr) {
  info.state = OtaState::Flashing;
  info.progress = 0;
  if (!sdHold()) { fail(Str::OTA_E_SD); return false; }
  bool ok = false;
  Manifest m;
  size_t len = 0;
  uint8_t* json = sdReadAll(backupJson(ver).c_str(), len, sizeof(latestText) - 1);
  if (!json) { fail(Str::OTA_E_SD); sdRelease(); return false; }
  String text((const char*)json, len);
  free(json);
  if (!parseManifest(text.c_str(), m) || strcmp(m.version, ver) != 0) fail(Str::OTA_E_MANIFEST);
  else if (!verifySignature(m)) fail(Str::OTA_E_SIG);
  else if (wantSha && strcmp(m.sha, wantSha) != 0) { olog("[OTA] SD backup v%s differs from the release", ver); fail(Str::OTA_E_HASH); }
  else {
    File f = sdFs().open(backupBin(ver), FILE_READ);
    OtaWriter w;
    if (!f) fail(Str::OTA_E_SD);
    else if (!w.begin(m, nullptr)) fail(w.error());
    else {
      uint8_t* buf = (uint8_t*)malloc(4096);     // heap only while flashing
      bool rd = buf != nullptr;
      while (rd && f.available()) {
        int n = f.read(buf, 4096);
        if (n <= 0 || w.write(buf, n) != (size_t)n) { rd = false; break; }
        vTaskDelay(1);
      }
      free(buf);
      if (!rd) { w.abort(); fail(w.error() == Str::OTA_V_NEVER ? Str::OTA_E_SD : w.error()); }
      else if (!w.finish(m.version)) fail(w.error());
      else ok = true;
    }
    if (f) f.close();
  }
  sdRelease();
  return ok;
}

static void doRollback() {
  strlcpy(info.target, info.prev, sizeof(info.target));
  bool ok = false;
  if (!info.prev[0]) { fail(Str::OTA_E_NO_PREV); return; }
  if (!info.prevOnSd) {
    const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
    esp_err_t e = other ? esp_ota_set_boot_partition(other) : ESP_FAIL;
    if (e == ESP_OK) { ok = true; olog("[OTA] rollback: boot slot %s (v%s)", other->label, info.prev); }
    else olog("[OTA] rollback via slot failed: %s", esp_err_to_name(e));
  }
  if (!ok) {
    olog("[OTA] rollback: installing v%s from the SD backup", info.prev);
    ok = flashFromSd(info.prev);
  }
  if (!ok) { if (info.state != OtaState::Failed) fail(Str::OTA_E_NO_PREV); return; }
  setPref("skip", FW_VERSION);                 // auto mode must not reinstall what we left
  setPref("to", info.prev);
  info.progress = 100;
  info.state = OtaState::Done;
}

static void otaTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    for (;;) {
      Job j = job;
      if (j == J_CHECK) doCheck();
      else if (j == J_INSTALL) doInstall();
      else if (j == J_ROLLBACK) doRollback();
      Job q = queued;
      queued = J_NONE;
      if (q == J_NONE || info.state == OtaState::Done) { job = J_NONE; break; }
      olog("[OTA] starting the queued %s", q == J_INSTALL ? "install" : "rollback");
      if (q == J_INSTALL) { info.state = OtaState::Downloading; info.progress = 0; }
      else                { info.state = OtaState::Flashing; info.progress = 0; }
      job = q;
    }
  }
}

// Refused → the progress screen must not stay on "downloading": show why.
static bool refuse(Str why, const char* what) {
  info.result = why;
  info.state = OtaState::Failed;
  olog("[OTA] %s refused (job %d, task %s)", what, (int)job, taskHandle ? "ok" : "missing");
  return false;
}

static bool startJob(Job j) {
  if (j != J_CHECK) {
    if (j == J_INSTALL) strlcpy(info.target, info.latest, sizeof(info.target));
    else                strlcpy(info.target, info.prev, sizeof(info.target));
  }
  if (!taskHandle) return j == J_CHECK ? false : refuse(Str::OTA_E_BUSY, "start");
  if (info.state == OtaState::Done) return false;
  if (job != J_NONE) {
    if (j == J_CHECK) return false;
    if (job == J_CHECK && queued == J_NONE) {    // the automatic check is running → right after it
      queued = j;
      info.progress = 0;
      olog("[OTA] %s queued after the running check", j == J_INSTALL ? "install" : "rollback");
      return true;
    }
    return refuse(Str::OTA_E_BUSY, j == J_INSTALL ? "install" : "rollback");
  }
  job = j;
  if (j == J_CHECK) info.state = OtaState::Checking;
  if (j == J_INSTALL) { info.state = OtaState::Downloading; info.progress = 0; }
  if (j == J_ROLLBACK) { info.state = OtaState::Flashing; info.progress = 0; }
  xTaskNotifyGive(taskHandle);
  return true;
}

// ------------------------------------------------------------
//  Public
// ------------------------------------------------------------
// mbedTLS allocates its ~40 KB per TLS connection from internal RAM only (sdkconfig of the
// Arduino libs) → "TLS no mem". With PSRAM it goes there instead (internal RAM as a fallback).
static void* tlsCalloc(size_t n, size_t size) {
  return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void otaBegin() {
  if (psramFound()) {
    mbedtls_platform_set_calloc_free(tlsCalloc, free);
    olog("[OTA] PSRAM %u kB free - TLS buffers in PSRAM", (unsigned)(ESP.getFreePsram() / 1024));
  } else {
    olog("[OTA] no PSRAM - TLS buffers in internal RAM");
  }
#ifdef OTA_TEST_URL
  const char* def = OTA_TEST_URL;                // test builds only (-DOTA_TEST_URL=...)
#else
  const char* def = DEFAULT_MANIFEST_URL;
#endif
  strlcpy(manifestUrl, settings.otaUrl[0] ? settings.otaUrl : def, sizeof(manifestUrl));
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  info.pendingVerify = running && esp_ota_get_state_partition(running, &st) == ESP_OK &&
                       st == ESP_OTA_IMG_PENDING_VERIFY;
  Preferences pr;
  if (pr.begin("ota", false)) {
    if (running) pr.putString(slotKey(running).c_str(), FW_VERSION);
    String to = pr.getString("to", "");
    info.justUpdated = to.length() && to == FW_VERSION;
    strlcpy(skipVersion, pr.getString("skip", "").c_str(), sizeof(skipVersion));
    pr.end();
  }
  findPrevious();
  xTaskCreatePinnedToCore(otaTask, "ota", 16384, nullptr, 1, &taskHandle, 0);
}

bool otaCheckNow() {
  if (WiFi.status() != WL_CONNECTED) { info.result = Str::OTA_E_WIFI; return false; }
  checkWasAuto = false;
  return startJob(J_CHECK);
}

bool otaInstall() {
  if (!info.available) { info.result = info.latest[0] ? Str::OTA_V_UPTODATE : Str::OTA_V_NEVER; return false; }
  if (WiFi.status() != WL_CONNECTED) { info.result = Str::OTA_E_WIFI; info.state = OtaState::Failed; return false; }
  if (app.rtpConnected) { info.result = Str::OTA_E_RTP; info.state = OtaState::Failed; return false; }
  if (!powerOk(MIN_BATT_PCT)) { info.result = Str::OTA_E_POWER; info.state = OtaState::Failed; return false; }
  return startJob(J_INSTALL);
}

bool otaRollback() {
  if (!info.prev[0])    { info.result = Str::OTA_E_NO_PREV; info.state = OtaState::Failed; return false; }
  if (app.rtpConnected) { info.result = Str::OTA_E_RTP; info.state = OtaState::Failed; return false; }
  if (info.prevOnSd && !powerOk(MIN_BATT_PCT)) { info.result = Str::OTA_E_POWER; info.state = OtaState::Failed; return false; }
  return startJob(J_ROLLBACK);
}

void otaLoop(void (*log)(const char*)) {
  // log lines from the task
  while (logTail != logHead) {
    char line[120];
    portENTER_CRITICAL(&logMux);
    memcpy(line, logQ[logTail], sizeof(line));
    logTail = (logTail + 1) % LOGQ;
    portEXIT_CRITICAL(&logMux);
    log(line);
  }
  uint32_t now = millis();

  // the new version has been running long enough → confirm it (no rollback any more)
  if (info.pendingVerify && now > CONFIRM_MS) {
    esp_ota_mark_app_valid_cancel_rollback();
    info.pendingVerify = false;
    setPref("to", "");
    char l[64];
    snprintf(l, sizeof(l), "[OTA] v%s confirmed", FW_VERSION);
    log(l);
  }

  if (app.rtpConnected) lastRtpMs = now;
  if (settings.otaMode == OTA_OFF || job != J_NONE || info.state == OtaState::Done) return;
  if (WiFi.status() != WL_CONNECTED) return;

  // periodic check
  if (!nextCheckMs) nextCheckMs = now + FIRST_CHECK_MS;
  if ((int32_t)(now - nextCheckMs) >= 0) {
    nextCheckMs = now + CHECK_EVERY_MS;
    checkWasAuto = true;
    startJob(J_CHECK);
    return;
  }
  // a failed automatic check → try again sooner
  if (checkWasAuto && info.state == OtaState::Idle &&
      (info.result == Str::OTA_E_NET || info.result == Str::OTA_E_HTTP)) {
    checkWasAuto = false;
    nextCheckMs = now + RETRY_MS;
  }

  // auto install: only with external power (or a full battery), without an RTP session for a while
  if (settings.otaMode == OTA_AUTO && info.available && strcmp(info.latest, skipVersion) != 0 &&
      powerOk(AUTO_MIN_BATT_PCT) && !app.rtpConnected && now > AUTO_IDLE_MS && now - lastRtpMs > AUTO_IDLE_MS &&
      info.state == OtaState::Idle) {
    char l[64];
    snprintf(l, sizeof(l), "[OTA] auto install v%s", info.latest);
    log(l);
    settingsSave();                              // the new firmware starts from these settings
    otaInstall();
  }
}
