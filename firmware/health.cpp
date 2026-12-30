#include "health.h"
#include "bus.h"
#include "settings.h"
#include "voice.h"
#include "util.h"
#include "wifi_mgr.h"
#include <esp_core_dump.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_task_wdt.h>

static const uint32_t HANG_MS = 30000, PROVEN_MS = 30000, GIVE_UP_MS = 120000;
static String crash;
static bool proven = false;
static uint32_t lastLoop = 0, slowest = 0;     // longest time between two rounds of the main loop

// The Arduino core asks this at the start: do not accept new firmware yet, healthLoop() does that.
extern "C" bool verifyRollbackLater() { return true; }

static void readCrash() {
  crash = "";
  if (esp_core_dump_image_check() != ESP_OK) return;
  esp_core_dump_summary_t *s = (esp_core_dump_summary_t *)malloc(sizeof(esp_core_dump_summary_t));
  if (!s) return;
  if (esp_core_dump_get_summary(s) == ESP_OK) {
    char part[48], sha[65] = "";
    esp_app_get_elf_sha256(sha, sizeof(sha));
    bool same = strncmp(sha, (const char *)s->app_elf_sha256, 8) == 0;
    snprintf(part, sizeof(part), "task %s, pc 0x%08lx, trace", s->exc_task, (unsigned long)s->exc_pc);
    crash = part;
    for (uint32_t i = 0; i < s->exc_bt_info.depth && i < 12; i++) {
      snprintf(part, sizeof(part), " 0x%08lx", (unsigned long)s->exc_bt_info.bt[i]);
      crash += part;
    }
    crash += same ? " (this firmware)" : " (other firmware)";
  }
  free(s);
}

void healthBegin() {
  readCrash();
  esp_task_wdt_config_t c = {};
  c.timeout_ms = HANG_MS;
  c.idle_core_mask = 1;       // as before: also watch that core 0 gets some rest
  c.trigger_panic = true;
  esp_task_wdt_reconfigure(&c);
  enableLoopWDT();
}

void healthLoop() {
  uint32_t now = millis();
  if (lastLoop) slowest = max(slowest, now - lastLoop);
  lastLoop = now;

  if (proven || now < PROVEN_MS) return;
  esp_ota_img_states_t state;
  bool trial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
  // New firmware must reach the voice server, because the next update comes from there.
  // Without a voice server a network is enough.
  bool reachable = settings.voiceHost.length() ? voiceLinked() : wifiConnected() || wifiApActive();
  if (trial && !reachable) {
    if (now > GIVE_UP_MS) esp_ota_mark_app_invalid_rollback_and_reboot();
    return;
  }
  proven = true;
  if (trial) {
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.println("[health] New firmware works, keeping it");
  }
}

bool healthProven() { return proven; }

void healthBusy() { feedLoopWDT(); }

static uint32_t lowest() { return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL); }
static uint32_t block() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); }

String healthText() {
  return "Memory:    " + String(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024) + " KB free, lowest " + String(lowest() / 1024) +
         " KB, largest piece " + String(block() / 1024) + " KB\n" +
         "I2C:       " + String(busErrors()) + " errors in " + String(millis() / 1000) + " s\n" +
         "Main loop: longest round " + String(slowest) + " ms\n" +
         "Firmware:  " + (proven ? "accepted" : "on trial (needs 30 s and the voice server)") + ", slot " + esp_ota_get_running_partition()->label + "\n" +
         "Crash:     " + (crash.length() ? crash : String("none recorded")) + "\n";
}

String healthJson() {
  return "{\"heapLowest\":" + String(lowest()) + ",\"heapBlock\":" + String(block()) + ",\"i2cErrors\":" + String(busErrors()) +
         ",\"loopMax\":" + String(slowest) +
         ",\"proven\":" + (proven ? "true" : "false") + ",\"crash\":" + jsonStr(crash) + "}";
}

bool healthClearCrash() {
  if (esp_core_dump_image_erase() != ESP_OK) return false;
  crash = "";
  return true;
}
