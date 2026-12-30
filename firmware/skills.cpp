#include "skills.h"
#include "app.h"
#include "led.h"
#include "oled.h"
#include "speaker.h"

// A skill is a list of steps. Each step starts when the servos rest and the pause of the step before is over.
struct Step { float pan, tilt; uint16_t pauseMs; };
struct Skill { const char *word; const Step *steps; int count; };

static const Step NOD[] = {
  {90, 105, 100}, {90, 75, 100}, {90, 105, 100}, {90, 75, 100}, {90, 90, 0},
};

static const Skill SKILLS[] = {
  {"", nullptr, 0},       // never matches; new skills go below
  {"nod", NOD, 5},
};

static const Skill *running = nullptr;
static int step = 0;
static uint32_t restedAt = 0;

// blink_one_eye: normal eyes, wink, normal, wink, normal, then give the screen back.
static int eyeStage = 0;       // 0 = idle
static uint32_t eyeAt = 0;
static const char *EYE_MOODS[] = {"normal", "wink", "normal", "wink", "normal"};
static const uint16_t EYE_MS[] = {700, 400, 500, 400, 700};

bool skillStart(const String &word) {
  if (word == "blink_one_eye") {
    eyeStage = 1;
    eyeAt = millis();
    oledEyes(EYE_MOODS[0]);
    return true;
  }
  for (const Skill &s : SKILLS) {
    if (!s.count || word != s.word) continue;
    running = &s;
    step = 0;
    headAim(s.steps[0].pan, s.steps[0].tilt);
    restedAt = 0;
    return true;
  }
  return false;
}

void skillsLoop() {
  if (eyeStage && millis() - eyeAt >= EYE_MS[eyeStage - 1]) {
    if (eyeStage >= 5) { eyeStage = 0; oledClear(); }
    else { oledEyes(EYE_MOODS[eyeStage]); eyeStage++; eyeAt = millis(); }
  }
  if (!running) return;
  if (headBusy()) { restedAt = 0; return; }
  if (!restedAt) { restedAt = millis(); return; }
  if (millis() - restedAt < running->steps[step].pauseMs) return;
  if (++step >= running->count) { running = nullptr; return; }
  headAim(running->steps[step].pan, running->steps[step].tilt);
  restedAt = 0;
}

bool skillBusy() { return running || eyeStage; }
