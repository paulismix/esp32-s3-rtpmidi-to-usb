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
#include <ESP_I2S.h>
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

static I2SClass      i2s;
static QueueHandle_t beepQueue = nullptr;
static uint8_t       esAddr = 0x18;
static bool          wireStarted = false;
static volatile AudioStatus audioStatus = AudioStatus::None;   // no beep yet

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
    i2s.write((const uint8_t*)buf, n * 4);
    done += n;
  }
}

static void beepTask(void*) {
  BeepReq r;
  for (;;) {
    if (xQueueReceive(beepQueue, &r, portMAX_DELAY) != pdTRUE) continue;

    i2s.setPins(PIN_SCLK, PIN_LRCK, PIN_DSDIN, PIN_ASDOUT, PIN_MCLK);
    if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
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
      // i2s.write() returns once the data is queued to DMA (~90 ms of audio) → silence,
      // so the tone plays completely, and only then turn the amplifier off
      writeTone(0, TAIL_MS);
      delay(20);
      digitalWrite(PIN_PA_CTRL, LOW);
      codecOff();
      audioStatus = AudioStatus::Ok;
    } else {
      audioStatus = AudioStatus::NotFound;
    }
    i2s.end();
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

