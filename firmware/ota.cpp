#include "ota.h"
#include "ota_key.h"
#include "commands.h"
#include "health.h"
#include <Preferences.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <psa/crypto.h>

static const uint32_t REPORT_EVERY = 16384;
static bool active = false;
static uint32_t build, size, done, reported, heardAt;
static uint8_t wanted[32];
static psa_hash_operation_t hash;

static bool fromHex(const String &s, uint8_t *out, size_t len) {
  if (s.length() != len * 2) return false;
  for (size_t i = 0; i < len * 2; i++) if (!isxdigit((unsigned char)s[i])) return false;
  for (size_t i = 0; i < len; i++) out[i] = strtoul(s.substring(i * 2, i * 2 + 2).c_str(), nullptr, 16);
  return true;
}

static bool signedWith(const uint8_t *publicKey, const String &message, const uint8_t *signature) {
  psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&a, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
  psa_set_key_bits(&a, 256);
  psa_set_key_usage_flags(&a, PSA_KEY_USAGE_VERIFY_MESSAGE);
  psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  psa_key_id_t key;
  if (psa_crypto_init() != PSA_SUCCESS || psa_import_key(&a, publicKey, sizeof(OTA_KEYS[0]), &key) != PSA_SUCCESS) return false;
  bool ok = psa_verify_message(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), (const uint8_t *)message.c_str(), message.length(), signature, 64) == PSA_SUCCESS;
  psa_destroy_key(key);
  return ok;
}

static bool signedByUs(const String &message, const uint8_t *signature) {
  for (auto &key : OTA_KEYS) if (signedWith(key, message, signature)) return true;
  return false;
}

static uint32_t lastBuild(uint32_t save = 0) {
  Preferences p;
  p.begin("ota", false);
  if (save) p.putUInt("build", save);
  uint32_t b = p.getUInt("build", 0);
  p.end();
  return b;
}

static void refuse(const String &why, String &reply) {
  otaAbort();
  reply = "ota refused: " + why;
  Serial.println("[ota] Refused: " + why);
}

void otaBegin(const String &header, String &reply) {
  std::vector<String> a = splitArgs(header);
  uint8_t signature[64];
  if (active || Update.isRunning()) return refuse("another update is running", reply);
  if (a.size() != 4 || !fromHex(a[2], wanted, 32) || !fromHex(a[3], signature, 64)) return refuse("bad header", reply);
  // The text is signed as it was received, so the numbers below are exactly the signed ones.
  if (!signedByUs("deskbuddy-ota-1|" + a[0] + "|" + a[1] + "|" + a[2], signature)) return refuse("wrong signature", reply);
  build = strtoul(a[0].c_str(), nullptr, 10);
  size = strtoul(a[1].c_str(), nullptr, 10);
  if (build <= lastBuild()) return refuse("not newer than build " + String(lastBuild()), reply);
  const esp_partition_t *slot = esp_ota_get_next_update_partition(nullptr);
  if (!slot || !size || size > slot->size) return refuse("does not fit", reply);
  hash = psa_hash_operation_init();
  if (psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS || !Update.begin(size)) return refuse(String("cannot start: ") + Update.errorString(), reply);
  done = reported = 0;
  active = true;
  heardAt = millis();
  reply = "ota ready";
  Serial.printf("[ota] Receiving build %lu, %lu bytes\n", (unsigned long)build, (unsigned long)size);
}

void otaData(const uint8_t *data, size_t len, String &reply) {
  heardAt = millis();
  if (!active) return;                  // the rest of a refused file
  if (len > size - done) return refuse("too long", reply);
  if (psa_hash_update(&hash, data, len) != PSA_SUCCESS || Update.write((uint8_t *)data, len) != len) return refuse(String("write error: ") + Update.errorString(), reply);
  done += len;
  if (done < size) {
    if (done - reported >= REPORT_EVERY) { reported = done; reply = "ota at " + String(done); }
    return;
  }
  uint8_t got[32];
  size_t n = 0;
  if (psa_hash_finish(&hash, got, sizeof(got), &n) != PSA_SUCCESS || n != 32 || memcmp(got, wanted, 32)) return refuse("damaged file", reply);
  if (!Update.end()) return refuse(String("not usable: ") + Update.errorString(), reply);
  active = false;
  lastBuild(build);
  reply = "ota ok";
  Serial.println("[ota] Complete and checked, restarting");
  scheduleRestart(2000);
}

void otaAbort() {
  if (!active) return;
  active = false;
  psa_hash_abort(&hash);
  Update.abort();
}

bool otaActive() {
  if (active && millis() - heardAt > 30000) otaAbort();    // the server gave up
  return active;
}

String otaRunning() {
  char id[17] = "";
  esp_app_get_elf_sha256(id, sizeof(id));
  return String(id) + " " + esp_ota_get_running_partition()->label + (healthProven() ? " kept" : " trial");
}
