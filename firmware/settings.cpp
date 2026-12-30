#include "settings.h"
#include "config.h"
#include <Preferences.h>

Settings settings;
static Preferences prefs;
static const char *NS = "portal";

// The first network keeps the plain key, which older firmware used for its only network.
static String wifiKey(const char *base, int i) { return i ? String(base) + i : String(base); }

void settingsLoad() {
  prefs.begin(NS, true);
  settings.name = prefs.getString("name", DEFAULT_DEVICE_NAME);
  for (int i = 0; i < WIFI_MAX_SAVED; i++) {
    settings.wifi[i].ssid = prefs.getString(wifiKey("ssid", i).c_str(), "");
    settings.wifi[i].pass = prefs.getString(wifiKey("pass", i).c_str(), "");
  }
  settings.admin = prefs.getString("admin", "");
  settings.ble = prefs.getBool("ble", true);
  settings.voiceHost = prefs.getString("vhost", "");
  settings.voiceKey = prefs.getString("vkey", "");
  settings.oledBright = constrain(prefs.getInt("obright", 55), 1, 100);
  settings.oledFont = prefs.getString("ofont", "bold");
  settings.oledBig = prefs.getBool("obig", true);
  settings.oledEyes = prefs.getBool("oeyes", true);
  settings.oledInvert = prefs.getBool("oinvert", false);
  settings.speakerVolume = constrain(prefs.getInt("svol", 50), 0, 100);
  settings.speakerCut = constrain(prefs.getInt("scut", 600), 0, 1500);
  prefs.end();
}

void settingsSave() {
  prefs.begin(NS, false);
  prefs.putString("name", settings.name);
  for (int i = 0; i < WIFI_MAX_SAVED; i++) {
    prefs.putString(wifiKey("ssid", i).c_str(), settings.wifi[i].ssid);
    prefs.putString(wifiKey("pass", i).c_str(), settings.wifi[i].pass);
  }
  prefs.putString("admin", settings.admin);
  prefs.putBool("ble", settings.ble);
  prefs.putString("vhost", settings.voiceHost);
  prefs.putString("vkey", settings.voiceKey);
  prefs.putInt("obright", settings.oledBright);
  prefs.putString("ofont", settings.oledFont);
  prefs.putBool("obig", settings.oledBig);
  prefs.putBool("oeyes", settings.oledEyes);
  prefs.putBool("oinvert", settings.oledInvert);
  prefs.putInt("svol", settings.speakerVolume);
  prefs.putInt("scut", settings.speakerCut);
  prefs.end();
}

void settingsClear() {
  prefs.begin(NS, false);
  prefs.clear();
  prefs.end();
  settings = Settings();
  settings.name = DEFAULT_DEVICE_NAME;
}

bool wifiForget(const String &ssid) {
  bool found = false;
  int keep = 0;
  for (int i = 0; i < WIFI_MAX_SAVED; i++) {
    WifiNet n = settings.wifi[i];
    settings.wifi[i] = WifiNet();
    if (!n.ssid.length()) continue;
    if (!ssid.length() || n.ssid == ssid) found = true;
    else settings.wifi[keep++] = n;
  }
  return found;
}

void wifiRemember(const String &ssid, const String &pass) {
  wifiForget(ssid);
  for (int i = WIFI_MAX_SAVED - 1; i > 0; i--) settings.wifi[i] = settings.wifi[i - 1];
  settings.wifi[0].ssid = ssid;
  settings.wifi[0].pass = pass;
}

int wifiSavedCount() {
  int n = 0;
  while (n < WIFI_MAX_SAVED && settings.wifi[n].ssid.length()) n++;
  return n;
}

String wifiSavedNames() {
  String s;
  for (int i = 0; i < wifiSavedCount(); i++) s += (i ? ", " : "") + settings.wifi[i].ssid;
  return s;
}

String hostName() {
  String out;
  for (char c : settings.name) {
    c = tolower(c);
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      out += c;
    } else if ((c == '-' || c == ' ' || c == '_') && out.length() && !out.endsWith("-")) {
      out += '-';
    }
  }
  while (out.endsWith("-")) out.remove(out.length() - 1);
  if (!out.length()) out = DEFAULT_DEVICE_NAME;
  return out.substring(0, 32);
}
