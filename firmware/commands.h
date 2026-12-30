#pragma once
#include <Arduino.h>
#include <vector>

// Text commands shared by the USB serial port, the BLE UART and the web console.
// Type "help" for the list. Add your own in app.cpp (appCommand).
String runCommand(const String &line);
std::vector<String> splitArgs(const String &line);   // splits on spaces, "quoted text" stays one arg

// System helpers
void scheduleRestart(uint32_t delayMs);
void restartLoop();
void factoryReset();     // erase settings and restart
String statusJson();

// GPIO: only pins that are safe to drive on an ESP32-S3 with octal PSRAM.
bool gpioAllowed(int pin);
bool gpioWrite(int pin, int value);
int gpioRead(int pin);                 // switches the pin to input
String gpioJson();
