#pragma once
#include <Arduino.h>

// RGB status LED.
// "auto" mode shows device state: blue blink = setup mode, short green blink = online.
// Setting a color (web, serial, BLE, or your app code) switches auto mode off.
void ledBegin();
void ledLoop();
void ledSet(uint8_t r, uint8_t g, uint8_t b);   // fixed color, auto off
void ledAuto();                                 // back to status mode
void ledAlert(bool on);                         // fast red blink (BOOT held)
void ledFlash(uint8_t r, uint8_t g, uint8_t b, uint16_t ms);   // brief flash, then back
bool ledIsAuto();
void ledGet(uint8_t &r, uint8_t &g, uint8_t &b);
