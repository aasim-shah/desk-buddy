#include "ble_mgr.h"
#include "config.h"
#include "settings.h"
#include "commands.h"
#include "util.h"
#include <BLE.h>
#include <hid/HIDTypes.h>

static BLEStream bleSerial;

// ---- Media keys: the board also acts as a Bluetooth "keyboard" with media buttons ----
// HID consumer-control report, 1 byte: bit0 vol+, bit1 vol-, bit2 mute,
// bit3 play/pause, bit4 next, bit5 previous.
// clang-format off
static const uint8_t kMediaReportMap[] = {
  USAGE_PAGE(1), 0x0C, USAGE(1), 0x01, COLLECTION(1), 0x01, REPORT_ID(1), 0x01,
  LOGICAL_MINIMUM(1), 0x00, LOGICAL_MAXIMUM(1), 0x01, REPORT_SIZE(1), 0x01, REPORT_COUNT(1), 0x06,
  USAGE(1), 0xE9, USAGE(1), 0xEA, USAGE(1), 0xE2, USAGE(1), 0xCD, USAGE(1), 0xB5, USAGE(1), 0xB6,
  HIDINPUT(1), 0x02,
  REPORT_SIZE(1), 0x02, REPORT_COUNT(1), 0x01, HIDINPUT(1), 0x01,
  END_COLLECTION(0)
};
// clang-format on
static BLECharacteristic mediaInput;
static volatile bool mediaSubscribed = false;
static bool running = false;
static String rxLine;

void bleBegin() {
  if (!settings.ble) {
    Serial.println("[ble] Disabled in settings");
    return;
  }
  BTStatus st = BLE.begin(settings.name);
  if (!st) {
    Serial.printf("[ble] Start failed: %s\n", st.toString());
    return;
  }

  // HID needs an encrypted, bonded link ("Just Works": no PIN).
  BLESecurity sec = BLE.getSecurity();
  sec.setIOCapability(BLEIOCapability::NoInputNoOutput);
  sec.setAuthenticationMode(true, false, true);
  sec.onAuthenticationComplete([](const BLEConnInfo &c, bool ok) {
    Serial.printf("[ble] Pairing %s (encrypted=%d bonded=%d)\n", ok ? "OK" : "FAILED", c.isEncrypted(), c.isBonded());
  });

  // Register the HID service; bleSerial.begin() below starts the server with all services.
  BLEServer server = BLE.createServer();
  static BLEHIDDevice hid(server);
  hid.manufacturer("ESP32 Portal");
  hid.pnp(0x02, 0x303A, 0x4001, 0x0100);
  hid.hidInfo(0x00, 0x01);
  hid.reportMap(kMediaReportMap, sizeof(kMediaReportMap));
  hid.setBatteryLevel(100);
  mediaInput = hid.inputReport(1);
  mediaInput.onSubscribe([](BLECharacteristic &, const BLEConnInfo &c, uint16_t v) {
    mediaSubscribed = v != 0;
    Serial.printf("[ble] Media keys %s by phone (encrypted=%d)\n", v ? "enabled" : "disabled", c.isEncrypted());
  });
  mediaInput.onStatus([](BLECharacteristic &, BLECharacteristic::NotifyStatus st, uint32_t code) {
    Serial.printf("[ble] Notify status %d code %u\n", (int)st, (unsigned)code);
  });

  // BLEHIDDevice creates every HID characteristic with open (unencrypted) permissions.
  // Apple hosts (iOS/macOS) only register a HID device when the HID service requires
  // encryption, which makes them pair before reading the report map or subscribing.
  // Permissions are applied when the server starts, so changing them here is in time.
  for (BLECharacteristic chr : hid.hidService().getCharacteristics()) {
    uint16_t p = (uint16_t)chr.getPermissions();
    uint16_t enc = 0;
    if (p & (uint16_t)BLEPermission::ReadOpen) enc |= (uint16_t)BLEPermission::ReadEncrypted;
    if (p & (uint16_t)BLEPermission::WriteOpen) enc |= (uint16_t)BLEPermission::WriteEncrypted;
    if (enc) chr.setPermissions((BLEPermission)enc);
  }

  // iOS only accepts media keys over an encrypted (paired) link, and it won't pair
  // on its own for open characteristics, so ask for pairing on every connection.
  bleSerial.onConnect([](const BLEConnInfo &c) {
    Serial.println("[ble] Client connected");
    if (!c.isEncrypted()) {
      BTStatus s = BLE.getSecurity().startSecurity(c);
      if (!s) Serial.printf("[ble] Pairing request failed: %s\n", s.toString());
    }
  });
  bleSerial.onDisconnect([](const BLEConnInfo &, uint8_t) { Serial.println("[ble] Client disconnected"); });

  st = bleSerial.begin(settings.name);
  running = (bool)st;
  if (running) {
    // Advertise as a HID device so it shows up in phone Bluetooth settings.
    // (The UART service is still there after connecting.)
    BLEAdvertising adv = BLE.getAdvertising();
    adv.stop();
    adv.reset();
    adv.setName(settings.name);
    adv.setAppearance(BLE_APPEARANCE_HID_GENERIC);
    adv.addServiceUUID(BLEUUID((uint16_t)0x1812));
    adv.setScanResponse(true);
    adv.start();
    Serial.printf("[ble] Advertising as \"%s\" (UART service, send \"help\")\n", settings.name.c_str());
  } else {
    Serial.printf("[ble] Start failed: %s\n", st.toString());
  }
}

void bleLoop() {
  if (!running) return;
  while (bleSerial.available()) {
    int c = bleSerial.read();
    if (c < 0) break;
    if (c == '\r') continue;
    if (c == '\n') {
      rxLine.trim();
      if (rxLine.length()) bleSerial.print(runCommand(rxLine));
      rxLine = "";
    } else if (rxLine.length() < 256) {
      rxLine += (char)c;
    }
  }
  // Many BLE terminal apps send without a newline: run the line after a short pause.
  static uint32_t lastRx = 0;
  static size_t lastLen = 0;
  if (rxLine.length() != lastLen) {
    lastLen = rxLine.length();
    lastRx = millis();
  } else if (rxLine.length() && millis() - lastRx > 300) {
    String line = rxLine;
    rxLine = "";
    lastLen = 0;
    line.trim();
    if (line.length()) bleSerial.print(runCommand(line));
  }
}

bool bleMedia(const String &key) {
  uint8_t bit;
  if (key == "play" || key == "pause" || key == "playpause") bit = 1 << 3;
  else if (key == "next") bit = 1 << 4;
  else if (key == "prev" || key == "previous") bit = 1 << 5;
  else if (key == "volup" || key == "up") bit = 1 << 0;
  else if (key == "voldown" || key == "down") bit = 1 << 1;
  else if (key == "mute") bit = 1 << 2;
  else return false;
  if (!running || !mediaInput) return false;
  uint8_t v = bit;
  mediaInput.setValue(&v, 1);
  mediaInput.notify();
  delay(30);
  v = 0;
  mediaInput.setValue(&v, 1);
  mediaInput.notify();
  Serial.printf("[ble] Media key: %s (phone subscribed=%d)\n", key.c_str(), (int)mediaSubscribed);
  return true;
}

bool bleRunning() { return running; }
bool bleConnected() { return running && bleSerial.isConnected(); }

String bleStatusJson() {
  String j = "{";
  j += "\"enabled\":" + String(settings.ble ? "true" : "false");
  j += ",\"running\":" + String(running ? "true" : "false");
  j += ",\"connected\":" + String(bleConnected() ? "true" : "false");
  j += ",\"name\":" + jsonStr(settings.name);
  j += "}";
  return j;
}

String bleScanJson(bool start) {
  if (!running) return "{\"status\":\"off\",\"devices\":[]}";
  BLEScan scan = BLE.getScan();
  if (!scan) return "{\"status\":\"error\",\"devices\":[]}";

  if (start) {
    if (!scan.isScanning()) {
      scan.clearResults();
      scan.setActiveScan(true);
      scan.setFilterDuplicates(true);
      scan.start(BLE_SCAN_MS);
    }
    return "{\"status\":\"scanning\",\"devices\":[]}";
  }

  String j = "{\"status\":";
  j += scan.isScanning() ? "\"scanning\"" : "\"done\"";
  j += ",\"devices\":[";
  BLEScan::Results results = scan.getResults();
  bool first = true;
  for (const BLEAdvertisedDevice &dev : results) {
    if (!first) j += ",";
    first = false;
    j += "{\"address\":" + jsonStr(dev.getAddress().toString());
    j += ",\"name\":" + jsonStr(dev.haveName() ? dev.getName() : String(""));
    j += ",\"rssi\":" + String(dev.getRSSI());
    j += "}";
  }
  j += "]}";
  return j;
}

bool bleForgetAll() {
  if (!running) return false;
  return (bool)BLE.getSecurity().deleteAllBonds();
}
