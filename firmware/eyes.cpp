#include "eyes.h"
#include <initializer_list>
#include <math.h>
#include <string.h>

const char *const EYE_MOODS[EYES_MOODS] = {"normal", "happy", "love", "wink", "curious", "shy", "wow", "sleep", "dizzy"};

static const float EYE_Y = 15, LEFT_X = 40, RIGHT_X = 88, MOUTH_X = 64;

static uint8_t *buf;
static float follow;    // 0..1: the eyeballs follow the tilt, so they get smaller and roll further

static void dot(int x, int y, bool on = true) {
  if (x < 0 || x > 127 || y < 0 || y > 31) return;
  if (on) buf[x + y / 8 * 128] |= 1 << (y & 7);
  else buf[x + y / 8 * 128] &= ~(1 << (y & 7));
}

// Sets every dot around (cx, cy) for which inside(dx, dy) is true.
template <class F> static void shape(float cx, float cy, float rx, float ry, bool on, F inside) {
  for (int y = (int)floorf(cy - ry); y <= (int)ceilf(cy + ry); y++)
    for (int x = (int)floorf(cx - rx); x <= (int)ceilf(cx + rx); x++)
      if (inside(x - cx, y - cy)) dot(x, y, on);
}

static void oval(float cx, float cy, float rx, float ry, bool on = true) {
  if (rx <= 0 || ry <= 0) return;
  shape(cx, cy, rx, ry, on, [=](float x, float y) { return x * x / (rx * rx) + y * y / (ry * ry) <= 0.97f; });
}

// A bow drawn with a round pen: up = true is a smiling eye, up = false a sleeping eye.
static void bow(float cx, float cy, float rx, float ry, float thick, bool up) {
  for (int i = 0; i <= 40; i++) {
    float a = (0.06f + 0.88f * i / 40) * (float)M_PI;
    float y = ry * (sinf(a) - 0.5f);
    oval(cx - rx * cosf(a), up ? cy - y : cy + y, thick / 2, thick / 2);
  }
}

static void heart(float cx, float cy, float r) {
  shape(cx, cy, r * 1.3f, r * 1.3f, true, [=](float x, float y) {
    x /= r * 0.92f;
    y = -y / (r * 0.92f) + 0.12f;
    float a = x * x + y * y - 1;
    return a * a * a - x * x * y * y * y <= 0;
  });
}

// ---------- small parts ----------
enum Mouth { SMILE, CAT, OPEN, SMALL_O, TINY };

static void line3(float x, float y, float dx, float dy, int n) {
  for (int i = 0; i < n; i++) dot((int)lroundf(x + dx * i), (int)lroundf(y + dy * i));
}

static void mouth(Mouth m, float x, float y) {
  int cx = lroundf(x), cy = lroundf(y);
  switch (m) {
    case SMILE:
      for (int i = -4; i <= 4; i++) { int d = i * i / 6; dot(cx + i, cy + 2 - d); dot(cx + i, cy + 1 - d); }
      break;
    case CAT: {
      static const int8_t W[11] = {-1, 1, 2, 2, 1, -1, 1, 2, 2, 1, -1};
      for (int i = 0; i < 11; i++) { dot(cx - 5 + i, cy + W[i]); dot(cx - 5 + i, cy + W[i] - 1); }
      break;
    }
    case OPEN:      // a laughing mouth: flat on top, round below, with a tongue
      shape(cx, cy - 1, 5, 6, true, [](float dx, float dy) { return dy >= 0 && dx * dx / 27 + dy * dy / 37 <= 1; });
      line3(cx - 1, cy + 3, 1, 0, 3);
      break;
    case SMALL_O:
      line3(cx - 1, cy - 1, 1, 0, 3);
      line3(cx - 1, cy + 3, 1, 0, 3);
      line3(cx - 2, cy, 0, 1, 3);
      line3(cx + 2, cy, 0, 1, 3);
      break;
    case TINY:
      line3(cx - 1, cy + 1, 1, 0, 3);
      break;
  }
}

static void blush(float dy) {
  for (int i = 0; i < 3; i++) {
    line3(17 + i * 4, 26 + dy, -0.67f, 1, 4);
    line3(105 + i * 4, 26 + dy, -0.67f, 1, 4);
  }
}

static void letterZ(int x, int y, int n) {
  for (int i = 0; i < n; i++) { dot(x + i, y); dot(x + i, y + n - 1); dot(x + n - 1 - i, y + i); }
}

// A big round eye with a dark pupil and two sparkles. open: 1 = wide open, 0 = closed.
static void roundEye(float cx, float cy, float size, float open, float lookX, float lookY, float pupil, float twinkle) {
  if (open < 0.16f) { bow(cx, cy + 5, 11 * size, 5, 2.8f, false); return; }
  float rx = 13.5f * size * (1 + (1 - open) * 0.08f), ry = 14.2f * size * open;
  cy += (1 - open) * 5;
  oval(cx, cy, rx, ry);
  // The pupil and its sparkles stay inside the eye, so a closing lid covers them.
  auto part = [&](float px, float py, float r, bool on) {
    shape(px, py, r, r, on, [=](float x, float y) {
      float ex = px + x - cx, ey = py + y - cy, ix = rx - 1.6f, iy = ry - 1.6f;
      return x * x + y * y <= r * r && iy > 0 && ex * ex / (ix * ix) + ey * ey / (iy * iy) <= 1;
    });
  };
  float r = 10.2f * size * pupil * (1 - 0.36f * follow);
  float px = cx + lookX * (3.2f + 2.8f * follow), py = cy + lookY * (3.0f + 2.8f * follow);
  part(px, py, r, false);
  part(px - r * 0.34f, py - r * 0.38f, r * 0.40f + twinkle * 0.6f, true);
  part(px + r * 0.42f, py + r * 0.36f, r * 0.20f + 0.4f - twinkle * 0.5f, true);
}

// A spinning spiral in a round outline.
static void spiralEye(float cx, float cy, float spin) {
  for (int i = 0; i < 90; i++) {
    float a = i * 2 * (float)M_PI / 90;
    oval(cx + 13.2f * cosf(a), cy + 13.2f * sinf(a), 0.9f, 0.9f);
  }
  for (float a = 0; a < 4.4f * (float)M_PI; a += 0.09f) {
    float r = a * 0.72f;
    oval(cx + r * cosf(a - spin), cy + r * sinf(a - spin), 1.05f, 1.05f);
  }
}

// ---------- animation ----------
static uint32_t rngState = 0x1234567;
static uint32_t rnd(uint32_t lo, uint32_t hi) {
  rngState ^= rngState << 13; rngState ^= rngState >> 17; rngState ^= rngState << 5;
  return lo + rngState % (hi - lo);
}

static EyeMood mood = EYES_NORMAL, nextMood = EYES_NORMAL;
static uint32_t moodAt, moodUntil, blinkAt, lookAt, lastFrame;
static float lookX, lookY, toX, toY, room;       // room: usual sound level
static bool again;                               // blink twice
static float tiltX, tiltY;
static bool tilted;

void eyesTilt(float x, float y, bool active) {
  float d = sqrtf(x * x + y * y);
  if (d > 1) { x /= d; y /= d; }      // the eyeball rolls in a circle, so corners do not push it out
  tiltX = x; tiltY = y; tilted = active;
}

static const uint32_t CLOSE_MS = 70, SHUT_MS = 40, OPEN_MS = 130, BLINK_MS = CLOSE_MS + SHUT_MS + OPEN_MS;

static bool since(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

// Moods change while the eyes are shut in a blink, so nothing jumps.
static void change(EyeMood m, uint32_t now) {
  nextMood = m;
  if (!since(now, blinkAt)) blinkAt = now;
}

static float lidOpen(uint32_t now) {
  if (!since(now, blinkAt)) return 1;
  uint32_t t = now - blinkAt;
  float k;
  if (t < CLOSE_MS) k = 1 - (float)t / CLOSE_MS;
  else if (t < CLOSE_MS + SHUT_MS) k = 0;
  else if (t < BLINK_MS) k = (float)(t - CLOSE_MS - SHUT_MS) / OPEN_MS;
  else k = 1;
  return k * k * (3 - 2 * k);
}

void eyesShow(EyeMood m, uint32_t now) {
  mood = nextMood = m;
  moodAt = now;
  moodUntil = now + (m == EYES_DIZZY ? 3000 : 5000);
  blinkAt = now + (m == EYES_DIZZY ? 3000 : 2500);
}

void eyesStart(uint32_t now) {
  rngState ^= now | 1;
  if (!rngState) rngState = 1;
  mood = EYES_NORMAL;
  nextMood = EYES_HAPPY;
  moodAt = now;
  moodUntil = now + 3500;
  blinkAt = now - CLOSE_MS;      // start shut
  lookAt = now + 3500;
  lookX = lookY = toX = toY = 0;
  lastFrame = now;
  room = 1;                      // learn the usual sound level before being surprised
}

static void step(uint32_t now, bool asleep, float sound) {
  if (asleep) {
    if (nextMood != EYES_SLEEP) change(EYES_SLEEP, now);
  } else if (nextMood == EYES_SLEEP && since(now, moodUntil)) {
    change(EYES_HAPPY, now);
    moodUntil = now + 3000;
  } else {
    if (mood != EYES_WOW && nextMood != EYES_WOW && mood != EYES_DIZZY && sound > room + 0.28f) {
      change(EYES_WOW, now);
      moodUntil = now + 1600;
    }
    if (since(now, moodUntil)) {
      if (nextMood == EYES_NORMAL) {
        static const EyeMood PICK[] = {EYES_HAPPY, EYES_HAPPY, EYES_LOVE, EYES_WINK, EYES_CURIOUS, EYES_CURIOUS, EYES_SHY};
        static int last = -1;
        int i;
        do i = rnd(0, 7); while (last >= 0 && PICK[i] == PICK[last]);
        last = i;
        change(PICK[i], now);
        moodUntil = now + (PICK[i] == EYES_WINK ? 1300 : rnd(2600, 4200));
      } else {
        change(EYES_NORMAL, now);
        moodUntil = now + rnd(5000, 11000);
      }
    }
  }
  room += (sound - room) * (sound < room ? 0.05f : 0.02f);

  if (nextMood != mood && since(now, blinkAt + CLOSE_MS)) { mood = nextMood; moodAt = now; }
  if (since(now, blinkAt + BLINK_MS)) {
    again = !again && rnd(0, 5) == 0;
    blinkAt = now + (again ? 90 : rnd(1800, 5200));
  }

  if (since(now, lookAt)) {
    static const int8_t LOOK[][2] = {{0, 0}, {0, 0}, {-10, 0}, {10, 0}, {-7, -7}, {7, -7}, {-6, 6}, {6, 6}};
    const int8_t *l = LOOK[rnd(0, 8)];
    toX = l[0] / 10.0f; toY = l[1] / 10.0f;
    lookAt = now + rnd(900, 3000);
  }
  float tx = toX, ty = toY;
  if (mood == EYES_CURIOUS) { tx = sinf((now - moodAt) / 520.0f); ty = -0.5f; }
  if (mood == EYES_SHY) { tx = -0.8f; ty = 0.9f; }
  if (!tilted && (mood == EYES_WOW || mood == EYES_WINK)) tx = ty = 0;
  if (tilted) { tx = tiltX; ty = tiltY; }   // the eyes roll toward the low side
  float k = 1 - expf(-(float)(now - lastFrame) / 70);
  lookX += (tx - lookX) * k;
  lookY += (ty - lookY) * k;
  follow += ((tilted ? 1 : 0) - follow) * k;
  lastFrame = now;
}

void eyesDraw(uint8_t *buffer, uint32_t now, bool asleep, float sound) {
  buf = buffer;
  memset(buf, 0, 512);
  step(now, asleep, sound);

  float t = (now % 600000) / 1000.0f, m = (now - moodAt) / 1000.0f, open = lidOpen(now);
  float breath = sinf(t * 2.2f) * 0.7f, twinkle = sinf(t * 5) * 0.5f + 0.5f;
  float y = EYE_Y + breath * 0.5f, mx = MOUTH_X + lookX * 1.5f * (1 - follow), my = 25 + breath;
  float slide = 1 - follow;       // while tilted the eyes stay put and only the eyeballs roll
  auto both = [&](float size, float pupil) {
    roundEye(LEFT_X + lookX * 2 * slide, y + lookY * slide, size, open, lookX, lookY, pupil, twinkle);
    roundEye(RIGHT_X + lookX * 2 * slide, y + lookY * slide, size, open, lookX, lookY, pupil, twinkle);
  };

  // Happy, love and so on have no eyeballs to roll: show plain eyes while the board is tilted.
  EyeMood shown = tilted && mood != EYES_SLEEP && mood != EYES_DIZZY && mood != EYES_WOW ? EYES_NORMAL : mood;
  switch (shown) {
    case EYES_DIZZY: {
      float wx = cosf(m * 7) * 2, wy = sinf(m * 7) * 1.2f;       // both eyes sway in a small circle
      spiralEye(LEFT_X + wx, 15.5f + wy, m * 9);
      spiralEye(RIGHT_X + wx, 15.5f + wy, m * 9 + 2);
      for (int i = -6; i <= 6; i++) {                            // wavy mouth
        int d = (int)lroundf(sinf(i * 1.05f + m * 8) * 1.6f);
        dot(MOUTH_X + i, 26 + d); dot(MOUTH_X + i, 27 + d);
      }
      break;
    }
    case EYES_HAPPY: {
      float hop = fabsf(sinf(m * 6)) * -2.5f * (m < 2.1f);
      bow(LEFT_X, y + 2 + hop, 11, 12, 4.4f * (0.5f + 0.5f * open), true);
      bow(RIGHT_X, y + 2 + hop, 11, 12, 4.4f * (0.5f + 0.5f * open), true);
      mouth(OPEN, MOUTH_X, 22 + hop);
      blush(hop / 2);
      break;
    }
    case EYES_LOVE: {
      float beat = powf(fabsf(sinf(m * 4)), 3), r = (10 + beat * 2) * (0.3f + 0.7f * open);
      heart(LEFT_X, y, r);
      heart(RIGHT_X, y, r);
      mouth(CAT, MOUTH_X, 24);
      for (int i = 0; i < 2; i++) {      // little hearts float up at the sides
        float p = fmodf(m * 0.6f + i * 0.5f, 1);
        heart(i ? 108 + sinf(p * 6) * 2 : 18 - sinf(p * 6) * 2, 30 - p * 20, 2.6f);
      }
      break;
    }
    case EYES_WINK:
      roundEye(LEFT_X, y, 1, open, 0, 0, 1.05f, twinkle);
      bow(RIGHT_X, y + 2, 11, 12, 4.4f, true);
      mouth(CAT, MOUTH_X, 24);
      blush(0);
      break;
    case EYES_CURIOUS: {                 // the eye on the side it looks to is bigger
      roundEye(LEFT_X + lookX * 3, y, 0.93f - lookX * 0.12f, open, lookX, lookY, 1, twinkle);
      roundEye(RIGHT_X + lookX * 3, y, 0.93f + lookX * 0.12f, open, lookX, lookY, 1, twinkle);
      mouth(SMALL_O, mx, my);
      break;
    }
    case EYES_SHY:
      open *= 0.8f;
      both(0.95f, 1);
      mouth(TINY, mx, my);
      blush(0);
      break;
    case EYES_WOW:
      both(1.02f + 0.04f * sinf(m * 14) * (m < 0.6f), 0.72f);
      mouth(SMALL_O, MOUTH_X, 25);
      break;
    case EYES_SLEEP: {
      bow(LEFT_X, 16 + breath, 11, 9, 2.8f, false);
      bow(RIGHT_X, 16 + breath, 11, 9, 2.8f, false);
      mouth(breath > 0 ? SMALL_O : TINY, MOUTH_X, 24);
      for (int i = 0; i < 3; i++) {
        float p = fmodf(m * 0.28f + i / 3.0f, 1);
        if (m * 0.28f + i / 3.0f >= 1) letterZ(102 + p * 5 + sinf(p * 8) * 1.2f, 24 - p * 22, 3 + (int)(p * 3.5f));
      }
      break;
    }
    default:
      both(1, 1);
      mouth(SMILE, mx, my);
  }
}

// Solid brows and almond eyes. All coordinates are in OLED pixels.
void realisticDraw(uint8_t *buffer, uint32_t now) {
  buf = buffer;
  memset(buf, 0, 512);
  float t = now % 6200;
  auto blink = [t](float start) {
    float a = t - start;
    return fmaxf(0, fminf(1, fminf(a / 100, (300 - a) / 170)));
  };
  float shut = blink(1700) + blink(3420) + blink(5700);
  float lift = fmaxf(0, fminf(1, fminf((t-4300)/200, (5650-t)/350)));
  for (int side : {-1, 1}) {
    float cx = 63.5f + side*32;
    float px = cx + 11*tiltX, py = 19 + 5*tiltY - lift;
    for (int i=-25; i<25; ++i) {
      int x = int(cx + i + .5f);
      float q = side*(x-cx)/23;
      float brow = 6 - 2*q + 4*q*q - 2*lift + tiltY;
      float thick = 1.8f - 1.1f*q*q - .4f*q;
      for (int y=0; y<32; ++y)
        if (fabsf(y-brow) <= thick) dot(x,y);
      if (fabsf(q)>=1) continue;
      float arch = powf(1-q*q,.8f);
      float mid = 20 - 2*q;
      float lower = mid + arch*(6+lift-2*shut);
      float upper = lower - arch*(14+2*lift)*(1-shut);
      float dx = x-px;
      for (int y=10; y<30; ++y) {
        float dy = y-py;
        bool iris = dx*dx+dy*dy < 64;
        bool shine = (dx+2.5f)*(dx+2.5f)+(dy+2)*(dy+2) <= 2.5f;
        if (fabsf(y-upper)<.94f || (y>=upper && y<=lower && (!iris || shine))) dot(x,y);
      }
    }
  }
}
