#include "commands.h"
#include "config.h"
#include "settings.h"
#include "led.h"
#include "wifi_mgr.h"
#include "ble_mgr.h"
#include "app.h"
#include "oled.h"
#include "bus.h"
#include "voice.h"
#include "speaker.h"
#include "motion.h"
#include "health.h"
#include "util.h"
#include <WiFi.h>
#include <esp_system.h>

// ---------- restart / reset ----------

static uint32_t restartAt = 0;

void scheduleRestart(uint32_t delayMs) { restartAt = millis() + delayMs; if (!restartAt) restartAt = 1; }

void restartLoop() {
  if (restartAt && (int32_t)(millis() - restartAt) >= 0) {
    Serial.println("[sys] Restarting...");
    Serial.flush();
    ESP.restart();
  }
}

void factoryReset() {
  Serial.println("[sys] Factory reset: erasing settings");
  settingsClear();
  scheduleRestart(500);
}

// ---------- GPIO ----------

// Safe on ESP32-S3 + octal PSRAM. Excluded: 0/3/45/46 (boot straps), 19/20 (USB),
// 26-37 (flash + PSRAM bus), 43/44 (USB-serial UART), 38 (RGB LED), 8/9 (OLED I2C),
// 5/6/7 (speaker), 12/13/14 (microphone), 10/11 (servos).
static const int SAFE_PINS[] = {1, 2, 4, 15, 16, 17, 18, 21, 39, 40, 41, 42, 47, 48};
static const size_t SAFE_COUNT = sizeof(SAFE_PINS) / sizeof(SAFE_PINS[0]);
static int8_t pinMode_[49];   // -1 untouched, 0 input, 1 output
static int8_t pinValue_[49];
static bool pinInit = false;

static void initPins() {
  if (pinInit) return;
  for (int i = 0; i < 49; i++) { pinMode_[i] = -1; pinValue_[i] = -1; }
  pinInit = true;
}

bool gpioAllowed(int pin) {
  for (size_t i = 0; i < SAFE_COUNT; i++) if (SAFE_PINS[i] == pin) return true;
  return false;
}

bool gpioWrite(int pin, int value) {
  initPins();
  if (!gpioAllowed(pin)) return false;
  pinMode(pin, OUTPUT);
  digitalWrite(pin, value ? HIGH : LOW);
  pinMode_[pin] = 1;
  pinValue_[pin] = value ? 1 : 0;
  return true;
}

int gpioRead(int pin) {
  initPins();
  if (!gpioAllowed(pin)) return -1;
  pinMode(pin, INPUT);
  pinMode_[pin] = 0;
  pinValue_[pin] = digitalRead(pin);
  return pinValue_[pin];
}

String gpioJson() {
  initPins();
  String j = "[";
  for (size_t i = 0; i < SAFE_COUNT; i++) {
    int p = SAFE_PINS[i];
    if (i) j += ",";
    if (pinMode_[p] == 0) pinValue_[p] = digitalRead(p);   // keep inputs fresh
    j += "{\"pin\":" + String(p);
    j += ",\"mode\":" + jsonStr(pinMode_[p] == 1 ? "out" : pinMode_[p] == 0 ? "in" : "-");
    j += ",\"value\":" + String(pinValue_[p]);
    j += "}";
  }
  return j + "]";
}

// ---------- status ----------

static const char *resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_EXT: return "reset pin";
    case ESP_RST_USB: return "USB";
    default: return "other";
  }
}

String statusJson() {
  uint8_t r, g, b;
  ledGet(r, g, b);
  String j = "{";
  j += "\"name\":" + jsonStr(settings.name);
  j += ",\"fw\":" + jsonStr(FW_VERSION);
  j += ",\"build\":" + jsonStr(__DATE__ " " __TIME__);
  j += ",\"chip\":" + jsonStr(ESP.getChipModel());
  j += ",\"rev\":" + String(ESP.getChipRevision());
  j += ",\"cores\":" + String(ESP.getChipCores());
  j += ",\"mhz\":" + String(ESP.getCpuFreqMHz());
  j += ",\"flash\":" + String(ESP.getFlashChipSize());
  j += ",\"sketch\":" + String(ESP.getSketchSize());
  j += ",\"sketchMax\":" + String(ESP.getFreeSketchSpace());
  j += ",\"heap\":" + String(ESP.getHeapSize());
  j += ",\"heapFree\":" + String(ESP.getFreeHeap());
  j += ",\"psram\":" + String(ESP.getPsramSize());
  j += ",\"psramFree\":" + String(ESP.getFreePsram());
  j += ",\"temp\":" + String(temperatureRead(), 1);
  j += ",\"uptime\":" + String(millis() / 1000);
  j += ",\"reset\":" + jsonStr(resetReason());
  j += ",\"auth\":" + String(settings.admin.length() ? "true" : "false");
  j += ",\"led\":{\"auto\":" + String(ledIsAuto() ? "true" : "false");
  j += ",\"r\":" + String(r) + ",\"g\":" + String(g) + ",\"b\":" + String(b) + "}";
  j += ",\"wifi\":" + wifiStatusJson();
  j += ",\"ble\":" + bleStatusJson();
  j += ",\"oled\":" + oledStatusJson();
  j += ",\"voice\":" + voiceStatusJson();
  j += ",\"health\":" + healthJson();
  j += "}";
  return j;
}

// ---------- command parser ----------

std::vector<String> splitArgs(const String &line) {
  std::vector<String> out;
  String cur;
  bool quoted = false, has = false;
  for (size_t i = 0; i < line.length(); i++) {
    char c = line[i];
    if (c == '"') { quoted = !quoted; has = true; continue; }
    if (!quoted && isspace((unsigned char)c)) {
      if (has) { out.push_back(cur); cur = ""; has = false; }
      continue;
    }
    cur += c;
    has = true;
  }
  if (has) out.push_back(cur);
  return out;
}

static const char *HELP =
  "Commands:\n"
  "  status                      device summary\n"
  "  led <r> <g> <b>             set LED color (0-255)\n"
  "  led #rrggbb | off | auto    LED by hex, off, or status mode\n"
  "  gpio <pin> high|low|read    drive or read a safe pin\n"
  "  gpio list                   list safe pins\n"
  "  wifi <ssid> <password>      add a Wi-Fi network and restart (use \"quotes\" for spaces)\n"
  "  wifi list                   saved networks, newest first\n"
  "  wifi forget [ssid]          forget one network, or all of them, and restart\n"
  "  name <name>                 rename device (mDNS + BLE), restarts\n"
  "  password <new>              set web admin password (8+ chars)\n"
  "  ble on|off                  enable/disable Bluetooth, restarts\n"
  "  ble forget                  delete all Bluetooth pairings\n"
  "  media play|next|prev|volup|voldown|mute   media keys on the paired phone\n"
  "  voice <address> <key>       set the voice server, restarts\n"
  "  voice off                   forget the voice server, restarts\n"
  "  speaker volume <0-100>      loudness of spoken answers, 0 = silent, saved\n"
  "  speaker cut <0-1500>        remove sound below this many Hz (less buzz), 0 = off, saved\n"
  "  motion | motion zero        motion sensor reading | take this position as flat\n"
  "  speaker test | stop         short beep to check the wiring | stop talking\n"
  "  speaker check               beep and measure the signals on the amp pins\n"
  "  oled check                  find the OLED on any free pins, to check the wiring\n"
  "  mic check                   measure the mic pins and the raw signal (2 s)\n"
  "  mic off | on                stop listening for \"Hey bro\" (until a restart), or start again\n"
  "  look left|right|up|down|center   turn the head (also: turn left ...)\n"
  "  pan <10-170> | tilt <40-140>     move one servo, in degrees (90 = center)\n"
  "  servo | servo test | servo off   positions | sweep both | release both\n"
  "  servo check                 measure the signals on the servo pins\n"
  "  oled <text>                 show text on the OLED screen\n"
  "  oled clear                  back to the status screen (name + IP)\n"
  "  oled brightness <1-100>     screen brightness, saved\n"
  "  oled font bold|sans|serif|mono   letter style of answers, saved\n"
  "  oled size big|small         size of answers, saved\n"
  "  oled eyes on|off            animated eyes while the voice assistant is idle, saved\n"
  "  oled eyes <mood>            realistic normal happy love wink curious shy wow sleep dizzy\n"
  "  oled invert on|off          dark text on a lit background, saved\n"
  "  diag | diag clear           health: memory, I2C errors, last crash | forget the crash\n"
  "  restart                     reboot\n"
  "  factory-reset               erase all settings and reboot\n";

static String statusText() {
  String s;
  s += "Name:      " + settings.name + "  (fw " FW_VERSION ")\n";
  if (wifiConnected()) {
    s += "Wi-Fi:     " + WiFi.SSID() + "  " + WiFi.localIP().toString() + "  " + String(WiFi.RSSI()) + " dBm\n";
    s += "Portal:    http://" + hostName() + ".local  or  http://" + WiFi.localIP().toString() + "\n";
  } else {
    s += "Wi-Fi:     not connected" + String(wifiSavedCount() ? "" : " (none saved)") + "\n";
  }
  if (wifiSavedCount()) s += "Saved:     " + wifiSavedNames() + "\n";
  if (wifiApActive()) {
    s += "Setup AP:  " + wifiApSsid() + "  password " AP_PASSWORD "  -> http://" + WiFi.softAPIP().toString() + "\n";
  }
  s += "Bluetooth: " + String(bleRunning() ? (bleConnected() ? "connected" : "advertising") : "off") + "\n";
  s += "Login:     " + String(settings.admin.length() ? "user \"admin\" + your password" : "NO PASSWORD SET (run: password <new>)") + "\n";
  s += "Memory:    heap " + String(ESP.getFreeHeap() / 1024) + " KB free, PSRAM " + String(ESP.getFreePsram() / 1024) + " KB free\n";
  s += "Uptime:    " + String(millis() / 1000) + " s\n";
  return s;
}

static int hexByte(const String &s, int i) { return strtol(s.substring(i, i + 2).c_str(), nullptr, 16); }

String runCommand(const String &line) {
  std::vector<String> a = splitArgs(line);
  if (a.empty()) return "";
  String cmd = a[0];
  cmd.toLowerCase();

  String appOut;
  if (appCommand(a, appOut)) return appOut.endsWith("\n") ? appOut : appOut + "\n";

  if (cmd == "help" || cmd == "?") return HELP;
  if (cmd == "status") return statusText();
  if (cmd == "diag") {
    if (a.size() == 2 && a[1] == "clear") return healthClearCrash() ? "Crash record cleared\n" : "Nothing to clear\n";
    return "Last start: " + String(resetReason()) + "\n" + healthText();
  }

  if (cmd == "voice") {
    if (a.size() == 2 && a[1] == "off") {
      settings.voiceHost = settings.voiceKey = "";
      settingsSave();
      scheduleRestart(1000);
      return "Voice assistant off, restarting\n";
    }
    if (a.size() != 3) return "Voice: " + voiceStatusText() + "\n";
    String error = voiceConfigure(a[1], a[2]);
    if (error.length()) return error + "\n";
    scheduleRestart(1000);
    return "Voice server saved, restarting\n";
  }

  if (cmd == "motion") {
    if (a.size() == 2 && a[1] == "zero") { motionZero(); return "Motion: this position is now flat\n"; }
    return "Motion: " + motionStatusText() + "\n";
  }

  if (cmd == "speaker") {
    if (a.size() == 3 && a[1] == "volume" && a[2].length() && isDigit(a[2][0]) && a[2].toInt() <= 100) {
      settings.speakerVolume = a[2].toInt();
      settingsSave();
      return "Speaker volume " + String(settings.speakerVolume) + "\n";
    }
    if (a.size() == 3 && a[1] == "cut" && a[2].length() && isDigit(a[2][0]) && a[2].toInt() <= 1500) {
      settings.speakerCut = a[2].toInt();
      settingsSave();
      return "Speaker bass cut " + String(settings.speakerCut) + " Hz\n";
    }
    if (a.size() == 2 && a[1] == "test") { speakerBeep(); return "Speaker beep\n"; }
    if (a.size() == 2 && a[1] == "check") return speakerCheck();
    if (a.size() == 2 && a[1] == "stop") { speakerStop(); return "Speaker stopped\n"; }
    return "Speaker: " + speakerStatusText() + "\n";
  }

  if (cmd == "mic") {
    if (a.size() == 2 && a[1] == "check") return micCheck();
    if (a.size() == 2 && (a[1] == "on" || a[1] == "off")) {
      voiceListen(a[1] == "on");
      return a[1] == "on" ? "Listening for \"Hey bro\"\n" : "Not listening until \"mic on\" or a restart. Holding BOOT still asks\n";
    }
    return "usage: mic check | on | off\n";
  }

  if (cmd == "oled") {
    String text = line;
    text.trim();
    text = text.substring(4);  // everything after "oled", spaces kept
    text.trim();
    if (text.length() >= 2 && text[0] == '"' && text[text.length() - 1] == '"') text = text.substring(1, text.length() - 1);
    if (!text.length()) return String("OLED ") + (oledConnected() ? String("connected") : "not found (check wires: SDA=" + String(OLED_SDA_PIN) + ", SCL=" + String(OLED_SCL_PIN) + ")") + "\n";
    if (text == "check") return busCheck();
    if (text == "clear") { oledClear(); return "OLED back to status screen\n"; }
    if (a.size() == 3 && a[1] == "brightness" && a[2].toInt() >= 1 && a[2].toInt() <= 100) {
      settings.oledBright = a[2].toInt();
      settingsSave();
      oledApplyLook();
      return "OLED brightness " + String(settings.oledBright) + "\n";
    }
    if (a.size() == 3 && a[1] == "font" && (a[2] == "bold" || a[2] == "sans" || a[2] == "serif" || a[2] == "mono")) {
      settings.oledFont = a[2];
      settingsSave();
      return "OLED font " + a[2] + "\n";
    }
    if (a.size() == 3 && a[1] == "size" && (a[2] == "big" || a[2] == "small")) {
      settings.oledBig = a[2] == "big";
      settingsSave();
      return "OLED size " + a[2] + "\n";
    }
    if (a.size() == 3 && a[1] == "eyes") {
      if (a[2] == "on" || a[2] == "off") {
        settings.oledEyes = a[2] == "on";
        settingsSave();
        if (settings.oledEyes) oledEyes("");
        return "OLED eyes " + a[2] + "\n";
      }
      if (!settings.oledEyes) return "Eyes are off (oled eyes on)\n";
      if (oledEyes(a[2])) return "OLED eyes " + a[2] + "\n";
      return "usage: oled eyes on|off|realistic|normal|happy|love|wink|curious|shy|wow|sleep|dizzy\n";
    }
    if (a.size() == 2 && a[1] == "dump") return oledDump();
    if (a.size() > 2 && a[1] == "test" && voiceEnabled()) { voiceTestText(text.substring(text.indexOf("test") + 5)); return "OLED test\n"; }
    if (a.size() == 3 && a[1] == "invert" && (a[2] == "on" || a[2] == "off")) {
      settings.oledInvert = a[2] == "on";
      settingsSave();
      oledApplyLook();
      return "OLED invert " + a[2] + "\n";
    }
    oledShow(text);
    return String("Showing on OLED") + (oledConnected() ? "" : " (screen not connected right now; it shows once wired)") + "\n";
  }

  if (cmd == "led") {
    if (a.size() == 2 && a[1] == "off") { ledSet(0, 0, 0); return "LED off\n"; }
    if (a.size() == 2 && a[1] == "auto") { ledAuto(); return "LED status mode\n"; }
    if (a.size() == 2 && a[1].length() == 7 && a[1][0] == '#') {
      ledSet(hexByte(a[1], 1), hexByte(a[1], 3), hexByte(a[1], 5));
      return "LED " + a[1] + "\n";
    }
    if (a.size() == 4) {
      ledSet(constrain(a[1].toInt(), 0, 255), constrain(a[2].toInt(), 0, 255), constrain(a[3].toInt(), 0, 255));
      return "LED set\n";
    }
    return "usage: led <r> <g> <b> | led #rrggbb | led off | led auto\n";
  }

  if (cmd == "gpio") {
    if (a.size() == 2 && a[1] == "list") {
      String s = "Safe pins:";
      for (size_t i = 0; i < SAFE_COUNT; i++) s += " " + String(SAFE_PINS[i]);
      return s + "\n";
    }
    if (a.size() == 3) {
      int pin = a[1].toInt();
      if (!gpioAllowed(pin)) return "GPIO " + a[1] + " is not in the safe list (gpio list)\n";
      if (a[2] == "high" || a[2] == "1") { gpioWrite(pin, 1); return "GPIO " + String(pin) + " = HIGH\n"; }
      if (a[2] == "low" || a[2] == "0") { gpioWrite(pin, 0); return "GPIO " + String(pin) + " = LOW\n"; }
      if (a[2] == "read") return "GPIO " + String(pin) + " reads " + String(gpioRead(pin)) + "\n";
    }
    return "usage: gpio <pin> high|low|read | gpio list\n";
  }

  if (cmd == "wifi") {
    if (a.size() == 2 && a[1] == "list") return (wifiSavedCount() ? wifiSavedNames() : String("none saved")) + "\n";
    if ((a.size() == 2 || a.size() == 3) && a[1] == "forget") {
      if (a.size() == 3 && (!a[2].length() || !wifiForget(a[2]))) return "\"" + a[2] + "\" is not saved\n";
      if (a.size() == 2) wifiForget("");
      settingsSave();
      scheduleRestart(1000);
      return wifiSavedCount() ? "Forgotten, restarting. Still saved: " + wifiSavedNames() + "\n"
                              : String("Wi-Fi forgotten, restarting into setup mode\n");
    }
    if (a.size() == 2 || a.size() == 3) {
      String pass = a.size() == 3 ? a[2] : "";
      if (a[1].length() > 32) return "SSID too long\n";
      if (pass.length() && (pass.length() < 8 || pass.length() > 63)) return "Wi-Fi password must be 8-63 chars\n";
      if (!a[1].length()) return "SSID is empty\n";
      wifiRemember(a[1], pass);
      settingsSave();
      scheduleRestart(1000);
      String s = "Saved Wi-Fi \"" + a[1] + "\", restarting to connect\n";
      if (!settings.admin.length()) s += "Tip: set a web password with: password <new>\n";
      return s;
    }
    return "usage: wifi <ssid> <password> | wifi list | wifi forget [ssid]\n";
  }

  if (cmd == "name" && a.size() == 2) {
    if (!a[1].length() || a[1].length() > 29) return "Name must be 1-29 chars\n";
    settings.name = a[1];
    settingsSave();
    scheduleRestart(1000);
    return "Renamed to \"" + a[1] + "\" (http://" + hostName() + ".local), restarting\n";
  }

  if (cmd == "password" && a.size() == 2) {
    if (a[1].length() < 8) return "Password must be 8+ chars\n";
    settings.admin = a[1];
    settingsSave();
    return "Web password set. Log in as user \"admin\".\n";
  }

  if (cmd == "ble" && a.size() == 2 && (a[1] == "on" || a[1] == "off")) {
    settings.ble = a[1] == "on";
    settingsSave();
    scheduleRestart(1000);
    return "Bluetooth " + a[1] + ", restarting\n";
  }

  if (cmd == "ble" && a.size() == 2 && a[1] == "forget") {
    if (!bleForgetAll()) return "Bluetooth off or forget failed\n";
    return "All pairings deleted. Also \"Forget This Device\" on your phone/computer.\n";
  }

  if (cmd == "media" && a.size() == 2) {
    if (!bleMedia(a[1])) return "Unknown key or Bluetooth off. Keys: play next prev volup voldown mute\n";
    return "Sent " + a[1] + "\n";
  }

  if (cmd == "restart" || cmd == "reboot") { scheduleRestart(500); return "Restarting\n"; }
  if (cmd == "factory-reset") { factoryReset(); return "Erasing settings and restarting\n"; }

  return "Unknown command: " + a[0] + " (type help)\n";
}
