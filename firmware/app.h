#pragma once
#include <Arduino.h>
#include <vector>

// ===== YOUR CODE LIVES IN app.cpp =====
// The portal (Wi-Fi, web UI, Bluetooth, OTA updates) runs around these hooks,
// so every program you write keeps wireless updates and remote control.

void appSetup();   // runs once after Wi-Fi/BLE/web start
void appLoop();    // runs every loop; keep it non-blocking (no long delay())

// Custom text commands for serial, BLE and the web console.
// Return true if you handled the command and put the reply in `out`.
bool appCommand(const std::vector<String> &args, String &out);

// For skills (see skills.h): only from the main loop. The angles are kept inside the limits.
void headAim(float pan, float tilt);
bool headBusy();       // a servo moves or is about to

// An order from the voice server: left, right, up, down, center, or the word of a skill.
// Safe to call from any task: it starts in appLoop().
void headRequest(const String &word);
bool headMoving();     // a move is running or about to start
