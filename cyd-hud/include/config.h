#pragma once

// Copy secrets.example.h to secrets.h to bake in default Orbic Wi-Fi credentials,
// or leave defaults and configure via the RayScout-CYD-Setup Wi-Fi captive portal.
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

#ifndef CYD_NODE_ID
  #if defined(RAYSCOUT_BOARD_CYD_32_CAP)
    #define CYD_NODE_ID "cyd-32-cap"
  #elif defined(RAYSCOUT_BOARD_CYD_28_E32R28T)
    #define CYD_NODE_ID "cyd-28-e32r28t"
  #elif defined(RAYSCOUT_BOARD_CYD_24_PHANTOM)
    #define CYD_NODE_ID "cyd-24-phantom"
  #else
    #define CYD_NODE_ID "cyd-28-classic"
  #endif
#endif

// ============================================================================
//  CYD Board Pinout Profiles
// ============================================================================
#define CYD_BOOT_BTN        0
#define CYD_SPEAKER_PIN     26

// Common TFT HSPI Display Bus across all 3 CYD boards
#define CYD_TFT_SCK         14
#define CYD_TFT_MOSI        13
#define CYD_TFT_MISO        12
#define CYD_TFT_CS          15
#define CYD_TFT_DC          2
#define CYD_TFT_RST         -1

#if defined(RAYSCOUT_BOARD_CYD_32_CAP)
  // --- ESP32-2432S032 V1.2 (3.2" IPS ST7789 + GT911 Capacitive Touch) ---
  #define CYD_BOARD_LABEL     "CYD 3.2 CAP"
  #define CYD_PANEL_ST7789    1
  #define CYD_DEFAULT_INVERT  true
  #define CYD_DEFAULT_RGB_ORD false
  #define CYD_DEFAULT_ROT     1
  #define CYD_TFT_BL          27

  // Capacitive GT911 I2C Touch
  #define CYD_TOUCH_GT911     1
  #define CYD_GT911_SDA       33
  #define CYD_GT911_SCL       32
  #define CYD_GT911_RST       25
  #define CYD_GT911_INT       21

  // Onboard Common-Anode RGB LED (Active LOW)
  #define CYD_LED_R           4
  #define CYD_LED_G           16
  #define CYD_LED_B           17
  // Exposed ADC1 pin on 4-pin JST (IO35/IO22/IO21/GND): auto-senses a 1:1 (2x100k) BAT+ divider
  #define CYD_BAT_ADC         35
  #define CYD_BAT_HAS_DIVIDER 0

#elif defined(RAYSCOUT_BOARD_CYD_28_E32R28T)
  // --- E32R28T (2.8" ESP32-32E ILI9341 + XPT2046 Resistive Touch) ---
  #define CYD_BOARD_LABEL     "CYD 2.8 E32R28T"
  #define CYD_PANEL_ILI9341   1
  #define CYD_DEFAULT_INVERT  false
  #define CYD_DEFAULT_RGB_ORD false
  #define CYD_DEFAULT_ROT     1
  #define CYD_TFT_BL          21

  // Resistive XPT2046 Soft/Dedicated SPI Touch
  #define CYD_TOUCH_XPT2046   1
  #define CYD_TP_CS           33
  #define CYD_TP_CLK          25
  #define CYD_TP_MOSI         32
  #define CYD_TP_MISO         39
  #define CYD_TP_IRQ          36

  // Onboard Common-Anode RGB LED (Active LOW)
  #define CYD_LED_R           22
  #define CYD_LED_G           16
  #define CYD_LED_B           17
  // Built-in PCB battery voltage divider on E32R28T
  #define CYD_BAT_ADC         34
  #define CYD_BAT_HAS_DIVIDER 1

#elif defined(RAYSCOUT_BOARD_CYD_24_PHANTOM)
  // --- Rabbit-Labs Phantom 2.4" / ESP32-2432S024 (ILI9341/ST7789 + Auto CST820/GT911/XPT2046) ---
  #define CYD_BOARD_LABEL     "PHANTOM 2.4"
  #define CYD_PANEL_ILI9341   1
  #define CYD_DEFAULT_INVERT  false
  #define CYD_DEFAULT_RGB_ORD false
  #define CYD_DEFAULT_ROT     1
  #define CYD_TFT_BL          27

  // Auto-detects CST820 (0x15), GT911 (0x5D/0x14), or shared-HSPI XPT2046 (CS=33, IRQ=36)
  #define CYD_TOUCH_PHANTOM_AUTO 1
  #define CYD_GT911_SDA       33
  #define CYD_GT911_SCL       32
  #define CYD_GT911_RST       25
  #define CYD_GT911_INT       21
  #define CYD_TP_CS           33
  #define CYD_TP_IRQ          36

  // Onboard Common-Anode RGB LED (Active LOW)
  #define CYD_LED_R           4
  #define CYD_LED_G           16
  #define CYD_LED_B           17
  #define CYD_BAT_ADC         35
  #define CYD_BAT_HAS_DIVIDER 0

#else
  // --- Classic ESP32-2432S028R (2.8" ILI9341 + XPT2046 Resistive Touch) ---
  #define CYD_BOARD_LABEL     "CYD 2.8 CLASSIC"
  #define CYD_PANEL_ILI9341   1
  #define CYD_DEFAULT_INVERT  false
  #define CYD_DEFAULT_RGB_ORD false
  #define CYD_DEFAULT_ROT     1
  #define CYD_TFT_BL          21

  // Resistive XPT2046 Dedicated SPI Touch
  #define CYD_TOUCH_XPT2046   1
  #define CYD_TP_CS           33
  #define CYD_TP_CLK          25
  #define CYD_TP_MOSI         32
  #define CYD_TP_MISO         39
  #define CYD_TP_IRQ          36

  // Onboard Common-Anode RGB LED (Active LOW)
  #define CYD_LED_R           4
  #define CYD_LED_G           16
  #define CYD_LED_B           17
  // Exposed ADC1 pin on P3 JST: auto-senses optional 1:1 (2x100k) BAT+ divider
  #define CYD_BAT_ADC         35
  #define CYD_BAT_HAS_DIVIDER 0
#endif

#define CYD_SETUP_AP_SSID   "RayScout-CYD-Setup"
#define CYD_POLL_MS         2600
#define CYD_GEIGER_MS       1100
#define CYD_BLE_SCAN_S      1
