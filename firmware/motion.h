#pragma once
#include <Arduino.h>

// MPU6050 motion sensor on the OLED's I2C wires. Optional: it is found whenever it is plugged in.
// Tilting the board makes the idle eyes look toward the low side; a knock startles them, shaking makes them dizzy.
void motionBegin();
void motionLoop();
String motionStatusText();
void motionZero();      // take the current position as flat
