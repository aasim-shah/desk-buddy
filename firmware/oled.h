#pragma once
#include <Arduino.h>

// 0.91" SSD1306 OLED (128x32) on I2C. Optional: if no screen answers, nothing happens.
// The screen is checked twice a second and set up again whenever it (re)appears,
// so a loose wire or a screen plugged in later just works.
void oledBegin();
void oledLoop();
bool oledConnected();
void oledShow(const String &text);  // show a message until cleared
void oledClear();                   // back to the status screen (name + IP)
void oledApplyLook();               // after changing settings.oledBright or settings.oledInvert
bool oledEyes(const String &mood);  // show the eyes now, "" = any mood; false if there is no such mood
String oledStatusJson();
String oledDump();                  // the picture on the screen, for testing
