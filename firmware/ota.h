#pragma once
#include <Arduino.h>

// Signed firmware updates through the voice server. The server only passes the file on: the board checks
// the signature of "deskbuddy-ota-1|build|size|sha256" before it writes anything, the hash of the whole file
// before it uses it, and refuses builds that are not newer than the last one installed this way.
// All calls come from the network task. `reply` is a message for the server ("" = nothing to say).
void otaBegin(const String &header, String &reply);   // "<build> <size> <sha256 hex> <signature hex>"
void otaData(const uint8_t *data, size_t len, String &reply);
void otaAbort();          // the connection was lost
bool otaActive();
String otaRunning();      // "<first 16 hex digits of the app's ID> <slot> kept|trial"
