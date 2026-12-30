#include "voice.h"
#include "config.h"
#include "settings.h"
#include "commands.h"
#include "wifi_mgr.h"
#include "led.h"
#include "speaker.h"
#include "util.h"
#include "app.h"
#include "ota.h"
#include "health.h"
#include <ESP_I2S.h>
#include <NetworkClientSecure.h>
#include <driver/gpio.h>
#include <atomic>

// Packet: A5 5A | seq | flags | predictor (int16) | step index | 256 bytes IMA ADPCM | checksum
// = 32 ms of 16 kHz audio, about 8.4 KB/s.
static const int FRAMES = 512;
static const size_t PACKET = 7 + FRAMES / 2 + 1;
enum { FLAG_ASK = 1, FLAG_END = 2, FLAG_PING = 4, FLAG_INFO = 8 };   // INFO: text for the server instead of sound

static const uint32_t TAP_MS = 350;        // shorter press = tap, longer = question
static const uint32_t TAIL_MS = 250;       // keep recording this long after BOOT is released
static const uint32_t PING_MS = 15000;
static const uint32_t SERVER_LOST_MS = 10000;  // the server says something every 2 s

static I2SClass i2s;
static bool running = false;
static volatile bool held = false;         // recording a question
static volatile bool micOn = false;        // always listening: live text and "Hey bro"
static volatile bool linked = false;
static volatile float level = 0;
static std::atomic<bool> checkReset{false};      // micCheck() starts a new measurement
static std::atomic<uint32_t> checkBlocks{0};
static volatile int32_t checkMin[2], checkMax[2];   // raw 24-bit samples: left, right

// ---------- waiting packets: 30 s in PSRAM, so a short Wi-Fi drop loses nothing ----------
static const uint32_t SLOTS = 940;
static uint8_t *ring = nullptr;
static std::atomic<uint32_t> head{0}, tail{0};   // audio task writes head, network task writes tail

// ---------- text for the OLED, shared between tasks ----------
static SemaphoreHandle_t lock = nullptr;
static String srvStatus, srvText, lastError;
static bool srvLive = false, srvAnswer = false;
static uint32_t srvTextAt = 0;

static void setText(const String &t, bool live, bool answer = false) {
  xSemaphoreTake(lock, portMAX_DELAY);
  srvText = t;
  srvLive = live;
  srvAnswer = answer || (!live && srvStatus.startsWith("Thinking"));
  srvTextAt = millis();
  xSemaphoreGive(lock);
}

// ---------- permission by button ----------
static String askText;                              // with "lock"
static std::atomic<uint32_t> askId{0};              // 0 = nothing is asked
static std::atomic<uint32_t> askedAt{0};
static std::atomic<uint32_t> answerId{0};           // set by the button, sent by the network task
static std::atomic<bool> answerYes{false};
static const uint32_t ASK_LIMIT_MS = 600000;

static void askPermission(const String &line) {     // "<number> <text>", or "" to stop asking
  int space = line.indexOf(' ');
  xSemaphoreTake(lock, portMAX_DELAY);
  askText = space > 0 ? line.substring(space + 1) : "";
  xSemaphoreGive(lock);
  askedAt = millis();
  askId = space > 0 ? strtoul(line.c_str(), nullptr, 10) : 0;
}

static void setError(const String &e) {
  xSemaphoreTake(lock, portMAX_DELAY);
  if (e.length() && e != lastError) Serial.println("[voice] " + e);
  lastError = e;
  xSemaphoreGive(lock);
}

// ---------- audio ----------
static const int16_t STEPS[89] = {
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
  107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
  876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
  5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
  27086, 29794, 32767};
static const int8_t STEP_CHANGE[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static uint8_t encode(int sample, int &pred, int &index) {
  int step = STEPS[index], diff = sample - pred, code = 0;
  if (diff < 0) { code = 8; diff = -diff; }
  int delta = step >> 3;
  if (diff >= step) { code |= 4; diff -= step; delta += step; }
  if (diff >= step >> 1) { code |= 2; diff -= step >> 1; delta += step >> 1; }
  if (diff >= step >> 2) { code |= 1; delta += step >> 2; }
  pred = constrain(pred + (code & 8 ? -delta : delta), -32768, 32767);
  index = constrain(index + STEP_CHANGE[code & 7], 0, 88);
  return code;
}

// Spoken answers arrive as IMA ADPCM, a quarter of the size: plain sound needs 32 KB/s, more than a
// far-away server reaches. Each block: predictor (int16), step index, 0, then two samples per byte.
struct SoundBlock { int at = 0, pred = 0, index = 0; };

static void decodeSound(SoundBlock &b, const uint8_t *data, int len) {
  int16_t out[256];
  int n = 0;
  for (int i = 0; i < len; i++, b.at++) {
    if (b.at == 0) { b.pred = data[i]; continue; }
    if (b.at == 1) { b.pred = (int16_t)(b.pred | data[i] << 8); continue; }
    if (b.at == 2) { b.index = min<int>(data[i], 88); continue; }
    if (b.at == 3) continue;
    for (int half = 0; half < 2; half++) {
      int code = half ? data[i] >> 4 : data[i] & 15, step = STEPS[b.index], delta = step >> 3;
      if (code & 4) delta += step;
      if (code & 2) delta += step >> 1;
      if (code & 1) delta += step >> 2;
      b.pred = constrain(b.pred + (code & 8 ? -delta : delta), -32768, 32767);
      b.index = constrain(b.index + STEP_CHANGE[code & 7], 0, 88);
      out[n++] = b.pred;
    }
    if (n == 256) { speakerPut((uint8_t *)out, n * 2); n = 0; }
  }
  if (n) speakerPut((uint8_t *)out, n * 2);
}

// Two high-pass filters at 100 Hz: remove the mic's DC offset and slow rumble.
static float highpass(float x) {
  static float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
  const float a = 0.962f;
  y1 = a * (y1 + x - x1); x1 = x;
  y2 = a * (y2 + y1 - x2); x2 = y1;
  return y2;
}

static void seal(uint8_t *pkt) {
  uint8_t check = 0;
  for (size_t i = 2; i < PACKET - 1; i++) check += pkt[i];
  pkt[PACKET - 1] = check;
}

static void audioTask(void *) {
  static int32_t in[FRAMES * 2];
  static uint8_t pkt[PACKET];
  int pred = 0, index = 0;
  uint8_t seq = 0;
  bool wasSending = false;
  for (;;) {
    if (i2s.readBytes((char *)in, sizeof(in)) != sizeof(in)) { vTaskDelay(1); continue; }
    if (checkReset.exchange(false)) {
      for (int c = 0; c < 2; c++) { checkMin[c] = INT32_MAX; checkMax[c] = INT32_MIN; }
      checkBlocks = 0;
    }
    for (int i = 0; i < FRAMES * 2; i++) {
      int32_t v = in[i] >> 8;
      if (v < checkMin[i & 1]) checkMin[i & 1] = v;
      if (v > checkMax[i & 1]) checkMax[i & 1] = v;
    }
    checkBlocks++;
    bool ask = held, sending = ask || micOn;
    bool deaf = speakerBusy() && !ask;    // do not hear our own spoken answer
    pkt[0] = 0xA5; pkt[1] = 0x5A; pkt[2] = seq;
    pkt[3] = (ask ? FLAG_ASK : 0) | (sending ? 0 : FLAG_END);
    pkt[4] = pred & 0xFF; pkt[5] = (pred >> 8) & 0xFF; pkt[6] = index;
    float sum = 0;
    for (int i = 0; i < FRAMES; i++) {
      float v = highpass(in[i * 2] >> 8) / 128;   // 24-bit to 16-bit, 2x louder
      if (deaf) v = 0;
      sum += v * v;
      uint8_t c = encode(constrain((int)v, -32768, 32767), pred, index);
      if (i & 1) pkt[7 + i / 2] |= c << 4; else pkt[7 + i / 2] = c;
    }
    float db = 20 * log10f(max(sqrtf(sum / FRAMES), 1.0f) / 65536.0f);
    level = constrain((db + 75) / 60, 0.0f, 1.0f);

    bool last = wasSending && !sending;   // one closing packet, so the server knows it is complete
    wasSending = sending;
    if (!sending && !last) continue;
    uint32_t h = head.load();
    // Keep one slot free for the closing packet.
    if (h - tail.load() >= SLOTS - (last ? 0 : 1)) continue;
    seal(pkt);
    memcpy(ring + (h % SLOTS) * PACKET, pkt, PACKET);
    head.store(h + 1);
    seq++;
  }
}

// ---------- network ----------
static void handleLine(const String &line) {
  if (line[0] == 'T' || line[0] == 'L') {
    setText(line.substring(1), line[0] == 'L');
  } else if (line[0] == 'C') {
    headRequest(line.substring(1));
  } else if (line[0] == 'B') {
    askPermission(line.substring(1));
  } else if (line[0] == 'S') {
    xSemaphoreTake(lock, portMAX_DELAY);
    srvStatus = line.substring(1);
    xSemaphoreGive(lock);
  }
}

static void splitAddress(const String &address, String &host, int &port) {
  int colon = address.lastIndexOf(':');
  host = colon > 0 ? address.substring(0, colon) : address;
  port = colon > 0 ? address.substring(colon + 1).toInt() : VOICE_PORT;
}

static bool sendInfo(NetworkClientSecure &client, const String &text) {
  static uint8_t pkt[PACKET];
  memset(pkt, 0, PACKET);
  pkt[0] = 0xA5; pkt[1] = 0x5A; pkt[3] = FLAG_INFO;
  memcpy(pkt + 4, text.c_str(), min<size_t>(text.length(), PACKET - 6));
  seal(pkt);
  return client.write(pkt, PACKET) == PACKET;
}

static void networkTask(void *) {
  static NetworkClientSecure client;
  static uint8_t batch[PACKET * 8];
  String host, line;
  int port;
  splitAddress(settings.voiceHost, host, port);
  static String key = settings.voiceKey;    // the client keeps a pointer to this
  uint32_t wait = 1000;

  for (;;) {
    if (!wifiConnected()) { vTaskDelay(pdMS_TO_TICKS(300)); continue; }

    client.setPreSharedKey("esp32", key.c_str());
    client.setHandshakeTimeout(10);
    if (!client.connect(host.c_str(), port, 6000)) {
      char why[80] = "";
      client.lastError(why, sizeof(why));
      setError("Cannot reach " + host + ":" + String(port) + (why[0] ? String(" (") + why + ")" : String("")));
      client.stop();
      vTaskDelay(pdMS_TO_TICKS(wait));
      wait = min<uint32_t>(wait * 2, 10000);
      continue;
    }
    client.setNoDelay(true);
    client.setTimeout(5000);
    Serial.printf("[voice] Connected to %s:%d (encrypted)\n", host.c_str(), port);
    setError("");
    wait = 1000;
    line = "";
    uint32_t heard = millis(), sent = millis();
    uint32_t soundLeft = 0;     // bytes of sound still to come after a "P<bytes>" (plain) or "A<bytes>" (ADPCM) line, or of firmware after "D<bytes>"
    char content = 0;
    bool toldKept = healthProven();
    if (!sendInfo(client, "boot " + otaRunning())) { client.stop(); continue; }
    SoundBlock block;
    linked = true;

    while (wifiConnected() && client.connected() && millis() - heard < SERVER_LOST_MS) {
      for (int budget = 8192; budget > 0 && client.available() > 0;) {
        heard = millis();
        if (soundLeft) {
          static uint8_t chunk[1024];
          int got = client.read(chunk, min<uint32_t>(soundLeft, sizeof(chunk)));
          if (got <= 0) break;
          if (content == 'D') {
            String reply;
            otaData(chunk, got, reply);
            if (reply.length()) sendInfo(client, reply);
          } else if (content == 'A') decodeSound(block, chunk, got);
          else speakerPut(chunk, got);
          soundLeft -= got;
          budget -= got;
          continue;
        }
        int c = client.read();
        if (c < 0) break;
        budget--;
        if (c != '\n') { if (line.length() < 600) line += (char)c; continue; }
        if (line[0] == 'P' || line[0] == 'A' || line[0] == 'D') {
          soundLeft = line.substring(1).toInt();
          content = line[0];
          block = SoundBlock();
        }
        else if (line == "X") speakerStop();
        else if (line[0] == 'F') {
          String reply;
          otaBegin(line.substring(1), reply);
          sendInfo(client, reply);
        }
        else handleLine(line);
        line = "";
      }

      if (uint32_t id = answerId.exchange(0)) sendInfo(client, "button " + String(id) + (answerYes ? " yes" : " no"));
      if (otaActive()) tail.store(head.load());      // no sound to the server during an update
      if (!toldKept && healthProven()) toldKept = sendInfo(client, "boot " + otaRunning());
      uint32_t t = tail.load(), n = min<uint32_t>(head.load() - t, 8);
      for (uint32_t i = 0; i < n; i++) memcpy(batch + i * PACKET, ring + ((t + i) % SLOTS) * PACKET, PACKET);
      if (!n && millis() - sent > PING_MS) {
        memset(batch, 0, PACKET);
        batch[0] = 0xA5; batch[1] = 0x5A; batch[3] = FLAG_PING;
        seal(batch);
        if (client.write(batch, PACKET) != PACKET) break;
        sent = millis();
      } else if (n) {
        if (client.write(batch, n * PACKET) != n * PACKET) break;   // unsent packets stay in the ring
        tail.store(t + n);
        sent = millis();
      }
      vTaskDelay(pdMS_TO_TICKS(n == 8 ? 1 : 10));
    }
    linked = false;
    askPermission("");        // the server asks again after it is back
    answerId = 0;
    otaAbort();
    client.stop();
    Serial.println("[voice] Connection lost, retrying");
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

bool voiceLinked() { return linked; }

void voiceListen(bool on) { micOn = on; }

// ---------- BOOT button ----------
void voiceButton(bool raw) {
  static bool down = false, resetDone = false;
  static uint32_t changedAt = 0, downAt = 0, upAt = 0, releasedAt = 0;
  static int taps = 0;
  uint32_t now = millis();

  static uint32_t answering = 0;        // the question that this press belongs to
  static uint32_t pressedAt = 0;
  if (askId && now - askedAt > ASK_LIMIT_MS) askPermission("");
  if (!answering && raw && !down && askId && now - askedAt > 700) { answering = askId; pressedAt = now; }
  if (answering) {                      // the whole press is used up here
    bool longPress = now - pressedAt >= 2000;
    ledAlert(raw && longPress);
    if (raw || now - pressedAt < 40) return;
    if (answering == askId) {           // still the same question
      answerYes = !longPress;
      answerId = answering;
      askPermission("");
    }
    ledAlert(false);
    answering = 0;
    changedAt = now;
    taps = 0;
    return;
  }

  if (raw != down && now - changedAt > 30) {
    changedAt = now;
    down = raw;
    if (down) {
      downAt = now;
      if (now - upAt > 600) taps = 0;
    } else {
      upAt = now;
      resetDone = false;
      ledAlert(false);
      if (held) releasedAt = now;
      else if (now - downAt < TAP_MS) {
        taps++;                         // only for the factory reset: a tap must never switch the hearing off
      } else taps = 0;
    }
  }

  if (down && taps >= 2) {              // two taps, then hold: factory reset
    if (now - downAt > 1000) ledAlert(true);
    if (now - downAt > FACTORY_RESET_HOLD_MS && !resetDone) { resetDone = true; factoryReset(); }
    return;
  }
  if (down && now - downAt > TAP_MS) {
    if (!held && ledIsAuto()) ledSet(0, 20, 0);
    held = true;
    releasedAt = 0;
  }
  if (held && !down && releasedAt && now - releasedAt > TAIL_MS) {
    held = false;
    ledAuto();
  }
}

// ---------- public ----------
void voiceBegin() {
  lock = xSemaphoreCreateMutex();
  if (!settings.voiceHost.length()) return;
  i2s.setPins(MIC_SCK_PIN, MIC_WS_PIN, -1, MIC_SD_PIN);
  ring = (uint8_t *)ps_malloc(SLOTS * PACKET);
  if (!ring || !i2s.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO)) {
    Serial.println("[voice] Microphone failed to start");
    return;
  }
  gpio_pulldown_en((gpio_num_t)MIC_SD_PIN);   // an unconnected mic then reads silence, not noise
  micOn = true;             // always on after a start
  running = true;
  xTaskCreatePinnedToCore(audioTask, "audio", 6144, nullptr, 10, nullptr, 0);
  xTaskCreatePinnedToCore(networkTask, "voicenet", 10240, nullptr, 2, nullptr, 0);
}

void voiceTestText(const String &text) { setText(text, false, true); }

bool voiceEnabled() { return running; }

// Real level of a clock pin while I2S is running.
static String clockCheck(const char *name, int number) {
  gpio_num_t pin = (gpio_num_t)number;
  gpio_input_enable(pin);
  uint32_t high = 0, changes = 0, total = 0, start = micros();
  int last = gpio_get_level(pin);
  while (micros() - start < 20000) {
    int now = gpio_get_level(pin);
    high += now; changes += now != last; total++;
    last = now;
  }
  return String(name) + " GPIO " + String(number) + ": " + String(changes / 40) + " kHz, high " + String(high * 100 / total) + "%" +
         (changes ? "" : last ? "  STUCK HIGH" : "  STUCK LOW") + "\n";
}

// Reports the raw samples, before any filter, with a weak pull-down and then a weak pull-up on SD.
// A data wire that nobody drives follows the pull; a working mic drives the left channel itself.
String micCheck() {
  if (!running) return "Mic: " + voiceStatusText() + "\n";
  String out = clockCheck("SCK", MIC_SCK_PIN) + clockCheck("WS ", MIC_WS_PIN);
  gpio_num_t sd = (gpio_num_t)MIC_SD_PIN;
  for (int up = 0; up < 2; up++) {
    gpio_set_pull_mode(sd, up ? GPIO_PULLUP_ONLY : GPIO_PULLDOWN_ONLY);
    delay(150);             // let samples from before the change drain
    checkReset = true;
    delay(700);
    if (checkReset || !checkBlocks) { out += "No audio data from I2S\n"; continue; }
    for (int c = 0; c < 2; c++)
      out += String("SD ") + (up ? "pull-up   " : "pull-down ") + (c ? "right" : "left ") + ": min " + String(checkMin[c]) +
             ", max " + String(checkMax[c]) + ", swing " + String(checkMax[c] - checkMin[c]) + "\n";
  }
  gpio_set_pull_mode(sd, GPIO_PULLDOWN_ONLY);
  return out + "Left swings: mic works. Left follows the pull (0, then -1): nothing drives SD.\n"
               "Always 0: SD is held low. The mic is on the left channel (L/R pin to GND)\n";
}

VoiceScreen voiceScreen() {
  VoiceScreen s;
  xSemaphoreTake(lock, portMAX_DELAY);
  s.text = srvText;
  s.live = srvLive;
  s.answer = srvAnswer;
  s.held = held;
  s.linked = linked;
  s.textAt = srvTextAt;
  s.status = srvStatus;
  bool failed = lastError.length();
  String question = askId ? askText : "";
  xSemaphoreGive(lock);
  if (question.length() && linked && !held) {
    s.status = "Press BOOT?";
    s.text = question;
    s.live = s.idle = s.waiting = false;
    s.answer = true;
    s.textAt = askedAt;
    s.level = -1;
    return s;
  }
  s.idle = linked && !held && s.status == "Listening" && s.text.length() && !s.live;
  s.waiting = linked && !held && s.status == "Listening";
  bool sending = held || micOn;
  s.level = sending ? (float)level : -1;
  if (held) s.status = linked ? "Ask now..." : "Ask (offline)";
  else if (!linked) s.status = failed ? "Server not found" : "Connecting...";
  else if (!micOn && s.status == "Listening") s.status = "Hold BOOT to ask";
  return s;
}

String voiceStatusText() {
  if (!settings.voiceHost.length()) return "off (set it with: voice <address> <key>)";
  if (!running) return "microphone failed";
  xSemaphoreTake(lock, portMAX_DELAY);
  String e = lastError;
  xSemaphoreGive(lock);
  return settings.voiceHost + (linked ? " connected" : e.length() ? ": " + e : " connecting") + (micOn ? ", listening for \"Hey bro\"" : "");
}

String voiceStatusJson() {
  return "{\"host\":" + jsonStr(settings.voiceHost) + ",\"connected\":" + (linked ? "true" : "false") +
         ",\"status\":" + jsonStr(voiceStatusText()) + "}";
}

String voiceConfigure(const String &address, const String &key) {
  String host;
  int port;
  splitAddress(address, host, port);
  if (!host.length() || host.length() > 100 || host.indexOf('/') >= 0 || port < 1 || port > 65535)
    return "Address must look like 203.0.113.5 or example.com:8770";
  if (key.length() < 32 || key.length() > 64 || key.length() % 2) return "Key must be 32-64 characters (0-9, a-f)";
  for (char c : key) if (!isxdigit(c)) return "Key must use only 0-9 and a-f";
  settings.voiceHost = address;
  settings.voiceKey = key;
  settingsSave();
  return "";
}
