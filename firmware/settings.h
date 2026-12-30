#pragma once
#include <Arduino.h>
#include "config.h"

struct WifiNet {
  String ssid;    // "" = empty slot
  String pass;
};

// Persistent settings, stored in NVS flash (survive reboots and firmware updates).
struct Settings {
  String name;    // device name, also used for mDNS host and BLE name
  WifiNet wifi[WIFI_MAX_SAVED];   // newest first, no gaps
  String admin;   // web admin password ("" = no login required)
  bool ble = true;
  String voiceHost;  // voice server, "host" or "host:port" ("" = voice assistant off)
  String voiceKey;   // shared secret, hex
  int oledBright = 55;       // 1-100
  String oledFont = "bold";  // bold, sans, serif or mono
  bool oledBig = true;       // big answers (one or two lines) instead of three small lines
  bool oledEyes = true;      // animated eyes while the voice assistant is idle
  bool oledInvert = false;   // dark text on a lit background
  int speakerVolume = 50;    // 0-100, 0 = silent
  int speakerCut = 600;      // Hz: sound below this is removed, tiny speakers only buzz on it (0 = off)
};

extern Settings settings;

void settingsLoad();
void settingsSave();
void settingsClear();   // erase everything (factory reset)
void wifiRemember(const String &ssid, const String &pass);   // add or update, and put it first
bool wifiForget(const String &ssid);                        // "" = all; false if not saved
int wifiSavedCount();
String wifiSavedNames();                                    // "Home, Phone"
String hostName();      // name made safe for mDNS: lowercase, a-z 0-9 and '-'
