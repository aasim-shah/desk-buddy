#pragma once
#include <Arduino.h>

// The I2C wires that the OLED and the motion sensor share.
// Never use an empty Wire.beginTransmission/endTransmission to look for a device: after a read that
// timed out, that "probe" can crash inside the ESP-IDF driver (StoreProhibited in i2c_isr_receive_handler).
void busBegin();
bool busWrite(uint8_t address, uint8_t a, uint8_t b);                        // two bytes: register and value
bool busRead(uint8_t address, uint8_t reg, uint8_t *data, size_t len);
String busCheck();          // looks for I2C devices on all free pins, to check the wiring
uint32_t busErrors();       // since the start
