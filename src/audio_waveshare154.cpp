// ============================================================
//  audio_waveshare154.cpp  —  beep via the ES8311 codec + NS4150B amplifier
//
//  Pins (Waveshare ESP32-S3-LCD-1.54 schematic):
//    Codec I2C: SDA GPIO42, SCL GPIO41 (shared with touch and IMU), address 0x18
//    I2S: MCLK GPIO8, SCLK GPIO9, LRCK GPIO10, ASDOUT GPIO11 (codec → ESP), DSDIN GPIO12 (ESP → codec)
//    PA_CTRL GPIO7 = NS4150B amplifier enable
//
//  To save battery everything is off and is powered only for the beep (~0.2 s):
//  I2S start → init ES8311 → amplifier → tones → amplifier off → ES8311 power-down → I2S stop.
//  Runs in its own task, loop() (MIDI) is never blocked.
//
//  ES8311 registers follow the official Espressif driver (esp-bsp/components/es8311):
//  slave mode, MCLK from pin 4.096 MHz (256 × 16 kHz), I2S 16 bit.
// ============================================================

#include <Wire.h>
#include <driver/i2s_std.h>
#include <esp_heap_caps.h>
#include <sdkconfig.h>
#include "board.h"

static constexpr int PIN_I2C_SDA = 42;
static constexpr int PIN_I2C_SCL = 41;
static constexpr int PIN_MCLK    = 8;
static constexpr int PIN_SCLK    = 9;
static constexpr int PIN_LRCK    = 10;
static constexpr int PIN_ASDOUT  = 11;
static constexpr int PIN_DSDIN   = 12;
static constexpr int PIN_PA_CTRL = 7;

static constexpr uint32_t SAMPLE_RATE = 16000;
static constexpr uint16_t AMP_WARMUP_MS = 150;   // amplifier start-up after PA_CTRL HIGH
static constexpr uint16_t TAIL_MS       = 250;   // let the DMA buffer play out before power-off

struct BeepReq {
  uint16_t freq[3];
  uint16_t ms[3];
  uint8_t  count;
  uint8_t  volume;
};

static QueueHandle_t beepQueue = nullptr;
static uint8_t       esAddr = 0x18;
static bool          wireStarted = false;
static volatile AudioStatus audioStatus = AudioStatus::None;   // no beep yet
static i2s_chan_handle_t    tx = nullptr;
static volatile uint16_t    audioErr = 0;        // esp_err_t of the last I2S failure
static volatile uint8_t     audioErrStage = 0;   // 1 = new channel, 2 = init, 3 = enable

// The driver says what is wrong only in its error log (serial is not available, the USB
// port is the host) → catch the last error line while starting, shown on Info.
static char         errLine[64] = "";
static vprintf_like_t prevLog = nullptr;
static int catchLog(const char* fmt, va_list ap) {
  char line[160];
  va_list cp;
  va_copy(cp, ap);
  vsnprintf(line, sizeof(line), fmt, cp);
  va_end(cp);
  if (line[0] == 'E') {                              // "E (123) i2s_std: i2s_std_set_clock(123): ..."
    const char* m = strrchr(line, ':');               // the message after the last ':'
    const char* f = strstr(line, ") ");
    char out[sizeof(errLine)];
    snprintf(out, sizeof(out), "%s", (m && m[1]) ? m + 2 : (f ? f + 2 : line));
    size_t n = strlen(out);
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = 0;
    if (n && !errLine[0]) strlcpy(errLine, out, sizeof(errLine));   // the first one = the cause
  }
  return prevLog ? prevLog(fmt, ap) : vprintf(fmt, ap);
}

// I2S straight over the ESP-IDF driver (the ESP_I2S wrapper only says "failed"):
// master, Philips 16 bit stereo, MCLK = 256 × fs = 4.096 MHz for the ES8311.
// The channel is created once and kept; between beeps it is only disabled (clocks stopped).
//
// PSRAM: the driver allocates its channel context with MALLOC_CAP_DEFAULT, which may land
// in PSRAM, but the Arduino libs are built with GDMA_ISR_IRAM_SAFE → the GDMA driver refuses
// it ("user context not in internal RAM"). So while the channel is created, the free PSRAM
// is taken for a moment and the driver has to use internal RAM.
static bool i2sCreate();
static bool i2sCreateInternal() {
  static constexpr int MAXP = 24;
  void* hold[MAXP];
  int n = 0;
  if (psramFound()) {
    heap_caps_malloc_extmem_enable(SIZE_MAX);
    while (n < MAXP) {
      size_t b = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
      if (b < 16) break;
      void* p = heap_caps_malloc(b, MALLOC_CAP_SPIRAM);
      if (!p) break;
      hold[n++] = p;
    }
  }
  bool ok = i2sCreate();
  while (n) heap_caps_free(hold[--n]);
  if (psramFound()) heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
  return ok;
}

static bool i2sCreate() {
  i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
  cc.auto_clear = true;                              // underrun → silence, not a buzz
  esp_err_t e = i2s_new_channel(&cc, &tx, nullptr);
  if (e != ESP_OK) { tx = nullptr; audioErr = e; audioErrStage = 1; return false; }
  i2s_std_config_t sc = {};
  i2s_std_clk_config_t clk = {};                     // (the IDF macro does not compile in C++)
  clk.sample_rate_hz = SAMPLE_RATE;
  clk.clk_src = I2S_CLK_SRC_DEFAULT;
  clk.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  i2s_std_slot_config_t slot = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  sc.clk_cfg = clk;
  sc.slot_cfg = slot;
  sc.gpio_cfg.mclk = (gpio_num_t)PIN_MCLK;
  sc.gpio_cfg.bclk = (gpio_num_t)PIN_SCLK;
  sc.gpio_cfg.ws   = (gpio_num_t)PIN_LRCK;
  sc.gpio_cfg.dout = (gpio_num_t)PIN_DSDIN;
  sc.gpio_cfg.din  = I2S_GPIO_UNUSED;
  errLine[0] = 0;
  prevLog = esp_log_set_vprintf(catchLog);
  e = i2s_channel_init_std_mode(tx, &sc);
  esp_log_set_vprintf(prevLog);
  if (e != ESP_OK) { audioErr = e; audioErrStage = 2; i2s_del_channel(tx); tx = nullptr; return false; }
  return true;
}

static bool i2sStart() {
  if (!tx && !i2sCreateInternal()) return false;
  esp_err_t e = i2s_channel_enable(tx);
  if (e != ESP_OK) { audioErr = e; audioErrStage = 3; return false; }
  return true;
}

static void i2sStop() {
  if (tx) i2s_channel_disable(tx);
}

static void i2sWrite(const void* d, size_t n) {
  size_t w = 0;
  if (tx) i2s_channel_write(tx, d, n, &w, pdMS_TO_TICKS(500));
}

// ------------------------------------------------------------
//  ES8311 over I2C
// ------------------------------------------------------------
static bool esWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(esAddr);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static uint8_t esRead(uint8_t reg) {
  Wire.beginTransmission(esAddr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return 0;
  if (Wire.requestFrom((int)esAddr, 1) != 1) return 0;
  return Wire.read();
}

static bool esProbe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

// Volume 1–100 % → DAC volume (0xBF = 0 dB, 0.5 dB steps): 100 % = 0 dB, 50 % = −20 dB
static uint8_t volumeReg(uint8_t vol) {
  if (vol == 0) return 0;
  int reg = 0xBF - (100 - vol) * 8 / 10;
  return (uint8_t)constrain(reg, 1, 0xBF);
}

static bool codecInit(uint8_t vol) {
  if (!wireStarted) {
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 100000);
    wireStarted = true;
  }
  if (esProbe(0x18)) esAddr = 0x18;
  else if (esProbe(0x19)) esAddr = 0x19;
  else return false;

  // reset + power-on
  esWrite(0x00, 0x1F);
  delay(20);
  esWrite(0x00, 0x00);
  esWrite(0x00, 0x80);

  // clocks: MCLK from pin, all clocks on, SCLK not inverted
  esWrite(0x01, 0x3F);
  esWrite(0x06, esRead(0x06) & ~0x20);

  // dividers for MCLK 4.096 MHz / 16 kHz: pre_div 1, mult 1×, adc/dac_div 1, single speed,
  // LRCK 0x00FF, BCLK div 4, OSR 0x10
  esWrite(0x02, (esRead(0x02) & 0x07) | (0 << 5) | (0 << 3));
  esWrite(0x03, 0x10);
  esWrite(0x04, 0x10);
  esWrite(0x05, 0x00);
  esWrite(0x06, (esRead(0x06) & 0xE0) | (4 - 1));
  esWrite(0x07, esRead(0x07) & 0xC0);
  esWrite(0x08, 0xFF);

  // format: slave, I2S, 16 bit (SDP in/out)
  esWrite(0x00, esRead(0x00) & 0xBF);
  esWrite(0x09, 0x0C);
  esWrite(0x0A, 0x0C);

  // analog power, DAC, output
  esWrite(0x0D, 0x01);
  esWrite(0x0E, 0x02);
  esWrite(0x12, 0x00);
  esWrite(0x13, 0x10);
  esWrite(0x1C, 0x6A);
  esWrite(0x37, 0x08);

  // volume + unmute
  esWrite(0x32, volumeReg(vol));
  esWrite(0x31, esRead(0x31) & ~0x60);
  return true;
}

static void codecOff() {
  esWrite(0x32, 0x00);   // DAC volume 0
  esWrite(0x31, esRead(0x31) | 0x60);   // mute
  esWrite(0x12, 0x02);   // DAC power-down
  esWrite(0x0E, 0xFF);   // PGA / ADC modulator off
  esWrite(0x0D, 0xFA);
  esWrite(0x00, 0x1F);   // reset (digital part stopped)
  esWrite(0x01, 0x00);   // clocks off
  esWrite(0x0D, 0xFC);   // analog power-down
}

// ------------------------------------------------------------
//  Tone generation (stereo 16 bit, soft attack/release against clicks)
// ------------------------------------------------------------
static void writeTone(uint16_t freq, uint16_t ms) {
  static int16_t buf[256 * 2];
  const uint32_t total = SAMPLE_RATE * ms / 1000;
  const uint32_t ramp = SAMPLE_RATE / 200;           // 5 ms
  const float step = 2.0f * PI * freq / SAMPLE_RATE;
  float phase = 0;
  for (uint32_t done = 0; done < total;) {
    uint32_t n = min<uint32_t>(256, total - done);
    for (uint32_t i = 0; i < n; i++) {
      uint32_t k = done + i;
      float env = 1.0f;
      if (freq == 0) env = 0;
      else if (k < ramp) env = (float)k / ramp;
      else if (total - k < ramp) env = (float)(total - k) / ramp;
      int16_t v = (int16_t)(sinf(phase) * 14000.0f * env);
      phase += step;
      if (phase > 2.0f * PI) phase -= 2.0f * PI;
      buf[i * 2] = v;
      buf[i * 2 + 1] = v;
    }
    i2sWrite(buf, n * 4);
    done += n;
  }
}

static void beepTask(void*) {
  BeepReq r;
  for (;;) {
    if (xQueueReceive(beepQueue, &r, portMAX_DELAY) != pdTRUE) continue;

    if (!i2sStart()) {
      audioStatus = AudioStatus::I2sError;
      continue;
    }
    delay(5);                          // MCLK running → the codec can start
    if (codecInit(r.volume)) {
      writeTone(0, 20);                // silence, let the DAC settle
      digitalWrite(PIN_PA_CTRL, HIGH);
      // The NS4150B has a start-up delay (pop suppression) → it would swallow a short
      // tone right after power-on. So silence first.
      writeTone(0, AMP_WARMUP_MS);
      for (uint8_t i = 0; i < r.count; i++) {
        writeTone(r.freq[i], r.ms[i]);
        if (i + 1 < r.count) writeTone(0, 40);
      }
      // i2sWrite() returns once the data is queued to DMA (~90 ms of audio) → silence,
      // so the tone plays completely, and only then turn the amplifier off
      writeTone(0, TAIL_MS);
      delay(20);
      digitalWrite(PIN_PA_CTRL, LOW);
      codecOff();
      audioStatus = AudioStatus::Ok;
    } else {
      audioStatus = AudioStatus::NotFound;
    }
    i2sStop();
  }
}

void boardBeep(const uint16_t* freqHz, const uint16_t* durMs, uint8_t count, uint8_t volume) {
  if (!volume || !count) return;
  if (!beepQueue) {
    beepQueue = xQueueCreate(2, sizeof(BeepReq));
    xTaskCreatePinnedToCore(beepTask, "beep", 4096, nullptr, 1, nullptr, 1);
  }
  BeepReq r = {};
  r.count = min<uint8_t>(count, 3);
  r.volume = volume;
  for (uint8_t i = 0; i < r.count; i++) { r.freq[i] = freqHz[i]; r.ms[i] = durMs[i]; }
  xQueueSend(beepQueue, &r, 0);        // queue full → the beep is skipped
}

void boardAudioTask() {}

AudioStatus boardAudioStatus() { return audioStatus; }
uint8_t     boardAudioAddr()   { return esAddr; }
uint16_t    boardAudioErr()     { return audioErr; }
uint8_t     boardAudioErrStage(){ return audioErrStage; }
const char* boardAudioErrText() { return errLine; }

