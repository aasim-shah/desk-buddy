#pragma once
#include <Arduino.h>

// Small skills, started by voice. Add the moves in skills.cpp and the phrases in voice/skills.json.
// What skills.cpp can use:
//   headAim(pan, tilt)      app.h      move smoothly to these degrees, kept inside safe limits. 90, 90 is straight ahead.
//                                      pan 135 = left, 45 = right; tilt 60 = up, 120 = down. One servo moves at a time.
//   headBusy()              app.h      the servos still move. Wait for false before the next headAim()
//   oledShow(text)          oled.h     text or emoji on the screen until oledClear()
//   oledEyes(mood)          oled.h     normal happy love wink curious shy wow sleep dizzy
//   ledSet(r, g, b), ledAuto(), ledFlash(r, g, b, ms)     led.h
//   speakerTone(hz, ms)     speaker.h  one beep, 100 to 4000 Hz, up to 1000 ms
//   millis(), random()
bool skillStart(const String &word);    // from skills.json; false = no such skill. Runs in the main loop
void skillsLoop();                      // called every 2 ms or so: never wait or use delay() here
bool skillBusy();                       // a skill is running: the voice waits a little for it
