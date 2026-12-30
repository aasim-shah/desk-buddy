#pragma once
#include <Arduino.h>

// Keeps the board running by itself:
//   - a main loop that hangs for 30 s restarts the board
//   - new firmware that does not run for 30 s with a network (or the setup network) is undone:
//     the board goes back to the version before it
//   - after a crash, "diag" shows where it happened
void healthBegin();     // call at the end of setup()
void healthLoop();
void healthBusy();      // call during long work in the main loop, such as a firmware upload
String healthText();
String healthJson();
bool healthClearCrash();
bool healthProven();       // this firmware has run well for 30 s with a network
