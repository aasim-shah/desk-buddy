#include "web.h"
#include "config.h"
#include "settings.h"
#include "led.h"
#include "wifi_mgr.h"
#include "ble_mgr.h"
#include "commands.h"
#include "health.h"
#include "util.h"
#include "web_ui.h"
#include <WiFi.h>
#include <WebServer.h>
#include <Update.h>

static WebServer server(80);
static bool otaAllowed = false;
static String otaError;

// ---------- helpers ----------

// Login is required once an admin password exists. Before that (first setup) the
// portal is open, but it is only reachable on the password-protected setup network.
static bool authed() {
  if (!settings.admin.length()) return true;
  if (server.authenticate(ADMIN_USER, settings.admin.c_str())) return true;
  server.requestAuthentication(BASIC_AUTH, "ESP32 Portal");
  return false;
}

static void sendJson(const String &body, int code = 200) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", body);
}

static void sendOk(const String &msg, bool restart = false) {
  sendJson("{\"ok\":true,\"message\":" + jsonStr(msg) + ",\"restart\":" + (restart ? "true" : "false") + "}");
}

static void sendErr(const String &msg, int code = 400) {
  sendJson("{\"ok\":false,\"message\":" + jsonStr(msg) + "}", code);
}

// Browsers send Origin on POST. Reject requests coming from other sites (CSRF).
static bool sameOrigin() {
  String origin = server.header("Origin");
  if (!origin.length()) return true;   // curl / scripts
  return origin == "http://" + server.hostHeader();
}

static bool guardPost() {
  if (!authed()) return false;
  if (!sameOrigin()) { sendErr("Cross-site request blocked", 403); return false; }
  return true;
}

// Requests for other host names while the setup AP is up are phone/laptop
// "is there internet?" checks: send them to the portal so the login page pops up.
static bool captiveRedirect() {
  if (!wifiApActive()) return false;
  String host = server.hostHeader();
  String apIp = WiFi.softAPIP().toString();
  if (host == apIp || host == hostName() + ".local" || host == WiFi.localIP().toString()) return false;
  server.sendHeader("Location", "http://" + apIp + "/", true);
  server.send(302, "text/plain", "");
  return true;
}

// ---------- handlers ----------

static void handleRoot() {
  if (captiveRedirect()) return;
  if (!authed()) return;
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/html", INDEX_HTML);
}

static void handleLed() {
  if (!guardPost()) return;
  String mode = server.arg("mode");
  if (mode == "auto") { ledAuto(); return sendOk("LED status mode"); }
  if (mode == "off") { ledSet(0, 0, 0); return sendOk("LED off"); }
  ledSet(constrain(server.arg("r").toInt(), 0, 255), constrain(server.arg("g").toInt(), 0, 255),
         constrain(server.arg("b").toInt(), 0, 255));
  sendOk("LED set");
}

static void handleWifiConnect() {
  if (!guardPost()) return;
  String ssid = server.arg("ssid");
  String pass = server.arg("pass");
  String admin = server.arg("admin");
  if (!ssid.length() || ssid.length() > 32) return sendErr("Enter a network name (1-32 chars)");
  if (pass.length() && (pass.length() < 8 || pass.length() > 63)) return sendErr("Wi-Fi password must be 8-63 characters");
  if (!settings.admin.length()) {
    if (admin.length() < 8) return sendErr("Choose a portal password (8+ characters) to protect the dashboard");
    settings.admin = admin;
  }
  wifiRemember(ssid, pass);
  settingsSave();
  scheduleRestart(1500);
  sendOk("Saved. Restarting to join \"" + ssid + "\". Reconnect this device to that network, then open http://" +
         hostName() + ".local", true);
}

static void handleWifiForget() {
  if (!guardPost()) return;
  wifiForget("");
  settingsSave();
  scheduleRestart(1500);
  sendOk("Wi-Fi forgotten. Restarting into setup mode: join \"" + wifiApSsid() + "\" (password " AP_PASSWORD ")", true);
}

static void handleSettings() {
  if (!guardPost()) return;
  bool restart = false;
  String msg;
  if (server.hasArg("name")) {
    String name = server.arg("name");
    name.trim();
    if (!name.length() || name.length() > 29) return sendErr("Name must be 1-29 characters");
    if (name != settings.name) {
      settings.name = name;
      restart = true;
      msg += "Name saved; new address http://" + hostName() + ".local. ";
    }
  }
  if (server.hasArg("admin") && server.arg("admin").length()) {
    if (server.arg("admin").length() < 8) return sendErr("Password must be 8+ characters");
    settings.admin = server.arg("admin");
    msg += "Password changed; log in again as \"admin\". ";
  }
  if (server.hasArg("ble")) {
    bool on = server.arg("ble") == "1";
    if (on != settings.ble) {
      settings.ble = on;
      restart = true;
      msg += String("Bluetooth ") + (on ? "enabled. " : "disabled. ");
    }
  }
  settingsSave();
  if (restart) {
    scheduleRestart(1500);
    msg += "Restarting...";
  }
  sendOk(msg.length() ? msg : "Nothing changed", restart);
}

static void handleGpio() {
  if (server.method() == HTTP_GET) {
    if (!authed()) return;
    return sendJson(gpioJson());
  }
  if (!guardPost()) return;
  int pin = server.arg("pin").toInt();
  if (!gpioAllowed(pin)) return sendErr("GPIO " + server.arg("pin") + " is not a safe pin");
  String action = server.arg("action");
  if (action == "read") {
    int v = gpioRead(pin);
    return sendOk("GPIO " + String(pin) + " reads " + String(v));
  }
  gpioWrite(pin, action == "high" ? 1 : 0);
  sendOk("GPIO " + String(pin) + (action == "high" ? " HIGH" : " LOW"));
}

static void handleCmd() {
  if (!guardPost()) return;
  String out = runCommand(server.arg("c"));
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/plain", out);
}

static void handleOtaDone() {
  if (!otaAllowed) {
    if (!authed()) return;
    return sendErr(otaError.length() ? otaError : "Upload rejected", 403);
  }
  if (Update.hasError() || otaError.length()) {
    return sendErr("Update failed: " + (otaError.length() ? otaError : String(Update.errorString())), 500);
  }
  scheduleRestart(1500);
  sendOk("Firmware installed. Restarting...", true);
}

static void handleOtaUpload() {
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    otaError = "";
    otaAllowed = (!settings.admin.length() || server.authenticate(ADMIN_USER, settings.admin.c_str())) && sameOrigin();
    if (!otaAllowed) {
      otaError = "Not authorized";
      return;
    }
    Serial.printf("[ota] Receiving %s\n", up.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) otaError = Update.errorString();
  } else if (!otaAllowed || otaError.length()) {
    return;
  } else if (up.status == UPLOAD_FILE_WRITE) {
    healthBusy();
    if (Update.write(up.buf, up.currentSize) != up.currentSize) otaError = Update.errorString();
  } else if (up.status == UPLOAD_FILE_END) {
    if (Update.end(true)) {
      Serial.printf("[ota] Done, %u bytes\n", (unsigned)up.totalSize);
    } else {
      otaError = Update.errorString();
    }
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    otaError = "Upload aborted";
  }
}

static void handleNotFound() {
  if (captiveRedirect()) return;
  server.send(404, "text/plain", "Not found");
}

// ---------- setup ----------

void webBegin() {
  const char *headers[] = {"Origin"};
  server.collectHeaders(headers, 1);

  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, [] { if (authed()) sendJson(statusJson()); });
  server.on("/api/led", HTTP_POST, handleLed);
  server.on("/api/wifi/scan", HTTP_GET, [] { if (authed()) sendJson(wifiScanJson(server.hasArg("start"))); });
  server.on("/api/wifi/connect", HTTP_POST, handleWifiConnect);
  server.on("/api/wifi/forget", HTTP_POST, handleWifiForget);
  server.on("/api/ble/scan", HTTP_GET, [] { if (authed()) sendJson(bleScanJson(server.hasArg("start"))); });
  server.on("/api/settings", HTTP_POST, handleSettings);
  server.on("/api/gpio", HTTP_ANY, handleGpio);
  server.on("/api/cmd", HTTP_POST, handleCmd);
  server.on("/api/restart", HTTP_POST, [] { if (guardPost()) { scheduleRestart(1000); sendOk("Restarting...", true); } });
  server.on("/api/factory-reset", HTTP_POST, [] { if (guardPost()) { factoryReset(); sendOk("Settings erased. Restarting into setup mode...", true); } });
  server.on("/update", HTTP_POST, handleOtaDone, handleOtaUpload);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println("[web] Server started on port 80");
}

void webLoop() { server.handleClient(); }
