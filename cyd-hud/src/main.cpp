#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <LovyanGFX.hpp>
#include <NimBLEDevice.h>
#include <ArduinoJson.h>
#include <vector>
#include <math.h>

#include "config.h"
#include "rayscout_owl_logo.h"

// ============================================================================
//  RayScout OS v1.0 — Pocket Touch HUD for Cheap Yellow Display (CYD)
//  Supports:
//    • ESP32-2432S032 V1.2 (3.2" ST7789 + GT911 Capacitive Touch)
//    • E32R28T             (2.8" ESP32-32E ILI9341 + XPT2046 Resistive Touch)
//    • ESP32-2432S028R     (Classic 2.8" ILI9341 + XPT2046 Resistive Touch)
//  6 Touch Screens • Hub & Standalone Passive RF Mode • RGB Threat Beacon
//  Speaker Sonar Alerts • Captive Wi-Fi Setup Portal • Flip/Invert Calibration
// ============================================================================

class LGFX_CYD : public lgfx::LGFX_Device {
  lgfx::Bus_SPI   _bus;
  lgfx::Light_PWM _light;
#if defined(CYD_PANEL_ST7789)
  lgfx::Panel_ST7789 _panel;
#else
  lgfx::Panel_ILI9341 _panel;
#endif
#if defined(CYD_TOUCH_PHANTOM_AUTO)
  lgfx::Touch_XPT2046 _touch;
#endif
public:
  LGFX_CYD() {
    {
      auto cfg = _bus.config();
      cfg.spi_host    = HSPI_HOST;
      cfg.spi_mode    = 0;
      cfg.freq_write  = 40000000;
      cfg.freq_read   = 16000000;
      cfg.spi_3wire   = false;
      cfg.use_lock    = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk    = CYD_TFT_SCK;
      cfg.pin_mosi    = CYD_TFT_MOSI;
      cfg.pin_miso    = CYD_TFT_MISO;
      cfg.pin_dc      = CYD_TFT_DC;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl      = CYD_TFT_BL;
      cfg.invert      = false;
      cfg.freq        = 12000;
      cfg.pwm_channel = 6;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs           = CYD_TFT_CS;
      cfg.pin_rst          = CYD_TFT_RST;
      cfg.pin_busy         = -1;
      cfg.panel_width      = 240;
      cfg.panel_height     = 320;
      cfg.memory_width     = 240;
      cfg.memory_height    = 320;
      cfg.offset_x         = 0;
      cfg.offset_y         = 0;
      cfg.offset_rotation  = 0;
      cfg.dummy_read_pixel = 8;
      cfg.dummy_read_bits  = 1;
      cfg.readable         = true;
      cfg.invert           = CYD_DEFAULT_INVERT;
      cfg.rgb_order        = CYD_DEFAULT_RGB_ORD;
      cfg.dlen_16bit       = false;
#if defined(CYD_TOUCH_PHANTOM_AUTO)
      cfg.bus_shared       = true;
#else
      cfg.bus_shared       = false;
#endif
      _panel.config(cfg);
    }
#if defined(CYD_TOUCH_PHANTOM_AUTO)
    {
      auto cfg = _touch.config();
      cfg.x_min = 240; cfg.x_max = 3820;
      cfg.y_min = 260; cfg.y_max = 3800;
      cfg.pin_int    = -1;          // Polling mode avoids stuck PENIRQ lockups on shared HSPI
      cfg.bus_shared = true;
      cfg.offset_rotation = 0;
      cfg.spi_host   = HSPI_HOST;
      cfg.freq       = 1000000;     // Rock-solid 1 MHz clock for XPT2046 on shared HSPI
      cfg.pin_sclk   = CYD_TFT_SCK;
      cfg.pin_mosi   = CYD_TFT_MOSI;
      cfg.pin_miso   = CYD_TFT_MISO;
      cfg.pin_cs     = CYD_TP_CS;
      _touch.config(cfg);
      _panel.setTouch(&_touch);
    }
#endif
    setPanel(&_panel);
  }
};

// RayScout Brand Palette (Midnight Navy • Electric Cyan • Phosphor Green • Violet)
static const uint16_t C_BG       = 0x0042; // #070b12 midnight obsidian navy
static const uint16_t C_RAIL     = 0x0883; // #0b111a tactical navy rail
static const uint16_t C_CARD     = 0x10C5; // #111926 deep navy-charcoal card
static const uint16_t C_CARD_HI  = 0x1927; // #182438 elevated highlight card
static const uint16_t C_BORDER   = 0x21A9; // #23364d crisp steel-blue border
static const uint16_t C_TEAL     = 0x3DFF; // #38bdf8 RayScout Electric Cyan
static const uint16_t C_TEAL_BG  = 0x0969; // #0c2d48 deep cyan active pill fill
static const uint16_t C_GREEN    = 0x262B; // #22c55e RayScout Phosphor Radar Green
static const uint16_t C_CORAL    = 0xEA28; // #ef4444 alert crimson badge / high threat
static const uint16_t C_PINK     = 0xAA9E; // #a855f7 RayScout Neon Violet
static const uint16_t C_AMBER    = 0xFCE1; // #f59e0b warn gold
static const uint16_t C_BLUE     = 0x7E9F; // #7dd3fc ice sky-blue accent
static const uint16_t C_ORANGE   = 0xFC87; // #fb923c OpenDroneID
static const uint16_t C_TEXT     = 0xF7BE; // #f1f5f9 bright crisp white
static const uint16_t C_MUTED    = 0x84B5; // #8294aa cool slate gray
static const uint16_t C_DIM      = 0x426B; // #424d5c subtle divider

static const int RAIL_W = 42;
static const int TOP_H  = 24;

enum HudScreen {
  SCR_HOME = 0,
  SCR_ALERTS = 1,
  SCR_NODES = 2,
  SCR_SPECTRUM = 3,
  SCR_RADAR = 4,
  SCR_QUICK = 5
};

struct SensorObs {
  String type, id, name, authMode, mfgId, trackerTag, ridHex, source;
  int channel = 0, frequency = 0, rssi = -90;
  std::vector<String> serviceUuids;
};

struct HubStatus {
  bool online = false;
  int wifi = 0, cell = 0, ble = 0, probe = 0, lora = 0, totalObs = 0, alertsOpen = 0;
  float driveMi = 0.0f, netPerMin = 0.0f;
  long uptimeS = 0;
  bool rhReachable = false, rhRec = false;
  int rhHigh = 0, rhWarns = 0, rhBatt = -1;
  String rhLatestWarn;
  int xiaoCount = 0;
};

struct RadarDot   { String id, name, type; int rssi = -90; bool drone = false; };
struct AlertRow   { String id, sev, title, detail, devId; };
struct TrackerRow { String id, kind, trend; int rssi = -90, best = -90; long durS = 0; };

static LGFX_CYD g_tft;
static LGFX_Sprite g_canvas(&g_tft);
static bool g_canvasReady = false;
static Preferences g_prefs;

// Runtime settings (persisted in NVS)
static String g_ssid, g_pass, g_hubBase, g_nodeId;
static bool g_soloMode     = false; // true = Standalone passive Wi-Fi/BLE HUD (no Orbic needed)
static bool g_ledEnabled   = true;
static bool g_audioEnabled = true;
static bool g_invertDisp   = CYD_DEFAULT_INVERT;
static uint8_t g_rotation  = CYD_DEFAULT_ROT; // 1 or 3
static uint8_t g_brightness = 85;             // 15..100%

// Touch state & persistent resistive calibration
static uint8_t g_gt911Addr = 0;
static uint8_t g_cst820Addr = 0;
static uint32_t g_lastTouchMs = 0;
static bool g_hasTouchCal = false;
static uint16_t g_lgfxCal[8] = {0};
static int g_xptMinX = 240, g_xptMaxX = 3820, g_xptMinY = 260, g_xptMaxY = 3800;
static bool g_xptSwapXY = false;

// UI Navigation & State
static HudScreen g_scr = SCR_HOME;
static int g_selIdx = 0;
static int g_nodeTab = 0; // 0=Trackers, 1=Live RF
static bool g_dirty = true;
static bool g_needPoll = false;
static uint32_t g_lastPoll = 0;
static uint32_t g_lastSensorSync = 0;
static uint32_t g_lastUserInputMs = 0;
static uint32_t g_lastSoloScan = 0;
static int g_nodesScroll = 0;
static int g_alertsScroll = 0;
static int g_prevAlertCount = 0;
static int g_prevRhHigh = 0;

static HubStatus g_st;
static std::vector<SensorObs> g_outBatch;
static std::vector<RadarDot> g_dots;
static std::vector<AlertRow> g_alerts;
static std::vector<TrackerRow> g_trackers;

// Spectrum / Geiger Rolling History
static String g_huntId, g_huntName, g_huntTrend = "steady";
static int g_huntRssi = -95, g_huntBest = -95, g_huntSeen = 0;
static std::vector<int> g_specTrace;
static const int WF_ROWS = 28;
static const int WF_COLS = 48;
static uint8_t g_waterfall[WF_ROWS][WF_COLS];

static uint32_t hashStr(const String &s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
  return h;
}

// --- Optional Speaker Audio Chimes (LEDC channel 5 on GPIO26) ---
static void playTone(int freq, int ms) {
  if (!g_audioEnabled || freq <= 0) return;
  ledcSetup(5, freq, 8);
  ledcAttachPin(CYD_SPEAKER_PIN, 5);
  ledcWrite(5, 96);
  delay(ms);
  ledcWrite(5, 0);
  ledcDetachPin(CYD_SPEAKER_PIN);
}

static void playAlertChime(bool high) {
  if (!g_audioEnabled) return;
  if (high) {
    playTone(1560, 70); delay(35); playTone(2090, 90); delay(35); playTone(1560, 80);
  } else {
    playTone(1320, 55); delay(30); playTone(1760, 65);
  }
}

// --- Onboard Common-Anode RGB Threat Beacon LED (Active LOW) ---
static void setRgbLed(bool r, bool g, bool b) {
  if (!g_ledEnabled) { r = false; g = false; b = false; }
  digitalWrite(CYD_LED_R, r ? LOW : HIGH);
  digitalWrite(CYD_LED_G, g ? LOW : HIGH);
  digitalWrite(CYD_LED_B, b ? LOW : HIGH);
}

static void updateThreatLed() {
  if (!g_ledEnabled) { setRgbLed(false, false, false); return; }
  uint32_t ms = millis();
  if (g_st.rhHigh > 0) {
    // Urgent flashing crimson on high Stingray / Rayhunter alert
    setRgbLed((ms / 220) % 2 == 0, false, false);
  } else if (g_st.rhWarns > 0 || g_st.alertsOpen > 0 || !g_trackers.empty()) {
    // Slow amber pulse on warning / tracker present
    bool on = (ms % 1400) < 700;
    setRgbLed(on, on, false);
  } else if (g_soloMode) {
    // Gentle blue heartbeat in standalone solo mode
    bool on = (ms % 2400) < 250;
    setRgbLed(false, false, on);
  } else if (g_st.online) {
    // Calm cyan/green heartbeat when linked & all clear
    bool on = (ms % 2600) < 220;
    setRgbLed(false, on, on);
  } else {
    // Dim red/blue blink while reconnecting to Orbic
    bool on = (ms % 1800) < 160;
    setRgbLed(on, false, on);
  }
}

// --- CYD Battery ADC Monitor (Built-in GPIO34 on E32R28T; optional 2x100k divider on GPIO35 for 3.2" CYD) ---
static int readCydBatteryMv() {
#if CYD_BAT_ADC >= 0
  uint32_t sum = 0;
  int mn = 9999, mx = 0;
  for (int i = 0; i < 16; i++) {
    int v = analogReadMilliVolts(CYD_BAT_ADC);
    sum += v;
    if (v < mn) mn = v;
    if (v > mx) mx = v;
  }
  int avg = (int)(sum / 16);
  int spread = mx - mn;
  int packMv = avg * 2;
  // Require real 1S LiPo divider range (2.90V..4.55V) and low noise (rejects floating pins)
  if (packMv < 2900 || packMv > 4550) return -1;
  #if !CYD_BAT_HAS_DIVIDER
    if (spread > 90) return -1;
  #endif
  return packMv;
#else
  return -1;
#endif
}

static int readCydBatteryPct() {
  int mv = readCydBatteryMv();
  if (mv < 0) return -1;
  return constrain((mv - 3300) * 100 / (4200 - 3300), 0, 100);
}

static void applyDisplaySettings() {
  g_tft.setRotation(g_rotation);
  g_tft.invertDisplay(g_invertDisp);
  g_tft.setBrightness(map(constrain(g_brightness, 15, 100), 15, 100, 32, 255));
}

static void loadConfig() {
  g_prefs.begin("rs_cyd", true);
  g_ssid         = g_prefs.getString("ssid", ORBIC_WIFI_SSID);
  g_pass         = g_prefs.getString("pass", ORBIC_WIFI_PASS);
  g_hubBase      = g_prefs.getString("hub", ORBIC_HUB_BASE);
  g_nodeId       = g_prefs.getString("node", CYD_NODE_ID);
  g_soloMode     = g_prefs.getBool("solo", false);
  g_ledEnabled   = g_prefs.getBool("led", true);
  g_audioEnabled = g_prefs.getBool("aud", true);
  g_invertDisp   = g_prefs.getBool("inv", CYD_DEFAULT_INVERT);
  g_rotation     = g_prefs.getUChar("rot", CYD_DEFAULT_ROT);
  if (g_rotation != 1 && g_rotation != 3) g_rotation = CYD_DEFAULT_ROT;
  g_brightness   = g_prefs.getUChar("br", 85);
  g_hasTouchCal  = g_prefs.getBool("tcal_ok", false);
  if (g_hasTouchCal) {
    g_prefs.getBytes("lgfx_cal", g_lgfxCal, sizeof(g_lgfxCal));
    g_xptMinX   = g_prefs.getInt("tx0", 240);
    g_xptMaxX   = g_prefs.getInt("tx1", 3820);
    g_xptMinY   = g_prefs.getInt("ty0", 260);
    g_xptMaxY   = g_prefs.getInt("ty1", 3800);
    g_xptSwapXY = g_prefs.getBool("tswap", false);
  }
  g_prefs.end();
}

static void saveConfig() {
  g_prefs.begin("rs_cyd", false);
  g_prefs.putString("ssid", g_ssid);
  g_prefs.putString("pass", g_pass);
  g_prefs.putString("hub", g_hubBase);
  g_prefs.putString("node", g_nodeId);
  g_prefs.putBool("solo", g_soloMode);
  g_prefs.putBool("led", g_ledEnabled);
  g_prefs.putBool("aud", g_audioEnabled);
  g_prefs.putBool("inv", g_invertDisp);
  g_prefs.putUChar("rot", g_rotation);
  g_prefs.putUChar("br", g_brightness);
  g_prefs.putBool("tcal_ok", g_hasTouchCal);
  if (g_hasTouchCal) {
    g_prefs.putBytes("lgfx_cal", g_lgfxCal, sizeof(g_lgfxCal));
    g_prefs.putInt("tx0", g_xptMinX);
    g_prefs.putInt("tx1", g_xptMaxX);
    g_prefs.putInt("ty0", g_xptMinY);
    g_prefs.putInt("ty1", g_xptMaxY);
    g_prefs.putBool("tswap", g_xptSwapXY);
  }
  g_prefs.end();
}

// ============================================================================
//  Unified CYD Touch Driver (GT911 Capacitive OR XPT2046 Resistive)
// ============================================================================
#if defined(CYD_TOUCH_GT911) || defined(CYD_TOUCH_PHANTOM_AUTO)
static void probeTouchBeforeTft() {
  // Probe I2C capacitive touch BEFORE LovyanGFX initializes shared-HSPI XPT2046 on GPIO33!
  pinMode(CYD_GT911_INT, OUTPUT);
  pinMode(CYD_GT911_RST, OUTPUT);
  digitalWrite(CYD_GT911_INT, LOW);
  digitalWrite(CYD_GT911_RST, LOW);
  delay(20);
  digitalWrite(CYD_GT911_RST, HIGH);
  delay(60);
  pinMode(CYD_GT911_INT, INPUT);

  Wire.begin(CYD_GT911_SDA, CYD_GT911_SCL);
  Wire.setClock(400000);
#if defined(CYD_TOUCH_PHANTOM_AUTO)
  Wire.beginTransmission(0x15);
  if (Wire.endTransmission() == 0) {
    g_cst820Addr = 0x15;
    Serial.println("[CYD Touch] CST820/CST816S detected at 0x15");
    return;
  }
#endif
  for (uint8_t addr : {(uint8_t)0x5D, (uint8_t)0x14}) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      g_gt911Addr = addr;
      Serial.printf("[CYD Touch] GT911 detected at 0x%02X\n", addr);
      return;
    }
  }
#if defined(CYD_TOUCH_PHANTOM_AUTO)
  // Release I2C BEFORE g_tft.init() so GPIO33 stays cleanly owned by LovyanGFX XPT2046!
  Wire.end();
  pinMode(CYD_TP_CS, OUTPUT); digitalWrite(CYD_TP_CS, HIGH);
  Serial.println("[CYD Touch] No I2C cap touch; shared-HSPI XPT2046 (CS=33, polling)");
#else
  Serial.println("[CYD Touch] GT911 not found on I2C (33/32)");
#endif
}

static void initTouchAfterTft() {
#if defined(CYD_TOUCH_PHANTOM_AUTO)
  if (g_cst820Addr == 0 && g_gt911Addr == 0 && g_hasTouchCal) {
    g_tft.setTouchCalibrate(g_lgfxCal);
    Serial.println("[CYD Touch] Applied saved NVS resistive calibration");
  }
#endif
}

static bool readTouch(int &tx, int &ty) {
  if ((millis() - g_lastTouchMs) < 190) return false;

#if defined(CYD_TOUCH_PHANTOM_AUTO)
  if (g_cst820Addr != 0) {
    Wire.beginTransmission(g_cst820Addr);
    Wire.write(0x02);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom(g_cst820Addr, (uint8_t)5) != 5) return false;
    uint8_t pts = Wire.read();
    uint8_t xh = Wire.read(), xl = Wire.read();
    uint8_t yh = Wire.read(), yl = Wire.read();
    if (pts == 0) return false;
    int rawX = ((xh & 0x0F) << 8) | xl;
    int rawY = ((yh & 0x0F) << 8) | yl;
    if (rawX <= 240 && rawY <= 320) {
      if (g_rotation == 1) { tx = constrain(rawY, 0, 319); ty = constrain(239 - rawX, 0, 239); }
      else { tx = constrain(319 - rawY, 0, 319); ty = constrain(rawX, 0, 239); }
      g_lastTouchMs = millis();
      return true;
    }
    return false;
  }
  if (g_gt911Addr == 0) {
    uint16_t lx = 0, ly = 0;
    if (g_tft.getTouch(&lx, &ly)) {
      tx = constrain((int)lx, 0, 319);
      ty = constrain((int)ly, 0, 239);
      g_lastTouchMs = millis();
      Serial.printf("[Touch] x=%d y=%d\n", tx, ty);
      return true;
    }
    return false;
  }
#endif

  if (g_gt911Addr == 0) return false;
  Wire.beginTransmission(g_gt911Addr);
  Wire.write(0x81); Wire.write(0x4E);
  if (Wire.endTransmission() != 0) return false;
  Wire.requestFrom(g_gt911Addr, (uint8_t)1);
  if (!Wire.available()) return false;
  uint8_t status = Wire.read();
  if ((status & 0x80) == 0) return false;
  uint8_t pts = status & 0x0F;

  bool hit = false;
  if (pts > 0) {
    Wire.beginTransmission(g_gt911Addr);
    Wire.write(0x81); Wire.write(0x50);
    if (Wire.endTransmission() == 0 && Wire.requestFrom(g_gt911Addr, (uint8_t)4) == 4) {
      uint16_t rawX = Wire.read() | ((uint16_t)Wire.read() << 8);
      uint16_t rawY = Wire.read() | ((uint16_t)Wire.read() << 8);
      if (rawX <= 240 && rawY <= 320) {
        if (g_rotation == 1) {
          tx = constrain((int)rawY, 0, 319);
          ty = constrain(239 - (int)rawX, 0, 239);
        } else {
          tx = constrain(319 - (int)rawY, 0, 319);
          ty = constrain((int)rawX, 0, 239);
        }
        g_lastTouchMs = millis();
        hit = true;
      }
    }
  }
  Wire.beginTransmission(g_gt911Addr);
  Wire.write(0x81); Wire.write(0x4E); Wire.write(0x00);
  Wire.endTransmission();
  return hit;
}

static void runTouchCalibration() {
#if defined(CYD_TOUCH_PHANTOM_AUTO)
  if (g_cst820Addr != 0 || g_gt911Addr != 0) return; // Capacitive needs no cal
  g_tft.fillScreen(C_BG);
  g_tft.setTextDatum(MC_DATUM);
  g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_TEAL, C_BG);
  g_tft.drawString("TOUCH CALIBRATION", 160, 96);
  g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_TEXT, C_BG);
  g_tft.drawString("Tap each glowing corner crosshair", 160, 122);
  g_tft.drawString("firmly with stylus or fingernail", 160, 138);
  g_tft.setTextDatum(TL_DATUM);
  g_tft.calibrateTouch(g_lgfxCal, C_TEAL, C_BG, 24);
  g_tft.setTouchCalibrate(g_lgfxCal);
  g_hasTouchCal = true;
  saveConfig();
  playAlertChime(false);
  g_dirty = true;
#endif
}

#else
// Bit-banged XPT2046 Resistive Touch (zero SPI bus conflict with HSPI TFT!)
static void probeTouchBeforeTft() {}

static void initTouchAfterTft() {
  pinMode(CYD_TP_CS, OUTPUT);   digitalWrite(CYD_TP_CS, HIGH);
  pinMode(CYD_TP_CLK, OUTPUT);  digitalWrite(CYD_TP_CLK, LOW);
  pinMode(CYD_TP_MOSI, OUTPUT); digitalWrite(CYD_TP_MOSI, LOW);
  pinMode(CYD_TP_MISO, INPUT);
  pinMode(CYD_TP_IRQ, INPUT);
  Serial.printf("[CYD Touch] XPT2046 initialized (cal=%d x:%d..%d y:%d..%d swap=%d)\n",
                (int)g_hasTouchCal, g_xptMinX, g_xptMaxX, g_xptMinY, g_xptMaxY, (int)g_xptSwapXY);
}

static uint16_t xptTransfer12(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(CYD_TP_MOSI, (cmd >> i) & 1);
    digitalWrite(CYD_TP_CLK, HIGH);
    delayMicroseconds(2);
    digitalWrite(CYD_TP_CLK, LOW);
    delayMicroseconds(2);
  }
  uint16_t val = 0;
  for (int i = 0; i < 12; i++) {
    digitalWrite(CYD_TP_CLK, HIGH);
    delayMicroseconds(2);
    val = (val << 1) | (digitalRead(CYD_TP_MISO) ? 1 : 0);
    digitalWrite(CYD_TP_CLK, LOW);
    delayMicroseconds(2);
  }
  for (int i = 0; i < 4; i++) {
    digitalWrite(CYD_TP_CLK, HIGH); delayMicroseconds(1);
    digitalWrite(CYD_TP_CLK, LOW);  delayMicroseconds(1);
  }
  return val;
}

static bool readXptRaw(int &rawX, int &rawY) {
  digitalWrite(CYD_TP_CS, LOW);
  uint16_t z1 = xptTransfer12(0xB1);
  if (z1 < 180) { digitalWrite(CYD_TP_CS, HIGH); return false; }

  uint32_t sumX = 0, sumY = 0;
  for (int i = 0; i < 4; i++) {
    sumX += xptTransfer12(0xD0);
    sumY += xptTransfer12(0x90);
  }
  digitalWrite(CYD_TP_CS, HIGH);

  rawX = (int)(sumX / 4);
  rawY = (int)(sumY / 4);
  return (rawX >= 100 && rawX <= 3980 && rawY >= 100 && rawY <= 3980);
}

static bool readTouch(int &tx, int &ty) {
  if ((millis() - g_lastTouchMs) < 190) return false;
  int rx = 0, ry = 0;
  if (!readXptRaw(rx, ry)) return false;

  int ax = g_xptSwapXY ? ry : rx;
  int ay = g_xptSwapXY ? rx : ry;
  int lx = map(ax, g_xptMinX, g_xptMaxX, 0, 319);
  int ly = map(ay, g_xptMinY, g_xptMaxY, 0, 239);
  if (g_rotation == 3) { lx = 319 - lx; ly = 239 - ly; }
  tx = constrain(lx, 0, 319);
  ty = constrain(ly, 0, 239);
  g_lastTouchMs = millis();
  Serial.printf("[Touch] x=%d y=%d (raw %d,%d)\n", tx, ty, rx, ry);
  return true;
}

static void runTouchCalibration() {
  const int pts[4][2] = {{24, 24}, {296, 24}, {24, 216}, {296, 216}};
  int capX[4] = {0}, capY[4] = {0};

  for (int i = 0; i < 4; i++) {
    g_tft.fillScreen(C_BG);
    g_tft.setTextDatum(MC_DATUM);
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_TEAL, C_BG);
    g_tft.drawString("TOUCH CALIBRATION (" + String(i + 1) + "/4)", 160, 102);
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED, C_BG);
    g_tft.drawString("Tap the glowing corner target", 160, 126);
    g_tft.setTextDatum(TL_DATUM);

    int cx = pts[i][0], cy = pts[i][1];
    g_tft.drawCircle(cx, cy, 12, C_TEAL);
    g_tft.drawFastHLine(cx - 16, cy, 33, C_GREEN);
    g_tft.drawFastVLine(cx, cy - 16, 33, C_GREEN);
    g_tft.fillCircle(cx, cy, 3, C_CORAL);

    // Wait for release first
    int rx = 0, ry = 0;
    while (readXptRaw(rx, ry)) delay(20);
    delay(120);
    // Wait for steady press
    while (!readXptRaw(rx, ry)) delay(15);
    delay(45);
    readXptRaw(rx, ry);
    capX[i] = rx; capY[i] = ry;
    playTone(1500 + i * 180, 30);
    while (readXptRaw(rx, ry)) delay(20);
  }

  // Detect whether horizontal movement (pt0->pt1) changed rawX or rawY more
  int dxH = abs(capX[1] - capX[0]), dyH = abs(capY[1] - capY[0]);
  g_xptSwapXY = (dyH > dxH);
  int xL = g_xptSwapXY ? (capY[0] + capY[2]) / 2 : (capX[0] + capX[2]) / 2;
  int xR = g_xptSwapXY ? (capY[1] + capY[3]) / 2 : (capX[1] + capX[3]) / 2;
  int yT = g_xptSwapXY ? (capX[0] + capX[1]) / 2 : (capY[0] + capY[1]) / 2;
  int yB = g_xptSwapXY ? (capX[2] + capX[3]) / 2 : (capY[2] + capY[3]) / 2;
  // Extrapolate from 24px inset corners out to 0..319 / 0..239 edges
  int spanX = (xR - xL) * 320 / 272;
  int spanY = (yB - yT) * 240 / 192;
  int midX = (xL + xR) / 2, midY = (yT + yB) / 2;
  if (g_rotation == 3) {
    g_xptMinX = midX + spanX / 2; g_xptMaxX = midX - spanX / 2;
    g_xptMinY = midY + spanY / 2; g_xptMaxY = midY - spanY / 2;
  } else {
    g_xptMinX = midX - spanX / 2; g_xptMaxX = midX + spanX / 2;
    g_xptMinY = midY - spanY / 2; g_xptMaxY = midY + spanY / 2;
  }
  g_hasTouchCal = true;
  saveConfig();
  playAlertChime(false);
  g_dirty = true;
}
#endif

static void pushWaterfallSample(int rssi) {
  g_specTrace.push_back(rssi);
  if (g_specTrace.size() > WF_COLS) g_specTrace.erase(g_specTrace.begin());
  for (int r = WF_ROWS - 1; r > 0; r--) {
    memcpy(g_waterfall[r], g_waterfall[r - 1], WF_COLS);
  }
  for (int c = 0; c < WF_COLS; c++) {
    int val = (c < (int)g_specTrace.size()) ? g_specTrace[c] : -105;
    g_waterfall[0][c] = (uint8_t)constrain((val + 105) * 255 / 65, 0, 255);
  }
}

static uint16_t heatColor(uint8_t v) {
  if (v < 35)  return C_BG;
  if (v < 95)  return g_tft.color565(12, 48 + (v - 35) * 2, 110 + (v - 35) * 2);
  if (v < 165) return g_tft.color565(90 + (v - 95) * 2, 60, 210);
  return g_tft.color565(245, 160 - (v - 165), 40);
}

// ============================================================================
//  Passive BLE Tracker & OpenDroneID Scanner (Heap-Safe for Classic ESP32)
// ============================================================================
static void runQuickBLEScan(bool populateSoloLists) {
  if (ESP.getFreeHeap() < 42000) return; // Keep heap safe for Wi-Fi/HTTP
  NimBLEDevice::init("");
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(false);
  scan->setInterval(80);
  scan->setWindow(60);
  NimBLEScanResults res = scan->start(CYD_BLE_SCAN_S, false);

  if (populateSoloLists) {
    g_trackers.clear();
  }
  int bleCount = 0;
  for (int i = 0; i < res.getCount() && i < 36; i++) {
    NimBLEAdvertisedDevice dev = res.getDevice(i);
    bleCount++;
    SensorObs o;
    o.type = "BLE";
    o.id = String(dev.getAddress().toString().c_str()); o.id.toUpperCase();
    o.name = dev.haveName() ? String(dev.getName().c_str()) : "";
    o.authMode = "[BLE]"; o.channel = 37; o.frequency = 2402;
    o.rssi = dev.getRSSI(); o.source = "cyd_ble";

    if (dev.haveManufacturerData()) {
      std::string m = dev.getManufacturerData();
      if (m.size() >= 2) {
        uint16_t cid = (uint8_t)m[0] | ((uint16_t)(uint8_t)m[1] << 8);
        char hex[8]; snprintf(hex, sizeof(hex), "0x%04X", cid); o.mfgId = String(hex);
        if (cid == 0x004C && m.size() >= 4 && ((uint8_t)m[2] == 0x12 || (uint8_t)m[2] == 0x19)) {
          o.trackerTag = "airtag_separated";
          if (o.name.isEmpty()) o.name = "Apple AirTag";
        }
      }
    }
    if (dev.haveServiceUUID()) {
      for (int s = 0; s < dev.getServiceUUIDCount(); s++) {
        String u = String(dev.getServiceUUID(s).toString().c_str()); u.toUpperCase();
        o.serviceUuids.push_back(u);
        if (u.indexOf("FEED") >= 0 || u.indexOf("FEEC") >= 0) o.trackerTag = "tile";
        else if (u.indexOf("FD5A") >= 0) o.trackerTag = "smarttag";
        else if (u.indexOf("FE33") >= 0) o.trackerTag = "chipolo";
      }
    }
    if (dev.haveServiceData()) {
      for (int s = 0; s < dev.getServiceDataCount(); s++) {
        String u = String(dev.getServiceDataUUID(s).toString().c_str()); u.toUpperCase();
        if (u.indexOf("FFFA") >= 0) {
          std::string raw = dev.getServiceData(s);
          String hex;
          for (size_t b = 0; b < raw.size(); b++) { char h[3]; snprintf(h, sizeof(h), "%02X", (uint8_t)raw[b]); hex += h; }
          o.ridHex = hex;
        }
      }
    }

    if (!populateSoloLists) {
      if (g_outBatch.size() < 32) g_outBatch.push_back(o);
    } else {
      RadarDot d;
      d.id = o.id; d.name = o.name; d.type = "BLE"; d.rssi = o.rssi; d.drone = !o.ridHex.isEmpty();
      if (g_dots.size() < 35) g_dots.push_back(d);
      if (!o.trackerTag.isEmpty() && g_trackers.size() < 16) {
        TrackerRow tr;
        tr.id = o.id;
        tr.kind = (o.trackerTag == "airtag_separated") ? "AirTag" :
                  (o.trackerTag == "tile" ? "Tile" : (o.trackerTag == "smarttag" ? "SmartTag" : "Chipolo"));
        tr.trend = "live"; tr.rssi = o.rssi; tr.best = o.rssi;
        g_trackers.push_back(tr);
      }
      if (!o.ridHex.isEmpty()) {
        AlertRow ar;
        ar.id = o.id; ar.sev = "warn"; ar.title = "OpenDroneID Beacon";
        ar.detail = o.id + " (" + String(o.rssi) + " dBm)"; ar.devId = o.id;
        g_alerts.insert(g_alerts.begin(), ar);
        if (g_alerts.size() > 14) g_alerts.pop_back();
      }
    }
  }
  if (populateSoloLists) g_st.ble = bleCount;
  scan->clearResults();
  NimBLEDevice::deinit(true);
}

// ============================================================================
//  Standalone Solo Passive RF Scan (Wi-Fi APs + BLE Trackers — No Orbic Needed)
// ============================================================================
static void runSoloPassiveScan() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  int n = WiFi.scanNetworks(false, true, false, 120);
  g_dots.clear();
  g_alerts.clear();
  int peakRssi = -102;
  int wifiCnt = max(0, n);
  for (int i = 0; i < wifiCnt && g_dots.size() < 24; i++) {
    RadarDot d;
    d.id = WiFi.BSSIDstr(i);
    d.name = WiFi.SSID(i);
    if (d.name.isEmpty()) d.name = "<Hidden AP>";
    d.type = "WIFI";
    d.rssi = WiFi.RSSI(i);
    if (d.rssi > peakRssi) peakRssi = d.rssi;
    g_dots.push_back(d);

    // Flag suspicious open / surveillance-style SSIDs locally
    String low = d.name; low.toLowerCase();
    if (low.indexOf("flock") >= 0 || low.indexOf("penguin") >= 0 || low.indexOf("axon") >= 0 || low.indexOf("stingray") >= 0) {
      AlertRow ar; ar.id = d.id; ar.sev = "warn"; ar.title = "RF Match: " + d.name;
      ar.detail = d.id + " CH" + String(WiFi.channel(i)) + " " + String(d.rssi) + "dBm"; ar.devId = d.id;
      g_alerts.push_back(ar);
    }
  }
  WiFi.scanDelete();

  runQuickBLEScan(true);
  for (const auto &tr : g_trackers) {
    AlertRow ar; ar.id = tr.id; ar.sev = "warn"; ar.title = "BLE Tracker: " + tr.kind;
    ar.detail = tr.id + " (" + String(tr.rssi) + " dBm)"; ar.devId = tr.id;
    g_alerts.push_back(ar);
  }

  g_st.online      = false;
  g_st.wifi        = wifiCnt;
  g_st.totalObs    = wifiCnt + g_st.ble;
  g_st.alertsOpen  = (int)g_alerts.size();
  g_st.uptimeS     = millis() / 1000;
  g_st.rhReachable = false;
  g_st.rhHigh      = 0;
  g_st.rhWarns     = g_st.alertsOpen;

  if (!g_huntId.isEmpty()) {
    for (const auto &d : g_dots) {
      if (d.id == g_huntId) {
        g_huntRssi = d.rssi;
        if (d.rssi > g_huntBest) g_huntBest = d.rssi;
        g_huntSeen++;
        pushWaterfallSample(g_huntRssi);
        break;
      }
    }
  } else {
    pushWaterfallSample(peakRssi);
  }
  g_dirty = true;
}

// ============================================================================
//  Captive Portal Wi-Fi & Mode Setup (With Live Nearby Wi-Fi Dropdown!)
// ============================================================================
static String generateSetupPasscode() {
  static const char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  String code;
  code.reserve(8);
  for (int i = 0; i < 8; i++) {
    code += kAlphabet[esp_random() % (sizeof(kAlphabet) - 1)];
  }
  return code;
}

static String htmlEscape(const String &in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '\'') out += "&#39;";
    else if (c == '"') out += "&quot;";
    else out += c;
  }
  return out;
}

static void runSetupMode() {
  setRgbLed(false, false, true);
  String setupApPass = generateSetupPasscode();
  bool hasSavedPass = g_pass.length() > 0 && g_pass != "your-orbic-password";

  auto drawSetup = [&](const char *statusLine) {
    g_tft.startWrite();
    g_tft.fillScreen(C_BG);
    g_tft.fillRect(0, 0, 320, 26, C_RAIL);
    g_tft.drawFastHLine(0, 26, 320, C_BORDER);
    g_tft.pushImage(6, 4, RAYSCOUT_OWL_ICON_SIZE, RAYSCOUT_OWL_ICON_SIZE, (const uint16_t *)RAYSCOUT_OWL_ICON_565);
    g_tft.setFont(&fonts::Font2);
    g_tft.setTextColor(C_TEAL, C_RAIL);
    g_tft.setCursor(28, 5);
    g_tft.print("RAYSCOUT CYD // WI-FI SETUP");

    g_tft.fillRoundRect(10, 34, 300, 98, 8, C_CARD);
    g_tft.drawRoundRect(10, 34, 300, 98, 8, C_TEAL);
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED, C_CARD);
    g_tft.setCursor(20, 42); g_tft.print("1. Join WPA2 Wi-Fi:");
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_GREEN, C_CARD);
    g_tft.setCursor(20, 54); g_tft.print(CYD_SETUP_AP_SSID);
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_AMBER, C_CARD);
    g_tft.setCursor(20, 74); g_tft.printf("PASS: %s", setupApPass.c_str());
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED, C_CARD);
    g_tft.setCursor(20, 96); g_tft.print("2. Open browser (auto-opens):");
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_TEAL, C_CARD);
    g_tft.setCursor(20, 108); g_tft.print("http://192.168.4.1");

    // 3 Touch buttons directly on CYD setup screen: Standalone | Cal Touch | Flip/Inv
    g_tft.fillRoundRect(10, 142, 108, 42, 8, C_TEAL_BG);
    g_tft.drawRoundRect(10, 142, 108, 42, 8, C_TEAL);
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_TEXT);
    g_tft.setTextDatum(MC_DATUM);
    g_tft.drawString("Solo Mode", 64, 157);
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_TEAL);
    g_tft.drawString("Wi-Fi + BLE", 64, 173);

    g_tft.fillRoundRect(124, 142, 84, 42, 8, C_CARD);
    g_tft.drawRoundRect(124, 142, 84, 42, 8, C_GREEN);
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_GREEN);
    g_tft.drawString("Calib", 166, 157);
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED);
    g_tft.drawString("4-pt touch", 166, 173);

    g_tft.fillRoundRect(214, 142, 96, 42, 8, C_CARD);
    g_tft.drawRoundRect(214, 142, 96, 42, 8, C_AMBER);
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_AMBER);
    g_tft.drawString("Flip/Inv", 262, 157);
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED);
    g_tft.drawString("Screen fix", 262, 173);
    g_tft.setTextDatum(TL_DATUM);

    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED, C_BG);
    g_tft.setCursor(12, 198);
    g_tft.printf("Board: %s | Saved: %s", CYD_BOARD_LABEL, g_ssid.substring(0, 15).c_str());
    g_tft.setTextColor(C_TEAL, C_BG);
    g_tft.setCursor(12, 214);
    g_tft.print(statusLine);
    g_tft.endWrite();
  };

  // Draw Setup UI IMMEDIATELY so we never appear stuck on the boot logo!
  drawSetup("Starting WPA2 setup AP (battery-safe TX)...");

  // Start WPA2 SoftAP at battery-friendly TX power (avoids LiPo brownout spikes)
  WiFi.mode(WIFI_AP);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  WiFi.softAP(CYD_SETUP_AP_SSID, setupApPass.c_str());
  delay(120);
  Serial.printf("[CYD] Setup AP '%s' WPA2 Pass: %s | http://192.168.4.1\n",
                CYD_SETUP_AP_SSID, setupApPass.c_str());

  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());
  WebServer srv(80);
  bool done = false;
  String optionsHtml;

  drawSetup("Portal ready! Tap Solo Mode or join WPA2 AP.");

  auto sendWeb = [&]() {
    if (optionsHtml.isEmpty()) {
      int netCount = WiFi.scanNetworks(false, false, false, 90);
      for (int i = 0; i < netCount && i < 16; i++) {
        String s = WiFi.SSID(i);
        if (s.isEmpty()) continue;
        String esc = htmlEscape(s);
        optionsHtml += "<option value='" + esc + "'>" + esc + " (" + String(WiFi.RSSI(i)) + " dBm)</option>";
      }
      WiFi.scanDelete();
    }
    String passHint = hasSavedPass ? "Leave blank to keep saved password" : "Enter Orbic Wi-Fi password";
    String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<title>RayScout CYD Setup</title><style>body{font-family:system-ui,monospace;background:#070b12;color:#f1f5f9;padding:20px;max-width:460px;margin:auto}"
                  "input,select{width:100%;padding:11px;margin:6px 0 14px;background:#111926;color:#fff;border:1px solid #23364d;border-radius:8px;box-sizing:border-box}"
                  "button{width:100%;padding:13px;background:#0c2d48;color:#38bdf8;border:1px solid #38bdf8;border-radius:8px;font-weight:bold;font-size:15px}</style></head><body>"
                  "<h2 style='color:#38bdf8'>RayScout CYD // Setup</h2><form method='POST' action='/save'>"
                  "<label>Nearby Wi-Fi (tap to auto-fill)</label>"
                  "<select onchange=\"if(this.value)document.getElementById('ssid').value=this.value\"><option value=''>-- Select Orbic / Wi-Fi --</option>" + optionsHtml + "</select>"
                  "<label>Orbic Wi-Fi SSID</label><input id='ssid' name='ssid' value='" + htmlEscape(g_ssid) + "' required>"
                  "<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='' placeholder='" + passHint + "'>"
                  "<label>Orbic Hub URL</label><input name='hub' value='" + htmlEscape(g_hubBase) + "' required>"
                  "<label>Operating Mode</label><select name='mode'>"
                  "<option value='hub'" + String(!g_soloMode ? " selected" : "") + ">Orbic Hub HUD (Cellular + Rayhunter + BLE)</option>"
                  "<option value='solo'" + String(g_soloMode ? " selected" : "") + ">Standalone Solo (Passive Wi-Fi + BLE Radar)</option></select>"
                  "<button type='submit'>Save &amp; Reboot</button></form></body></html>";
    srv.send(200, "text/html", html);
  };

  srv.on("/", HTTP_GET, sendWeb);
  srv.onNotFound(sendWeb);
  srv.on("/save", HTTP_POST, [&]() {
    g_ssid = srv.arg("ssid"); g_ssid.trim();
    String newPass = srv.arg("pass");
    if (!newPass.isEmpty() || !hasSavedPass) g_pass = newPass;
    g_hubBase = srv.arg("hub"); g_hubBase.trim();
    g_soloMode = (srv.arg("mode") == "solo");
    saveConfig();
    srv.send(200, "text/html", "<html><body style='background:#070b12;color:#38bdf8;font-family:monospace;padding:24px'><h2>Saved! Rebooting RayScout CYD...</h2></body></html>");
    done = true;
  });
  srv.begin();

  while (!done) {
    dns.processNextRequest();
    srv.handleClient();
    if (digitalRead(CYD_BOOT_BTN) == LOW) {
      while (digitalRead(CYD_BOOT_BTN) == LOW) delay(15);
      runTouchCalibration();
      drawSetup("Touch calibrated! Tap Solo or connect phone.");
    }
    int tx, ty;
    if (readTouch(tx, ty)) {
      playTone(1200, 18);
      if (ty >= 138 && ty <= 190 && tx < 120) {
        g_soloMode = true;
        saveConfig();
        done = true;
      } else if (ty >= 138 && ty <= 190 && tx >= 120 && tx < 212) {
        runTouchCalibration();
        drawSetup("Touch calibrated! Tap Solo or connect phone.");
      } else if (ty >= 138 && ty <= 190 && tx >= 212) {
        static uint8_t step = 0;
        step = (step + 1) % 4;
        g_rotation   = (step & 1) ? 3 : 1;
        g_invertDisp = (step & 2) ? !CYD_DEFAULT_INVERT : CYD_DEFAULT_INVERT;
        applyDisplaySettings();
        saveConfig();
        drawSetup("Display updated! Tap Solo or connect phone.");
      }
    }
    delay(15);
  }
  delay(450);
  ESP.restart();
}

// ============================================================================
//  Orbic Hub REST Client
// ============================================================================
static bool httpGetJson(const String &path, JsonDocument &doc) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.begin(g_hubBase + path);
  http.setTimeout(2200);
  int code = http.GET();
  if (code != 200) { http.end(); return false; }
  String body = http.getString();
  http.end();
  return deserializeJson(doc, body) == DeserializationError::Ok;
}

static void pushSensorBatchToOrbic() {
  if (WiFi.status() != WL_CONNECTED) return;
  JsonDocument doc;
  doc["node_id"] = g_nodeId; doc["role"] = "ble";
  doc["has_lora"] = false; doc["has_gps"] = false; doc["has_oled"] = true;
  doc["uptime_sec"] = millis() / 1000; doc["deauth_frames"] = 0;

  JsonArray arr = doc["observations"].to<JsonArray>();
  for (const auto &o : g_outBatch) {
    JsonObject obj = arr.add<JsonObject>();
    obj["type"] = o.type; obj["id"] = o.id; obj["name"] = o.name;
    obj["auth_mode"] = o.authMode; obj["channel"] = o.channel;
    obj["frequency"] = o.frequency; obj["rssi"] = o.rssi; obj["source"] = o.source;
    if (!o.mfgId.isEmpty()) obj["mfg_id"] = o.mfgId;
    if (!o.trackerTag.isEmpty()) obj["tracker_tag"] = o.trackerTag;
    if (!o.ridHex.isEmpty()) obj["rid_hex"] = o.ridHex;
  }
  String payload; serializeJson(doc, payload);
  HTTPClient http;
  http.begin(g_hubBase + "/api/v1/ingest");
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(2400);
  int code = http.POST(payload);
  if (code >= 200 && code < 300) g_outBatch.clear();
  http.end();
}

static void pollOrbicHub() {
  JsonDocument doc;
  if (!httpGetJson("/api/v1/status", doc)) { g_st.online = false; g_dirty = true; return; }
  g_st.online       = true;
  g_st.wifi         = doc["stats"]["wifi"] | 0;
  g_st.cell         = doc["stats"]["cell"] | 0;
  g_st.ble          = doc["stats"]["ble"] | 0;
  g_st.probe        = doc["stats"]["probe"] | 0;
  g_st.lora         = doc["stats"]["lora"] | 0;
  g_st.totalObs     = doc["stats"]["total_obs"] | 0;
  g_st.alertsOpen   = doc["stats"]["alerts_open"] | 0;
  g_st.driveMi      = doc["drive"]["distance_mi"] | 0.0f;
  g_st.netPerMin    = doc["drive"]["networks_per_min"] | 0.0f;
  g_st.uptimeS      = doc["uptime_s"] | 0;
  g_st.rhReachable  = doc["rayhunter"]["reachable"] | false;
  g_st.rhRec        = doc["rayhunter"]["active_recording"] | false;
  g_st.rhHigh       = doc["rayhunter"]["high_warnings"] | 0;
  g_st.rhWarns      = doc["rayhunter"]["warning_count"] | 0;
  g_st.rhBatt       = doc["rayhunter"]["battery_level"] | -1;
  g_st.rhLatestWarn = String(doc["rayhunter"]["latest_warning"] | "");
  int xc = 0;
  for (JsonObject c : doc["companions"].as<JsonArray>()) if (c["connected"] | false) xc++;
  g_st.xiaoCount = xc;

  // Trigger speaker chime if a new alert or Stingray warning arrives
  if (g_st.rhHigh > g_prevRhHigh) playAlertChime(true);
  else if (g_st.alertsOpen > g_prevAlertCount) playAlertChime(false);
  g_prevRhHigh = g_st.rhHigh;
  g_prevAlertCount = g_st.alertsOpen;

  if (g_scr == SCR_HOME || g_scr == SCR_ALERTS) {
    JsonDocument ad;
    if (httpGetJson("/api/v1/alerts?limit=14", ad)) {
      g_alerts.clear();
      for (JsonObject a : ad.as<JsonArray>()) {
        if (g_alerts.size() >= 14) break;
        AlertRow r; r.id = String(a["id"]|""); r.sev = String(a["severity"]|"info");
        r.title = String(a["title"]|""); r.detail = String(a["detail"]|""); r.devId = String(a["device_id"]|"");
        g_alerts.push_back(r);
      }
    }
  }
  if (g_scr == SCR_HOME || g_scr == SCR_NODES) {
    JsonDocument td;
    if (httpGetJson("/api/v1/trackers", td)) {
      g_trackers.clear();
      for (JsonObject t : td.as<JsonArray>()) {
        if (g_trackers.size() >= 16) break;
        TrackerRow r; r.id = String(t["id"]|""); r.kind = String(t["kind"]|"Tracker");
        r.trend = String(t["trend"]|"steady"); r.rssi = t["rssi"]|-90; r.best = t["best_rssi"]|-90; r.durS = t["duration_s"]|0;
        g_trackers.push_back(r);
      }
    }
  }
  if (g_scr == SCR_RADAR || g_scr == SCR_NODES || (g_scr == SCR_SPECTRUM && g_huntId.isEmpty())) {
    JsonDocument od;
    if (httpGetJson("/api/v1/observations?limit=35", od)) {
      g_dots.clear();
      int peakRssi = -102;
      for (JsonObject o : od.as<JsonArray>()) {
        RadarDot d; d.id = String(o["id"]|""); d.name = String(o["name"]|""); d.type = String(o["type"]|"WIFI");
        d.rssi = o["rssi"]|-90; d.drone = !o["remote_id"].isNull();
        if (d.rssi > peakRssi) peakRssi = d.rssi;
        g_dots.push_back(d);
      }
      if (g_huntId.isEmpty()) pushWaterfallSample(peakRssi);
    }
  }
  if (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty()) {
    JsonDocument hd;
    if (httpGetJson("/api/v1/hunt?id=" + g_huntId, hd)) {
      g_huntRssi  = hd["observation"]["rssi"] | -95;
      g_huntBest  = hd["observation"]["best_rssi"] | g_huntRssi;
      g_huntSeen  = hd["observation"]["seen_count"] | 0;
      g_huntName  = String(hd["observation"]["name"] | g_huntId);
      g_huntTrend = String(hd["trend"] | "steady");
      pushWaterfallSample(g_huntRssi);
    }
  }
  g_dirty = true;
}

// ============================================================================
//  RayScout OS UI Chrome & 6 Screens (320x240 Landscape)
// ============================================================================
static void drawRailIcon(int idx, int cx, int cy, uint16_t col) {
  switch (idx) {
    case 0:
      g_canvas.drawLine(cx - 8, cy, cx, cy - 8, col);
      g_canvas.drawLine(cx, cy - 8, cx + 8, cy, col);
      g_canvas.drawRect(cx - 6, cy, 12, 8, col);
      g_canvas.drawRect(cx - 2, cy + 3, 4, 5, col);
      break;
    case 1:
      g_canvas.drawRoundRect(cx - 7, cy - 7, 14, 12, 3, col);
      g_canvas.drawFastVLine(cx, cy - 4, 4, col);
      g_canvas.fillCircle(cx, cy + 2, 1, col);
      break;
    case 2:
      g_canvas.drawCircle(cx - 4, cy - 3, 3, col);
      g_canvas.drawCircle(cx + 4, cy - 2, 2, col);
      g_canvas.drawRoundRect(cx - 8, cy + 2, 8, 5, 2, col);
      g_canvas.drawRoundRect(cx + 1, cy + 2, 7, 5, 2, col);
      break;
    case 3:
      g_canvas.drawLine(cx - 9, cy, cx - 5, cy, col);
      g_canvas.drawLine(cx - 5, cy, cx - 2, cy - 7, col);
      g_canvas.drawLine(cx - 2, cy - 7, cx + 2, cy + 7, col);
      g_canvas.drawLine(cx + 2, cy + 7, cx + 5, cy - 2, col);
      g_canvas.drawLine(cx + 5, cy - 2, cx + 9, cy, col);
      break;
    case 4:
      g_canvas.drawCircle(cx, cy, 7, col);
      g_canvas.drawCircle(cx, cy, 2, col);
      g_canvas.drawFastHLine(cx - 10, cy, 4, col);
      g_canvas.drawFastHLine(cx + 7, cy, 4, col);
      g_canvas.drawFastVLine(cx, cy - 10, 4, col);
      g_canvas.drawFastVLine(cx, cy + 7, 4, col);
      break;
    case 5:
      g_canvas.drawCircle(cx, cy, 5, col);
      g_canvas.drawCircle(cx, cy, 2, col);
      for (int a = 0; a < 8; a++) {
        float r = a * 0.7854f;
        g_canvas.drawLine(cx + cosf(r) * 6, cy + sinf(r) * 6, cx + cosf(r) * 8, cy + sinf(r) * 8, col);
      }
      break;
  }
}

static void drawChrome() {
  g_canvas.fillRect(0, 0, RAIL_W, 240, C_RAIL);
  g_canvas.drawFastVLine(RAIL_W - 1, 0, 240, C_BORDER);

  for (int i = 0; i < 6; i++) {
    int y = i * 40;
    bool act = ((int)g_scr == i);
    if (act) {
      g_canvas.fillRect(0, y + 4, 3, 32, C_TEAL);
      g_canvas.fillRoundRect(6, y + 4, 30, 32, 7, C_TEAL_BG);
    }
    drawRailIcon(i, 21, y + 20, act ? C_TEAL : C_MUTED);

    if (i == 1 && g_st.alertsOpen > 0) {
      g_canvas.fillRoundRect(25, y + 3, 15, 12, 6, C_CORAL);
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEXT, C_CORAL); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString(g_st.alertsOpen > 99 ? "99" : String(g_st.alertsOpen), 32, y + 9);
      g_canvas.setTextDatum(TL_DATUM);
    }
    if (i == 2 && !g_trackers.empty()) {
      g_canvas.fillRoundRect(24, y + 3, 16, 12, 6, C_PINK);
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_BG, C_PINK); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString("+" + String(g_trackers.size()), 32, y + 9);
      g_canvas.setTextDatum(TL_DATUM);
    }
  }

  g_canvas.fillRect(RAIL_W, 0, 320 - RAIL_W, TOP_H, C_RAIL);
  g_canvas.drawFastHLine(RAIL_W, TOP_H - 1, 320 - RAIL_W, C_BORDER);

  const char *titles[6] = {"RayScout-CYD", "Alerts", "Nodes & Trackers", "Spectrum & Hunt", "RF Radar", "Quick Panel"};
  g_canvas.pushImage(RAIL_W + 5, 3, RAYSCOUT_OWL_ICON_SIZE, RAYSCOUT_OWL_ICON_SIZE, (const uint16_t *)RAYSCOUT_OWL_ICON_565);
  g_canvas.setFont(&fonts::Font2);
  g_canvas.setTextColor(g_scr == SCR_HOME ? C_TEAL : C_TEXT, C_RAIL);
  g_canvas.setCursor(RAIL_W + 27, 4);
  g_canvas.print(titles[(int)g_scr]);

  int rx = 314;
  int cydBat = readCydBatteryPct();
  int showBat = (cydBat >= 0) ? cydBat : (g_st.online ? g_st.rhBatt : -1);
  g_canvas.drawRoundRect(rx - 22, 6, 20, 11, 2, C_MUTED);
  g_canvas.fillRect(rx - 2, 9, 2, 5, C_MUTED);
  int fillW = (showBat >= 0) ? max(2, 16 * showBat / 100) : 10;
  uint16_t batCol = (showBat >= 0 && showBat < 25) ? C_CORAL : (cydBat >= 0 ? C_GREEN : C_TEAL);
  g_canvas.fillRect(rx - 20, 8, fillW, 7, batCol);
  rx -= 26;

  g_canvas.setFont(&fonts::Font0);
  g_canvas.setTextDatum(MR_DATUM);
  g_canvas.setTextColor(cydBat >= 0 ? C_GREEN : C_TEXT, C_RAIL);
  g_canvas.drawString(cydBat >= 0 ? ("C" + String(cydBat) + "%") : (showBat >= 0 ? ("O" + String(showBat) + "%") : "BAT"), rx, 11);
  rx -= 30;

  g_canvas.setTextColor(g_soloMode ? C_BLUE : (g_st.online ? C_GREEN : C_AMBER), C_RAIL);
  g_canvas.drawString(g_soloMode ? "SOLO" : (g_st.online ? "HUB" : "OFF"), rx, 11);
  g_canvas.setTextDatum(TL_DATUM);
}

static void drawHomeScreen() {
  int x0 = RAIL_W + 6, w = 320 - x0 - 6;

  uint16_t rhCol = g_st.rhHigh > 0 ? C_CORAL : (g_st.rhWarns > 0 ? C_AMBER : (g_soloMode ? C_BLUE : (g_st.online ? C_GREEN : C_MUTED)));
  g_canvas.setFont(&fonts::Font4);
  g_canvas.setTextColor(rhCol, C_BG);
  g_canvas.setCursor(x0 + 2, TOP_H + 4);
  if (g_soloMode) g_canvas.print(g_st.alertsOpen > 0 ? ("ALERT " + String(g_st.alertsOpen)) : "SOLO SCAN");
  else if (!g_st.online) g_canvas.print("OFFLINE");
  else if (g_st.rhHigh > 0) g_canvas.print("HIGH ALERT");
  else if (g_st.rhWarns > 0) g_canvas.print("WARN " + String(g_st.rhWarns));
  else g_canvas.print("ALL CLEAR");

  g_canvas.setFont(&fonts::Font0);
  g_canvas.setTextDatum(TR_DATUM);
  g_canvas.setTextColor(C_TEXT, C_BG);
  g_canvas.drawString(g_soloMode ? CYD_BOARD_LABEL : (g_st.rhRec ? "RAYHUNTER REC" : "RAYHUNTER"), 314, TOP_H + 6);
  g_canvas.setTextColor(C_MUTED, C_BG);
  if (g_soloMode) g_canvas.drawString("Passive RF HUD", 314, TOP_H + 18);
  else g_canvas.drawString(String(g_st.driveMi, 1) + "mi  " + String(g_st.netPerMin, 0) + "/m", 314, TOP_H + 18);
  g_canvas.setTextDatum(TL_DATUM);

  g_canvas.setFont(&fonts::Font0);
  g_canvas.setTextColor(C_MUTED, C_BG);
  g_canvas.setCursor(x0 + 2, TOP_H + 31);
  int cMv = readCydBatteryMv();
  int cPct = readCydBatteryPct();
  String cStr = (cPct >= 0) ? ("CYD:" + String(cPct) + "%(" + String(cMv / 1000.0f, 1) + "V)") : "CYD:PWR";
  if (g_soloMode) g_canvas.printf("%s  W:%d B:%d  %ldm", cStr.c_str(), g_st.wifi, g_st.ble, g_st.uptimeS / 60);
  else g_canvas.printf("%s  ORB:%d%%  Up:%ldm", cStr.c_str(), g_st.rhBatt >= 0 ? g_st.rhBatt : 0, g_st.uptimeS / 60);

  int cw = (w - 10) / 3;
  int ch = 82;
  int r1y = TOP_H + 44;
  int r2y = r1y + ch + 6;

  auto cardBox = [&](int col, int row, const char *hdr, uint16_t hdrCol) -> int {
    int cx = x0 + col * (cw + 5);
    int cy = (row == 0) ? r1y : r2y;
    g_canvas.fillRoundRect(cx, cy, cw, ch, 8, C_CARD);
    g_canvas.drawRoundRect(cx, cy, cw, ch, 8, C_BORDER);
    g_canvas.fillCircle(cx + 9, cy + 10, 3, hdrCol);
    g_canvas.setFont(&fonts::Font0);
    g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + 16, cy + 7);
    g_canvas.print(hdr);
    return cx;
  };

  // Card 1: CELL / RAYHUNTER
  {
    int cx = cardBox(0, 0, "CELL", g_st.rhHigh > 0 ? C_CORAL : C_GREEN);
    g_canvas.setFont(&fonts::Font4); g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + 7, r1y + 22);
    g_canvas.print(g_soloMode ? "--" : String(g_st.cell));
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + 7, r1y + 50);
    g_canvas.print(g_soloMode ? "Need Orbic" : (g_st.rhReachable ? "RH Online" : "RH Wait"));
    g_canvas.setTextColor(g_st.rhHigh > 0 ? C_CORAL : C_GREEN, C_CARD);
    g_canvas.setCursor(cx + 7, r1y + 62);
    g_canvas.printf("Hi:%d W:%d", g_st.rhHigh, g_st.rhWarns);
  }
  // Card 2: ALERTS
  {
    int cx = cardBox(1, 0, "ALERTS", C_BLUE);
    if (g_st.alertsOpen > 0) {
      g_canvas.fillRoundRect(cx + cw - 22, r1y + 5, 17, 13, 6, C_CORAL);
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEXT, C_CORAL); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString(String(min(99, g_st.alertsOpen)), cx + cw - 13, r1y + 11);
      g_canvas.setTextDatum(TL_DATUM);
    }
    g_canvas.setFont(&fonts::Font0);
    if (!g_alerts.empty()) {
      g_canvas.setTextColor(C_TEAL, C_CARD); g_canvas.setCursor(cx + 7, r1y + 24); g_canvas.print(g_alerts[0].title.substring(0, 12));
      g_canvas.setTextColor(C_MUTED, C_CARD); g_canvas.setCursor(cx + 7, r1y + 36); g_canvas.print(g_alerts[0].detail.substring(0, 12));
      if (g_alerts.size() > 1) {
        g_canvas.setTextColor(C_AMBER, C_CARD); g_canvas.setCursor(cx + 7, r1y + 52); g_canvas.print(g_alerts[1].title.substring(0, 12));
      }
    } else {
      g_canvas.setTextColor(C_GREEN, C_CARD); g_canvas.setCursor(cx + 7, r1y + 34); g_canvas.print("No threats");
    }
  }
  // Card 3: NODES
  {
    int cx = cardBox(2, 0, "NODES", C_PINK);
    g_canvas.setFont(&fonts::Font4); g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + 7, r1y + 22);
    g_canvas.print(g_st.totalObs);
    g_canvas.setFont(&fonts::Font0);
    g_canvas.setTextColor(C_MUTED, C_CARD); g_canvas.setCursor(cx + 7, r1y + 50);
    g_canvas.printf("W:%d B:%d", g_st.wifi, g_st.ble);
    g_canvas.setTextColor(C_PINK, C_CARD); g_canvas.setCursor(cx + 7, r1y + 62);
    g_canvas.printf("Trackers: %u", (unsigned)g_trackers.size());
  }
  // Card 4: RADAR
  {
    int cx = cardBox(0, 1, "RADAR", C_GREEN);
    int rcx = cx + cw / 2, rcy = r2y + 46;
    g_canvas.drawCircle(rcx, rcy, 22, C_BORDER);
    g_canvas.drawCircle(rcx, rcy, 12, C_BORDER);
    g_canvas.fillCircle(rcx, rcy, 3, C_TEAL);
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEAL, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 68);
    g_canvas.printf("%u live", (unsigned)g_dots.size());
  }
  // Card 5: SPECTRUM
  {
    int cx = cardBox(1, 1, "SIGNAL", C_AMBER);
    int pk = g_specTrace.empty() ? -95 : g_specTrace.back();
    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 24);
    g_canvas.printf("%d dBm", pk);
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 46);
    g_canvas.print(g_huntId.isEmpty() ? "Tap to open" : "Hunt active");
    g_canvas.drawLine(cx + 8, r2y + 68, cx + 28, r2y + 60, C_TEAL);
    g_canvas.drawLine(cx + 28, r2y + 60, cx + 52, r2y + 66, C_TEAL);
    g_canvas.drawLine(cx + 52, r2y + 66, cx + cw - 8, r2y + 56, C_GREEN);
  }
  // Card 6: LINK / SETUP
  {
    int cx = cardBox(2, 1, "LINK", C_TEAL);
    g_canvas.setFont(&fonts::Font0);
    g_canvas.setTextColor(C_TEXT, C_CARD); g_canvas.setCursor(cx + 7, r2y + 26);
    g_canvas.print(g_soloMode ? "Standalone" : g_ssid.substring(0, 12));
    g_canvas.setTextColor(g_soloMode ? C_BLUE : (g_st.online ? C_GREEN : C_AMBER), C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 42);
    g_canvas.print(g_soloMode ? "Solo Passive" : (g_st.online ? "Hub linked" : "Tap Setup"));
    g_canvas.setTextColor(C_TEAL, C_CARD); g_canvas.setCursor(cx + 7, r2y + 58);
    g_canvas.printf("LED:%s A:%s", g_ledEnabled ? "ON" : "--", g_audioEnabled ? "ON" : "--");
  }
}

static void drawMiniScrollBar(int x, int yTop, int trackH, int scrollIdx, int visCnt, int totalCnt) {
  if (totalCnt <= visCnt || trackH < 16) return;
  g_canvas.fillRoundRect(x, yTop, 4, trackH, 2, C_CARD_HI);
  int thumbH = max(14, trackH * visCnt / totalCnt);
  int maxScr = max(1, totalCnt - visCnt);
  int thumbY = yTop + (trackH - thumbH) * constrain(scrollIdx, 0, maxScr) / maxScr;
  g_canvas.fillRoundRect(x, thumbY, 4, thumbH, 2, C_TEAL);
}

static void drawMiniScrollFooter(int scrollIdx, int visCnt, int totalCnt) {
  int x0 = RAIL_W + 6, w = 320 - x0 - 6;
  int by = 214, bh = 22;
  g_canvas.fillRoundRect(x0, by, w, bh, 5, C_RAIL);
  g_canvas.drawRoundRect(x0, by, w, bh, 5, C_BORDER);

  int first = totalCnt > 0 ? (scrollIdx + 1) : 0;
  int last  = min(totalCnt, scrollIdx + visCnt);
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_RAIL);
  g_canvas.setCursor(x0 + 6, by + 7);
  g_canvas.printf("%d-%d / %d  Tap item", first, last, totalCnt);

  bool canUp = (scrollIdx > 0), canDn = (scrollIdx + visCnt < totalCnt);
  int bw = 48, dnX = x0 + w - bw - 3, upX = dnX - bw - 4;
  g_canvas.fillRoundRect(upX, by + 2, bw, bh - 4, 4, canUp ? C_TEAL_BG : C_CARD);
  g_canvas.drawRoundRect(upX, by + 2, bw, bh - 4, 4, canUp ? C_TEAL : C_BORDER);
  g_canvas.setTextDatum(MC_DATUM); g_canvas.setTextColor(canUp ? C_TEXT : C_DIM);
  g_canvas.drawString("UP ^", upX + bw / 2, by + bh / 2);

  g_canvas.fillRoundRect(dnX, by + 2, bw, bh - 4, 4, canDn ? C_TEAL_BG : C_CARD);
  g_canvas.drawRoundRect(dnX, by + 2, bw, bh - 4, 4, canDn ? C_TEAL : C_BORDER);
  g_canvas.setTextColor(canDn ? C_TEXT : C_DIM);
  g_canvas.drawString("DN v", dnX + bw / 2, by + bh / 2);
  g_canvas.setTextDatum(TL_DATUM);
}

static void drawAlertsScreen() {
  int x0 = RAIL_W + 6, w = 320 - x0 - 12;
  const int visCnt = 4;
  int total = (int)g_alerts.size();
  int maxScr = max(0, total - visCnt);
  g_alertsScroll = constrain(g_alertsScroll, 0, maxScr);
  if (g_alerts.empty()) {
    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_GREEN, C_BG);
    g_canvas.setCursor(x0 + 40, 118); g_canvas.print("All clear - 0 alerts");
    return;
  }
  int y = TOP_H + 5;
  for (int i = g_alertsScroll; i < total && (i - g_alertsScroll) < visCnt; i++) {
    const auto &a = g_alerts[i];
    bool sel = (i == g_selIdx);
    uint16_t badgeCol = a.sev == "high" ? C_CORAL : (a.sev == "warn" ? C_AMBER : C_BLUE);
    g_canvas.fillRoundRect(x0, y, w, 40, 7, sel ? C_CARD_HI : C_CARD);
    g_canvas.drawRoundRect(x0, y, w, 40, 7, sel ? C_TEAL : C_BORDER);
    g_canvas.fillCircle(x0 + 16, y + 20, 11, badgeCol);
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_BG, badgeCol); g_canvas.setTextDatum(MC_DATUM);
    g_canvas.drawString(a.sev == "high" ? "HI" : (a.sev == "warn" ? "WN" : "IN"), x0 + 16, y + 20);
    g_canvas.setTextDatum(TL_DATUM);

    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, sel ? C_CARD_HI : C_CARD);
    g_canvas.setCursor(x0 + 33, y + 4); g_canvas.print(a.title.substring(0, 25));
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, sel ? C_CARD_HI : C_CARD);
    g_canvas.setCursor(x0 + 33, y + 25); g_canvas.print(a.detail.substring(0, 35));
    y += 43;
  }
  drawMiniScrollBar(x0 + w + 2, TOP_H + 5, 170, g_alertsScroll, visCnt, total);
  drawMiniScrollFooter(g_alertsScroll, visCnt, total);
}

static void drawNodesScreen() {
  int x0 = RAIL_W + 6, fullW = 320 - x0 - 6, w = fullW - 6;
  g_canvas.fillRoundRect(x0, TOP_H + 4, fullW, 22, 6, C_CARD);
  g_canvas.drawRoundRect(x0, TOP_H + 4, fullW, 22, 6, C_BORDER);
  int hw = fullW / 2;
  g_canvas.fillRoundRect(x0 + 2 + g_nodeTab * hw, TOP_H + 6, hw - 4, 18, 5, C_TEAL_BG);
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextDatum(MC_DATUM);
  g_canvas.setTextColor(g_nodeTab == 0 ? C_TEAL : C_MUTED); g_canvas.drawString("BLE Trackers (" + String(g_trackers.size()) + ")", x0 + hw / 2, TOP_H + 15);
  g_canvas.setTextColor(g_nodeTab == 1 ? C_TEAL : C_MUTED); g_canvas.drawString("Live RF (" + String(g_dots.size()) + ")", x0 + hw + hw / 2, TOP_H + 15);
  g_canvas.setTextDatum(TL_DATUM);

  const int visCnt = 4;
  int total = (g_nodeTab == 0) ? (int)g_trackers.size() : (int)g_dots.size();
  int maxScr = max(0, total - visCnt);
  g_nodesScroll = constrain(g_nodesScroll, 0, maxScr);

  int y = TOP_H + 30;
  if (g_nodeTab == 0) {
    if (g_trackers.empty()) {
      g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_MUTED, C_BG);
      g_canvas.setCursor(x0 + 18, 118); g_canvas.print("No AirTag/Tile detected");
      drawMiniScrollFooter(0, visCnt, 0);
      return;
    }
    for (int i = g_nodesScroll; i < total && (i - g_nodesScroll) < visCnt; i++) {
      const auto &t = g_trackers[i];
      bool sel = (i == g_selIdx);
      uint16_t tc = t.trend == "closer" ? C_CORAL : (t.trend == "away" ? C_GREEN : C_TEAL);
      g_canvas.fillRoundRect(x0, y, w, 35, 6, sel ? C_CARD_HI : C_CARD);
      g_canvas.drawRoundRect(x0, y, w, 35, 6, sel ? C_TEAL : C_BORDER);
      g_canvas.fillCircle(x0 + 11, y + 17, 4, tc);
      g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, sel ? C_CARD_HI : C_CARD);
      g_canvas.setCursor(x0 + 21, y + 3); g_canvas.print(t.kind.substring(0, 14));
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, sel ? C_CARD_HI : C_CARD);
      g_canvas.setCursor(x0 + 21, y + 22); g_canvas.print(t.id);
      g_canvas.setTextDatum(MR_DATUM); g_canvas.setTextColor(tc, sel ? C_CARD_HI : C_CARD);
      g_canvas.drawString(String(t.rssi) + "dBm " + t.trend, x0 + w - 6, y + 17);
      g_canvas.setTextDatum(TL_DATUM);
      y += 38;
    }
  } else {
    for (int i = g_nodesScroll; i < total && (i - g_nodesScroll) < visCnt; i++) {
      const auto &d = g_dots[i];
      bool sel = (i == g_selIdx);
      uint16_t col = d.drone ? C_ORANGE : (d.type == "BLE" ? C_PINK : (d.type == "LTE" ? C_GREEN : C_BLUE));
      g_canvas.fillRoundRect(x0, y, w, 35, 6, sel ? C_CARD_HI : C_CARD);
      g_canvas.drawRoundRect(x0, y, w, 35, 6, sel ? C_TEAL : C_BORDER);
      g_canvas.fillCircle(x0 + 11, y + 17, 4, col);
      g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, sel ? C_CARD_HI : C_CARD);
      g_canvas.setCursor(x0 + 21, y + 3); g_canvas.print((d.name.length() ? d.name : d.id).substring(0, 17));
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, sel ? C_CARD_HI : C_CARD);
      g_canvas.setCursor(x0 + 21, y + 22); g_canvas.print(d.type + " " + d.id);
      g_canvas.setTextDatum(MR_DATUM); g_canvas.setTextColor(C_TEAL, sel ? C_CARD_HI : C_CARD);
      g_canvas.drawString(String(d.rssi) + " dBm", x0 + w - 6, y + 17);
      g_canvas.setTextDatum(TL_DATUM);
      y += 38;
    }
  }
  drawMiniScrollBar(x0 + w + 2, TOP_H + 30, 150, g_nodesScroll, visCnt, total);
  drawMiniScrollFooter(g_nodesScroll, visCnt, total);
}

static void drawSpectrumScreen() {
  int x0 = RAIL_W + 6, w = 320 - x0 - 6;
  int mw = (w - 9) / 4;
  int my = TOP_H + 5;
  int nowVal = g_specTrace.empty() ? -98 : g_specTrace.back();
  int bestVal = g_huntId.isEmpty() ? nowVal : g_huntBest;
  struct MBox { const char *k; String v; uint16_t c; };
  MBox mb[4] = {
    {"NOW",   String(nowVal), C_TEXT},
    {"PEAK",  String(bestVal), C_AMBER},
    {"TREND", g_huntId.isEmpty() ? "LIVE" : g_huntTrend.substring(0, 5), g_huntTrend == "closer" ? C_CORAL : C_TEAL},
    {"MODE",  g_huntId.isEmpty() ? "BAND" : "HUNT", C_GREEN}
  };
  for (int i = 0; i < 4; i++) {
    int bx = x0 + i * (mw + 3);
    g_canvas.fillRoundRect(bx, my, mw, 32, 5, C_CARD);
    g_canvas.drawRoundRect(bx, my, mw, 32, 5, C_BORDER);
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextDatum(TC_DATUM);
    g_canvas.setTextColor(C_MUTED, C_CARD); g_canvas.drawString(mb[i].k, bx + mw / 2, my + 4);
    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(mb[i].c, C_CARD);
    g_canvas.drawString(mb[i].v, bx + mw / 2, my + 14);
  }
  g_canvas.setTextDatum(TL_DATUM);

  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEAL, C_BG); g_canvas.setCursor(x0 + 2, my + 36);
  g_canvas.print(g_huntId.isEmpty() ? "Live Peak RF (Tap a Node to Geiger Hunt)" : ("HUNT: " + g_huntName + " [Tap to clear]").substring(0, 44));

  int gy = my + 48, gh = 72;
  g_canvas.fillRoundRect(x0, gy, w, gh, 6, C_BG);
  g_canvas.drawRoundRect(x0, gy, w, gh, 6, C_BORDER);
  for (int x = x0 + 4; x < x0 + w - 4; x += 6) g_canvas.drawFastHLine(x, gy + 18, 3, C_AMBER);
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_DIM, C_BG);
  g_canvas.setCursor(x0 + 4, gy + 6);  g_canvas.print("-45");
  g_canvas.setCursor(x0 + 4, gy + 32); g_canvas.print("-70");
  g_canvas.setCursor(x0 + 4, gy + 58); g_canvas.print("-95");

  for (size_t i = 1; i < g_specTrace.size(); i++) {
    int x1 = x0 + 24 + (int)((i - 1) * (w - 28) / max(1, WF_COLS - 1));
    int x2 = x0 + 24 + (int)(i * (w - 28) / max(1, WF_COLS - 1));
    int y1 = gy + gh - 4 - constrain((g_specTrace[i - 1] + 105) * (gh - 8) / 65, 2, gh - 8);
    int y2 = gy + gh - 4 - constrain((g_specTrace[i] + 105) * (gh - 8) / 65, 2, gh - 8);
    g_canvas.drawLine(x1, y1, x2, y2, C_TEAL);
  }

  int wy = gy + gh + 5, wh = 234 - wy;
  g_canvas.fillRoundRect(x0, wy, w, wh, 6, C_BG);
  g_canvas.drawRoundRect(x0, wy, w, wh, 6, C_BORDER);
  int cellW = max(2, (w - 6) / WF_COLS);
  int cellH = max(2, (wh - 6) / WF_ROWS);
  for (int r = 0; r < WF_ROWS && (wy + 3 + r * cellH) < (wy + wh - 3); r++) {
    for (int c = 0; c < WF_COLS; c++) {
      uint8_t v = g_waterfall[r][c];
      if (v >= 35) g_canvas.fillRect(x0 + 3 + c * cellW, wy + 3 + r * cellH, cellW, cellH, heatColor(v));
    }
  }
}

static void drawRadarScreen() {
  int x0 = RAIL_W + 6, w = 320 - x0 - 6;
  int cx = x0 + w / 2, cy = TOP_H + (240 - TOP_H) / 2;
  int maxR = 88;

  for (int i = 1; i <= 3; i++) g_canvas.drawCircle(cx, cy, maxR * i / 3, C_BORDER);
  g_canvas.drawFastHLine(cx - maxR, cy, maxR * 2, C_BORDER);
  g_canvas.drawFastVLine(cx, cy - maxR, maxR * 2, C_BORDER);
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEAL, C_BG);
  g_canvas.setCursor(cx - 3, cy - maxR - 10); g_canvas.print("N");

  for (const auto &d : g_dots) {
    int r = constrain(d.rssi, -100, -30);
    int dist = max(10, (int)(((float)(r + 30) / -70.0f) * maxR));
    float ang = ((hashStr(d.id) % 3600) / 3600.0f) * 6.28318f;
    uint16_t col = d.drone ? C_ORANGE : (d.type == "BLE" ? C_PINK : (d.type == "LTE" ? C_GREEN : C_BLUE));
    g_canvas.fillCircle(cx + (int)(cosf(ang) * dist), cy + (int)(sinf(ang) * dist), d.drone ? 5 : 3, col);
  }
  g_canvas.fillCircle(cx, cy, 4, C_TEAL);
  g_canvas.fillCircle(cx, cy, 2, C_TEXT);

  g_canvas.fillRoundRect(x0 + 4, 214, 114, 20, 10, C_CARD);
  g_canvas.drawRoundRect(x0 + 4, 214, 114, 20, 10, C_BORDER);
  g_canvas.setTextColor(C_TEXT, C_CARD); g_canvas.setCursor(x0 + 14, 220);
  g_canvas.printf("%u signals live", (unsigned)g_dots.size());
}

static void drawQuickPanelScreen() {
  int x0 = RAIL_W + 8, w = 320 - x0 - 8;
  g_canvas.fillRoundRect(x0 - 2, TOP_H + 4, w + 4, 232 - TOP_H, 10, C_RAIL);
  g_canvas.drawRoundRect(x0 - 2, TOP_H + 4, w + 4, 232 - TOP_H, 10, C_BORDER);

  struct QTile { const char *name; const char *sub; bool on; };
  QTile tiles[4] = {
    {"Wi-Fi",  g_st.online ? "Linked" : "Setup",  g_st.online && !g_soloMode},
    {"LED",    g_ledEnabled ? "Beacon" : "Off",   g_ledEnabled},
    {"Audio",  g_audioEnabled ? "Chime" : "Mute", g_audioEnabled},
    {"Mode",   g_soloMode ? "Solo" : "Orbic",     g_soloMode}
  };
  int tw = (w - 15) / 4, th = 54, ty = TOP_H + 12;
  for (int i = 0; i < 4; i++) {
    int tx = x0 + 3 + i * (tw + 3);
    uint16_t bg = tiles[i].on ? C_TEAL_BG : C_CARD;
    g_canvas.fillRoundRect(tx, ty, tw, th, 8, bg);
    g_canvas.drawRoundRect(tx, ty, tw, th, 8, tiles[i].on ? C_TEAL : C_BORDER);
    g_canvas.fillCircle(tx + 12, ty + 14, 4, tiles[i].on ? C_TEAL : C_MUTED);
    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, bg); g_canvas.setCursor(tx + 6, ty + 24);
    g_canvas.print(tiles[i].name);
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(tiles[i].on ? C_TEAL : C_MUTED, bg); g_canvas.setCursor(tx + 6, ty + 41);
    g_canvas.print(tiles[i].sub);
  }

  // Brightness touch slider
  int sy = ty + 72;
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_RAIL); g_canvas.setCursor(x0 + 6, sy); g_canvas.print("DISP");
  int sx = x0 + 46, sw = w - 88;
  g_canvas.fillRoundRect(sx, sy + 1, sw, 6, 3, C_CARD_HI);
  int fw = max(6, sw * g_brightness / 100);
  g_canvas.fillRoundRect(sx, sy + 1, fw, 6, 3, C_TEAL);
  g_canvas.fillCircle(sx + fw, sy + 4, 7, C_TEXT);
  g_canvas.setTextDatum(MR_DATUM); g_canvas.setTextColor(C_TEXT, C_RAIL);
  g_canvas.drawString(String(g_brightness) + "%", x0 + w - 4, sy + 4);
  g_canvas.setTextDatum(TL_DATUM);

  // Display & Touch Calibration Row: Flip 180 | Invert | Cal Touch | Wi-Fi AP
  int by = ty + 102, bw = (w - 15) / 4;
  const char *btns[4] = {"Flip", g_invertDisp ? "Inv:ON" : "Inv:OF", "Calib", "Wi-Fi"};
  uint16_t bcols[4] = {C_BLUE, C_AMBER, C_GREEN, C_TEAL};
  for (int i = 0; i < 4; i++) {
    int bx = x0 + 3 + i * (bw + 3);
    g_canvas.fillRoundRect(bx, by, bw, 30, 6, C_CARD);
    g_canvas.drawRoundRect(bx, by, bw, 30, 6, bcols[i]);
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextDatum(MC_DATUM); g_canvas.setTextColor(bcols[i], C_CARD);
    g_canvas.drawString(btns[i], bx + bw / 2, by + 15);
  }
  g_canvas.setTextDatum(TL_DATUM);

  g_canvas.drawFastHLine(x0 + 4, 198, w - 8, C_BORDER);
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_RAIL);
  g_canvas.setCursor(x0 + 6, 206);
  int qMv = readCydBatteryMv(), qPct = readCydBatteryPct();
  if (qPct >= 0) g_canvas.printf("CYD Batt: %d%% (%.2fV) | %s", qPct, qMv / 1000.0f, CYD_BOARD_LABEL);
  else g_canvas.printf("CYD PWR: No ADC (IO35) | %s", CYD_BOARD_LABEL);
  g_canvas.setTextColor(C_TEAL, C_RAIL); g_canvas.setCursor(x0 + 6, 219);
  g_canvas.printf("Orbic:%d%%  Heap:%uKB  Hub:%s", g_st.rhBatt >= 0 ? g_st.rhBatt : 0, (unsigned)(ESP.getFreeHeap() / 1024), g_soloMode ? "Solo" : (g_st.online ? "OK" : "Wait"));
}

static void renderAll() {
  if (g_canvasReady) {
    g_canvas.fillRect(RAIL_W, TOP_H, 320 - RAIL_W, 240 - TOP_H, C_BG);
    drawChrome();
    switch (g_scr) {
      case SCR_HOME:     drawHomeScreen(); break;
      case SCR_ALERTS:   drawAlertsScreen(); break;
      case SCR_NODES:    drawNodesScreen(); break;
      case SCR_SPECTRUM: drawSpectrumScreen(); break;
      case SCR_RADAR:    drawRadarScreen(); break;
      case SCR_QUICK:    drawQuickPanelScreen(); break;
    }
    g_tft.startWrite();
    g_canvas.pushSprite(0, 0);
    g_tft.endWrite();
  }
  g_dirty = false;
}

static void launchHuntFromSelection() {
  if (g_scr == SCR_NODES && g_nodeTab == 0 && g_selIdx >= 0 && g_selIdx < (int)g_trackers.size()) {
    g_huntId = g_trackers[g_selIdx].id; g_huntName = g_trackers[g_selIdx].kind;
    g_scr = SCR_SPECTRUM; g_dirty = true; g_needPoll = true;
  } else if (g_scr == SCR_NODES && g_nodeTab == 1 && g_selIdx >= 0 && g_selIdx < (int)g_dots.size()) {
    g_huntId = g_dots[g_selIdx].id; g_huntName = g_dots[g_selIdx].name.length() ? g_dots[g_selIdx].name : g_dots[g_selIdx].id;
    g_scr = SCR_SPECTRUM; g_dirty = true; g_needPoll = true;
  } else if (g_scr == SCR_ALERTS && g_selIdx >= 0 && g_selIdx < (int)g_alerts.size() && !g_alerts[g_selIdx].devId.isEmpty()) {
    g_huntId = g_alerts[g_selIdx].devId; g_huntName = g_alerts[g_selIdx].title;
    g_scr = SCR_SPECTRUM; g_dirty = true; g_needPoll = true;
  }
}

static void handleInputs() {
  uint32_t now = millis();
  // BOOT button: single tap = next screen, double tap = Touch Calibration, hold 1.4s = Wi-Fi Setup
  static uint32_t s_lastBootTap = 0;
  if (digitalRead(CYD_BOOT_BTN) == LOW) {
    uint32_t t0 = millis();
    while (digitalRead(CYD_BOOT_BTN) == LOW && (millis() - t0) < 1600) delay(15);
    if ((millis() - t0) >= 1400) { runSetupMode(); return; }
    if ((millis() - s_lastBootTap) < 480) {
      s_lastBootTap = 0;
      runTouchCalibration();
      return;
    }
    s_lastBootTap = millis();
    g_scr = (HudScreen)(((int)g_scr + 1) % 6);
    g_selIdx = 0; g_dirty = true; g_needPoll = true; g_lastUserInputMs = now;
    return;
  }

  int tx, ty;
  if (!readTouch(tx, ty)) return;
  g_lastUserInputMs = now;
  playTone(1480, 12);

  // Left navigation rail
  if (tx < RAIL_W + 8) {
    g_scr = (HudScreen)constrain(ty / 40, 0, 5);
    g_selIdx = 0; g_dirty = true; g_needPoll = true;
    return;
  }

  if (g_scr == SCR_HOME && ty > TOP_H + 40) {
    int x0 = RAIL_W + 6, w = 320 - x0 - 6;
    int col = constrain((tx - x0) * 3 / max(1, w), 0, 2);
    int row = (ty < TOP_H + 132) ? 0 : 1;
    if (row == 0 && col == 0) { g_scr = SCR_ALERTS; g_dirty = true; g_needPoll = true; }
    else if (row == 0 && col == 1) { g_scr = SCR_ALERTS; g_selIdx = 0; g_dirty = true; g_needPoll = true; }
    else if (row == 0 && col == 2) { g_scr = SCR_NODES; g_selIdx = 0; g_dirty = true; g_needPoll = true; }
    else if (row == 1 && col == 0) { g_scr = SCR_RADAR; g_dirty = true; g_needPoll = true; }
    else if (row == 1 && col == 1) { g_scr = SCR_SPECTRUM; g_dirty = true; g_needPoll = true; }
    else if (row == 1 && col == 2) { g_scr = SCR_QUICK; g_dirty = true; }
    return;
  }

  if ((g_scr == SCR_NODES || g_scr == SCR_ALERTS) && ty >= 210) {
    int x0 = RAIL_W + 6, w = 320 - x0 - 6, bw = 48;
    int dnX = x0 + w - bw - 3, upX = dnX - bw - 4;
    if (tx >= upX - 4 && tx <= upX + bw + 2) {
      if (g_scr == SCR_NODES) { g_nodesScroll = max(0, g_nodesScroll - 4); g_selIdx = g_nodesScroll; }
      else { g_alertsScroll = max(0, g_alertsScroll - 4); g_selIdx = g_alertsScroll; }
      g_dirty = true;
    } else if (tx >= dnX - 2 && tx <= dnX + bw + 6) {
      if (g_scr == SCR_NODES) { g_nodesScroll += 4; g_selIdx = g_nodesScroll; }
      else { g_alertsScroll += 4; g_selIdx = g_alertsScroll; }
      g_dirty = true;
    }
    return;
  }

  if (g_scr == SCR_NODES && ty >= TOP_H + 2 && ty <= TOP_H + 28) {
    g_nodeTab = (tx < (RAIL_W + (320 - RAIL_W) / 2)) ? 0 : 1;
    g_selIdx = 0; g_nodesScroll = 0; g_dirty = true; g_needPoll = true; return;
  }
  if (g_scr == SCR_NODES && ty > TOP_H + 30 && ty < 210) {
    int visIdx = constrain((ty - (TOP_H + 30)) / 38, 0, 3);
    g_selIdx = g_nodesScroll + visIdx;
    launchHuntFromSelection(); return;
  }
  if (g_scr == SCR_ALERTS && ty > TOP_H + 5 && ty < 210) {
    int visIdx = constrain((ty - (TOP_H + 5)) / 43, 0, 3);
    g_selIdx = g_alertsScroll + visIdx;
    launchHuntFromSelection(); return;
  }
  if (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty() && ty >= TOP_H + 30 && ty <= TOP_H + 56) {
    g_huntId = ""; g_huntName = ""; g_dirty = true; return;
  }
  if (g_scr == SCR_QUICK) {
    int x0 = RAIL_W + 8, w = 320 - x0 - 8, ty0 = TOP_H + 12;
    if (ty >= ty0 && ty <= ty0 + 56) {
      int ti = constrain((tx - x0) * 4 / max(1, w), 0, 3);
      if (ti == 0) { runSetupMode(); return; }
      else if (ti == 1) { g_ledEnabled = !g_ledEnabled; saveConfig(); g_dirty = true; }
      else if (ti == 2) { g_audioEnabled = !g_audioEnabled; saveConfig(); if (g_audioEnabled) playAlertChime(false); g_dirty = true; }
      else if (ti == 3) {
        g_soloMode = !g_soloMode; saveConfig();
        if (!g_soloMode && WiFi.status() != WL_CONNECTED) WiFi.begin(g_ssid.c_str(), g_pass.c_str());
        g_dirty = true; g_needPoll = true;
      }
    } else if (ty >= ty0 + 62 && ty <= ty0 + 94) {
      g_brightness = constrain((tx - (x0 + 46)) * 100 / max(1, w - 88), 15, 100);
      applyDisplaySettings(); saveConfig(); g_dirty = true;
    } else if (ty >= ty0 + 98 && ty <= ty0 + 136) {
      int bi = constrain((tx - x0) * 4 / max(1, w), 0, 3);
      if (bi == 0) { g_rotation = (g_rotation == 1) ? 3 : 1; applyDisplaySettings(); saveConfig(); g_dirty = true; }
      else if (bi == 1) { g_invertDisp = !g_invertDisp; applyDisplaySettings(); saveConfig(); g_dirty = true; }
      else if (bi == 2) { runTouchCalibration(); return; }
      else if (bi == 3) { runSetupMode(); return; }
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n[RayScout CYD v1.0] Booting %s...\n", CYD_BOARD_LABEL);

  pinMode(CYD_BOOT_BTN, INPUT_PULLUP);
  pinMode(CYD_LED_R, OUTPUT); digitalWrite(CYD_LED_R, HIGH);
  pinMode(CYD_LED_G, OUTPUT); digitalWrite(CYD_LED_G, HIGH);
  pinMode(CYD_LED_B, OUTPUT); digitalWrite(CYD_LED_B, HIGH);

  // Reserve Wi-Fi driver DRAM at battery-safe TX power BEFORE allocating 76KB sprite
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_15dBm);
  WiFi.disconnect();

  loadConfig();
  probeTouchBeforeTft();
  g_tft.init();
  applyDisplaySettings();
  initTouchAfterTft();
  g_canvas.setColorDepth(8);
  g_canvasReady = (g_canvas.createSprite(320, 240) != nullptr);
  Serial.printf("[CYD] Sprite ready=%d freeHeap=%u\n", (int)g_canvasReady, (unsigned)ESP.getFreeHeap());

  // RayScout Official Owl Logo Boot Splash (Full 24-bit JPEG)
  setRgbLed(false, true, true);
  g_tft.fillScreen(0x0000);
  int lx = (320 - RAYSCOUT_OWL_SPLASH_SIZE) / 2;
  int ly = 14;
  g_tft.drawJpg(RAYSCOUT_OWL_SPLASH_JPG, RAYSCOUT_OWL_SPLASH_JPG_LEN, lx, ly);
  g_tft.drawRoundRect(lx - 2, ly - 2, RAYSCOUT_OWL_SPLASH_SIZE + 4, RAYSCOUT_OWL_SPLASH_SIZE + 4, 12, C_BORDER);
  g_tft.setTextDatum(MC_DATUM);
  g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_TEAL, 0x0000);
  g_tft.drawString("CYD HUD v1.0  //  " CYD_BOARD_LABEL, 160, 210);
  int bootBat = readCydBatteryPct();
  if (bootBat >= 0) {
    g_tft.setTextColor(C_GREEN, 0x0000);
    g_tft.drawString("CYD BATTERY: " + String(bootBat) + "% (" + String(readCydBatteryMv() / 1000.0f, 2) + "V)", 160, 224);
  }
  g_tft.setTextDatum(TL_DATUM);
  playAlertChime(false);
  delay(1000);
  Serial.printf("[CYD] Splash done. solo=%d ssid=%s\n", (int)g_soloMode, g_ssid.c_str());

  // If BOOT held or never configured and not in solo mode -> show setup (with 1-tap Solo option!)
  if (digitalRead(CYD_BOOT_BTN) == LOW || (!g_soloMode && g_ssid == "Orbic-Speed-4G")) {
    runSetupMode();
  }

  // Render dashboard IMMEDIATELY before starting any network scan/connect!
  renderAll();

  if (g_soloMode) {
    runSoloPassiveScan();
  } else {
    WiFi.mode(WIFI_STA);
    WiFi.setTxPower(WIFI_POWER_15dBm);
    WiFi.begin(g_ssid.c_str(), g_pass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 6000) delay(120);
    if (WiFi.status() == WL_CONNECTED) pollOrbicHub();
  }
  g_dirty = true;
}

void loop() {
  updateThreatLed();
  handleInputs();
  if (g_dirty) renderAll();

  uint32_t now = millis();
  if (g_soloMode) {
    bool idleEnough = (now - g_lastUserInputMs) >= 5500;
    if ((g_needPoll && idleEnough) || (idleEnough && (now - g_lastSoloScan) >= 11000)) {
      g_needPoll = false;
      g_lastSoloScan = now;
      runSoloPassiveScan();
    }
  } else {
    uint32_t pollInt = (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty()) ? CYD_GEIGER_MS : CYD_POLL_MS;
    if (g_needPoll || (now - g_lastPoll) >= pollInt) {
      g_needPoll = false;
      g_lastPoll = now;
      if (WiFi.status() != WL_CONNECTED) WiFi.reconnect();
      else pollOrbicHub();
    }
    if (g_scr != SCR_SPECTRUM && (now - g_lastSensorSync) >= 16000 && (now - g_lastUserInputMs) >= 4000) {
      g_lastSensorSync = now;
      runQuickBLEScan(false);
      pushSensorBatchToOrbic();
    }
  }

  if (g_dirty) renderAll();
  delay(15);
}
