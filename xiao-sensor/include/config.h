#pragma once

#if __has_include("secrets.h")
#include "secrets.h"
#endif

// --- Orbic RC400L Hotspot Defaults (overridable via NVS Captive Portal!) ---
#ifndef ORBIC_WIFI_SSID
#define ORBIC_WIFI_SSID "Orbic-Speed-4G"
#endif

#ifndef ORBIC_WIFI_PASS
#define ORBIC_WIFI_PASS "change-me-passphrase"
#endif

#ifndef ORBIC_HUB_URL
#define ORBIC_HUB_URL "http://192.168.1.1:8090/api/v1/ingest"
#endif

#ifndef NODE_ID
  #ifdef ENABLE_LORA_SX1262
    #define NODE_ID "xiao-s3-sx1262"
  #else
    #define NODE_ID "xiao-s3-scanner"
  #endif
#endif

// --- Captive Portal Setup AP (launches on first boot or when holding BOOT at power-on) ---
#define SETUP_AP_SSID         "RayScout-Setup"
#ifndef SETUP_AP_PASS
#define SETUP_AP_PASS         "rayscout"  // Default WPA2 setup portal password (min 8 chars; customizable in portal)
#endif
#define SETUP_PORTAL_MS       180000  // 3 minutes before retrying Orbic AP
#define SETUP_FAIL_THRESHOLD  3       // Only used if unconfigured; configured nodes stay silent against deauths
#define BOOT_BUTTON_PIN       0

// --- Optional 0.96" I2C OLED Pocket HUD (SSD1306 128x64 on free XIAO D4/D5) ---
// Auto-detected at boot on I2C 0x3C — zero config needed if an OLED is wired in!
#define OLED_SDA_PIN          5
#define OLED_SCL_PIN          6
#define OLED_I2C_ADDR         0x3C

// --- Default Sensor Role (overridable via RayScout-Setup captive portal!) ---
// "all" = BLE + Probes + LoRa | "ble_probe" = fast BLE/Probes only | "lora_gps" = LoRa/GPS only
#ifndef SENSOR_ROLE
#define SENSOR_ROLE           "all"
#endif

// --- Onboard LED & Optional Piezo Buzzer ---
// Seeed XIAO ESP32-S3 built-in orange user LED is GPIO21 (active LOW).
#define STATUS_LED_PIN        21
#define STATUS_LED_ACTIVE_LOW 1
// Optional passive/active piezo buzzer on D0 (GPIO1). Set to -1 to disable.
#define BUZZER_PIN            1

// --- Scan Timing (Time-sliced for 2.4 GHz BLE + Wi-Fi coexistence) ---
#define BLE_SCAN_SECONDS      4
#define WIFI_SNIFF_MS         3000
#define WIFI_CONNECT_TMO_MS   7000
#define MAX_BATCH_OBS         64

// --- Optional External UART GPS Module (e.g. Seeed L76K / BN-220 / ATGM336H) ---
// Uses free XIAO ESP32-S3 hardware UART pins (does not conflict with Wio-SX1262 B2B pins).
#define GPS_RX_PIN            44
#define GPS_TX_PIN            43
#define GPS_BAUD              9600

// --- Seeed Studio Wio-SX1262 + XIAO ESP32-S3 B2B Pinout ---
#define LORA_SCK_PIN          7
#define LORA_MISO_PIN         8
#define LORA_MOSI_PIN         9
#define LORA_CS_PIN           41
#define LORA_BUSY_PIN         40
#define LORA_DIO1_PIN         39
#define LORA_RST_PIN          42

// US 915 MHz ISM band defaults (matches Meshtastic US LongFast frequency 906.875 MHz)
#define LORA_FREQ_MHZ         906.875f
#define LORA_BW_KHZ           250.0f
#define LORA_SF               11
#define LORA_CR               5
#define LORA_SYNC_WORD        0x2B
#define LORA_TX_POWER_DBM     20
#define LORA_PREAMBLE_LEN     16
#define LORA_TCXO_VOLTAGE     1.8f
