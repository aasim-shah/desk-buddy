#pragma once
#include <Arduino.h>

// Voice assistant over Wi-Fi. Streams the INMP441 microphone to your own server
// (voice/), which sends back text for the OLED.
//   Hold BOOT            ask a question
//   It always listens for "Hey bro" and shows live text. Console: "mic off" until "mic on" or a restart.
//   Tap twice, then hold 5 s   factory reset
// The connection is encrypted with a shared secret key (TLS-PSK), so only a board
// and a server that have the same key can talk to each other.
void voiceBegin();                  // does nothing until a server is set
void voiceButton(bool down);        // call often with the state of BOOT
// While the server asks for permission (line "B<number> <text>"), BOOT answers it and does nothing else:
// a short press is yes, holding it for 2 s is no. The answer comes only from the real button.
String micCheck();                  // raw microphone samples, to check the wiring (takes 2 s)
bool voiceEnabled();                // a server is set and the microphone started
bool voiceLinked();                 // connected to the server now
void voiceListen(bool on);          // stop or start listening for "Hey bro", until the next restart
String voiceStatusJson();
String voiceStatusText();

// What the OLED should show.
struct VoiceScreen {
  String status;    // top line
  String text;      // lines below
  bool live;        // text is still growing: show its end
  bool answer;      // the text is an answer, not your own words
  bool held;        // BOOT is held: recording a question
  bool linked;      // connected to the server
  uint32_t textAt;  // millis() when the text arrived
  bool idle;        // nothing is going on: the text may use the whole screen
  bool waiting;     // connected and nobody is asking: the eyes may show (live text can still be on)
  float level;      // microphone level 0..1, or -1 when nothing is being sent
};
VoiceScreen voiceScreen();
void voiceTestText(const String &text);   // show text as if it was an answer

// Checks and saves "host" or "host:port" and the key. Returns an error text, or "" when saved.
String voiceConfigure(const String &address, const String &key);
