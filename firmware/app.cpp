// ===== Put your own program here =====
// Everything else in this folder is the portal. Edit only this file for new projects,
// then upload over USB (make flash) or Wi-Fi (make ota / System tab in the portal).
//
// Useful helpers:
//   ledSet(r, g, b) / ledAuto()      -> led.h
//   gpioWrite(pin, 1) / gpioRead(pin) -> commands.h (safe pins only)
//   wifiConnected()                   -> wifi_mgr.h
//   settings.name                     -> settings.h

#include "app.h"
#include "config.h"
#include "led.h"
#include "commands.h"
#include "wifi_mgr.h"
#include "skills.h"
#include <driver/gpio.h>
#include <atomic>

// ---- Pan/tilt head: two SG90 servos ----

struct Axis {
  const char *name;
  int pin;
  float low, high;        // safe limits in degrees
  float angle, target;
  bool attached;
  // The current move: a curve that starts and ends with no speed and no acceleration.
  float goal, from, speed, accel, duration, time;   // degrees and seconds; duration 0 = resting
};
static Axis pan = {"pan", SERVO_PAN_PIN, 10, 170, 90, 90, false, 90, 90, 0, 0, 0, 0};
static Axis tilt = {"tilt", SERVO_TILT_PIN, 40, 140, 90, 90, false, 90, 90, 0, 0, 0, 0};

static const uint32_t SERVO_FRAME_MS = 20;
static const float SERVO_SPEED = 70;     // fastest point of a move, degrees per second: slow moves draw less current

// The test moves one axis at a time, so the servo currents do not add up.
struct Pose { float pan, tilt; };
static const Pose TEST[] = {{90, 90}, {60, 90}, {120, 90}, {90, 90}, {90, 70}, {90, 110}, {90, 90}};
static const int TEST_COUNT = sizeof(TEST) / sizeof(TEST[0]);
static int testStep = -1;                // -1 = no test running
static uint32_t arrivedAt = 0;
static uint32_t tiltStartAt = 0;         // tilt starts a little after pan at boot, 0 = done

static void writeAxis(Axis &a) {
  float us = 600 + a.angle * 10;         // 0 to 180 degrees is 600 to 2400 us
  ledcWrite(a.pin, (uint32_t)(us * 16384 / 20000));   // 14-bit duty, 20 ms period
}

static SemaphoreHandle_t servoLock = nullptr;   // held while the PWM outputs are used or changed

static bool startAxis(Axis &a) {
  if (!a.attached) {
    xSemaphoreTake(servoLock, portMAX_DELAY);
    a.goal = a.angle;
    a.duration = 0;
    a.attached = ledcAttach(a.pin, 50, 14);
    if (a.attached) writeAxis(a);
    xSemaphoreGive(servoLock);
    if (!a.attached) Serial.printf("[servo] %s failed to start on GPIO %d\n", a.name, a.pin);
  }
  return a.attached;
}

static bool servosStart() {
  tiltStartAt = 0;
  bool panOk = startAxis(pan), tiltOk = startAxis(tilt);
  return panOk && tiltOk;
}

static void servosOff() {
  testStep = -1;
  tiltStartAt = 0;
  xSemaphoreTake(servoLock, portMAX_DELAY);
  for (Axis *a : {&pan, &tilt}) {
    if (a->attached) ledcDetach(a->pin);
    a->attached = false;
    a->target = a->angle;
    a->goal = a->angle;
    a->duration = 0;
  }
  xSemaphoreGive(servoLock);
}

static void aim(Axis &a, float degrees) { a.target = constrain(degrees, a.low, a.high); }

static void plan(Axis &a) {
  // Continue from the present speed and acceleration, so a new target in the middle of a move is smooth too.
  bool moving = a.duration > 0;
  if (!moving) a.speed = a.accel = 0;
  a.goal = a.target;
  a.from = a.angle;
  a.duration = max(0.6f, 1.875f * fabsf(a.goal - a.from) / SERVO_SPEED + fabsf(a.speed) / SERVO_SPEED);
  a.time = 0;
}

// Quintic curve from the present state to the goal. Returns true while the axis is moving.
static bool stepAxis(Axis &a) {
  if (a.duration <= 0) return false;
  static const float dt = SERVO_FRAME_MS / 1000.0f;
  a.time += dt;
  if (a.time >= a.duration) {
    a.angle = a.goal;
    a.speed = a.accel = a.duration = 0;
    writeAxis(a);
    return false;
  }
  // The start state is kept in the curve: advance it by one step each time.
  float left = a.duration - a.time + dt, d = a.goal - a.angle;
  float v = a.speed * left, c = a.accel * left * left;
  float p2 = c / 2, p3 = 10 * d - 6 * v - 1.5f * c, p4 = -15 * d + 8 * v + 1.5f * c, p5 = 6 * d - 3 * v - 0.5f * c;
  float u = dt / left;
  a.angle = constrain(a.angle + u * (v + u * (p2 + u * (p3 + u * (p4 + u * p5)))), a.low, a.high);
  a.speed = (v + u * (2 * p2 + u * (3 * p3 + u * (4 * p4 + u * 5 * p5)))) / left;
  a.accel = (2 * p2 + u * (6 * p3 + u * (12 * p4 + u * 20 * p5))) / (left * left);
  writeAxis(a);
  return true;
}

// Only one servo moves at a time: two together may need more current than the supply gives.
static void stepServos() {
  if (pan.attached && pan.target != pan.goal && !tilt.duration) plan(pan);
  if (tilt.attached && tilt.target != tilt.goal && !pan.duration) plan(tilt);
  stepAxis(pan);
  stepAxis(tilt);
}

// Moves the servos from its own task: the main loop pauses now and then (screen, Wi-Fi), which made them jerk.
static volatile uint32_t longestGap = 0;        // between two steps, in ms

static void servoTask(void *) {
  TickType_t wake = xTaskGetTickCount();
  uint32_t last = millis();
  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(SERVO_FRAME_MS));
    uint32_t now = millis();
    if (now - last > longestGap) longestGap = now - last;
    last = now;
    xSemaphoreTake(servoLock, portMAX_DELAY);
    stepServos();
    xSemaphoreGive(servoLock);
  }
}

static void servoLoop() {
  static uint32_t lastFrame = 0;
  uint32_t now = millis();
  if (tiltStartAt && (int32_t)(now - tiltStartAt) >= 0) { tiltStartAt = 0; startAxis(tilt); }
  if (now - lastFrame < SERVO_FRAME_MS) return;
  lastFrame = now;

  if (testStep < 0) return;
  if (pan.angle != pan.target || tilt.angle != tilt.target) { arrivedAt = now; return; }
  if (now - arrivedAt < 500) return;     // rest at each position
  arrivedAt = now;
  if (++testStep >= TEST_COUNT) {
    testStep = -1;
    Serial.println("[servo] Test done");
    return;
  }
  aim(pan, TEST[testStep].pan);
  aim(tilt, TEST[testStep].tilt);
  Serial.printf("[servo] Test: pan %.0f, tilt %.0f\n", pan.target, tilt.target);
}

static String servoText() {
  String s;
  for (Axis *a : {&pan, &tilt}) {
    s += String(a->name) + " " + String(a->angle, 0) + (a->attached ? "" : " (off)") + ", GPIO " + String(a->pin) + "\n";
  }
  s += "longest gap between steps " + String((uint32_t)longestGap) + " ms (normal: " + String((uint32_t)SERVO_FRAME_MS) + ")\n";
  longestGap = 0;
  return s;
}

// Reads back the real level of the signal pins. A shorted wire shows as stuck; an open wire looks fine.
static String servoCheck() {
  String s;
  for (Axis *a : {&pan, &tilt}) {
    if (!a->attached) { s += String(a->name) + ": off\n"; continue; }
    gpio_num_t pin = (gpio_num_t)a->pin;
    gpio_input_enable(pin);
    uint32_t high = 0, total = 0, pulses = 0, start = micros();
    int last = gpio_get_level(pin);
    while (micros() - start < 100000) {   // five 20 ms periods
      int now = gpio_get_level(pin);
      high += now; pulses += now && !last; total++;
      last = now;
    }
    s += String(a->name) + " GPIO " + String(a->pin) + ": " + String(pulses * 10) + " Hz, pulse " +
         String(pulses ? (uint32_t)((uint64_t)high * 100000 / total / pulses) : 0) + " us (want 50 Hz, " +
         String(600 + a->angle * 10, 0) + " us)" + (pulses ? "" : last ? "  STUCK HIGH" : "  STUCK LOW") + "\n";
  }
  return s;
}

static bool isNumber(const String &s) {
  if (!s.length()) return false;
  for (char c : s) if (!isDigit(c)) return false;
  return true;
}

static bool servoCommand(const std::vector<String> &args, String &out) {
  const String &cmd = args[0];
  if (cmd == "servo") {
    if (args.size() == 1) { out = servoText(); return true; }
    if (args.size() == 2 && args[1] == "check") { out = servoCheck(); return true; }
    if (args.size() == 2 && args[1] == "off") { servosOff(); out = "Servos released"; return true; }
    if (args.size() == 2 && args[1] == "test") {
      if (!servosStart()) { out = "Servo PWM failed to start"; return true; }
      testStep = 0;
      arrivedAt = millis();
      aim(pan, TEST[0].pan);
      aim(tilt, TEST[0].tilt);
      out = "Servo test: left/right first, then up/down (about 15 s)";
      return true;
    }
    out = "usage: servo | servo test | servo check | servo off";
    return true;
  }
  if (cmd == "pan" || cmd == "tilt") {
    Axis &a = cmd == "pan" ? pan : tilt;
    if (args.size() != 2 || !isNumber(args[1])) {
      out = "usage: " + cmd + " <" + String(a.low, 0) + "-" + String(a.high, 0) + ">";
      return true;
    }
    testStep = -1;
    if (!servosStart()) { out = "Servo PWM failed to start"; return true; }
    aim(a, args[1].toInt());
    out = cmd + " to " + String(a.target, 0);
    return true;
  }
  if (cmd == "look" || cmd == "turn") {
    String way = args.size() == 2 ? args[1] : "";
    if (way != "left" && way != "right" && way != "up" && way != "down" && way != "center") {
      out = "usage: " + cmd + " left|right|up|down|center";
      return true;
    }
    testStep = -1;
    if (!servosStart()) { out = "Servo PWM failed to start"; return true; }
    if (way == "left") aim(pan, 135);          // swap 135 and 45 if the head turns the wrong way
    else if (way == "right") aim(pan, 45);
    else if (way == "up") aim(tilt, 60);       // swap 60 and 120 if the head nods the wrong way
    else if (way == "down") aim(tilt, 120);
    else { aim(pan, 90); aim(tilt, 90); }
    out = "Looking " + way;
    return true;
  }
  return false;
}

// ---- Moves asked by voice ----
static const char *HEAD_WORDS[] = {"left", "right", "up", "down", "center"};
static std::atomic<uint32_t> headWanted{0};    // one bit per word: the network task sets, the main loop clears

static QueueHandle_t skillsWanted = nullptr;      // words of up to 23 letters

void headRequest(const String &word) {
  for (int i = 0; i < 5; i++) if (word == HEAD_WORDS[i]) { headWanted |= 1u << i; return; }
  char w[24];
  strlcpy(w, word.c_str(), sizeof(w));
  if (skillsWanted) xQueueSend(skillsWanted, w, 0);
}

void headAim(float p, float t) {
  testStep = -1;
  if (!servosStart()) return;
  aim(pan, constrain(p, 45.0f, 135.0f));
  aim(tilt, constrain(t, 60.0f, 120.0f));
}

bool headMoving() { return headBusy() || skillBusy(); }

bool headBusy() {
  if (headWanted) return true;
  for (const Axis *a : {&pan, &tilt}) if (a->attached && (a->duration > 0 || a->target != a->goal)) return true;
  return false;
}

static void headRequestLoop() {
  char w[24];
  if (skillsWanted && xQueueReceive(skillsWanted, w, 0)) Serial.printf("[skill] %s%s\n", w, skillStart(w) ? "" : ": not known");
  uint32_t wanted = headWanted, taken = wanted;
  for (int i = 0; wanted; i++, wanted >>= 1) {
    if (!(wanted & 1)) continue;
    String word = HEAD_WORDS[i], out;
    servoCommand({"look", word}, out);
    Serial.println("[servo] Voice: " + out);
  }
  headWanted &= ~taken;      // only now, so headMoving() has no gap
}

void appSetup() {
  servoLock = xSemaphoreCreateMutex();
  skillsWanted = xQueueCreate(4, 24);
  startAxis(pan);
  tiltStartAt = millis() + 500;   // one servo at a time, so their start currents do not add up
  xTaskCreatePinnedToCore(servoTask, "servo", 3072, nullptr, 6, nullptr, 1);
}

void appLoop() {
  headRequestLoop();
  skillsLoop();
  servoLoop();
}

bool appCommand(const std::vector<String> &args, String &out) {
  return servoCommand(args, out);
}
