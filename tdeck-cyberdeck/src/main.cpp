#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <SPI.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <LovyanGFX.hpp>
#include <RadioLib.h>
#include <NimBLEDevice.h>
#include <ArduinoJson.h>
#include <TinyGPSPlus.h>
#include <vector>
#include <math.h>

#include "config.h"
#include "rayscout_owl_logo.h"

// ============================================================================
//  RayScout OS v0.7 — CAIRN-Inspired UI for LilyGO T-Deck & T-Deck Plus
//  Left Icon Rail • Smooth Fonts • 6-Card Home Bento • Spectrum Waterfall
//  Radar • Quick Panel Sliders • GT911 Touch + Trackball + QWERTY Keyboard
// ============================================================================

class LGFX_TDeck : public lgfx::LGFX_Device {
  lgfx::Bus_SPI      _bus;
  lgfx::Light_PWM    _light;
  lgfx::Panel_ST7789 _panel;
public:
  LGFX_TDeck() {
    {
      auto cfg = _bus.config();
      cfg.spi_host    = SPI2_HOST;
      cfg.spi_mode    = 0;
      cfg.freq_write  = 40000000;
      cfg.freq_read   = 16000000;
      cfg.spi_3wire   = false;
      cfg.use_lock    = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk    = TDECK_SPI_SCK;   // 40
      cfg.pin_mosi    = TDECK_SPI_MOSI;  // 41
      cfg.pin_miso    = TDECK_SPI_MISO;  // 38
      cfg.pin_dc      = TDECK_TFT_DC;    // 11
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl      = TDECK_TFT_BL;   // 42
      cfg.invert      = false;
      cfg.freq        = 12000;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs           = TDECK_TFT_CS;  // 12
      cfg.pin_rst          = -1;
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
      cfg.invert           = true;
      cfg.rgb_order        = false;
      cfg.dlen_16bit       = false;
      cfg.bus_shared       = true;
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};

// RayScout Brand Palette (Midnight Navy • Electric Cyan • Phosphor Green • Violet)
static const uint16_t C_BG       = 0x0042; // #070b12 midnight obsidian navy
static const uint16_t C_RAIL     = 0x0883; // #0b111a tactical navy rail
static const uint16_t C_CARD     = 0x10C5; // #111926 deep navy-charcoal card
static const uint16_t C_CARD_HI  = 0x1927; // #182438 elevated highlight card
static const uint16_t C_BORDER   = 0x21A9; // #23364d crisp steel-blue border
static const uint16_t C_TEAL     = 0x3DFF; // #38bdf8 RayScout Electric Cyan (primary)
static const uint16_t C_TEAL_BG  = 0x0969; // #0c2d48 deep cyan active pill fill
static const uint16_t C_GREEN    = 0x262B; // #22c55e RayScout Phosphor Radar Green
static const uint16_t C_CORAL    = 0xEA28; // #ef4444 alert crimson badge / high threat
static const uint16_t C_PINK     = 0xAA9E; // #a855f7 RayScout Neon Violet (+N trackers)
static const uint16_t C_AMBER    = 0xFCE1; // #f59e0b LoRa / radio / warn gold
static const uint16_t C_BLUE     = 0x7E9F; // #7dd3fc ice sky-blue accent
static const uint16_t C_ORANGE   = 0xFC87; // #fb923c OpenDroneID
static const uint16_t C_TEXT     = 0xF7BE; // #f1f5f9 bright crisp white
static const uint16_t C_MUTED    = 0x84B5; // #8294aa cool slate gray
static const uint16_t C_DIM      = 0x426B; // #424d5c subtle divider

static const int RAIL_W = 42;
static const int TOP_H  = 24;

enum CairnScreen {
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
struct PagerMsg   { String text; float rssi = 0, snr = 0; };

static LGFX_TDeck g_tft;
static LGFX_Sprite g_canvas(&g_tft);
static bool g_canvasReady = false;
static SX1262 g_lora = new Module(TDECK_LORA_CS, TDECK_LORA_DIO1, TDECK_LORA_RST, TDECK_LORA_BUSY, SPI);
static TinyGPSPlus g_gps;
static Preferences g_prefs;

static volatile bool g_loraRxFlag = false;
static bool g_loraReady = false;
static bool g_gpsAutoSwitched = false;
static uint32_t g_gpsBaud = 38400;
static bool g_gpsEverSeen = false;

// GT911 Touch Controller (T-Deck Plus capacitive touch on I2C 0x5D or 0x14)
static uint8_t g_gt911Addr = 0;
static uint32_t g_lastTouchMs = 0;

// Runtime settings
static String g_ssid, g_pass, g_hubBase, g_nodeId;
static bool g_pagerMode = false;
static uint8_t g_brightness = 80; // 15..100%
static uint8_t g_kbLight    = 40; // 0..100%

// UI Navigation & State
static CairnScreen g_scr = SCR_HOME;
static int g_selIdx = 0;
static int g_nodeTab = 0; // 0=Trackers, 1=Live RF
static bool g_dirty = true;
static uint32_t g_lastPoll = 0;
static uint32_t g_lastSensorSync = 0;

static HubStatus g_st;
static std::vector<SensorObs> g_outBatch;
static std::vector<RadarDot> g_dots;
static std::vector<AlertRow> g_alerts;
static std::vector<TrackerRow> g_trackers;
static std::vector<PagerMsg> g_pagerLog;

// Spectrum / Geiger Rolling History (48 samples for CAIRN waveform + waterfall)
static String g_huntId, g_huntName, g_huntTrend = "steady";
static int g_huntRssi = -95, g_huntBest = -95, g_huntSeen = 0;
static std::vector<int> g_specTrace;
static const int WF_ROWS = 28;
static const int WF_COLS = 48;
static uint8_t g_waterfall[WF_ROWS][WF_COLS];

// Trackball Hall-effect edge state & smooth list scroll
static uint8_t g_tbPrevUp = 1, g_tbPrevDn = 1, g_tbPrevLt = 1, g_tbPrevRt = 1, g_tbPrevClk = 1;
static uint32_t g_lastTbMs = 0;
static uint32_t g_lastUserInputMs = 0;
static int g_nodesScroll = 0;
static int g_alertsScroll = 0;
static bool g_needPoll = false;

ICACHE_RAM_ATTR void onLoRaRx() { g_loraRxFlag = true; }

static uint32_t hashStr(const String &s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
  return h;
}

static int readBatteryMv() { return analogReadMilliVolts(TDECK_BAT_ADC) * 2; }
static int readBatteryPct() {
  int mv = readBatteryMv();
  if (mv < 2500) return -1;
  return constrain((mv - 3300) * 100 / (4200 - 3300), 0, 100);
}

static void applyLights() {
  g_tft.setBrightness(map(constrain(g_brightness, 10, 100), 10, 100, 28, 255));
  Wire.beginTransmission(TDECK_KB_ADDR);
  Wire.write((uint8_t)0x01);
  Wire.write((uint8_t)map(constrain(g_kbLight, 0, 100), 0, 100, 0, 220));
  Wire.endTransmission();
}

static char readKeyboard() {
  Wire.requestFrom((uint8_t)TDECK_KB_ADDR, (uint8_t)1);
  if (Wire.available()) {
    char c = (char)Wire.read();
    if (c != 0 && c != (char)0xFF) return c;
  }
  return 0;
}

// --- Lightweight GT911 Capacitive Touch Driver (T-Deck Plus) ---
static void initTouchGT911() {
  for (uint8_t addr : {(uint8_t)0x5D, (uint8_t)0x14}) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      g_gt911Addr = addr;
      Serial.printf("[Touch] GT911 detected at 0x%02X\n", addr);
      return;
    }
  }
}

static bool readTouch(int &tx, int &ty) {
  if (g_gt911Addr == 0) return false;
  if ((millis() - g_lastTouchMs) < 180) return false;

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
      // T-Deck Plus GT911 portrait (240x320) -> landscape rotation(1) (320x240)
      if (rawX <= 320 && rawY <= 320) {
        if (rawX <= 240 && rawY <= 320) {
          tx = constrain((int)rawY, 0, 319);
          ty = constrain(239 - (int)rawX, 0, 239);
        } else {
          tx = constrain((int)rawX, 0, 319);
          ty = constrain((int)rawY, 0, 239);
        }
        g_lastTouchMs = millis();
        hit = true;
      }
    }
  }
  // Clear GT911 status register
  Wire.beginTransmission(g_gt911Addr);
  Wire.write(0x81); Wire.write(0x4E); Wire.write(0x00);
  Wire.endTransmission();
  return hit;
}

static void loadConfig() {
  g_prefs.begin("rs_tdeck", true);
  g_ssid       = g_prefs.getString("ssid", ORBIC_WIFI_SSID);
  g_pass       = g_prefs.getString("pass", ORBIC_WIFI_PASS);
  g_hubBase    = g_prefs.getString("hub", ORBIC_HUB_BASE);
  g_nodeId     = g_prefs.getString("node", TDECK_NODE_ID);
  g_pagerMode  = g_prefs.getBool("pager", false);
  g_brightness = g_prefs.getUChar("br", 80);
  g_kbLight    = g_prefs.getUChar("kb", 40);
  g_prefs.end();
}

static void saveConfig() {
  g_prefs.begin("rs_tdeck", false);
  g_prefs.putString("ssid", g_ssid);
  g_prefs.putString("pass", g_pass);
  g_prefs.putString("hub", g_hubBase);
  g_prefs.putString("node", g_nodeId);
  g_prefs.putBool("pager", g_pagerMode);
  g_prefs.putUChar("br", g_brightness);
  g_prefs.putUChar("kb", g_kbLight);
  g_prefs.end();
}

static void drainGPS() {
  while (Serial1.available() > 0) {
    if (g_gps.encode(Serial1.read())) g_gpsEverSeen = true;
  }
  if (!g_gpsAutoSwitched && !g_gpsEverSeen && millis() > 7000 && g_gps.charsProcessed() < 20) {
    g_gpsAutoSwitched = true;
    g_gpsBaud = (g_gpsBaud == 38400) ? 9600 : 38400;
    Serial1.updateBaudRate(g_gpsBaud);
  }
}

static void initLoRa() {
  digitalWrite(TDECK_TFT_CS, HIGH);
  digitalWrite(TDECK_SD_CS, HIGH);
  int st = g_lora.begin(TDECK_LORA_FREQ_MHZ, TDECK_LORA_BW_KHZ, TDECK_LORA_SF, TDECK_LORA_CR,
                        TDECK_LORA_SYNC, TDECK_LORA_TX_DBM, TDECK_LORA_PREAMBLE, TDECK_LORA_TCXO_V);
  if (st == RADIOLIB_ERR_NONE) {
    g_lora.setDio2AsRfSwitch(true);
    g_lora.setDio1Action(onLoRaRx);
    g_lora.startReceive();
    g_loraReady = true;
  }
}

static void pushWaterfallSample(int rssi) {
  g_specTrace.push_back(rssi);
  if (g_specTrace.size() > WF_COLS) g_specTrace.erase(g_specTrace.begin());
  // Scroll waterfall down 1 row and paint newest intensity stripe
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
  if (v < 95)  return g_tft.color565(12, 48 + (v - 35) * 2, 110 + (v - 35) * 2); // RayScout deep electric cyan
  if (v < 165) return g_tft.color565(90 + (v - 95) * 2, 60, 210);              // RayScout neon violet
  return g_tft.color565(245, 160 - (v - 165), 40);                             // amber -> crimson peak
}

static void pollLoRaRx() {
  if (!g_loraReady || !g_loraRxFlag) return;
  g_loraRxFlag = false;
  digitalWrite(TDECK_TFT_CS, HIGH);
  digitalWrite(TDECK_SD_CS, HIGH);

  uint8_t buf[180];
  size_t len = g_lora.getPacketLength();
  if (len >= sizeof(buf)) len = sizeof(buf) - 1;
  int st = g_lora.readData(buf, len);
  if (st == RADIOLIB_ERR_NONE && len > 0) {
    buf[len] = '\0';
    float rssi = g_lora.getRSSI(), snr = g_lora.getSNR();
    PagerMsg pm;
    String rawTxt = String((const char *)buf);
    if (rawTxt.startsWith("RS|")) pm.text = rawTxt.substring(3);
    else if (len >= 16) {
      uint32_t fromNode = (uint32_t)buf[4] | ((uint32_t)buf[5] << 8) | ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 24);
      char mBuf[48]; snprintf(mBuf, sizeof(mBuf), "MESH !%08lx (%uB)", (unsigned long)fromNode, (unsigned)len);
      pm.text = String(mBuf);
    } else pm.text = "LoRa " + String(len) + "B";
    pm.rssi = rssi; pm.snr = snr;
    g_pagerLog.insert(g_pagerLog.begin(), pm);
    if (g_pagerLog.size() > 12) g_pagerLog.pop_back();
    if (g_pagerMode || g_scr == SCR_ALERTS) g_dirty = true;

    SensorObs o;
    o.type = "LORA"; o.frequency = (int)TDECK_LORA_FREQ_MHZ; o.rssi = (int)rssi; o.source = "tdeck_lora";
    if (rawTxt.startsWith("RS|")) {
      o.id = "MESH-LORA-" + String(millis() % 100000);
      o.name = rawTxt;
      o.authMode = "[RAYSCOUT-MESH]";
    } else {
      o.id = (len >= 16) ? pm.text.substring(0, 14) : "LORA-TDECK";
      o.name = pm.text;
      o.authMode = len >= 16 ? "[MESHTASTIC]" : "[LORA-915]";
    }
    if (g_outBatch.size() < 40) g_outBatch.push_back(o);
  }
  g_lora.startReceive();
}

static void transmitLoRaAlert(const String &msg) {
  if (!g_loraReady) return;
  digitalWrite(TDECK_TFT_CS, HIGH);
  digitalWrite(TDECK_SD_CS, HIGH);
  g_lora.standby();
  String tx = msg;
  g_lora.transmit(tx);
  g_lora.startReceive();
}

static void runQuickBLEScan() {
  NimBLEDevice::init("");
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setActiveScan(false);
  scan->setInterval(80);
  scan->setWindow(60);
  NimBLEScanResults res = scan->start(TDECK_BLE_SCAN_S, false);
  for (int i = 0; i < res.getCount() && g_outBatch.size() < 45; i++) {
    NimBLEAdvertisedDevice dev = res.getDevice(i);
    SensorObs o;
    o.type = "BLE";
    o.id = String(dev.getAddress().toString().c_str()); o.id.toUpperCase();
    o.name = dev.haveName() ? String(dev.getName().c_str()) : "";
    o.authMode = "[BLE]"; o.channel = 37; o.frequency = 2402;
    o.rssi = dev.getRSSI(); o.source = "tdeck_ble";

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
        bool dup = false;
        for (const auto &eu : o.serviceUuids) { if (eu == u) { dup = true; break; } }
        if (!dup && o.serviceUuids.size() < 8) o.serviceUuids.push_back(u);
        if (u.indexOf("FFFA") >= 0) {
          std::string raw = dev.getServiceData(s);
          String hex;
          for (size_t b = 0; b < raw.size(); b++) { char h[3]; snprintf(h, sizeof(h), "%02X", (uint8_t)raw[b]); hex += h; }
          o.ridHex = hex;
        }
      }
    }
    g_outBatch.push_back(o);
  }
  scan->clearResults();
  NimBLEDevice::deinit(true);
}

// --- CAIRN-Styled Wi-Fi & Mode Setup (Keyboard + Touch + WPA2 Captive Portal) ---
static String generateSetupPasscode() {
  static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  String pw;
  pw.reserve(8);
  for (int i = 0; i < 8; i++) {
    pw += alphabet[esp_random() % (sizeof(alphabet) - 1)];
  }
  return pw;
}

static String htmlEscape(const String &in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

static void runSetupMode() {
  String setupApPass = generateSetupPasscode();
  Serial.printf("[Setup] T-Deck WPA2 AP '%s' pass=%s\n", TDECK_SETUP_AP_SSID, setupApPass.c_str());
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(TDECK_SETUP_AP_SSID, setupApPass.c_str());

  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());
  WebServer srv(80);
  bool done = false;

  bool hasSavedPass = !g_pass.isEmpty() && g_pass != "change-me-to-orbic-password";
  int field = 0;
  String editSsid = (g_ssid == "Orbic-Speed-4G") ? "" : g_ssid;
  // Security: never pre-fill saved password on screen or in HTTP form
  String editPass = "";

  auto drawSetup = [&]() {
    digitalWrite(TDECK_LORA_CS, HIGH);
    digitalWrite(TDECK_SD_CS, HIGH);
    g_tft.startWrite();
    g_tft.fillScreen(C_BG);
    g_tft.fillRect(0, 0, 320, 26, C_RAIL);
    g_tft.drawFastHLine(0, 26, 320, C_BORDER);
    g_tft.setFont(&fonts::Font2);
    g_tft.setTextColor(C_TEAL, C_RAIL);
    g_tft.setCursor(10, 5);
    g_tft.print("RAYSCOUT OS // WI-FI SETUP");

    g_tft.setFont(&fonts::Font0);
    g_tft.setTextColor(C_MUTED, C_BG);
    g_tft.setCursor(10, 32);
    g_tft.print("AP: " TDECK_SETUP_AP_SSID "  URL: 192.168.4.1");
    g_tft.setTextColor(C_GREEN, C_BG);
    g_tft.setCursor(10, 44);
    g_tft.printf("WPA2 PASS: %s  (or type on QWERTY)", setupApPass.c_str());

    // SSID card
    g_tft.fillRoundRect(10, 62, 300, 40, 7, C_CARD);
    g_tft.drawRoundRect(10, 62, 300, 40, 7, field == 0 ? C_TEAL : C_BORDER);
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED, C_CARD); g_tft.setCursor(18, 68); g_tft.print("ORBIC WI-FI SSID");
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(C_TEXT, C_CARD);  g_tft.setCursor(18, 80); g_tft.print(editSsid + (field == 0 ? "_" : ""));

    // Password card (never displays saved password)
    g_tft.fillRoundRect(10, 110, 300, 40, 7, C_CARD);
    g_tft.drawRoundRect(10, 110, 300, 40, 7, field == 1 ? C_TEAL : C_BORDER);
    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED, C_CARD); g_tft.setCursor(18, 116); g_tft.print("ORBIC WI-FI PASSWORD");
    g_tft.setFont(&fonts::Font2);
    if (editPass.isEmpty() && hasSavedPass && field != 1) {
      g_tft.setTextColor(C_MUTED, C_CARD);
      g_tft.setCursor(18, 128);
      g_tft.print("(saved - leave blank to keep)");
    } else {
      g_tft.setTextColor(C_TEXT, C_CARD);
      g_tft.setCursor(18, 128);
      String masked;
      for (size_t i = 0; i < editPass.length(); i++) masked += '*';
      g_tft.print(masked + (field == 1 ? "_" : ""));
    }

    // CAIRN Pill Buttons
    g_tft.fillRoundRect(10, 162, 144, 34, 8, field == 2 ? C_TEAL : C_TEAL_BG);
    g_tft.drawRoundRect(10, 162, 144, 34, 8, C_TEAL);
    g_tft.setFont(&fonts::Font2); g_tft.setTextColor(field == 2 ? C_BG : C_TEAL);
    g_tft.setTextDatum(MC_DATUM); g_tft.drawString("Save & Connect", 82, 179);

    g_tft.fillRoundRect(166, 162, 144, 34, 8, field == 3 ? C_AMBER : C_CARD);
    g_tft.drawRoundRect(166, 162, 144, 34, 8, C_AMBER);
    g_tft.setTextColor(field == 3 ? C_BG : C_AMBER);
    g_tft.drawString("915MHz Pager", 238, 179);
    g_tft.setTextDatum(TL_DATUM);

    g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_MUTED, C_BG);
    g_tft.setCursor(10, 210);
    g_tft.print("Tap a field, roll trackball, or press Enter.");
    g_tft.endWrite();
  };

  auto sendWeb = [&]() {
    String passHint = hasSavedPass ? "Leave blank to keep saved password" : "Enter Orbic Wi-Fi password";
    String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<title>RayScout T-Deck Setup</title><style>body{font-family:monospace;background:#050709;color:#f1f5f9;padding:20px;max-width:460px;margin:auto}"
                  "input,select{width:100%;padding:10px;margin:6px 0 14px;background:#12161b;color:#fff;border:1px solid #282f38;border-radius:8px;box-sizing:border-box}"
                  "button{width:100%;padding:12px;background:#0b3430;color:#1ce5c3;border:1px solid #1ce5c3;border-radius:8px;font-weight:bold}</style></head><body>"
                  "<h2 style='color:#1ce5c3'>RayScout OS // T-Deck Setup</h2><form method='POST' action='/save'>"
                  "<label>Orbic Wi-Fi SSID</label><input name='ssid' value='" + htmlEscape(g_ssid) + "' required>"
                  "<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='' placeholder='" + passHint + "'>"
                  "<label>Orbic Hub URL</label><input name='hub' value='" + htmlEscape(g_hubBase) + "' required>"
                  "<label>Mode</label><select name='mode'><option value='cyberdeck'>Cyberdeck (Orbic Wi-Fi + HUD)</option>"
                  "<option value='pager'" + String(g_pagerMode ? " selected" : "") + ">Off-Grid 915 MHz LoRa Pager</option></select>"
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
    g_pagerMode = (srv.arg("mode") == "pager");
    saveConfig();
    srv.send(200, "text/html", "<html><body style='background:#050709;color:#1ce5c3;font-family:monospace;padding:24px'><h2>Saved! Rebooting...</h2></body></html>");
    done = true;
  });
  srv.begin();
  drawSetup();

  uint8_t prevUp  = digitalRead(TDECK_TB_UP);
  uint8_t prevDn  = digitalRead(TDECK_TB_DOWN);
  uint8_t prevClk = digitalRead(TDECK_TB_CLICK);
  uint32_t lastTb = 0;

  while (!done) {
    dns.processNextRequest();
    srv.handleClient();

    int tx, ty;
    if (readTouch(tx, ty)) {
      if (ty >= 60 && ty <= 104) { field = 0; drawSetup(); }
      else if (ty >= 108 && ty <= 152) { field = 1; drawSetup(); }
      else if (ty >= 160 && ty <= 200 && tx < 160 && !editSsid.isEmpty()) {
        g_ssid = editSsid; if (!editPass.isEmpty() || !hasSavedPass) g_pass = editPass; g_pagerMode = false; saveConfig(); done = true;
      } else if (ty >= 160 && ty <= 200 && tx >= 160) {
        g_pagerMode = true; saveConfig(); done = true;
      }
    }

    char k = readKeyboard();
    if (k) {
      if (k == '\r' || k == '\n') {
        if (field == 0) field = 1;
        else if (field == 1) field = 2;
        else if (field == 2 && !editSsid.isEmpty()) { g_ssid = editSsid; if (!editPass.isEmpty() || !hasSavedPass) g_pass = editPass; g_pagerMode = false; saveConfig(); done = true; }
        else if (field == 3) { g_pagerMode = true; saveConfig(); done = true; }
      } else if (k == 0x08 || k == 0x7F) {
        if (field == 0 && editSsid.length()) editSsid.remove(editSsid.length() - 1);
        else if (field == 1 && editPass.length()) editPass.remove(editPass.length() - 1);
      } else if (k == '\t') {
        field = (field + 1) % 4;
      } else if (k >= 32 && k <= 126) {
        if (field == 0 && editSsid.length() < 32) editSsid += k;
        else if (field == 1 && editPass.length() < 63) editPass += k;
      }
      drawSetup();
    }

    uint8_t curUp = digitalRead(TDECK_TB_UP), curDn = digitalRead(TDECK_TB_DOWN), curClk = digitalRead(TDECK_TB_CLICK);
    uint32_t now = millis();
    if (curDn != prevDn && (now - lastTb) > 160) { field = (field + 1) % 4; lastTb = now; drawSetup(); }
    else if (curUp != prevUp && (now - lastTb) > 160) { field = (field + 3) % 4; lastTb = now; drawSetup(); }
    else if (curClk == LOW && prevClk == HIGH && (now - lastTb) > 200) {
      lastTb = now;
      if (field == 2 && !editSsid.isEmpty()) { g_ssid = editSsid; if (!editPass.isEmpty() || !hasSavedPass) g_pass = editPass; g_pagerMode = false; saveConfig(); done = true; }
      else if (field == 3) { g_pagerMode = true; saveConfig(); done = true; }
      else { field = (field + 1) % 4; drawSetup(); }
    }
    prevUp = curUp; prevDn = curDn; prevClk = curClk;
    delay(15);
  }
  delay(500);
  ESP.restart();
}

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
  doc["node_id"] = g_nodeId; doc["role"] = "all";
  doc["has_lora"] = g_loraReady; doc["has_gps"] = g_gpsEverSeen; doc["has_oled"] = true;
  doc["uptime_sec"] = millis() / 1000; doc["deauth_frames"] = 0;

  if (g_gps.location.isValid() && g_gps.location.age() < 10000) {
    JsonObject g = doc["gps"].to<JsonObject>();
    g["lat"] = g_gps.location.lat(); g["lon"] = g_gps.location.lng();
    g["alt"] = g_gps.altitude.isValid() ? g_gps.altitude.meters() : 0.0;
    g["acc"] = g_gps.hdop.isValid() ? (g_gps.hdop.hdop() * 5.0) : 6.0;
    g["valid"] = true; g["source"] = "tdeck_gps";
  }

  JsonArray arr = doc["observations"].to<JsonArray>();
  for (const auto &o : g_outBatch) {
    JsonObject obj = arr.add<JsonObject>();
    obj["type"] = o.type; obj["id"] = o.id; obj["name"] = o.name;
    obj["auth_mode"] = o.authMode; obj["channel"] = o.channel;
    obj["frequency"] = o.frequency; obj["rssi"] = o.rssi; obj["source"] = o.source;
    if (!o.mfgId.isEmpty()) obj["mfg_id"] = o.mfgId;
    if (!o.trackerTag.isEmpty()) obj["tracker_tag"] = o.trackerTag;
    if (!o.ridHex.isEmpty()) obj["rid_hex"] = o.ridHex;
    if (!o.serviceUuids.empty()) {
      JsonArray uu = obj["service_uuids"].to<JsonArray>();
      for (const auto &u : o.serviceUuids) uu.add(u);
    }
  }
  String payload; serializeJson(doc, payload);
  HTTPClient http;
  http.begin(g_hubBase + "/api/v1/ingest");
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(2500);
  int code = http.POST(payload);
  if (code >= 200 && code < 300) {
    g_outBatch.clear();
    JsonDocument resp;
    if (deserializeJson(resp, http.getString()) == DeserializationError::Ok) {
      for (JsonVariant v : resp["lora_alerts"].as<JsonArray>()) transmitLoRaAlert(v.as<String>());
    }
  }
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

  // Always refresh alerts & trackers lightly for rail badges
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
//  CAIRN Vector Icon & Chrome Primitives
// ============================================================================
static void drawRailIcon(int idx, int cx, int cy, uint16_t col) {
  switch (idx) {
    case 0: // Home house
      g_canvas.drawLine(cx - 8, cy, cx, cy - 8, col);
      g_canvas.drawLine(cx, cy - 8, cx + 8, cy, col);
      g_canvas.drawRect(cx - 6, cy, 12, 8, col);
      g_canvas.drawRect(cx - 2, cy + 3, 4, 5, col);
      break;
    case 1: // Alerts bell/shield
      g_canvas.drawRoundRect(cx - 7, cy - 7, 14, 12, 3, col);
      g_canvas.drawFastVLine(cx, cy - 4, 4, col);
      g_canvas.fillCircle(cx, cy + 2, 1, col);
      break;
    case 2: // Nodes / Trackers
      g_canvas.drawCircle(cx - 4, cy - 3, 3, col);
      g_canvas.drawCircle(cx + 4, cy - 2, 2, col);
      g_canvas.drawRoundRect(cx - 8, cy + 2, 8, 5, 2, col);
      g_canvas.drawRoundRect(cx + 1, cy + 2, 7, 5, 2, col);
      break;
    case 3: // Spectrum / Geiger waveform
      g_canvas.drawLine(cx - 9, cy, cx - 5, cy, col);
      g_canvas.drawLine(cx - 5, cy, cx - 2, cy - 7, col);
      g_canvas.drawLine(cx - 2, cy - 7, cx + 2, cy + 7, col);
      g_canvas.drawLine(cx + 2, cy + 7, cx + 5, cy - 2, col);
      g_canvas.drawLine(cx + 5, cy - 2, cx + 9, cy, col);
      break;
    case 4: // Radar / GPS crosshair
      g_canvas.drawCircle(cx, cy, 7, col);
      g_canvas.drawCircle(cx, cy, 2, col);
      g_canvas.drawFastHLine(cx - 10, cy, 4, col);
      g_canvas.drawFastHLine(cx + 7, cy, 4, col);
      g_canvas.drawFastVLine(cx, cy - 10, 4, col);
      g_canvas.drawFastVLine(cx, cy + 7, 4, col);
      break;
    case 5: // Quick Panel / Gear
      g_canvas.drawCircle(cx, cy, 5, col);
      g_canvas.drawCircle(cx, cy, 2, col);
      for (int a = 0; a < 8; a++) {
        float r = a * 0.7854f;
        g_canvas.drawLine(cx + cosf(r) * 6, cy + sinf(r) * 6, cx + cosf(r) * 8, cy + sinf(r) * 8, col);
      }
      break;
  }
}

static void drawCairnChrome() {
  // Left Vertical Side-Rail (42px wide x 240px tall)
  g_canvas.fillRect(0, 0, RAIL_W, 240, C_RAIL);
  g_canvas.drawFastVLine(RAIL_W - 1, 0, 240, C_BORDER);

  bool gpsOk = g_gps.location.isValid() && g_gps.location.age() < 10000;
  for (int i = 0; i < 6; i++) {
    int y = i * 40;
    bool act = ((int)g_scr == i);
    if (act) {
      g_canvas.fillRect(0, y + 4, 3, 32, C_TEAL); // CAIRN signature glowing left bar
      g_canvas.fillRoundRect(6, y + 4, 30, 32, 7, C_TEAL_BG);
    }
    drawRailIcon(i, 21, y + 20, act ? C_TEAL : C_MUTED);

    // Coral unread alert badge on icon 1
    if (i == 1 && g_st.alertsOpen > 0) {
      g_canvas.fillRoundRect(25, y + 3, 15, 12, 6, C_CORAL);
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEXT, C_CORAL); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString(g_st.alertsOpen > 99 ? "99" : String(g_st.alertsOpen), 32, y + 9);
      g_canvas.setTextDatum(TL_DATUM);
    }
    // Magenta tracker count badge on icon 2
    if (i == 2 && !g_trackers.empty()) {
      g_canvas.fillRoundRect(24, y + 3, 16, 12, 6, C_PINK);
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_BG, C_PINK); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString("+" + String(g_trackers.size()), 32, y + 9);
      g_canvas.setTextDatum(TL_DATUM);
    }
    // Green live GPS dot on icon 4
    if (i == 4 && gpsOk) {
      g_canvas.fillCircle(32, y + 9, 3, C_GREEN);
    }
  }

  // Top Status Bar (x=42..320, h=24)
  g_canvas.fillRect(RAIL_W, 0, 320 - RAIL_W, TOP_H, C_RAIL);
  g_canvas.drawFastHLine(RAIL_W, TOP_H - 1, 320 - RAIL_W, C_BORDER);

  const char *titles[6] = {"RayScout-TDeck", "Alerts", "Nodes & Trackers", "Spectrum & Hunt", "RF Radar", "Quick Panel"};
  g_canvas.pushImage(RAIL_W + 5, 3, RAYSCOUT_OWL_ICON_SIZE, RAYSCOUT_OWL_ICON_SIZE, (const uint16_t *)RAYSCOUT_OWL_ICON_565);
  g_canvas.setFont(&fonts::Font2);
  g_canvas.setTextColor(g_scr == SCR_HOME ? C_TEAL : C_TEXT, C_RAIL);
  g_canvas.setCursor(RAIL_W + 27, 4);
  g_canvas.print(g_pagerMode ? "915MHz Pager" : titles[(int)g_scr]);

  // Right status cluster: Wi-Fi + GPS sats + Graphical Battery
  int rx = 314;
  int bat = readBatteryPct();
  // Graphical battery cell
  g_canvas.drawRoundRect(rx - 22, 6, 20, 11, 2, C_MUTED);
  g_canvas.fillRect(rx - 2, 9, 2, 5, C_MUTED);
  int fillW = (bat >= 0) ? max(2, 16 * bat / 100) : 8;
  uint16_t batCol = (bat >= 0 && bat < 25) ? C_CORAL : C_GREEN;
  g_canvas.fillRect(rx - 20, 8, fillW, 7, batCol);
  rx -= 26;

  g_canvas.setFont(&fonts::Font0);
  g_canvas.setTextDatum(MR_DATUM);
  g_canvas.setTextColor(C_TEXT, C_RAIL);
  g_canvas.drawString(bat >= 0 ? (String(bat) + "%") : "--%", rx, 11);
  rx -= 28;

  // GPS sat count
  g_canvas.setTextColor(gpsOk ? C_GREEN : C_DIM, C_RAIL);
  g_canvas.drawString(gpsOk ? ("G" + String(g_gps.satellites.value())) : "G-", rx, 11);
  rx -= 22;

  // Hub link / Wi-Fi indicator
  g_canvas.setTextColor(g_st.online ? C_TEAL : C_AMBER, C_RAIL);
  g_canvas.drawString(g_pagerMode ? "LR" : (g_st.online ? "OK" : "OFF"), rx, 11);
  g_canvas.setTextDatum(TL_DATUM);
}

// --- Screen 0: Iconic CAIRN Bento Home Dashboard ---
static void drawHomeScreen() {
  int x0 = RAIL_W + 6, w = 320 - x0 - 6; // 266px content width

  // Top Hero Header (CAIRN Big Status Readout + Sub-line)
  uint16_t rhCol = g_st.rhHigh > 0 ? C_CORAL : (g_st.rhWarns > 0 ? C_AMBER : (g_st.rhReachable ? C_TEXT : C_MUTED));
  g_canvas.setFont(&fonts::Font4);
  g_canvas.setTextColor(rhCol, C_BG);
  g_canvas.setCursor(x0 + 2, TOP_H + 4);
  if (g_pagerMode) g_canvas.print("PAGER RX");
  else if (!g_st.online) g_canvas.print("OFFLINE");
  else if (g_st.rhHigh > 0) g_canvas.print("HIGH ALERT");
  else if (g_st.rhWarns > 0) g_canvas.print("WARN " + String(g_st.rhWarns));
  else g_canvas.print("ALL CLEAR");

  // Top-right telemetry metadata
  g_canvas.setFont(&fonts::Font0);
  g_canvas.setTextDatum(TR_DATUM);
  g_canvas.setTextColor(C_TEXT, C_BG);
  g_canvas.drawString(g_st.rhRec ? "RAYHUNTER REC" : "RAYHUNTER", 314, TOP_H + 6);
  g_canvas.setTextColor(C_MUTED, C_BG);
  g_canvas.drawString(String(g_st.driveMi, 1) + "mi  " + String(g_st.netPerMin, 0) + "/m", 314, TOP_H + 18);
  g_canvas.setTextDatum(TL_DATUM);

  // Subtle status sub-bar
  g_canvas.setFont(&fonts::Font0);
  g_canvas.setTextColor(C_MUTED, C_BG);
  g_canvas.setCursor(x0 + 2, TOP_H + 31);
  g_canvas.printf("Orbic:%d%%  XIAO:%d  Up:%ldm", g_st.rhBatt >= 0 ? g_st.rhBatt : 0, g_st.xiaoCount, g_st.uptimeS / 60);

  // 6 CAIRN Rounded Bento Cards (3 cols x 2 rows)
  int cw = (w - 10) / 3; // 85px each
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

  // Card 1: BATTERY (with CAIRN green trend line)
  {
    int cx = cardBox(0, 0, "BATTERY", C_GREEN);
    int bat = readBatteryPct();
    g_canvas.setFont(&fonts::Font4); g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + 7, r1y + 22);
    g_canvas.print(bat >= 0 ? (String(bat) + "%") : "--%");
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + 7, r1y + 50);
    g_canvas.printf("%.2fV BATT", readBatteryMv() / 1000.0f);
    g_canvas.drawLine(cx + 8, r1y + 66, cx + cw - 8, r1y + 72, C_GREEN);
  }
  // Card 2: ALERTS (with pill count + latest preview)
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
  // Card 3: NODES (Total unique + magenta tracker badge)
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
  // Card 4: GPS
  {
    int cx = cardBox(0, 1, "GPS", C_GREEN);
    bool ok = g_gps.location.isValid() && g_gps.location.age() < 10000;
    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(ok ? C_GREEN : C_MUTED, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 23);
    g_canvas.print(ok ? "Fix" : "Scan");
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + 46, r2y + 27);
    g_canvas.printf("%lu sat", (unsigned long)g_gps.satellites.value());
    g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 47);
    if (ok) {
      g_canvas.printf("%.4f", g_gps.location.lat());
      g_canvas.setCursor(cx + 7, r2y + 59);
      g_canvas.printf("%.4f", g_gps.location.lng());
    } else {
      g_canvas.print("Waiting sky");
      g_canvas.setCursor(cx + 7, r2y + 59);
      g_canvas.printf("%lu baud", (unsigned long)g_gpsBaud);
    }
  }
  // Card 5: RADIO (LoRa 906.875 MHz)
  {
    int cx = cardBox(1, 1, "RADIO", C_AMBER);
    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 23);
    g_canvas.print("906.875");
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 45);
    g_canvas.print("SF11 BW250");
    g_canvas.setTextColor(g_loraReady ? C_TEAL : C_CORAL, C_CARD);
    g_canvas.setCursor(cx + 7, r2y + 59);
    g_canvas.printf("LoRa:%s C:%d", g_loraReady ? "OK" : "NO", g_st.cell);
  }
  // Card 6: NETWORK (Orbic Link)
  {
    int cx = cardBox(2, 1, "NETWORK", C_TEAL);
    g_canvas.setFont(&fonts::Font0);
    g_canvas.setTextColor(C_TEXT, C_CARD); g_canvas.setCursor(cx + 7, r2y + 26);
    g_canvas.print(g_ssid.substring(0, 12));
    g_canvas.setTextColor(g_st.online ? C_GREEN : C_AMBER, C_CARD); g_canvas.setCursor(cx + 7, r2y + 42);
    g_canvas.print(g_st.online ? "Hub linked" : "Reconnecting");
    g_canvas.setTextColor(C_TEAL, C_CARD); g_canvas.setCursor(cx + 7, r2y + 58);
    g_canvas.print(g_pagerMode ? "Mode: Pager" : "Mode: Deck");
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
  g_canvas.printf("%d-%d / %d  [W/S]", first, last, totalCnt);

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

// --- Screen 1: Alerts (CAIRN Chat-List Style with Circular Badges + Scroll) ---
static void drawAlertsScreen() {
  int x0 = RAIL_W + 6, w = 320 - x0 - 12;
  const int visCnt = 4;
  if (g_pagerMode) {
    int y = TOP_H + 5;
    int total = (int)g_pagerLog.size();
    int maxScr = max(0, total - visCnt);
    g_alertsScroll = constrain(g_alertsScroll, 0, maxScr);
    if (g_pagerLog.empty()) {
      g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_MUTED, C_BG);
      g_canvas.setCursor(x0 + 18, 120); g_canvas.print("Listening 906.875 MHz...");
      return;
    }
    for (int i = g_alertsScroll; i < total && (i - g_alertsScroll) < visCnt; i++) {
      const auto &m = g_pagerLog[i];
      g_canvas.fillRoundRect(x0, y, w, 40, 7, C_CARD);
      g_canvas.drawRoundRect(x0, y, w, 40, 7, C_BORDER);
      g_canvas.fillCircle(x0 + 16, y + 20, 10, C_AMBER);
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_BG, C_AMBER); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString("LR", x0 + 16, y + 20); g_canvas.setTextDatum(TL_DATUM);
      g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, C_CARD); g_canvas.setCursor(x0 + 32, y + 4);
      g_canvas.print(m.text.substring(0, 25));
      g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_CARD); g_canvas.setCursor(x0 + 32, y + 24);
      g_canvas.printf("RSSI %.0f dBm  SNR %.1f dB", m.rssi, m.snr);
      y += 43;
    }
    drawMiniScrollBar(x0 + w + 2, TOP_H + 5, 170, g_alertsScroll, visCnt, total);
    drawMiniScrollFooter(g_alertsScroll, visCnt, total);
    return;
  }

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

// --- Screen 2: Nodes & Trackers (CAIRN Segmented Pills + Scrollable Rows) ---
static void drawNodesScreen() {
  int x0 = RAIL_W + 6, fullW = 320 - x0 - 6, w = fullW - 6;
  // CAIRN segmented filter pills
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

// --- Screen 3: CAIRN Spectrum Oscilloscope + Thermal Waterfall / Geiger Hunt ---
static void drawSpectrumScreen() {
  int x0 = RAIL_W + 6, w = 320 - x0 - 6;

  // 4 CAIRN Metric Mini-Cards across top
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

  // Target subtitle
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_TEAL, C_BG); g_canvas.setCursor(x0 + 2, my + 36);
  g_canvas.print(g_huntId.isEmpty() ? "Live Peak RF Activity (Select a Node to Geiger Hunt)" : ("HUNTING: " + g_huntName + " (" + g_huntId + ")").substring(0, 44));

  // Upper Oscilloscope Box (CAIRN teal trace + amber dashed threshold)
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

  // Lower Thermal Waterfall Spectrogram (CAIRN Signature!)
  int wy = gy + gh + 5, wh = 234 - wy;
  g_canvas.fillRoundRect(x0, wy, w, wh, 6, C_BG);
  g_canvas.drawRoundRect(x0, wy, w, wh, 6, C_BORDER);
  int cellW = max(2, (w - 6) / WF_COLS);
  int cellH = max(2, (wh - 6) / WF_ROWS);
  for (int r = 0; r < WF_ROWS && (wy + 3 + r * cellH) < (wy + wh - 3); r++) {
    for (int c = 0; c < WF_COLS; c++) {
      uint8_t v = g_waterfall[r][c];
      if (v >= 35) {
        g_canvas.fillRect(x0 + 3 + c * cellW, wy + 3 + r * cellH, cellW, cellH, heatColor(v));
      }
    }
  }
}

// --- Screen 4: CAIRN Dark RF Radar / Position ---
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

  // Bottom-left CAIRN pill count
  g_canvas.fillRoundRect(x0 + 4, 214, 108, 20, 10, C_CARD);
  g_canvas.drawRoundRect(x0 + 4, 214, 108, 20, 10, C_BORDER);
  g_canvas.setTextColor(C_TEXT, C_CARD); g_canvas.setCursor(x0 + 14, 220);
  g_canvas.printf("%u signals live", (unsigned)g_dots.size());
}

// --- Screen 5: CAIRN Quick Panel (4x2 Tiles + Teal Sliders!) ---
static void drawQuickPanelScreen() {
  int x0 = RAIL_W + 8, w = 320 - x0 - 8;
  g_canvas.fillRoundRect(x0 - 2, TOP_H + 4, w + 4, 232 - TOP_H, 10, C_RAIL);
  g_canvas.drawRoundRect(x0 - 2, TOP_H + 4, w + 4, 232 - TOP_H, 10, C_BORDER);

  struct QTile { const char *name; const char *sub; bool on; };
  QTile tiles[4] = {
    {"Wi-Fi",  g_st.online ? "Linked" : "Setup",  g_st.online},
    {"LoRa",   g_loraReady ? "906.87" : "Off",    g_loraReady},
    {"Pager",  g_pagerMode ? "RX On"  : "Off",    g_pagerMode},
    {"LTE SDR","NoModem",                          true}
  };
  int tw = (w - 15) / 4, th = 54, ty = TOP_H + 12;
  for (int i = 0; i < 4; i++) {
    int tx = x0 + 3 + i * (tw + 3);
    bool sel = (g_selIdx == i);
    uint16_t bg = tiles[i].on ? C_TEAL_BG : C_CARD;
    g_canvas.fillRoundRect(tx, ty, tw, th, 8, bg);
    g_canvas.drawRoundRect(tx, ty, tw, th, 8, sel ? C_TEAL : (tiles[i].on ? C_TEAL : C_BORDER));
    g_canvas.fillCircle(tx + 12, ty + 14, 4, tiles[i].on ? C_TEAL : C_MUTED);
    g_canvas.setFont(&fonts::Font2); g_canvas.setTextColor(C_TEXT, bg); g_canvas.setCursor(tx + 6, ty + 24);
    g_canvas.print(tiles[i].name);
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(tiles[i].on ? C_TEAL : C_MUTED, bg); g_canvas.setCursor(tx + 6, ty + 41);
    g_canvas.print(tiles[i].sub);
  }

  // CAIRN Brightness & Keyboard Light Sliders (with crisp white circular knob!)
  auto drawSlider = [&](int y, const char *lbl, uint8_t pct) {
    g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_RAIL); g_canvas.setCursor(x0 + 6, y); g_canvas.print(lbl);
    int sx = x0 + 46, sw = w - 88;
    g_canvas.fillRoundRect(sx, y + 1, sw, 6, 3, C_CARD_HI);
    int fw = max(6, sw * pct / 100);
    g_canvas.fillRoundRect(sx, y + 1, fw, 6, 3, C_TEAL);
    g_canvas.fillCircle(sx + fw, y + 4, 7, C_TEXT);
    g_canvas.setTextDatum(MR_DATUM); g_canvas.setTextColor(C_TEXT, C_RAIL);
    g_canvas.drawString(String(pct) + "%", x0 + w - 4, y + 4);
    g_canvas.setTextDatum(TL_DATUM);
  };
  drawSlider(ty + 74,  "DISP", g_brightness);
  drawSlider(ty + 108, "KEYS", g_kbLight);

  // CAIRN Footer Telemetry Line
  g_canvas.drawFastHLine(x0 + 4, 200, w - 8, C_BORDER);
  g_canvas.setFont(&fonts::Font0); g_canvas.setTextColor(C_MUTED, C_RAIL);
  g_canvas.setCursor(x0 + 6, 208);
  g_canvas.printf("RayScout OS v0.7 | Nodes: %d | Orbic %d%%", g_st.totalObs, g_st.rhBatt >= 0 ? g_st.rhBatt : 0);
  g_canvas.setTextColor(C_TEAL, C_RAIL); g_canvas.setCursor(x0 + 6, 220);
  g_canvas.print("[1-6] Screens  [B] Bright  [P] Pager  [C] Wi-Fi");
}

static void renderAll() {
  digitalWrite(TDECK_LORA_CS, HIGH);
  digitalWrite(TDECK_SD_CS, HIGH);
  
  g_canvas.fillRect(RAIL_W, TOP_H, 320 - RAIL_W, 240 - TOP_H, C_BG);
  drawCairnChrome();
  switch (g_scr) {
    case SCR_HOME:     drawHomeScreen(); break;
    case SCR_ALERTS:   drawAlertsScreen(); break;
    case SCR_NODES:    drawNodesScreen(); break;
    case SCR_SPECTRUM: drawSpectrumScreen(); break;
    case SCR_RADAR:    drawRadarScreen(); break;
    case SCR_QUICK:    drawQuickPanelScreen(); break;
  }
  g_tft.startWrite();
  if (g_canvasReady) g_canvas.pushSprite(0, 0);
  g_tft.endWrite();
  g_dirty = false;
}

static void launchLteSdrPartition() {
  const esp_partition_t *part = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, nullptr);
  uint8_t magic = 0;
  if (!part || esp_partition_read(part, 0, &magic, 1) != ESP_OK || magic != 0xE9) {
    g_tft.startWrite();
    g_tft.fillRoundRect(30, 80, 260, 80, 10, C_CARD);
    g_tft.drawRoundRect(30, 80, 260, 80, 10, C_AMBER);
    g_tft.setFont(&fonts::Font2);
    g_tft.setTextColor(C_AMBER, C_CARD);
    g_tft.setCursor(44, 96);
    g_tft.print("LTE SDR slot not installed");
    g_tft.setFont(&fonts::Font0);
    g_tft.setTextColor(C_MUTED, C_CARD);
    g_tft.setCursor(44, 126);
    g_tft.print("Reflash T-Deck Dual-Boot from Web Flasher");
    g_tft.endWrite();
    delay(1800);
    g_dirty = true;
    return;
  }
  g_tft.startWrite();
  g_tft.fillScreen(C_BG);
  g_tft.fillRoundRect(24, 72, 272, 96, 12, C_CARD);
  g_tft.drawRoundRect(24, 72, 272, 96, 12, C_TEAL);
  g_tft.setFont(&fonts::Font2);
  g_tft.setTextColor(C_TEAL, C_CARD);
  g_tft.setCursor(44, 92);
  g_tft.print("LAUNCHING NOMODEM LTE SDR");
  g_tft.setFont(&fonts::Font0);
  g_tft.setTextColor(C_GREEN, C_CARD);
  g_tft.setCursor(44, 122);
  g_tft.print("Passive 4G Mid-Band Scanner (RX-Only)");
  g_tft.setTextColor(C_MUTED, C_CARD);
  g_tft.setCursor(44, 142);
  g_tft.print("Press [R] anytime to return to RayScout OS");
  g_tft.endWrite();
  delay(500);
  if (esp_ota_set_boot_partition(part) == ESP_OK) {
    ESP.restart();
  }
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
  // 1. Capacitive Touch (GT911 on T-Deck Plus) — instant redraw BEFORE any Wi-Fi poll!
  int tx, ty;
  if (readTouch(tx, ty)) {
    g_lastUserInputMs = now;
    if (tx < RAIL_W + 8) {
      g_scr = (CairnScreen)constrain(ty / 40, 0, 5);
      g_selIdx = 0; g_dirty = true; g_needPoll = true;
      return;
    }
    // Home Bento Card shortcuts
    if (g_scr == SCR_HOME && ty > TOP_H + 40) {
      int x0 = RAIL_W + 6, w = 320 - x0 - 6;
      int col = constrain((tx - x0) * 3 / max(1, w), 0, 2);
      int row = (ty < TOP_H + 132) ? 0 : 1;
      if (row == 0 && col == 1) { g_scr = SCR_ALERTS; g_selIdx = 0; g_dirty = true; g_needPoll = true; }
      else if (row == 0 && col == 2) { g_scr = SCR_NODES; g_selIdx = 0; g_dirty = true; g_needPoll = true; }
      else if (row == 1 && col == 0) { g_scr = SCR_RADAR; g_dirty = true; g_needPoll = true; }
      else if (row == 1 && col == 1) { g_scr = SCR_SPECTRUM; g_dirty = true; g_needPoll = true; }
      else if (row == 1 && col == 2) { g_scr = SCR_QUICK; g_dirty = true; }
      return;
    }
    // Scroll footer [UP ^] / [DN v] touch buttons on Nodes & Alerts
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
    if (g_scr == SCR_QUICK) {
      if (ty >= TOP_H + 10 && ty <= TOP_H + 70) {
        int ti = constrain((tx - RAIL_W - 8) / 66, 0, 3);
        if (ti == 0) runSetupMode();
        else if (ti == 2) { g_pagerMode = !g_pagerMode; saveConfig(); g_dirty = true; }
        else if (ti == 3) launchLteSdrPartition();
      } else if (ty >= TOP_H + 75 && ty <= TOP_H + 105) {
        g_brightness = constrain((tx - (RAIL_W + 54)) * 100 / 176, 15, 100);
        applyLights(); saveConfig(); g_dirty = true;
      } else if (ty >= TOP_H + 110 && ty <= TOP_H + 140) {
        g_kbLight = constrain((tx - (RAIL_W + 54)) * 100 / 176, 0, 100);
        applyLights(); saveConfig(); g_dirty = true;
      }
      return;
    }
  }

  // 2. QWERTY Keyboard + Edge-Triggered Hall-Effect Trackball
  char k = readKeyboard();
  uint8_t up = digitalRead(TDECK_TB_UP), dn = digitalRead(TDECK_TB_DOWN);
  uint8_t lt = digitalRead(TDECK_TB_LEFT), rt = digitalRead(TDECK_TB_RIGHT);
  uint8_t ck = digitalRead(TDECK_TB_CLICK);

  bool tbReady = (now - g_lastTbMs) > 150;
  bool goUp = (tbReady && up != g_tbPrevUp) || k == 'w' || k == 'W';
  bool goDn = (tbReady && dn != g_tbPrevDn) || k == 's' || k == 'S';
  bool goLt = (tbReady && lt != g_tbPrevLt) || k == 'a' || k == 'A';
  bool goRt = (tbReady && rt != g_tbPrevRt) || k == 'd' || k == 'D';
  bool goOk = (tbReady && ck == LOW && g_tbPrevClk == HIGH) || k == '\r' || k == '\n';
  if (up != g_tbPrevUp || dn != g_tbPrevDn || lt != g_tbPrevLt || rt != g_tbPrevRt || (ck == LOW && g_tbPrevClk == HIGH)) {
    g_lastTbMs = now;
  }
  g_tbPrevUp = up; g_tbPrevDn = dn; g_tbPrevLt = lt; g_tbPrevRt = rt; g_tbPrevClk = ck;

  if (k || goUp || goDn || goLt || goRt || goOk) g_lastUserInputMs = now;

  if (k >= '1' && k <= '6') { g_scr = (CairnScreen)(k - '1'); g_selIdx = 0; g_dirty = true; g_needPoll = true; return; }
  if (k == 'b' || k == 'B') { g_brightness = (g_brightness >= 95) ? 25 : (g_brightness + 25); applyLights(); saveConfig(); g_dirty = true; }
  if (k == 'c' || k == 'C') { runSetupMode(); return; }
  if (k == 'x' || k == 'X') { launchLteSdrPartition(); return; }
  if (k == 'p' || k == 'P') {
    g_pagerMode = !g_pagerMode; saveConfig();
    if (!g_pagerMode && WiFi.status() != WL_CONNECTED) WiFi.begin(g_ssid.c_str(), g_pass.c_str());
    g_dirty = true;
  }
  if (k == ' ' && g_scr == SCR_NODES) { g_nodeTab = 1 - g_nodeTab; g_selIdx = 0; g_nodesScroll = 0; g_dirty = true; g_needPoll = true; }

  if (goLt) { g_scr = (CairnScreen)(((int)g_scr + 5) % 6); g_selIdx = 0; g_dirty = true; g_needPoll = true; }
  if (goRt) { g_scr = (CairnScreen)(((int)g_scr + 1) % 6); g_selIdx = 0; g_dirty = true; g_needPoll = true; }
  if (goUp || goDn) {
    int maxIdx = 3;
    if (g_scr == SCR_NODES) maxIdx = max(0, (g_nodeTab == 0 ? (int)g_trackers.size() : (int)g_dots.size()) - 1);
    else if (g_scr == SCR_ALERTS) maxIdx = max(0, (g_pagerMode ? (int)g_pagerLog.size() : (int)g_alerts.size()) - 1);
    g_selIdx = constrain(g_selIdx + (goDn ? 1 : -1), 0, maxIdx);
    if (g_scr == SCR_NODES) {
      if (g_selIdx < g_nodesScroll) g_nodesScroll = g_selIdx;
      else if (g_selIdx >= g_nodesScroll + 4) g_nodesScroll = g_selIdx - 3;
    } else if (g_scr == SCR_ALERTS) {
      if (g_selIdx < g_alertsScroll) g_alertsScroll = g_selIdx;
      else if (g_selIdx >= g_alertsScroll + 4) g_alertsScroll = g_selIdx - 3;
    }
    g_dirty = true;
  }
  if (goOk) {
    if (g_scr == SCR_QUICK) {
      if (g_selIdx == 2) { g_pagerMode = !g_pagerMode; saveConfig(); g_dirty = true; }
      else if (g_selIdx == 0) runSetupMode();
      else if (g_selIdx == 3) launchLteSdrPartition();
    } else {
      launchHuntFromSelection();
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(TDECK_POWERON, OUTPUT);
  digitalWrite(TDECK_POWERON, HIGH);
  delay(500);

  pinMode(TDECK_TFT_CS, OUTPUT);  digitalWrite(TDECK_TFT_CS, HIGH);
  pinMode(TDECK_SD_CS, OUTPUT);   digitalWrite(TDECK_SD_CS, HIGH);
  pinMode(TDECK_LORA_CS, OUTPUT); digitalWrite(TDECK_LORA_CS, HIGH);

  pinMode(TDECK_TB_UP, INPUT_PULLUP);
  pinMode(TDECK_TB_DOWN, INPUT_PULLUP);
  pinMode(TDECK_TB_LEFT, INPUT_PULLUP);
  pinMode(TDECK_TB_RIGHT, INPUT_PULLUP);
  pinMode(TDECK_TB_CLICK, INPUT_PULLUP);
  g_tbPrevUp = digitalRead(TDECK_TB_UP); g_tbPrevDn = digitalRead(TDECK_TB_DOWN);
  g_tbPrevLt = digitalRead(TDECK_TB_LEFT); g_tbPrevRt = digitalRead(TDECK_TB_RIGHT);
  g_tbPrevClk = digitalRead(TDECK_TB_CLICK);

  Wire.begin(TDECK_I2C_SDA, TDECK_I2C_SCL);
  SPI.begin(TDECK_SPI_SCK, TDECK_SPI_MISO, TDECK_SPI_MOSI);

  loadConfig();
  g_tft.init();
  g_tft.setRotation(1);
  g_canvas.setColorDepth(8);
  g_canvasReady = (g_canvas.createSprite(320, 240) != nullptr);
  applyLights();
  initTouchGT911();

  // RayScout Official Owl Logo Boot Splash (Full 24-bit JPEG)
  g_tft.fillScreen(0x0000);
  int lx = (320 - RAYSCOUT_OWL_SPLASH_SIZE) / 2;
  int ly = 14;
  g_tft.drawJpg(RAYSCOUT_OWL_SPLASH_JPG, RAYSCOUT_OWL_SPLASH_JPG_LEN, lx, ly);
  g_tft.drawRoundRect(lx - 2, ly - 2, RAYSCOUT_OWL_SPLASH_SIZE + 4, RAYSCOUT_OWL_SPLASH_SIZE + 4, 12, C_BORDER);
  g_tft.setTextDatum(MC_DATUM);
  g_tft.setFont(&fonts::Font0); g_tft.setTextColor(C_TEAL, 0x0000); g_tft.drawString("RF SENTINEL v0.9  //  T-DECK PLUS", 160, 212);
  g_tft.setTextDatum(TL_DATUM);

  Serial1.begin(g_gpsBaud, SERIAL_8N1, TDECK_GPS_RX, TDECK_GPS_TX);
  initLoRa();

  if (digitalRead(TDECK_TB_CLICK) == LOW || (!g_pagerMode && g_ssid == "Orbic-Speed-4G")) {
    runSetupMode();
  }

  if (!g_pagerMode) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(g_ssid.c_str(), g_pass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 9000) { drainGPS(); delay(150); }
    if (WiFi.status() == WL_CONNECTED) pollOrbicHub();
  }
  g_dirty = true;
}

void loop() {
  drainGPS();
  pollLoRaRx();
  handleInputs();
  // Always flush UI changes IMMEDIATELY before any network/BLE work!
  if (g_dirty) renderAll();

  uint32_t now = millis();
  if (!g_pagerMode) {
    uint32_t pollInt = (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty()) ? TDECK_GEIGER_MS : TDECK_POLL_MS;
    if (g_needPoll || (now - g_lastPoll) >= pollInt) {
      g_needPoll = false;
      g_lastPoll = now;
      if (WiFi.status() != WL_CONNECTED) WiFi.reconnect();
      else pollOrbicHub();
    }
    if (g_scr != SCR_SPECTRUM && (now - g_lastSensorSync) >= 14000 && (now - g_lastUserInputMs) >= 4000) {
      g_lastSensorSync = now;
      runQuickBLEScan();
      pushSensorBatchToOrbic();
    }
  }

  if (g_dirty) renderAll();
  delay(15);
}
