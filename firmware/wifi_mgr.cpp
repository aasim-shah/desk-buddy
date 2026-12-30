#include "wifi_mgr.h"
#include "config.h"
#include "settings.h"
#include "util.h"
#include <WiFi.h>
#include <DNSServer.h>
#include <ESPmDNS.h>

static DNSServer dns;
static bool apActive = false;
static bool wasConnected = false;
static uint32_t lastOk = 0;
static uint32_t lastAttempt = 0;
static String apSsid;
static int current = 0;   // index of the saved network in use or being tried

static void startAp() {
  if (apActive) return;
  WiFi.mode(WIFI_AP_STA);   // AP_STA so Wi-Fi scans work while the AP is up
  WiFi.softAP(apSsid.c_str(), AP_PASSWORD);
  WiFi.AP.enableDhcpCaptivePortal();
  dns.start();              // answers every DNS name with our IP (captive portal)
  apActive = true;
  Serial.printf("[wifi] Setup network \"%s\" (password \"%s\") -> open http://%s\n",
                apSsid.c_str(), AP_PASSWORD, WiFi.softAPIP().toString().c_str());
}

static void stopAp() {
  if (!apActive) return;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  apActive = false;
  Serial.println("[wifi] Setup network closed");
}

static void connectSta() {
  lastAttempt = millis();
  const WifiNet &n = settings.wifi[current];
  Serial.printf("[wifi] Connecting to \"%s\"...\n", n.ssid.c_str());
  WiFi.begin(n.ssid.c_str(), n.pass.c_str());
}

void wifiBegin() {
  uint64_t mac = ESP.getEfuseMac();
  char suffix[5];
  snprintf(suffix, sizeof(suffix), "%02X%02X", (uint8_t)(mac >> 32), (uint8_t)(mac >> 40));
  apSsid = String(AP_SSID_PREFIX) + suffix;

  WiFi.persistent(false);          // settings live in our own NVS namespace
  WiFi.setAutoReconnect(false);    // we retry ourselves, so the setup AP stays stable
  WiFi.setHostname(hostName().c_str());

  int saved = wifiSavedCount();
  if (saved) {
    for (current = 0; current < saved; current++) {
      WiFi.mode(WIFI_OFF);   // clears the last failure, or the wait below ends at once
      WiFi.mode(WIFI_STA);
      connectSta();
      if (WiFi.waitForConnectResult(WIFI_CONNECT_TIMEOUT_MS) == WL_CONNECTED) break;
    }
    if (current == saved) current = 0;
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("[wifi] Could not connect, starting setup network");
      startAp();
    }
  } else {
    Serial.println("[wifi] No Wi-Fi saved, starting setup network");
    startAp();
  }

  if (MDNS.begin(hostName().c_str())) {
    MDNS.addService("http", "tcp", 80);
  }
}

void wifiLoop() {
  if (apActive) dns.processNextRequest();

  uint32_t now = millis();
  bool ok = WiFi.status() == WL_CONNECTED;

  if (ok) {
    if (!wasConnected) {
      wasConnected = true;
      Serial.printf("[wifi] Connected to \"%s\", IP %s -> open http://%s.local or http://%s\n",
                    WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), hostName().c_str(),
                    WiFi.localIP().toString().c_str());
    }
    lastOk = now;
    // Back online after a drop: close the fallback AP once nobody is using it.
    if (apActive && WiFi.softAPgetStationNum() == 0) stopAp();
    return;
  }

  if (wasConnected) {
    wasConnected = false;
    Serial.println("[wifi] Connection lost, retrying");
    WiFi.disconnect();
    connectSta();   // the same network first, then the others in turn
  }
  int saved = wifiSavedCount();
  if (!saved) return;

  if (!apActive && now - lastOk > WIFI_AP_FALLBACK_MS) startAp();

  // Retrying switches radio channels, which would kick phones off the setup AP.
  bool apInUse = apActive && WiFi.softAPgetStationNum() > 0;
  if (!apInUse && now - lastAttempt > WIFI_RETRY_MS) {
    current = (current + 1) % saved;
    WiFi.disconnect();
    connectSta();
  }
}

bool wifiConnected() { return WiFi.status() == WL_CONNECTED; }
bool wifiApActive() { return apActive; }
String wifiApSsid() { return apSsid; }

String wifiStatusJson() {
  bool ok = wifiConnected();
  String j = "{";
  j += "\"connected\":" + String(ok ? "true" : "false");
  j += ",\"saved\":" + jsonStr(wifiSavedNames());
  j += ",\"ssid\":" + jsonStr(ok ? WiFi.SSID() : String(""));
  j += ",\"ip\":" + jsonStr(ok ? WiFi.localIP().toString() : String(""));
  j += ",\"rssi\":" + String(ok ? WiFi.RSSI() : 0);
  j += ",\"channel\":" + String(ok ? WiFi.channel() : 0);
  j += ",\"host\":" + jsonStr(hostName() + ".local");
  j += ",\"mac\":" + jsonStr(WiFi.macAddress());
  j += ",\"ap\":" + String(apActive ? "true" : "false");
  j += ",\"apSsid\":" + jsonStr(apSsid);
  j += ",\"apIp\":" + jsonStr(apActive ? WiFi.softAPIP().toString() : String(""));
  j += ",\"apClients\":" + String(apActive ? WiFi.softAPgetStationNum() : 0);
  j += "}";
  return j;
}

static const char *authName(wifi_auth_mode_t a) {
  switch (a) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "Enterprise";
    default: return "secured";
  }
}

String wifiScanJson(bool start) {
  int16_t n = WiFi.scanComplete();
  if (start) {
    if (n != WIFI_SCAN_RUNNING) {
      WiFi.scanDelete();
      WiFi.scanNetworks(true);
    }
    return "{\"status\":\"scanning\"}";
  }
  if (n == WIFI_SCAN_RUNNING) return "{\"status\":\"scanning\"}";
  if (n < 0) return "{\"status\":\"idle\",\"networks\":[]}";

  String j = "{\"status\":\"done\",\"networks\":[";
  for (int i = 0; i < n; i++) {
    if (i) j += ",";
    j += "{\"ssid\":" + jsonStr(WiFi.SSID(i));
    j += ",\"rssi\":" + String(WiFi.RSSI(i));
    j += ",\"channel\":" + String(WiFi.channel(i));
    j += ",\"auth\":" + jsonStr(authName(WiFi.encryptionType(i)));
    j += "}";
  }
  j += "]}";
  return j;
}
