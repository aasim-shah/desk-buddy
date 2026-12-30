#pragma once

// ---- Firmware identity ----
#define FW_VERSION "1.14.4"

// ---- Board pins (ESP32-S3 N16R8 DevKitC-style board) ----
#define RGB_LED_PIN 38       // WS2812 RGB LED on this board (other boards use 48)
#define BOOT_BUTTON_PIN 0    // BOOT button, active LOW
#define OLED_SDA_PIN 8       // 0.91" SSD1306 OLED, I2C data
#define OLED_SCL_PIN 9       // 0.91" SSD1306 OLED, I2C clock (labelled SCK on the screen)
#define OLED_ADDR 0x3C
#define MIC_SCK_PIN 12       // INMP441 microphone, I2S (L/R pin to GND)
#define MIC_WS_PIN 13
#define MIC_SD_PIN 14
#define AMP_BCLK_PIN 5       // MAX98357A speaker amplifier, I2S (SD and GAIN unconnected or GAIN to Vin)
#define AMP_LRC_PIN 6
#define AMP_DIN_PIN 7
#define SERVO_PAN_PIN 10     // SG90 bottom servo, left/right (servo power: external 5V, grounds joined)
#define SERVO_TILT_PIN 11    // SG90 upper servo, up/down
#define MPU_ADDR 0x68        // MPU6050 motion sensor, on the OLED's I2C wires (AD0 to GND or open)
#define MPU_X_SIGN 1         // flip to -1 if the eyes look the wrong way when you tilt left/right
#define MPU_Y_SIGN 1         // flip to -1 if the eyes look the wrong way when you tilt forward/back
#define MPU_SWAP_XY 0        // 1 if left/right tilt moves the eyes up/down

// ---- Defaults ----
#define DEFAULT_DEVICE_NAME "esp32s3"   // also the mDNS host: http://esp32s3.local
#define ADMIN_USER "admin"              // web login user name
#define AP_PASSWORD "esp32setup"        // password of the setup Wi-Fi network (8+ chars)
#define AP_SSID_PREFIX "ESP32-Setup-"

#define VOICE_PORT 8770                 // voice server port when the address has none

#define WIFI_MAX_SAVED 4                // saved networks; adding one more drops the oldest

// ---- Timing ----
#define WIFI_CONNECT_TIMEOUT_MS 15000   // per saved network at boot
#define WIFI_AP_FALLBACK_MS 30000       // start setup AP after Wi-Fi is lost this long
#define WIFI_RETRY_MS 20000             // while disconnected, try the next saved network this often
#define FACTORY_RESET_HOLD_MS 5000      // hold BOOT this long to factory reset
#define BLE_SCAN_MS 5000
#define EYES_AFTER_MS 8000              // quiet this long (plus reading time): show the eyes
#define EYES_FRAME_MS 40                // 25 pictures per second
