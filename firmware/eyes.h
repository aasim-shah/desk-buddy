#pragma once
#include <stdint.h>

// Cute animated eyes for the idle OLED. No Arduino code in here, so it can also be
// compiled on a computer to look at the pictures.
enum EyeMood { EYES_NORMAL, EYES_HAPPY, EYES_LOVE, EYES_WINK, EYES_CURIOUS, EYES_SHY, EYES_WOW, EYES_SLEEP, EYES_DIZZY, EYES_MOODS };
extern const char *const EYE_MOODS[EYES_MOODS];

void eyesStart(uint32_t now);                 // call when the eyes appear: they open and look happy
void eyesShow(EyeMood mood, uint32_t now);    // play this mood now
// Board tilt from the motion sensor, -1..1 each way (x: right, y: down). active=false: eyes look around by themselves.
void eyesTilt(float x, float y, bool active);
// Draws one frame into an SSD1306 buffer (128x32, 512 bytes).
// asleep: eyes closed with floating Zs. sound: microphone level 0..1, a sudden noise surprises them.
void eyesDraw(uint8_t *buffer, uint32_t now, bool asleep, float sound);

void realisticDraw(uint8_t *buffer, uint32_t now);
