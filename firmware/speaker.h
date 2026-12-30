#pragma once
#include <Arduino.h>

// Speaker: MAX98357A I2S amplifier (BCLK, LRC, DIN pins in config.h).
// Plays 16 kHz, 16-bit mono sound that the voice server sends with each answer.
void speakerBegin();
void speakerPut(const uint8_t *data, size_t len);   // queue sound (16-bit little-endian samples)
void speakerStop();                                 // drop whatever is still queued
void speakerBeep();                                 // short test tone, to check the wiring
void speakerTone(int hz, int ms);                    // one beep, 100 to 4000 Hz, up to 1 s
String speakerCheck();       // beep and measure the signals on the amp pins
bool speakerBusy();                                 // playing now, or stopped a moment ago (mic should not listen)
String speakerStatusText();
