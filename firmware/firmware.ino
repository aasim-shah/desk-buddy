// ESP32-S3 Control Portal
// Wi-Fi setup (captive portal), web dashboard, Bluetooth LE UART, GPIO/LED control,
// and over-the-air firmware updates. Your own code goes in app.cpp.

#include "config.h"
#include "settings.h"
#include "led.h"
#include "wifi_mgr.h"
#include "ble_mgr.h"
#include "web.h"
#include "commands.h"
#include "app.h"
#include "oled.h"
#include "voice.h"
#include "speaker.h"
#include "motion.h"
#include "health.h"

static String serialLine;

static void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      serialLine.trim();
      if (serialLine.length()) Serial.print(runCommand(serialLine));
      serialLine = "";
    } else if (serialLine.length() < 256) {
      serialLine += c;
    }
  }
}

// BOOT button when no voice server is set (otherwise see voice.h):
//   1 click = play/pause, 2 clicks = next track, 3 clicks = previous track
//   hold 5 s = factory reset (clears Wi-Fi and password)
static void bootClicks(int n) {
  const char *key = n == 1 ? "play" : n == 2 ? "next" : "prev";
  ledFlash(0, 0, 40, 120);
  if (!bleMedia(key)) Serial.println("[btn] Bluetooth off, media key not sent");
}

static void handleBootButton() {
  if (voiceEnabled()) return voiceButton(digitalRead(BOOT_BUTTON_PIN) == LOW);
  static bool wasDown = false;
  static uint32_t pressedAt = 0, releasedAt = 0, lastChange = 0;
  static int clicks = 0;
  static bool resetDone = false;

  uint32_t now = millis();
  bool down = digitalRead(BOOT_BUTTON_PIN) == LOW;

  if (down != wasDown && now - lastChange > 30) {   // debounce
    lastChange = now;
    wasDown = down;
    if (down) {
      pressedAt = now;
    } else {
      ledAlert(false);
      if (now - pressedAt < 800) {   // short press = click
        clicks++;
        releasedAt = now;
      }
      resetDone = false;
    }
  }

  if (down) {
    uint32_t held = now - pressedAt;
    if (held > 1000) { ledAlert(true); clicks = 0; }
    if (held >= FACTORY_RESET_HOLD_MS && !resetDone) {
      resetDone = true;
      factoryReset();
    }
  } else if (clicks && now - releasedAt > 400) {     // click group finished
    bootClicks(min(clicks, 3));
    clicks = 0;
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== ESP32-S3 Control Portal v" FW_VERSION " ===");

  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  settingsLoad();
  ledBegin();
  oledBegin();
  motionBegin();
  wifiBegin();
  bleBegin();
  webBegin();
  voiceBegin();
  speakerBegin();
  appSetup();

  Serial.print(runCommand("status"));
  Serial.println("Type \"help\" for commands.");
  healthBegin();
}

void loop() {
  wifiLoop();
  webLoop();
  bleLoop();
  handleSerial();
  handleBootButton();
  ledLoop();
  oledLoop();
  motionLoop();
  appLoop();
  restartLoop();
  healthLoop();
  delay(2);
}
