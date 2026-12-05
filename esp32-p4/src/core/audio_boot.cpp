// Som de boot (~3 s) pelo codec ES8311 + amplificador NS4150 da placa (só P4).
// Roda numa tarefa própria para não atrasar o boot. Sem alto-falante ligado, nada se ouve.
// Pinos: padrão Waveshare ESP32-P4-WIFI6-Touch-LCD (iguais à ESP32-P4-Function-EV).
#include "audio_boot.h"
#include <Arduino.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <math.h>
#include "services/app_log.h"

static constexpr int PIN_MCLK = 13, PIN_BCLK = 12, PIN_WS = 10, PIN_DOUT = 9, PIN_PA = 53;
static constexpr uint8_t ES_ADDR = 0x18;
static constexpr uint32_t RATE = 16000;

static bool esWrite(uint8_t reg, uint8_t v) {
  Wire.beginTransmission(ES_ADDR); Wire.write(reg); Wire.write(v);
  return Wire.endTransmission() == 0;
}

// ES8311 escravo, MCLK = 256·fs, I2S 16 bits, só DAC.
static bool esInit() {
  if (!esWrite(0x00, 0x1F)) return false;        // reset
  delay(5);
  esWrite(0x00, 0x00);
  esWrite(0x45, 0x00);
  esWrite(0x01, 0x3F);                            // clocks ligados, MCLK do pino
  esWrite(0x02, 0x00);                            // pre_div 1, mult 1
  esWrite(0x03, 0x10); esWrite(0x04, 0x10);       // OSR
  esWrite(0x05, 0x00);
  esWrite(0x06, 0x07);                            // BCLK = MCLK/8
  esWrite(0x07, 0x00); esWrite(0x08, 0xFF);       // LRCK = MCLK/256
  esWrite(0x09, 0x0C); esWrite(0x0A, 0x0C);       // I2S, 16 bits
  esWrite(0x0B, 0x00); esWrite(0x0C, 0x00);
  esWrite(0x10, 0x1F); esWrite(0x11, 0x7F);
  esWrite(0x00, 0x80);                            // liga, modo escravo
  esWrite(0x0D, 0x01); esWrite(0x0E, 0x02);
  esWrite(0x12, 0x00); esWrite(0x13, 0x10);       // DAC ligado, saída habilitada
  esWrite(0x1C, 0x6A); esWrite(0x37, 0x08);
  esWrite(0x32, 0xB0);                            // volume (~-7 dB)
  esWrite(0x31, 0x00);                            // sem mute
  return true;
}

static void bootChimeTask(void *) {
  vTaskDelay(pdMS_TO_TICKS(200));
  I2SClass i2s;
  i2s.setPins(PIN_BCLK, PIN_WS, PIN_DOUT, -1, PIN_MCLK);
  if (!i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
    Log.println("Audio: I2S falhou"); vTaskDelete(nullptr);
  }
  if (!esInit()) {
    Log.println("Audio: ES8311 não respondeu"); i2s.end(); vTaskDelete(nullptr);
  }
  pinMode(PIN_PA, OUTPUT); digitalWrite(PIN_PA, HIGH);

  // Arpejo suave (Dó maior com 9ª) que se sobrepõe e decai: ~3 s.
  static const float notes[] = {523.25f, 659.25f, 783.99f, 1046.5f, 1174.7f};
  static const float starts[] = {0.0f, 0.18f, 0.36f, 0.54f, 0.80f};
  const int N = sizeof(notes) / sizeof(notes[0]);
  const uint32_t total = RATE * 3;
  int16_t buf[256 * 2];
  for (uint32_t i = 0; i < total; i += 256) {
    for (int k = 0; k < 256; ++k) {
      const float t = (float)(i + k) / RATE;
      float s = 0;
      for (int n = 0; n < N; ++n) {
        const float u = t - starts[n];
        if (u < 0) continue;
        const float env = (u < 0.01f ? u / 0.01f : 1.0f) * expf(-u * 2.2f);
        const float ph = 2.0f * (float)M_PI * notes[n] * u;
        s += env * (sinf(ph) + 0.25f * sinf(2 * ph));
      }
      if (t > 2.8f) s *= (3.0f - t) / 0.2f;       // fim sem estalo
      const int16_t v = (int16_t)constrain(s * 5000.0f, -32000.0f, 32000.0f);
      buf[2 * k] = buf[2 * k + 1] = v;
    }
    i2s.write((uint8_t *)buf, sizeof(buf));
  }
  memset(buf, 0, sizeof(buf));
  for (int i = 0; i < 8; ++i) i2s.write((uint8_t *)buf, sizeof(buf));
  digitalWrite(PIN_PA, LOW);
  esWrite(0x31, 0x60);                            // mute
  i2s.end();
  vTaskDelete(nullptr);
}

void audioBootChime() {
  xTaskCreatePinnedToCore(bootChimeTask, "chime", 6144, nullptr, 1, nullptr, 0);
}
