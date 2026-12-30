#include "speaker.h"
#include "config.h"
#include "settings.h"
#include "app.h"
#include <ESP_I2S.h>
#include <atomic>
#include <driver/gpio.h>

static const uint32_t RATE = 16000;
static const uint32_t RING = 1 << 22;   // 131 s of sound, in PSRAM (a power of two, so the counters may wrap)
static const uint32_t START_BYTES = RATE;      // collect 0.5 s before playing, so a slow moment is not heard
static const uint32_t START_WAIT_MS = 400;     // nothing more is coming: play what there is
static const uint32_t QUIET_AFTER_MS = 400;   // the mic stays deaf this long after the last sound (echo)

static I2SClass amp;
static bool running = false;
static uint8_t *ring = nullptr;
static std::atomic<uint32_t> head{0}, tail{0};   // network task writes head, speaker task writes tail
static std::atomic<bool> stopNow{false}, beepNow{false};
static std::atomic<uint32_t> toneHz{1000}, toneLength{RATE / 3};    // for the next beep; length in samples
static std::atomic<uint32_t> lastSound{0}, lastPut{0};
static std::atomic<uint32_t> pauses{0}, dropped{0};   // ran dry in the middle of an answer | bytes lost

static float gain() {
  float v = settings.speakerVolume / 100.0f;
  return v * v;    // ears hear loudness roughly this way, so 50 sounds like half
}

// Fourth-order high-pass (two Butterworth sections), then a limiter. A tiny speaker cannot play bass:
// it only rattles, so removing the bass and raising the rest is both clearer and louder.
static const float MAKEUP = 2.0f, CEILING = 0.5f;

static float clean(float x) {
  static int cut = -1;
  static float b[2], a1[2], a2[2], z1[2], z2[2], peak = 0;
  if (cut != settings.speakerCut) {
    cut = settings.speakerCut;
    const float q[2] = {0.5412f, 1.3066f};
    float w = 2 * PI * cut / RATE;
    for (int i = 0; i < 2; i++) {
      float alpha = sinf(w) / (2 * q[i]), a0 = 1 + alpha;
      b[i] = (1 + cosf(w)) / 2 / a0;
      a1[i] = -2 * cosf(w) / a0;
      a2[i] = (1 - alpha) / a0;
      z1[i] = z2[i] = 0;
    }
  }
  if (cut) {
    for (int i = 0; i < 2; i++) {
      float y = b[i] * x + z1[i];
      z1[i] = -2 * b[i] * x - a1[i] * y + z2[i];
      z2[i] = b[i] * x - a2[i] * y;
      x = y;
    }
    x *= MAKEUP;
  }
  x *= gain();
  peak = max(fabsf(x), peak * 0.9995f);
  return peak > CEILING ? x * CEILING / peak : x;
}

static void speakerTask(void *) {
  static int16_t frame[256 * 2];   // stereo: the same sample left and right
  uint32_t beepLeft = 0, beepAll = 1, beepPhase = 0, beepHz = 1000, dryAt = 0;
  bool playing = false;
  for (;;) {
    if (stopNow.exchange(false)) { tail.store(head.load()); beepLeft = 0; playing = false; dryAt = 0; }
    if (beepNow.exchange(false)) { beepLeft = beepAll = toneLength; beepHz = toneHz; beepPhase = 0; }

    uint32_t t = tail.load(), bytes = (head.load() - t) & ~1u;
    int n = 0;
    if (!bytes) {
      if (playing) dryAt = millis();
      playing = false;
    } else if (!playing && headMoving() && millis() - lastPut.load() < 6000) {
      // Servos and amplifier may share a weak 5 V supply: finish the move first, then speak.
    } else if (!playing && (bytes >= START_BYTES || millis() - lastPut.load() > START_WAIT_MS)) {
      if (dryAt && millis() - dryAt < 3000) pauses++;
      playing = true;
    }
    if (beepLeft) {
      for (; n < 256 && beepLeft; n++, beepLeft--, beepPhase++) {
        // A pure 1 kHz tone with soft ends: if this buzzes, the cause is the speaker, its wires or its power.
        float edge = min(1.0f, min(beepLeft, beepAll - beepLeft) / 400.0f);
        frame[n * 2] = frame[n * 2 + 1] = 32767 * clean(0.25f * edge * sinf(2 * PI * ((beepPhase * beepHz) % RATE) / RATE));
      }
    } else if (playing) {
      n = min<uint32_t>(bytes / 2, 256);
      for (int i = 0; i < n; i++) {
        uint32_t at = (t + i * 2) % RING;
        int16_t s = ring[at] | ring[(at + 1) % RING] << 8;
        frame[i * 2] = frame[i * 2 + 1] = 32767 * clean(s / 32768.0f);
      }
      tail.store(t + n * 2);
    }
    if (n) lastSound.store(millis());
    else { memset(frame, 0, sizeof(frame)); n = 256; }   // silence keeps the amp clocked and quiet
    amp.write((uint8_t *)frame, n * 4);                   // waits for room, which paces this loop
  }
}

void speakerBegin() {
  if (!settings.voiceHost.length()) return;   // only the voice assistant uses it
  ring = (uint8_t *)ps_malloc(RING);
  amp.setPins(AMP_BCLK_PIN, AMP_LRC_PIN, AMP_DIN_PIN, -1);
  if (!ring || !amp.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
    Serial.println("[speaker] Failed to start");
    return;
  }
  running = true;
  xTaskCreatePinnedToCore(speakerTask, "speaker", 4096, nullptr, 9, nullptr, 1);
}

void speakerPut(const uint8_t *data, size_t len) {
  if (!running) return;
  uint32_t h = head.load();
  if (RING - (h - tail.load()) < len) { dropped += len; return; }   // full: drop it rather than wait
  for (size_t i = 0; i < len; i++) ring[(h + i) % RING] = data[i];
  lastPut.store(millis());
  head.store(h + len);
  lastSound.store(millis());
}

void speakerStop() { stopNow = true; }

void speakerBeep() { speakerTone(1000, 333); }

void speakerTone(int hz, int ms) {
  toneHz = constrain(hz, 100, 4000);
  toneLength = RATE / 1000 * constrain(ms, 10, 1000);
  beepNow = true;
}

// Beeps and reads back the real level of the three wires at the board's pins.
String speakerCheck() {
  if (!running) return speakerStatusText() + "\n";
  const int pins[] = {AMP_BCLK_PIN, AMP_LRC_PIN, AMP_DIN_PIN};
  const char *names[] = {"BCLK", "LRC ", "DIN "};
  String out;
  speakerBeep();
  delay(100);      // sound that is already waiting goes first
  for (int p = 0; p < 3; p++) {
    gpio_num_t pin = (gpio_num_t)pins[p];
    gpio_input_enable(pin);
    uint32_t high = 0, changes = 0, total = 0, start = micros();
    int last = gpio_get_level(pin);
    while (micros() - start < 20000) {
      int now = gpio_get_level(pin);
      high += now; changes += now != last; total++;
      last = now;
    }
    out += String(names[p]) + " GPIO " + String(pins[p]) + ": " + String(changes / 40) + " kHz, high " + String(high * 100 / total) + "%" +
           (changes ? "" : last ? "  STUCK HIGH" : "  STUCK LOW") + "\n";
  }
  return out;
}

bool speakerBusy() {
  return running && (head.load() != tail.load() || millis() - lastSound.load() < QUIET_AFTER_MS);
}

String speakerStatusText() {
  if (!running) return settings.voiceHost.length() ? "failed to start" : "off (needs the voice server)";
  return "volume " + String(settings.speakerVolume) + ", bass cut " + String(settings.speakerCut) + " Hz, " + String(pauses.load()) + " pauses, " + String(dropped.load()) + " bytes lost" + (speakerBusy() ? ", playing" : "");
}
