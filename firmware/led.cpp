#include "led.h"
#include "config.h"
#include "wifi_mgr.h"

static uint8_t cr = 0, cg = 0, cb = 0;
static bool autoMode = true;
static bool alert = false;
static uint32_t flashUntil = 0;
static uint8_t fr = 0, fg = 0, fb = 0;
static uint8_t shownR = 255, shownG = 255, shownB = 255;

static void show(uint8_t r, uint8_t g, uint8_t b) {
  if (r == shownR && g == shownG && b == shownB) return;
  shownR = r; shownG = g; shownB = b;
  rgbLedWrite(RGB_LED_PIN, r, g, b);
}

void ledBegin() { show(0, 0, 0); }

void ledSet(uint8_t r, uint8_t g, uint8_t b) {
  cr = r; cg = g; cb = b;
  autoMode = false;
}

void ledAuto() { autoMode = true; }
void ledAlert(bool on) { alert = on; }
void ledFlash(uint8_t r, uint8_t g, uint8_t b, uint16_t ms) {
  fr = r; fg = g; fb = b;
  flashUntil = millis() + ms;
}
bool ledIsAuto() { return autoMode; }
void ledGet(uint8_t &r, uint8_t &g, uint8_t &b) { r = cr; g = cg; b = cb; }

void ledLoop() {
  uint32_t t = millis();
  if ((int32_t)(flashUntil - t) > 0) {
    show(fr, fg, fb);
  } else if (alert) {
    bool on = (t / 100) % 2;
    show(on ? 60 : 0, 0, 0);
  } else if (!autoMode) {
    show(cr, cg, cb);
  } else if (wifiApActive()) {
    bool on = (t / 500) % 2;          // 1 Hz blue blink: waiting for setup
    show(0, 0, on ? 30 : 0);
  } else if (wifiConnected()) {
    bool on = (t % 3000) < 80;        // short green blink every 3 s: online
    show(0, on ? 25 : 0, 0);
  } else {
    bool on = (t % 1000) < 80;        // short yellow blink: connecting
    show(on ? 25 : 0, on ? 15 : 0, 0);
  }
}
