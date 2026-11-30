#pragma once

// Copy secrets.example.h to secrets.h to bake in default Orbic Wi-Fi credentials,
// or leave defaults and configure from your phone via the built-in RayScout-Tab5-Setup portal.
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

#define HUD_SETUP_AP_SSID  "RayScout-Tab5-Setup"
#define HUD_POLL_MS        2500
#define HUD_GEIGER_POLL_MS 1100
