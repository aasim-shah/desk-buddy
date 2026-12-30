#include "bus.h"
#include "config.h"
#include <Wire.h>

static uint32_t errors = 0;
static int inARow = 0;
static uint32_t resetAt = 0;

static int sda = OLED_SDA_PIN, scl = OLED_SCL_PIN;
static bool answers(int sda, int scl, uint8_t address);

// SDA and SCL are easily swapped on a breadboard, so both orders work. Runs again after many errors.
void busBegin() {
  if (answers(sda, scl, OLED_ADDR) || !answers(scl, sda, OLED_ADDR)) {
    // as it was
  } else {
    std::swap(sda, scl);
    Serial.printf("[i2c] The screen is wired with SDA=%d, SCL=%d\n", sda, scl);
  }
  Wire.begin(sda, scl, 400000);
  Wire.setTimeOut(20);
}

// Many errors in a row: a device may be holding the wires or the driver may be confused. Start fresh.
static bool result(bool ok) {
  if (ok) { inARow = 0; return true; }
  errors++;
  if (++inARow >= 10 && millis() - resetAt > 5000) {
    resetAt = millis();
    inARow = 0;
    Wire.end();
    busBegin();
  }
  return false;
}

bool busWrite(uint8_t address, uint8_t a, uint8_t b) {
  Wire.beginTransmission(address);
  Wire.write(a);
  Wire.write(b);
  return result(Wire.endTransmission() == 0);
}

bool busRead(uint8_t address, uint8_t reg, uint8_t *data, size_t len) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return result(false);
  if (Wire.requestFrom(address, (uint8_t)len) != len) return result(false);
  for (size_t i = 0; i < len; i++) data[i] = Wire.read();
  return result(true);
}

// ---- Wiring check. Done by hand, slowly and without the driver, so wrong wires cannot confuse it. ----
static void release(int pin) { pinMode(pin, INPUT_PULLUP); delayMicroseconds(10); }
static void pullLow(int pin) { digitalWrite(pin, LOW); pinMode(pin, OUTPUT_OPEN_DRAIN); digitalWrite(pin, LOW); delayMicroseconds(10); }

static bool answers(int sda, int scl, uint8_t address) {
  release(sda); release(scl);
  if (!digitalRead(sda) || !digitalRead(scl)) return false;
  pullLow(sda); pullLow(scl);                 // start
  uint8_t b = address << 1;
  for (int i = 7; i >= 0; i--) {
    if (b >> i & 1) release(sda); else pullLow(sda);
    release(scl); pullLow(scl);
  }
  release(sda); release(scl);
  bool yes = !digitalRead(sda);
  pullLow(scl); pullLow(sda); release(scl); release(sda);     // stop
  return yes;
}

String busCheck() {
  // Pins without mic, amp, servos, LED, memory, USB and startup functions
  static const int PINS[] = {OLED_SDA_PIN, OLED_SCL_PIN, 1, 2, 4, 15, 16, 17, 18, 21, 39, 40, 41, 42, 47};
  Wire.end();
  int high[16], n = 0;
  String out = "Pins held high by a powered module:";
  for (int pin : PINS) {
    pinMode(pin, INPUT_PULLDOWN);
    delay(2);
    if (digitalRead(pin)) { high[n++] = pin; out += " " + String(pin); }
  }
  out += n ? "\n" : " none (no power on VCC, no GND, or SDA and SCL not connected)\n";
  for (int pin : {OLED_SDA_PIN, OLED_SCL_PIN}) {
    pinMode(pin, INPUT_PULLUP);
    delay(2);
    out += "GPIO " + String(pin) + (digitalRead(pin) ? " is not shorted to GND\n" : " is held LOW: shorted to GND or module without power\n");
  }
  bool found = false;
  auto scan = [&](int sda, int scl) {      // not the pins in use, but the ones to try
    for (int address = 8; address < 120; address++) {
      if (!answers(sda, scl, address)) continue;
      found = true;
      out += "Device 0x" + String(address, HEX) + " answers with SDA=" + String(sda) + ", SCL=" + String(scl) + "\n";
    }
  };
  busBegin();         // finds the order again
  Wire.end();
  scan(OLED_SDA_PIN, OLED_SCL_PIN);
  scan(OLED_SCL_PIN, OLED_SDA_PIN);
  for (int i = 0; i < n; i++) for (int k = 0; k < n; k++)
    if (i != k && !(high[i] == OLED_SDA_PIN && high[k] == OLED_SCL_PIN) && !(high[i] == OLED_SCL_PIN && high[k] == OLED_SDA_PIN)) scan(high[i], high[k]);
  if (!found) out += "No device answers\n";
  for (int pin : PINS) pinMode(pin, INPUT);
  // Pictures with the normal driver. More lit dots need more current: errors only then mean a weak VCC or GND contact.
  static const uint8_t START[] = {0x00, 0xAE, 0xD5, 0x80, 0xA8, 0x1F, 0xD3, 0x00, 0x40, 0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA, 0x02,
                                  0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF};
  struct Look { const char *name; uint8_t dots, contrast; };
  static const Look LOOKS[] = {{"dark", 0, 1}, {"all lit, dim", 0xFF, 1}, {"all lit, bright", 0xFF, 0xFF}, {"dark again", 0, 1}};
  busBegin();
  auto send = [](const uint8_t *data, size_t len) {
    Wire.beginTransmission(OLED_ADDR);
    Wire.write(data, len);
    return Wire.endTransmission() == 0;
  };
  for (uint32_t speed : {100000, 400000}) {
    Wire.setClock(speed);
    for (const Look &look : LOOKS) {
      uint8_t contrast[] = {0x00, 0x81, look.contrast}, piece[33];
      memset(piece, look.dots, sizeof(piece));
      piece[0] = 0x40;
      for (int tries = 0; tries < 20 && !(send(START, sizeof(START)) && send(contrast, sizeof(contrast))); tries++) delay(5);
      for (int i = 0; i < 16; i++) send(piece, sizeof(piece));      // the picture changes here: not counted
      int bad = 0;
      for (int i = 0; i < 20 * 16; i++) {
        bad += !send(piece, sizeof(piece));
        if (i % 16 == 15) delay(5);
      }
      out += String(speed / 1000) + " kHz, " + look.name + ": " + String(bad) + " of 320 failed\n";
    }
  }
  static const uint8_t OFF[] = {0x00, 0xAE};
  for (int tries = 0; tries < 20 && !send(OFF, sizeof(OFF)); tries++) delay(5);
  Wire.setClock(400000);
  return out;
}

uint32_t busErrors() { return errors; }
