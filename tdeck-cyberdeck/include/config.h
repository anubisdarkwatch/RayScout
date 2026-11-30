#pragma once

// Copy secrets.example.h to secrets.h to bake in default Orbic Wi-Fi credentials,
// or leave defaults and configure via the T-Deck keyboard or RayScout-TDeck-Setup portal.
#if __has_include("secrets.h")
  #include "secrets.h"
#endif

#ifndef ORBIC_WIFI_SSID
  #define ORBIC_WIFI_SSID "Orbic-Speed-4G"
#endif

#ifndef ORBIC_WIFI_PASS
  #define ORBIC_WIFI_PASS "change-me-to-orbic-password"
#endif

#ifndef ORBIC_HUB_BASE
  #define ORBIC_HUB_BASE "http://192.168.1.1:8090"
#endif

#ifndef TDECK_NODE_ID
  #define TDECK_NODE_ID "tdeck-plus-1"
#endif

// --- Official LilyGO T-Deck / T-Deck Plus Pinout (utilities.h) ---
#define TDECK_POWERON       10   // MUST be set HIGH at boot (critical on battery!)
#define TDECK_SPI_SCK       40
#define TDECK_SPI_MISO      38
#define TDECK_SPI_MOSI      41

// All 3 shared SPI Chip Select pins (set ALL HIGH before SPI.begin!)
#define TDECK_TFT_CS        12
#define TDECK_TFT_DC        11
#define TDECK_TFT_RST       -1
#define TDECK_TFT_BL        42
#define TDECK_SD_CS         39
#define TDECK_LORA_CS       9

// Semtech SX1262 LoRa Radio (US915 Meshtastic LongFast default)
#define TDECK_LORA_BUSY     13
#define TDECK_LORA_RST      17
#define TDECK_LORA_DIO1     45
#define TDECK_LORA_FREQ_MHZ 906.875f
#define TDECK_LORA_BW_KHZ   250.0f
#define TDECK_LORA_SF       11
#define TDECK_LORA_CR       5
#define TDECK_LORA_SYNC     0x2B
#define TDECK_LORA_TX_DBM   17
#define TDECK_LORA_PREAMBLE 16
#define TDECK_LORA_TCXO_V   1.8f

// Shared I2C Bus (ESP32-C3 QWERTY Keyboard @ 0x55 + GT911 Touch @ 0x5D/0x14)
#define TDECK_I2C_SDA       18
#define TDECK_I2C_SCL       8
#define TDECK_KB_ADDR       0x55
#define TDECK_KB_INT        46
#define TDECK_TOUCH_INT     16

// Trackball Navigation + Center Click (Boot button)
#define TDECK_TB_UP         3
#define TDECK_TB_DOWN       15
#define TDECK_TB_LEFT       1
#define TDECK_TB_RIGHT      2
#define TDECK_TB_CLICK      0

// Built-in GPS on T-Deck Plus (Auto-bauds 38400 u-blox MIA-M10Q / 9600 Quectel L76K)
#define TDECK_GPS_TX        43
#define TDECK_GPS_RX        44

// Battery Voltage Monitor ADC
#define TDECK_BAT_ADC       4

#define TDECK_SETUP_AP_SSID "RayScout-TDeck-Setup"
#define TDECK_POLL_MS       2600
#define TDECK_GEIGER_MS     1100
#define TDECK_BLE_SCAN_S    2
