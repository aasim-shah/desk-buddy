#pragma once
#include <Arduino.h>

// Bluetooth LE: a "Nordic UART" service that accepts the same text commands
// as the serial port and the web console (try "help" from nRF Connect / a BLE terminal app),
// plus scanning for nearby BLE devices.
void bleBegin();
void bleLoop();
bool bleRunning();
bool bleConnected();
String bleStatusJson();
String bleScanJson(bool start);

// Media keys for the paired phone/computer: play, next, prev, volup, voldown, mute.
// Returns false for an unknown key or when Bluetooth is off.
bool bleMedia(const String &key);

// Delete all stored pairings (bonds). Phones/computers must then "Forget" and pair again.
bool bleForgetAll();
