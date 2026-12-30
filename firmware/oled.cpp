#include "oled.h"
#include "config.h"
#include "settings.h"
#include "wifi_mgr.h"
#include "util.h"
#include "voice.h"
#include "speaker.h"
#include "emoji.h"
#include "eyes.h"
#include "skills.h"
static bool realistic = true;
#include "bus.h"
#include <vector>
#include <WiFi.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <U8g2_for_Adafruit_GFX.h>

static Adafruit_SSD1306 display(128, 32, &Wire, -1, 400000UL, 400000UL);
static U8G2_FOR_ADAFRUIT_GFX fonts;     // nicer fonts for the voice screen
static bool present = false;
static String message;
static uint32_t messageAt = 0;
static uint32_t helloUntil = 0;

static bool probe() { return busWrite(OLED_ADDR, 0x00, 0xE3); }   // "do nothing" command: only checks that it answers

// ---------- voice assistant screen ----------
struct FontSet { const char *name; const uint8_t *small, *medium; };
static const FontSet FONTS[] = {
  {"bold", u8g2_font_helvB08_tr, u8g2_font_helvB10_tr},
  {"sans", u8g2_font_helvR08_tr, u8g2_font_helvR10_tr},
  {"serif", u8g2_font_timB08_tr, u8g2_font_timB10_tr},
  {"mono", u8g2_font_6x10_tr, u8g2_font_7x13B_tr},
};

static const FontSet &fontSet() {
  for (const FontSet &f : FONTS) if (settings.oledFont == f.name) return f;
  return FONTS[0];
}

// ---------- text with emojis ----------
static const int EMOJI_W = 17;      // 16 dots and a gap

static const uint8_t *emojiBits(uint32_t code) {
  int lo = 0, hi = EMOJI_COUNT - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (EMOJI_CODES[mid] == code) return EMOJI_BITS[mid];
    if (EMOJI_CODES[mid] < code) lo = mid + 1; else hi = mid - 1;
  }
  return nullptr;
}

// Reads the UTF-8 character at i and moves i behind it.
static uint32_t nextChar(const String &s, int &i) {
  uint8_t c = s[i++];
  int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  uint32_t code = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : c;
  while (more-- && i < (int)s.length() && ((uint8_t)s[i] & 0xC0) == 0x80) code = code << 6 | (s[i++] & 63);
  return code;
}

// Keeps plain letters and emojis we have a picture for. Phone quotes and dashes become plain ones,
// flags become letters (PK), everything else is dropped.
static String cleanText(const String &text) {
  String out;
  for (int i = 0; i < (int)text.length();) {
    int start = i;
    uint32_t c = nextChar(text, i);
    if (c < 32) out += ' ';
    else if (c < 127) out += (char)c;
    else if (c == 0xA0) out += ' ';
    else if (c == 0x2018 || c == 0x2019) out += '\'';
    else if (c == 0x201C || c == 0x201D) out += '"';
    else if (c == 0x2013 || c == 0x2014) out += '-';
    else if (c == 0x2026) out += "...";
    else if (c == 0xB0) out += " deg";
    else if (c >= 0x1F1E6 && c <= 0x1F1FF) out += (char)('A' + c - 0x1F1E6);
    else if (emojiBits(c)) out += text.substring(start, i);
  }
  return out;
}

// Calls letters(text) and emoji(bits) for each part of a cleaned line.
template <class L, class E> static void eachPart(const String &s, L letters, E emoji) {
  String run;
  for (int i = 0; i < (int)s.length();) {
    if ((uint8_t)s[i] < 0x80) { run += s[i++]; continue; }
    if (run.length()) { letters(run); run = ""; }
    if (const uint8_t *bits = emojiBits(nextChar(s, i))) emoji(bits);
  }
  if (run.length()) letters(run);
}

static int textWidth(const String &s) {
  int w = 0;
  eachPart(s, [&](const String &t) { w += fonts.getUTF8Width(t.c_str()); }, [&](const uint8_t *) { w += EMOJI_W; });
  return w;
}

static void drawLine(int x, int baseline, const String &s) {
  eachPart(s, [&](const String &t) { fonts.drawUTF8(x, baseline, t.c_str()); x += fonts.getUTF8Width(t.c_str()); },
           [&](const uint8_t *bits) { display.drawBitmap(x, baseline - 13, bits, 16, 16, SSD1306_WHITE); x += EMOJI_W; });
}

// One to three emojis and nothing else: draw them twice as big.
static bool drawOnlyEmojis(const String &s) {
  int count = 0;
  bool letters = false;
  eachPart(s, [&](const String &t) { for (char c : t) letters |= c != ' '; }, [&](const uint8_t *) { count++; });
  if (letters || !count || count > 3) return false;
  int x = (128 - count * 36 + 4) / 2;
  eachPart(s, [](const String &) {}, [&](const uint8_t *bits) {
    for (int i = 0; i < 256; i++)
      if (bits[i / 8] >> (7 - i % 8) & 1) display.fillRect(x + i % 16 * 2, i / 16 * 2, 2, 2, SSD1306_WHITE);
    x += 36;
  });
  return true;
}

// Splits text into lines that fit in `width` pixels with this font.
static std::vector<String> wrapPixels(const String &text, const uint8_t *font, int width) {
  fonts.setFont(font);
  auto wide = [&](const String &s) { return textWidth(s) > width; };
  std::vector<String> lines;
  String line;
  for (int i = 0, n = text.length(); i < n;) {
    int sp = text.indexOf(' ', i);
    if (sp < 0) sp = n;
    String word = text.substring(i, sp);
    i = sp + 1;
    if (!word.length()) continue;
    if (line.length() && wide(line + " " + word)) { lines.push_back(line); line = ""; }
    if (line.length()) { line += " " + word; continue; }
    while (word.length() > 1 && wide(word)) {     // longer than the screen: cut it
      int cut = word.length() - 1;
      while (cut > 1 && (((uint8_t)word[cut] & 0xC0) == 0x80 || wide(word.substring(0, cut)))) cut--;   // not inside an emoji
      lines.push_back(word.substring(0, cut));
      word = word.substring(cut);
    }
    line = word;
  }
  if (line.length()) lines.push_back(line);
  return lines;
}

// The Wi-Fi sign only appears when the signal is weak: a calm screen has nothing on it that you do not need.
static void drawWeakWifi() {
  static uint32_t checkedAt = 0;
  static bool weak = false;
  if (!checkedAt || millis() - checkedAt > 2000) {
    checkedAt = millis();
    int dbm = WiFi.RSSI();
    weak = dbm < (weak ? -76 : -80);      // two limits, so it does not flicker on and off
  }
  if (!weak) return;
  display.fillRect(119, 5, 2, 2, SSD1306_WHITE);
  for (int i = 1; i < 3; i++) display.drawPixel(120 + i * 3, 6, SSD1306_WHITE);
}

// ---------- the stage ----------
// Everything is one "scene" at a time. A new scene or page pushes the old one up and out.
// Text always has the same size, is shown page by page, and is never repeated.
enum Scene { NOTHING, HELLO, SETUP, FACE, WAVE, DOTS, CAPTION, PAGES, NOTICE };

static const uint32_t FRAME_MS = 28;       // 35 pictures per second
static const uint32_t SLIDE_MS = 400;
static const int SLIDE = 38;               // 32 dots of screen and a small gap
static const uint32_t CAPTION_MS = 4000;   // your own words stay this long after the last one

static Scene scene = NOTHING;
static uint32_t shown[128], leaving[128];  // one number per column, lowest bit on top
static uint32_t slideAt = 0;
static bool sliding = false, forceDraw = true;
static bool eyesOn = false;                // the eyes are on the screen
static bool eyesNow = false;               // asked for with "oled eyes": do not wait until it is quiet

static void oledReset() { scene = NOTHING; sliding = false; forceDraw = true; memset(shown, 0, sizeof(shown)); }

static void startSlide(uint32_t now) {
  memcpy(leaving, shown, sizeof(shown));
  slideAt = now;
  sliding = true;
}

// Slow start, slow end.
static float ease(float t) { return t < 0.5f ? 4 * t * t * t : 1 - powf(2 - 2 * t, 3) / 2; }

// A round dot at any position, not only on whole pixels: this keeps slow movement smooth.
static void disc(float cx, float cy, float r) {
  for (int y = floorf(cy - r); y <= ceilf(cy + r); y++)
    for (int x = floorf(cx - r); x <= ceilf(cx + r); x++)
      if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) display.drawPixel(x, y, SSD1306_WHITE);
}

static int rowsPerPage() { return settings.oledBig ? 2 : 3; }
static int rowStep() { return settings.oledBig ? 16 : 11; }
static int firstRow() { return settings.oledBig ? 13 : 9; }     // baseline
static const uint8_t *textFont() { return settings.oledBig ? fontSet().medium : fontSet().small; }

// Lines of about equal length look calmer: use the narrowest width that needs no extra line.
static std::vector<String> balanced(const String &text, int width) {
  std::vector<String> best = wrapPixels(text, textFont(), width);
  if (best.size() < 2) return best;
  int lo = width / 2, hi = width;
  while (hi - lo > 3) {
    int mid = (lo + hi) / 2;
    std::vector<String> l = wrapPixels(text, textFont(), mid);
    if (l.size() > best.size()) lo = mid;
    else { hi = mid; best = l; }
  }
  return best;
}

// ---------- text pages ----------
static std::vector<String> pageLines;
static String pageText, pageLook;
static int page = 0, pages = 0;
static uint32_t pageAt = 0, pageId = 0;
static bool pagesDone = false;

static void pagesStart(const String &text, uint32_t id, uint32_t now) {
  pageText = cleanText(text);
  pageLook = settings.oledFont + settings.oledBig;
  pageId = id;
  pageLines = balanced(pageText, 118);      // leaves room for the page marks
  pages = max(1, ((int)pageLines.size() + rowsPerPage() - 1) / rowsPerPage());
  page = 0;
  pageAt = now;
  pagesDone = false;
}

// Time to read this page, close to the speed of the spoken answer.
static uint32_t pageTime() {
  int letters = 0;
  for (int i = 0; i < rowsPerPage(); i++) {
    size_t n = page * rowsPerPage() + i;
    if (n < pageLines.size()) letters += pageLines[n].length();
  }
  return SLIDE_MS + max(1500, 400 + letters * 60) + (page == pages - 1 ? 3500 : 0);
}

static void drawPages() {
  if (pages == 1 && settings.oledBig && drawOnlyEmojis(pageText)) return;
  fonts.setFont(textFont());
  int from = page * rowsPerPage(), count = min(rowsPerPage(), (int)pageLines.size() - from);
  int y = firstRow() + (rowsPerPage() - count) * rowStep() / 2;
  int room = pages > 1 ? 122 : 128;
  for (int i = 0; i < count; i++) {
    const String &l = pageLines[from + i];
    drawLine((room - textWidth(l)) / 2, y + i * rowStep(), l);
  }
  if (pages < 2 || pages > 7) return;
  for (int i = 0; i < pages; i++) {          // page marks: a tall one is the page you see
    int top = 16 - (pages * 4 + 2) / 2 + i * 4 + (i > page ? 3 : 0);
    display.drawFastVLine(127, top, i == page ? 4 : 1, SSD1306_WHITE);
  }
}

// ---------- your own words, while you speak ----------
static void drawCaption(const String &text, bool fresh, float dt) {
  static String last, look;
  static std::vector<String> lines;
  static float at = 0;
  String now = settings.oledFont + settings.oledBig;
  if (fresh || text != last || look != now) {
    last = text;
    look = now;
    lines = wrapPixels(cleanText(text), textFont(), 124);
  }
  int n = lines.size();
  // The newest line is always at the bottom; a single line sits in the middle.
  float to = n >= rowsPerPage() ? (n - rowsPerPage()) * rowStep() : -(rowsPerPage() - n) * rowStep() / 2.0f;
  at = fresh ? to : at + (to - at) * (1 - expf(-dt / 110));
  fonts.setFont(textFont());
  for (int i = 0; i < n; i++) {
    int y = lroundf(firstRow() + i * rowStep() - at);
    if (y > -4 && y < 46) drawLine(2, y, lines[i]);
  }
}

// ---------- listening and thinking ----------
static void drawWave(uint32_t now, float level, float dt) {
  static float smooth = 0;
  smooth += (max(level, 0.0f) - smooth) * (1 - expf(-dt / (level > smooth ? 60 : 180)));
  for (int i = 0; i < 9; i++) {
    float side = 1 - fabsf(i - 4) / 5.5f;                                // the middle moves the most
    float move = 0.6f + 0.4f * sinf(now * 0.009f + i * 1.9f) * sinf(now * 0.0053f - i * 0.8f);
    float h = 2 + 1.2f * side * (1 + sinf(now * 0.004f - i * 0.6f)) + 24 * smooth * side * move;
    h = min(h, 14.0f);
    int x = 64 - 4 * 8 + i * 8 - 1;
    for (int y = 0; y < 32; y++) {
      float d = fabsf(y - 15.5f);
      if (d <= h) display.drawFastHLine(x - (d <= h - 1), y, d <= h - 1 ? 4 : 2, SSD1306_WHITE);
    }
  }
}

static void drawDots(uint32_t now) {
  for (int i = 0; i < 3; i++) {
    float up = max(0.0f, sinf(now * 0.0058f - i * 0.75f));
    disc(49.5f + i * 14, 17.5f - up * up * 6, 2.95f + up * 0.6f);
  }
}

static void centered(const String &text) {
  fonts.setFont(textFont());
  drawLine((128 - textWidth(text)) / 2, settings.oledBig ? 21 : 20, text);
}

static void drawSetup() {
  fonts.setFont(fontSet().small);
  String top = settings.name, bottom = "Connecting to Wi-Fi";
  if (wifiConnected()) bottom = WiFi.localIP().toString();
  else if (wifiApActive()) { top = "Join this Wi-Fi:"; bottom = wifiApSsid(); }
  drawLine((128 - textWidth(top)) / 2, 13, top);
  drawLine((128 - textWidth(bottom)) / 2, 27, bottom);
}

// ---------- which scene ----------
static Scene pickScene(const VoiceScreen &v, bool voice, uint32_t now) {
  static uint32_t heldAt = 0, linkedAt = 0, textAt = 0, joinedAt = 0;
  static bool wasHeld = false, wasLinked = false;
  if (now < helloUntil) return HELLO;
  if (message.length()) return PAGES;
  if (!voice) return realistic && settings.oledEyes ? FACE : SETUP;

  bool acting = eyesNow && skillBusy();                                  // a skill is playing something with the eyes
  if (v.textAt != textAt) { textAt = v.textAt; if (!acting) eyesNow = false; }   // new text wins, but not over a skill
  if (v.held) { heldAt = now; wasHeld = true; return WAVE; }
  if (v.linked && !wasLinked) joinedAt = now;
  wasLinked = v.linked;
  if (v.linked) linkedAt = now;
  else if (now - linkedAt > 2500) return realistic && settings.oledEyes ? FACE : NOTICE;                        // a short drop is not worth showing
  else return scene == NOTHING || scene == HELLO || scene == SETUP ? FACE : scene;

  if (acting) return FACE;
  bool stale = wasHeld && (int32_t)(v.textAt - heldAt) < 0;              // text from before the question
  if (v.status.startsWith("Writing")) return DOTS;
  if (v.status.startsWith("Thinking") && !v.answer) return DOTS;
  if (stale && now - heldAt < 1500) return DOTS;                         // until the server answers
  if (v.status.startsWith("Yes") && !v.live) return WAVE;
  if (eyesNow) return FACE;
  if (!v.text.length() || stale) return FACE;
  if (pageId == v.textAt) return pagesDone ? (settings.oledEyes ? FACE : PAGES) : PAGES;
  if (v.answer) return PAGES;
  if (now - v.textAt > CAPTION_MS) return FACE;
  if (v.live || scene == CAPTION) return CAPTION;
  if (now - v.textAt < 150 && scene != NOTHING) return scene;            // maybe a question: wait for its status
  // A message from the server (welcome, "I didn't hear anything") gets pages, words it heard are a caption.
  return scene == DOTS || now - joinedAt < 2000 ? PAGES : CAPTION;
}

static void drawFrame(uint32_t now) {
  static uint32_t lastAt = 0, sentAt = 0;
  float dt = min<uint32_t>(now - lastAt, 100);
  lastAt = now;

  bool voice = voiceEnabled() && wifiConnected();
  VoiceScreen v = {};
  if (voice) v = voiceScreen();
  Scene next = pickScene(v, voice, now);
  if (next == FACE && !settings.oledEyes && !eyesNow) next = NOTHING;    // eyes off: a dark, resting screen
  bool fresh = next != scene;

  if (next == PAGES) {
    bool own = message.length();
    uint32_t id = own ? messageAt : v.textAt;
    String look = settings.oledFont + settings.oledBig;
    if (pageId != id || pageLook != look) {
      fresh = true;
      pagesStart(own ? message : v.text, id, now);
    } else if (now - pageAt > pageTime()) {
      if (page + 1 < pages) { page++; pageAt = now; fresh = true; }
      else if (own && pages > 1) { page = 0; pageAt = now; fresh = true; }   // "oled <text>" stays until cleared
      else if (!own && !speakerBusy()) pagesDone = true;                     // stay while it is still being read aloud
    }
  }
  if (fresh) startSlide(now);
  if (next == FACE && !eyesOn) eyesStart(now);
  eyesOn = next == FACE;

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  fonts.setFontMode(1);
  fonts.setForegroundColor(SSD1306_WHITE);
  switch (next) {
    case HELLO: centered("Hello"); break;
    case SETUP: drawSetup(); break;
    case FACE:
      if (realistic) realisticDraw(display.getBuffer(), now);
      else {
        eyesDraw(display.getBuffer(), now, v.level < 0, max(v.level, 0.0f));
        drawWeakWifi();
      }
      break;
    case WAVE: drawWave(now, v.level, dt); break;
    case DOTS: drawDots(now); break;
    case CAPTION: drawCaption(v.text, scene != CAPTION, dt); break;
    case PAGES: drawPages(); break;
    case NOTICE: centered(v.status); break;
    default: break;
  }
  scene = next;

  // Put the picture together: the old one moves up and out, the new one follows it.
  uint8_t *b = display.getBuffer();
  int up = 0;
  if (sliding) {
    float t = (float)(now - slideAt) / SLIDE_MS;
    if (t >= 1) sliding = false;
    else up = lroundf(ease(t) * SLIDE);
  }
  bool changed = false;
  for (int x = 0; x < 128; x++) {
    uint32_t c = b[x] | b[x + 128] << 8 | b[x + 256] << 16 | (uint32_t)b[x + 384] << 24;
    if (sliding) c = (up < 32 ? leaving[x] >> up : 0) | (SLIDE - up < 32 ? c << (SLIDE - up) : 0);
    if (c != shown[x]) { shown[x] = c; changed = true; }
    for (int i = 0; i < 4; i++) b[x + i * 128] = c >> (i * 8);
  }
  // Send only changes, and everything every 2 s so a glitch on the wires heals itself.
  if (!changed && !forceDraw && now - sentAt < 2000) return;
  forceDraw = false;
  sentAt = now;
  display.display();
}

bool oledEyes(const String &mood) {
  int m = -1;
  for (int i = 0; i < EYES_MOODS; i++) if (mood == EYE_MOODS[i]) m = i;
  if (mood.length() && m < 0 && mood != "realistic") return false;
  realistic = !mood.length() || mood == "realistic";
  message = "";
  helloUntil = 0;
  eyesNow = true;
  if (m >= 0) {
    if (!eyesOn) { eyesStart(millis()); startSlide(millis()); scene = FACE; }
    eyesOn = true;
    eyesShow((EyeMood)m, millis());
  }
  return true;
}

// The picture on the screen as 4 rows of 128 bytes in hex (each byte = 8 dots, top dot first).
String oledDump() {
  String s;
  const uint8_t *b = display.getBuffer();
  char h[3];
  for (int i = 0; b && i < 512; i++) { snprintf(h, 3, "%02x", b[i]); s += h; if (i % 128 == 127) s += "\n"; }
  return s;
}

void oledBegin() {
  busBegin();
  helloUntil = millis() + 2500;
}

void oledApplyLook() {
  if (!present) return;       // applied when the screen appears
  bool low = settings.oledBright < 30;      // contrast alone does not get very dim
  display.ssd1306_command(SSD1306_SETPRECHARGE);
  display.ssd1306_command(low ? 0x11 : 0xF1);
  display.ssd1306_command(SSD1306_SETVCOMDETECT);
  display.ssd1306_command(low ? 0x00 : 0x40);
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command(settings.oledBright * 255 / 100);
  display.invertDisplay(settings.oledInvert);
}

void oledLoop() {
  uint32_t now = millis();
  static uint32_t lastCheck = 0, lastFrame = 0;
  if (present && now - lastFrame >= FRAME_MS) { lastFrame = now; drawFrame(now); }
  if (now - lastCheck < 500) return;
  lastCheck = now;

  static int misses = 0;
  bool p = probe();
  misses = p ? 0 : misses + 1;
  if (!p && present && misses < 3) return;     // one missed answer is not a lost screen
  if (p && !present) {
    display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR, true, false);     // busBegin() started the wires
    fonts.begin(display);
    Serial.println("[oled] Screen connected");
    oledReset();
  } else if (!p && present) {
    Serial.println("[oled] Screen lost (loose wire?)");
  }
  bool appeared = p && !present;
  present = p;
  if (appeared) oledApplyLook();
}

bool oledConnected() { return present; }

void oledShow(const String &text) {
  message = text;
  messageAt = millis();
  helloUntil = 0;
}

void oledClear() {
  realistic = true;     // the usual face again, after a skill showed another one
  message = "";
  helloUntil = 0;
}

String oledStatusJson() {
  return String("{\"connected\":") + (present ? "true" : "false") + ",\"brightness\":" + String(settings.oledBright) +
         ",\"font\":" + jsonStr(settings.oledFont) + ",\"big\":" + (settings.oledBig ? "true" : "false") +
         ",\"eyes\":" + (settings.oledEyes ? "true" : "false") +
         ",\"invert\":" + (settings.oledInvert ? "true" : "false") + ",\"text\":" + jsonStr(message) + "}";
}
