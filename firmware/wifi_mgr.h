#pragma once
#include <Arduino.h>

// Wi-Fi: joins one of the saved networks, newest first; if none is in range,
// opens a setup network "ESP32-Setup-XXXX" with a captive portal.
void wifiBegin();
void wifiLoop();
bool wifiConnected();
bool wifiApActive();
String wifiApSsid();
String wifiStatusJson();
String wifiScanJson(bool start);   // async scan: start=true begins a new scan
