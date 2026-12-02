// ============================================================
//  lang.h  —  GUI languages (EN / CZ)
//
//  Every text shown on the display goes through tr(). The language is chosen
//  in the menu (Language) or with `language = en | cz` in config.ini.
//  Logs, config.ini and docs are English only.
//
//  The display fonts are 7-bit ASCII → Czech texts are written without
//  diacritics.
//
//  Adding a string: add one X(...) line below (id, English, Czech).
// ============================================================
#pragma once
#include <Arduino.h>

enum Lang : uint8_t { LANG_EN = 0, LANG_CZ = 1, LANG_COUNT };

#define LANG_STRINGS(X)                                                                  \
  /* --- header / status rows --- */                                                     \
  X(WIFI_OFF,        "Wi-Fi off",             "Wi-Fi vyp.")                              \
  X(CHARGING,        "charging",              "nabiji")                                  \
  X(CONNECTING,      "connecting...",         "pripojuji...")                            \
  X(OFF,             "off",                   "vypnuto")                                 \
  X(CONNECTED,       "connected",             "pripojeno")                               \
  X(INVITING_MAC,    "inviting Mac...",       "zvu Mac...")                              \
  X(WAITING_MAC,     "waiting for Mac",       "ceka na Mac")                             \
  X(NO_NETWORK,      "no network",            "bez site")                                \
  X(NOT_FOUND,       "not found",             "nenalezen")                               \
  /* --- USB-MIDI diagnostics --- */                                                     \
  X(USB_NO_MIDI,     "no MIDI",               "bez MIDI")                                \
  X(USB_NO_OUT,      "no OUT",                "bez OUT")                                 \
  X(USB_CLAIM_ERR,   "claim err",             "chyba claim")                             \
  X(USB_ALLOC_ERR,   "alloc err",             "chyba alloc")                             \
  /* --- menu --- */                                                                     \
  X(MENU_TITLE,      "MENU",                  "MENU")                                    \
  X(MENU_HINT,       "-/+ select  PWR ok",    "-/+ vyber  PWR ok")                       \
  X(M_TIMEOUT,       "Display off",           "Zhasnuti")                                \
  X(M_BRIGHT,        "Brightness",            "Jas")                                     \
  X(M_BUTTONS,       "Buttons -/+",           "Tlacitka -/+")                            \
  X(M_ALERT,         "Alerts",                "Upozorneni")                              \
  X(M_BEEP,          "Beep",                  "Pipnuti")                                 \
  X(M_DEBUG,         "Debug log",             "Debug log")                               \
  X(M_LANG,          "Language",              "Jazyk")                                   \
  X(M_POWER,         "Power mode",            "Napajeni")                                \
  X(M_UPDATE,        "Update",                "Aktualizace")                             \
  X(M_SAVE,          "Save config to SD",     "Ulozit config na SD")                     \
  X(M_RELOAD,        "Load config.ini",       "Nacist config.ini")                       \
  X(M_INFO,          "Info",                  "Info")                                    \
  X(M_BACK,          "Back",                  "Zpet")                                    \
  X(M_FORMAT,        "Format SD card",        "Formatovat SD kartu")                     \
  X(M_OFF,           "Power off",             "Vypnout")                                 \
  X(V_NEVER,         "never",                 "nikdy")                                   \
  X(V_PATCH,         "patch",                 "patch")                                   \
  X(V_WAKE_ONLY,     "wake only",             "jen budi")                                \
  X(V_YES,           "yes",                   "ano")                                     \
  X(V_NO,            "no",                    "ne")                                      \
  X(V_OFF,           "off",                   "vyp")                                     \
  X(V_NO_SD,         " (no SD)",              " (bez SD)")                               \
  X(V_PWR_AGAIN,     "PWR again!",            "znovu PWR!")                              \
  X(V_LANG_NAME,     "English",               "Cestina")                                 \
  X(V_AUTO,          "auto",                  "auto")                                    \
  X(V_BATTERY,       "battery",               "baterie")                                 \
  X(V_PERF,          "performance",           "vykon")                                   \
  X(V_NOTIFY,        "notify",                "oznamit")                                 \
  X(V_NONE,          "-",                     "-")                                       \
  /* --- update menu --- */                                                              \
  X(UPD_TITLE,       "UPDATE",                "AKTUALIZACE")                             \
  X(U_CHECK,         "Check now",             "Hledat novou")                            \
  X(U_INSTALL,       "Install",               "Instalovat")                              \
  X(U_ROLLBACK,      "Previous version",      "Predchozi verze")                         \
  X(U_MODE,          "Auto check",            "Kontrola")                                \
  X(U_SD,            " SD",                   " SD")                                     \
  X(OTA_V_NEVER,     "not checked",           "nehledano")                               \
  X(OTA_V_CHECKING,  "checking...",           "hledam...")                               \
  X(OTA_V_UPTODATE,  "up to date",            "aktualni")                                \
  X(OTA_V_NEW,       "new",                   "nova")                                    \
  X(OTA_E_NET,       "no internet",           "bez internetu")                           \
  X(OTA_E_HTTP,      "server error",          "chyba serveru")                           \
  X(OTA_E_WIFI,      "no Wi-Fi",              "bez Wi-Fi")                               \
  X(OTA_E_MANIFEST,  "bad manifest",          "vadny manifest")                          \
  X(OTA_E_SIG,       "bad signature",         "neplatny podpis")                         \
  X(OTA_E_HASH,      "checksum mismatch",     "nesedi soucet")                           \
  X(OTA_E_SIZE,      "wrong size",            "spatna velikost")                         \
  X(OTA_E_FLASH,     "flash write error",     "chyba zapisu")                            \
  X(OTA_E_SD,        "SD read error",         "chyba SD karty")                          \
  X(OTA_E_RTP,       "stop RTP session",      "ukonci RTP session")                      \
  X(OTA_E_POWER,     "connect power",         "pripoj napajeni")                         \
  X(OTA_E_BUSY,      "busy, try again",       "zaneprazdneno, znovu")                    \
  X(OTA_E_NO_PREV,   "no previous version",   "neni predchozi")                          \
  /* --- update progress screen --- */                                                   \
  X(OTA_DOWNLOADING, "Downloading",           "Stahuji")                                 \
  X(OTA_FLASHING,    "Installing from SD",    "Instaluji z SD")                          \
  X(OTA_CHECKING,    "Checking...",           "Hledam...")                               \
  X(OTA_DONE,        "Done - restarting",     "Hotovo - restart")                        \
  X(OTA_FAILED,      "Update failed",         "Aktualizace selhala")                     \
  X(OTA_KEEP_POWER,  "keep the power on",     "nevypinej napajeni")                      \
  X(FOOT_UPDATE,     "update",                "aktualizace")                             \
  /* --- info screen --- */                                                              \
  X(I_WAIT_CONNECT,  "waiting for Connect",   "ceka na Connect")                         \
  X(I_MEASURED,      "(measured)",            "(mereno)")                                \
  X(I_ESTIMATE,      "(estimate)",            "(odhad)")                                 \
  X(I_UPTIME,        "Uptime",                "Bezi")                                    \
  X(I_POWER,         "Power",                 "Napajeni")                                \
  X(I_EXT,           "USB 5V",                "USB 5V")                                  \
  X(I_BEEP,          "Beep",                  "Pip")                                     \
  /* --- audio status --- */                                                             \
  X(AUD_NONE,        "-",                     "-")                                       \
  X(AUD_OK,          "OK",                    "OK")                                      \
  X(AUD_I2S_ERR,     "I2S error",             "chyba I2S")                               \
  X(AUD_NOT_FOUND,   "ES8311 not found",      "ES8311 nenalezen")                        \
  /* --- SD / config.ini status --- */                                                   \
  X(SD_NONE,         "-",                     "-")                                       \
  X(SD_NO_CARD,      "no SD card",            "SD karta neni")                           \
  X(SD_CREATED,      "config.ini created",    "config.ini vytvoren")                     \
  X(SD_UNCHANGED,    "config.ini unchanged",  "config.ini beze zmeny")                   \
  X(SD_LOADED,       "config.ini loaded",     "config.ini nacten")                       \
  X(SD_SAVED,        "config.ini saved",      "config.ini ulozen")                       \
  X(SD_SAVE_ERR,     "config.ini - error",    "config.ini - chyba")                      \
  X(SD_FORMATTED,    "SD formatted",          "SD zformatovana")                         \
  X(SD_FORMAT_FAIL,  "format failed",         "format selhal")                           \
  /* --- full-screen alerts (line 1 / line 2 must fit 240 px in 18pt bold) --- */        \
  X(AL_ZOOM_1,       "USB HOST",              "USB HOST")                                \
  X(AL_ZOOM_2,       "OFFLINE",               "ODPOJEN")                                 \
  X(AL_ZOOM_D,       "check USB cable",       "zkontroluj USB kabel")                    \
  X(AL_ABLETON_1,    "RTP-MIDI",              "RTP-MIDI")                                \
  X(AL_ABLETON_2,    "OFFLINE",               "ODPOJEN")                                 \
  X(AL_ABLETON_D,    "RTP-MIDI link lost",    "RTP-MIDI spojeni spadlo")                 \
  X(AL_WIFI_1,       "WI-FI",                 "WI-FI")                                   \
  X(AL_WIFI_2,       "LOST",                  "VYPADEK")                                 \
  X(AL_WIFI_D,       "reconnecting...",       "pripojuji znovu...")                      \
  X(AL_BATT_1,       "LOW",                   "SLABA")                                   \
  X(AL_BATT_2,       "BATTERY",               "BATERIE")                                 \
  X(AL_BATT_LEFT,    "%d%% left",             "zbyva %d%%")                              \
  X(AL_HINT,         "button = close",        "tlacitko = zavrit")                       \
  /* --- full-screen "all connected" (green) --- */                                      \
  X(OK_1,            "ALL",                   "VSE")                                     \
  X(OK_2,            "CONNECTED",             "PRIPOJENO")                               \
  X(OK_D,            "ready to play",         "pripraveno")                              \
  /* --- messages --- */                                                                 \
  X(MSG_CONFIG,      "config.ini",            "config.ini")                              \
  X(MSG_SAVING,      "saving to SD...",       "ukladam na SD...")                        \
  X(MSG_LOADING,     "loading from SD...",    "nacitam z SD...")                         \
  X(MSG_SAVED,       "saved to SD",           "ulozeno na SD")                           \
  X(MSG_LOADED,      "Settings loaded",       "Nastaveni nacteno")                       \
  X(MSG_RESTARTING,  "restarting...",         "restartuji...")                           \
  X(MSG_FORMATTING,  "Formatting SD...",      "Formatuji SD...")                         \
  X(MSG_KEEP_CARD,   "don't remove the card", "nevytahuj kartu")                         \
  X(MSG_FORMAT_FAIL, "Format failed",         "Format selhal")                           \
  X(MSG_CARD_IN,     "is a card inserted?",   "je vlozena karta?")                       \
  X(MSG_POWER_OFF,   "Powering off...",       "Vypinam...")                              \
  X(MSG_RELEASE,     "release the button",    "pust tlacitko")                           \
  X(MSG_CANT_OFF,    "Cannot power off",      "Nelze vypnout")                           \
  X(MSG_USB_POWER,   "powered from USB",      "napajeno z USB")

enum class Str : uint16_t {
#define LANG_ENUM(id, en, cz) id,
  LANG_STRINGS(LANG_ENUM)
#undef LANG_ENUM
  COUNT
};

// Text in the current GUI language (settings.language).
const char* tr(Str id);
