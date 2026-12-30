#include "motion.h"
#include "config.h"
#include "eyes.h"
#include "bus.h"

static const uint32_t READ_MS = 20, CHECK_MS = 2000;
static const float DEAD = 0.04f;    // tilt (in g) that is still "flat"
static const float FULL = 0.30f;    // tilt (in g) that makes the eyes look all the way
static const float KNOCK = 0.9f;    // sudden change of force (in g) that counts as a knock: startled
static const float SHAKE = 0.4f;    // average change over half a second that counts as shaking: dizzy

static bool found = false;
static uint32_t lastRead = 0, lastCheck = 0, knockedAt = 0, dizzyAt = 0;
static float ax, ay, az, smoothX, smoothY;
static float restX, restY, restZ, shaking;   // slow average of the force, and how much it changes
static float zeroX, zeroY;          // resting position, taken as "flat"
static int failures = 0, zeroLeft = 0;

static bool writeReg(uint8_t reg, uint8_t val) { return busWrite(MPU_ADDR, reg, val); }

static float gx, gy, biasX, biasY;
static bool readMotion() {
  uint8_t b[14];
  if (!busRead(MPU_ADDR, 0x3B, b, sizeof b)) return false;    // ACCEL_XOUT_H
  int16_t v[7];
  for (int i = 0; i < 7; i++) v[i] = b[i * 2] << 8 | b[i * 2 + 1];
  gx = v[4] / 131.0f; gy = v[5] / 131.0f;
  ax = v[0] / 16384.0f; ay = v[1] / 16384.0f; az = v[2] / 16384.0f;   // +-2 g range
  return true;
}

static bool start() {
  return writeReg(0x6B, 0x00)       // wake up
      && writeReg(0x1A, 0x04)       // 20 Hz low-pass: less jitter
      && writeReg(0x1B, 0x00)       // gyro +/-250 degrees/s
      && writeReg(0x1C, 0x00);      // +-2 g
}

void motionZero() { zeroLeft = 25; zeroX = zeroY = biasX = biasY = 0; eyesTilt(0, 0, false); }   // average the next half second

void motionBegin() {
  found = start();
  if (found) { Serial.println("[motion] MPU6050 found"); motionZero(); }
}

static float shape(float g) {
  float a = fabsf(g);
  if (a < DEAD) return 0;
  return copysignf(min(1.0f, (a - DEAD) / (FULL - DEAD)), g);
}

void motionLoop() {
  uint32_t now = millis();
  if (!found) {
    if (now - lastCheck < CHECK_MS) return;
    lastCheck = now;
    if ((found = start())) { Serial.println("[motion] MPU6050 found"); motionZero(); }
    return;
  }
  if (now - lastRead < READ_MS) return;
  float dt = min(0.05f, (now-lastRead)*0.001f);
  lastRead = now;
  if (!readMotion()) {
    if (++failures < 50) return;     // a missed read now and then is normal on shared wires
    found = false;
    failures = 0;
    eyesTilt(0, 0, false);
    Serial.println("[motion] MPU6050 lost");
    return;
  }
  failures = 0;
  float x = MPU_SWAP_XY ? ay : ax, y = MPU_SWAP_XY ? ax : ay;
  x *= MPU_X_SIGN; y *= MPU_Y_SIGN;
  if (zeroLeft) {
    biasX += gx/25; biasY += gy/25;
    zeroX += x / 25; zeroY += y / 25;
    restX = ax; restY = ay; restZ = az; shaking = 0;
    if (--zeroLeft == 0) smoothX = smoothY = 0;
    return;
  }
  x -= zeroX; y -= zeroY;
  // Predict gravity in sensor coordinates, then correct drift with acceleration.
  float dxg = -(gy-biasY)*az*dt*0.017453293f;
  float dyg = (gx-biasX)*az*dt*0.017453293f;
  smoothX += (MPU_SWAP_XY ? dyg : dxg)*MPU_X_SIGN;
  smoothY += (MPU_SWAP_XY ? dxg : dyg)*MPU_Y_SIGN;
  float k = dt/(0.12f+dt);
  smoothX += (x-smoothX)*k;
  smoothY += (y-smoothY)*k;
  float tx = shape(smoothX), ty = shape(smoothY);
  eyesTilt(tx, ty, tx != 0 || ty != 0);

  restX += (ax - restX) * 0.1f; restY += (ay - restY) * 0.1f; restZ += (az - restZ) * 0.1f;
  float dx = ax - restX, dy = ay - restY, dz = az - restZ;
  shaking += (sqrtf(dx * dx + dy * dy + dz * dz) - shaking) * 0.04f;
  if (shaking > SHAKE) {
    if (now - dizzyAt > 1000) { dizzyAt = now; eyesShow(EYES_DIZZY, now); }   // keeps going while you shake
  } else if (fabsf(sqrtf(ax * ax + ay * ay + az * az) - 1) > KNOCK && now - knockedAt > 2000 && now - dizzyAt > 3500) {
    knockedAt = now;
    eyesShow(EYES_WOW, now);
  }
}

String motionStatusText() {
  if (!found) return "MPU6050 not found (SDA=" + String(OLED_SDA_PIN) + ", SCL=" + String(OLED_SCL_PIN) + ", address 0x68)";
  return "tilt x " + String(smoothX, 2) + ", y " + String(smoothY, 2) + " (raw x " + String(ax, 2) + " g, y " + String(ay, 2) + " g, z " + String(az, 2) + " g)";
}
