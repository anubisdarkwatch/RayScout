#include <Arduino.h>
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

// Official LilyGO T-Deck / T-Deck Plus LovyanGFX ST7789 Display Driver (SPI2, shared with SX1262 & SD)
class LGFX_TDeck : public lgfx::LGFX_Device {
  lgfx::Bus_SPI      _bus;
  lgfx::Light_PWM    _light;
  lgfx::Panel_ST7789 _panel;
public:
  LGFX_TDeck() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;
      cfg.spi_mode   = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read  = 16000000;
      cfg.spi_3wire  = false;
      cfg.use_lock   = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk   = TDECK_SPI_SCK;   // 40
      cfg.pin_mosi   = TDECK_SPI_MOSI;  // 41
      cfg.pin_miso   = TDECK_SPI_MISO;  // 38
      cfg.pin_dc     = TDECK_TFT_DC;    // 11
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

// RayScout Tactical Dark Palette (RGB565)
static const uint16_t C_BG     = 0x0861; // #0b0f14
static const uint16_t C_PANEL  = 0x10C4; // #121821
static const uint16_t C_BORDER = 0x2188; // #233042
static const uint16_t C_TEXT   = 0xDF3E; // #dce6f2
static const uint16_t C_MUTED  = 0x84B5; // #8294aa
static const uint16_t C_ACCENT = 0x3DFF; // #38bdf8
static const uint16_t C_OK     = 0x262B; // #22c55e
static const uint16_t C_WARN   = 0xFCE1; // #f59e0b
static const uint16_t C_HIGH   = 0xEA28; // #ef4444
static const uint16_t C_PURPLE = 0xAA9E; // #a855f7
static const uint16_t C_ORANGE = 0xFC87; // #fb923c

enum DeckTab { TAB_RADAR = 0, TAB_ALERTS = 1, TAB_TRACKERS = 2, TAB_GEIGER = 3 };

struct SensorObs {
  String type, id, name, authMode, mfgId, trackerTag, ridHex, source;
  int channel = 0, frequency = 0, rssi = -90;
  std::vector<String> serviceUuids;
};

struct HubStatus {
  bool online = false;
  int wifi = 0, cell = 0, ble = 0, probe = 0, lora = 0, alertsOpen = 0;
  float driveMi = 0.0f, netPerMin = 0.0f;
  bool rhReachable = false, rhRec = false;
  int rhHigh = 0, rhWarns = 0, rhBatt = -1;
};

struct RadarDot { String id, type; int rssi = -90; bool drone = false; };
struct AlertRow { String id, sev, title, detail, devId; };
struct TrackerRow { String id, kind, trend; int rssi = -90, best = -90; long durS = 0; };
struct PagerMsg { String text; float rssi = 0, snr = 0; uint32_t ageMs = 0; };

// Hardware instances (shared SPI2 bus: SCK=40, MISO=38, MOSI=41)
static LGFX_TDeck g_tft;
static SX1262 g_lora = new Module(TDECK_LORA_CS, TDECK_LORA_DIO1, TDECK_LORA_RST, TDECK_LORA_BUSY, SPI);
static TinyGPSPlus g_gps;
static Preferences g_prefs;

static volatile bool g_loraRxFlag = false;
static bool g_loraReady = false;
static bool g_gpsAutoSwitched = false;
static uint32_t g_gpsBaud = 38400; // Start at u-blox MIA-M10Q; auto-falls back to 9600 (L76K)
static bool g_gpsEverSeen = false;

// Runtime config
static String g_ssid, g_pass, g_hubBase, g_nodeId;
static bool g_pagerMode = false;

// UI & State
static DeckTab g_tab = TAB_RADAR;
static int g_selIdx = 0;
static int g_brightLevel = 2; // 0=low, 1=med, 2=high
static bool g_dirty = true;
static uint32_t g_lastPoll = 0;
static uint32_t g_lastSensorSync = 0;

static HubStatus g_st;
static std::vector<SensorObs> g_outBatch;
static std::vector<RadarDot> g_dots;
static std::vector<AlertRow> g_alerts;
static std::vector<TrackerRow> g_trackers;
static std::vector<PagerMsg> g_pagerLog;

// Geiger Foxhunt state
static String g_huntId, g_huntName, g_huntTrend = "steady";
static int g_huntRssi = -95, g_huntBest = -95;
static std::vector<int> g_huntHist;

// Trackball edge debounce
static uint8_t g_tbPrevUp = 1, g_tbPrevDn = 1, g_tbPrevLt = 1, g_tbPrevRt = 1, g_tbPrevClk = 1;

ICACHE_RAM_ATTR void onLoRaRx() { g_loraRxFlag = true; }

static uint32_t hashStr(const String &s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
  return h;
}

static int readBatteryPct() {
  int mv = analogReadMilliVolts(TDECK_BAT_ADC) * 2;
  if (mv < 2500) return -1;
  return constrain((mv - 3300) * 100 / (4200 - 3300), 0, 100);
}

static void applyBacklight() {
  const uint8_t tftDuty[3] = {75, 165, 255};
  const uint8_t kbDuty[3]  = {0, 60, 180};
  g_tft.setBrightness(tftDuty[g_brightLevel % 3]);
  Wire.beginTransmission(TDECK_KB_ADDR);
  Wire.write((uint8_t)0x01); // T-Deck ESP32-C3 keyboard backlight command
  Wire.write(kbDuty[g_brightLevel % 3]);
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

static void loadConfig() {
  g_prefs.begin("rs_tdeck", true);
  g_ssid      = g_prefs.getString("ssid", ORBIC_WIFI_SSID);
  g_pass      = g_prefs.getString("pass", ORBIC_WIFI_PASS);
  g_hubBase   = g_prefs.getString("hub", ORBIC_HUB_BASE);
  g_nodeId    = g_prefs.getString("node", TDECK_NODE_ID);
  g_pagerMode = g_prefs.getBool("pager", false);
  g_prefs.end();
}

static void saveConfig() {
  g_prefs.begin("rs_tdeck", false);
  g_prefs.putString("ssid", g_ssid);
  g_prefs.putString("pass", g_pass);
  g_prefs.putString("hub", g_hubBase);
  g_prefs.putString("node", g_nodeId);
  g_prefs.putBool("pager", g_pagerMode);
  g_prefs.end();
}

static void drainGPS() {
  while (Serial1.available() > 0) {
    if (g_gps.encode(Serial1.read())) {
      g_gpsEverSeen = true;
    }
  }
  // Auto-detect T-Deck Plus GPS baud (38400 MIA-M10Q vs 9600 L76K)
  if (!g_gpsAutoSwitched && !g_gpsEverSeen && millis() > 7000 && g_gps.charsProcessed() < 20) {
    g_gpsAutoSwitched = true;
    g_gpsBaud = (g_gpsBaud == 38400) ? 9600 : 38400;
    Serial1.updateBaudRate(g_gpsBaud);
    Serial.printf("[GPS] Auto-switched baud to %lu\n", (unsigned long)g_gpsBaud);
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
    Serial.println("[LoRa] T-Deck SX1262 ready on 906.875 MHz");
  } else {
    Serial.printf("[LoRa] SX1262 init failed (%d)\n", st);
  }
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
    float rssi = g_lora.getRSSI();
    float snr  = g_lora.getSNR();

    // Record in Pager log
    PagerMsg pm;
    String rawTxt = String((const char *)buf);
    if (rawTxt.startsWith("RS|")) {
      pm.text = rawTxt.substring(3);
    } else if (len >= 16) {
      uint32_t fromNode = (uint32_t)buf[4] | ((uint32_t)buf[5] << 8) | ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 24);
      char mBuf[48];
      snprintf(mBuf, sizeof(mBuf), "MESH !%08lx (%uB)", (unsigned long)fromNode, (unsigned)len);
      pm.text = String(mBuf);
    } else {
      pm.text = "LoRa Packet " + String(len) + "B";
    }
    pm.rssi = rssi;
    pm.snr = snr;
    pm.ageMs = millis();
    g_pagerLog.insert(g_pagerLog.begin(), pm);
    if (g_pagerLog.size() > 12) g_pagerLog.pop_back();
    if (g_pagerMode) g_dirty = true;

    // Also queue for Orbic ingest when in Cyberdeck mode
    SensorObs o;
    o.type = "LORA";
    o.frequency = (int)TDECK_LORA_FREQ_MHZ;
    o.rssi = (int)rssi;
    o.source = "tdeck_lora";
    if (len >= 16) {
      uint32_t fromNode = (uint32_t)buf[4] | ((uint32_t)buf[5] << 8) | ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 24);
      char idBuf[24];
      snprintf(idBuf, sizeof(idBuf), "MESH-!%08lx", (unsigned long)fromNode);
      o.id = String(idBuf);
      o.name = pm.text;
      o.authMode = "[MESHTASTIC]";
    } else {
      o.id = "LORA-TDECK";
      o.name = pm.text;
      o.authMode = "[LORA-915]";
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

// Fast BLE 5.0 scan feeding AirTag Continuity, Tile, SmartTag, and OpenDroneID 0xFFFA into Orbic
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
    o.id = String(dev.getAddress().toString().c_str());
    o.id.toUpperCase();
    o.name = dev.haveName() ? String(dev.getName().c_str()) : "";
    o.authMode = "[BLE]";
    o.channel = 37;
    o.frequency = 2402;
    o.rssi = dev.getRSSI();
    o.source = "tdeck_ble";

    if (dev.haveManufacturerData()) {
      std::string m = dev.getManufacturerData();
      if (m.size() >= 2) {
        uint16_t cid = (uint8_t)m[0] | ((uint16_t)(uint8_t)m[1] << 8);
        char hex[8];
        snprintf(hex, sizeof(hex), "0x%04X", cid);
        o.mfgId = String(hex);
        // Zero-noise Apple FindMy / AirTag Continuity check (0x12 / 0x19)
        if (cid == 0x004C && m.size() >= 4 && ((uint8_t)m[2] == 0x12 || (uint8_t)m[2] == 0x19)) {
          o.trackerTag = "airtag_separated";
          if (o.name.isEmpty()) o.name = "Apple AirTag/FindMy";
        }
      }
    }
    if (dev.haveServiceUUID()) {
      for (int s = 0; s < dev.getServiceUUIDCount(); s++) {
        String u = String(dev.getServiceUUID(s).toString().c_str());
        u.toUpperCase();
        o.serviceUuids.push_back(u);
        if (u.indexOf("FEED") >= 0 || u.indexOf("FEEC") >= 0) o.trackerTag = "tile";
        else if (u.indexOf("FD5A") >= 0) o.trackerTag = "smarttag";
        else if (u.indexOf("FE33") >= 0) o.trackerTag = "chipolo";
      }
    }
    if (dev.haveServiceData()) {
      for (int s = 0; s < dev.getServiceDataCount(); s++) {
        String u = String(dev.getServiceDataUUID(s).toString().c_str());
        u.toUpperCase();
        if (u.indexOf("FFFA") >= 0) {
          std::string raw = dev.getServiceData(s);
          String hex;
          for (size_t b = 0; b < raw.size(); b++) {
            char h[3]; snprintf(h, sizeof(h), "%02X", (uint8_t)raw[b]); hex += h;
          }
          o.ridHex = hex;
        }
      }
    }
    g_outBatch.push_back(o);
  }
  scan->clearResults();
  NimBLEDevice::deinit(true);
}

// --- Dual Setup Mode: Type on T-Deck QWERTY Keyboard OR Join RayScout-TDeck-Setup AP ---
static void runSetupMode() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(TDECK_SETUP_AP_SSID);

  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());
  WebServer srv(80);
  bool done = false;

  // Interactive on-device fields (0=SSID, 1=Pass, 2=Save, 3=Pager Only)
  int field = 0;
  String editSsid = (g_ssid == "Orbic-Speed-4G") ? "" : g_ssid;
  String editPass = (g_pass == "change-me-to-orbic-password") ? "" : g_pass;

  auto drawSetup = [&]() {
    digitalWrite(TDECK_LORA_CS, HIGH);
    digitalWrite(TDECK_SD_CS, HIGH);
    g_tft.startWrite();
    g_tft.fillScreen(C_BG);
    g_tft.fillRect(0, 0, 320, 26, C_PANEL);
    g_tft.setTextColor(C_ACCENT);
    g_tft.setTextSize(2);
    g_tft.setCursor(8, 5);
    g_tft.print("RAYSCOUT T-DECK SETUP");

    g_tft.setTextSize(1);
    g_tft.setTextColor(C_MUTED);
    g_tft.setCursor(8, 34);
    g_tft.print("Type on QWERTY (Enter=Next) OR phone Wi-Fi:");
    g_tft.setTextColor(C_OK);
    g_tft.setCursor(8, 46);
    g_tft.print("AP: " TDECK_SETUP_AP_SSID " -> http://192.168.4.1");

    // SSID field
    g_tft.drawRect(8, 66, 304, 34, field == 0 ? C_ACCENT : C_BORDER);
    g_tft.setTextColor(C_MUTED); g_tft.setCursor(14, 70); g_tft.print("Orbic Wi-Fi SSID:");
    g_tft.setTextColor(C_TEXT);  g_tft.setCursor(14, 84); g_tft.print(editSsid + (field == 0 ? "_" : ""));

    // Password field
    g_tft.drawRect(8, 108, 304, 34, field == 1 ? C_ACCENT : C_BORDER);
    g_tft.setTextColor(C_MUTED); g_tft.setCursor(14, 112); g_tft.print("Orbic Wi-Fi Password:");
    g_tft.setTextColor(C_TEXT);  g_tft.setCursor(14, 126); g_tft.print(editPass + (field == 1 ? "_" : ""));

    // Action buttons
    g_tft.fillRoundRect(8, 154, 146, 30, 5, field == 2 ? C_OK : C_PANEL);
    g_tft.setTextColor(field == 2 ? C_BG : C_OK); g_tft.setCursor(26, 165); g_tft.print("[SAVE & CONNECT]");

    g_tft.fillRoundRect(166, 154, 146, 30, 5, field == 3 ? C_WARN : C_PANEL);
    g_tft.setTextColor(field == 3 ? C_BG : C_WARN); g_tft.setCursor(178, 165); g_tft.print("[915MHz PAGER ONLY]");

    g_tft.setTextColor(C_MUTED);
    g_tft.setCursor(8, 204);
    g_tft.print("Tip: Backspace deletes. Click trackball or Enter to confirm.");
    g_tft.endWrite();
  };

  auto sendWeb = [&]() {
    String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<title>RayScout T-Deck Setup</title><style>body{font-family:monospace;background:#0b0f14;color:#dce6f2;padding:20px;max-width:460px;margin:auto}"
                  "input,select{width:100%;padding:10px;margin:6px 0 14px;background:#121821;color:#fff;border:1px solid #233042;border-radius:6px;box-sizing:border-box}"
                  "button{width:100%;padding:12px;background:#0c4a6e;color:#fff;border:1px solid #38bdf8;border-radius:6px;font-weight:bold}</style></head><body>"
                  "<h2 style='color:#38bdf8'>RayScout T-Deck Plus Setup</h2><form method='POST' action='/save'>"
                  "<label>Orbic Wi-Fi SSID</label><input name='ssid' value='" + g_ssid + "' required>"
                  "<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='" + g_pass + "'>"
                  "<label>Orbic Hub URL</label><input name='hub' value='" + g_hubBase + "' required>"
                  "<label>Startup Mode</label><select name='mode'><option value='cyberdeck'>Cyberdeck (Orbic Wi-Fi + Sensors + HUD)</option>"
                  "<option value='pager'" + String(g_pagerMode ? " selected" : "") + ">Off-Grid 915 MHz LoRa Alert Pager</option></select>"
                  "<button type='submit'>Save &amp; Reboot</button></form></body></html>";
    srv.send(200, "text/html", html);
  };
  srv.on("/", HTTP_GET, sendWeb);
  srv.onNotFound(sendWeb);
  srv.on("/save", HTTP_POST, [&]() {
    g_ssid = srv.arg("ssid"); g_ssid.trim();
    g_pass = srv.arg("pass");
    g_hubBase = srv.arg("hub"); g_hubBase.trim();
    g_pagerMode = (srv.arg("mode") == "pager");
    saveConfig();
    srv.send(200, "text/html", "<html><body style='background:#0b0f14;color:#22c55e;font-family:monospace;padding:24px'><h2>Saved! Rebooting T-Deck...</h2></body></html>");
    done = true;
  });
  srv.begin();
  drawSetup();

  // Trackball uses Hall-effect sensors that can rest at either HIGH or LOW — must edge-trigger!
  uint8_t prevUp  = digitalRead(TDECK_TB_UP);
  uint8_t prevDn  = digitalRead(TDECK_TB_DOWN);
  uint8_t prevClk = digitalRead(TDECK_TB_CLICK);
  uint32_t lastTbMs = 0;

  while (!done) {
    dns.processNextRequest();
    srv.handleClient();
    char k = readKeyboard();
    if (k) {
      if (k == '\r' || k == '\n') {
        if (field == 0) field = 1;
        else if (field == 1) field = 2;
        else if (field == 2 && !editSsid.isEmpty()) {
          g_ssid = editSsid; g_pass = editPass; g_pagerMode = false;
          saveConfig(); done = true;
        } else if (field == 3) {
          g_pagerMode = true; saveConfig(); done = true;
        }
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

    uint8_t curUp  = digitalRead(TDECK_TB_UP);
    uint8_t curDn  = digitalRead(TDECK_TB_DOWN);
    uint8_t curClk = digitalRead(TDECK_TB_CLICK);
    uint32_t nowMs = millis();

    if (curDn != prevDn && (nowMs - lastTbMs) > 150) {
      field = (field + 1) % 4;
      lastTbMs = nowMs;
      drawSetup();
    } else if (curUp != prevUp && (nowMs - lastTbMs) > 150) {
      field = (field + 3) % 4;
      lastTbMs = nowMs;
      drawSetup();
    } else if (curClk == LOW && prevClk == HIGH && (nowMs - lastTbMs) > 200) {
      lastTbMs = nowMs;
      if (field == 2 && !editSsid.isEmpty()) { g_ssid = editSsid; g_pass = editPass; g_pagerMode = false; saveConfig(); done = true; }
      else if (field == 3) { g_pagerMode = true; saveConfig(); done = true; }
      else { field = (field + 1) % 4; drawSetup(); }
    }
    prevUp = curUp; prevDn = curDn; prevClk = curClk;
    delay(15);
  }
  delay(600);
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
  doc["node_id"] = g_nodeId;
  doc["role"] = "all";
  doc["has_lora"] = g_loraReady;
  doc["has_gps"] = g_gpsEverSeen;
  doc["has_oled"] = true;
  doc["uptime_sec"] = millis() / 1000;
  doc["deauth_frames"] = 0;

  if (g_gps.location.isValid() && g_gps.location.age() < 10000) {
    JsonObject g = doc["gps"].to<JsonObject>();
    g["lat"] = g_gps.location.lat();
    g["lon"] = g_gps.location.lng();
    g["alt"] = g_gps.altitude.isValid() ? g_gps.altitude.meters() : 0.0;
    g["acc"] = g_gps.hdop.isValid() ? (g_gps.hdop.hdop() * 5.0) : 6.0;
    g["valid"] = true;
    g["source"] = "tdeck_gps";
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

  String payload;
  serializeJson(doc, payload);
  HTTPClient http;
  http.begin(g_hubBase + "/api/v1/ingest");
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(2500);
  int code = http.POST(payload);
  if (code >= 200 && code < 300) {
    g_outBatch.clear();
    JsonDocument resp;
    if (deserializeJson(resp, http.getString()) == DeserializationError::Ok) {
      for (JsonVariant v : resp["lora_alerts"].as<JsonArray>()) {
        transmitLoRaAlert(v.as<String>());
      }
    }
  }
  http.end();
}

static void pollOrbicHub() {
  JsonDocument doc;
  if (!httpGetJson("/api/v1/status", doc)) {
    g_st.online = false;
    g_dirty = true;
    return;
  }
  g_st.online      = true;
  g_st.wifi        = doc["stats"]["wifi"] | 0;
  g_st.cell        = doc["stats"]["cell"] | 0;
  g_st.ble         = doc["stats"]["ble"] | 0;
  g_st.probe       = doc["stats"]["probe"] | 0;
  g_st.lora        = doc["stats"]["lora"] | 0;
  g_st.alertsOpen  = doc["stats"]["alerts_open"] | 0;
  g_st.driveMi     = doc["drive"]["distance_mi"] | 0.0f;
  g_st.netPerMin   = doc["drive"]["networks_per_min"] | 0.0f;
  g_st.rhReachable = doc["rayhunter"]["reachable"] | false;
  g_st.rhRec       = doc["rayhunter"]["active_recording"] | false;
  g_st.rhHigh      = doc["rayhunter"]["high_warnings"] | 0;
  g_st.rhWarns     = doc["rayhunter"]["warning_count"] | 0;
  g_st.rhBatt      = doc["rayhunter"]["battery_level"] | -1;

  if (g_tab == TAB_RADAR) {
    JsonDocument od;
    if (httpGetJson("/api/v1/observations?limit=40", od)) {
      g_dots.clear();
      for (JsonObject o : od.as<JsonArray>()) {
        RadarDot d;
        d.id = String(o["id"] | "");
        d.type = String(o["type"] | "WIFI");
        d.rssi = o["rssi"] | -90;
        d.drone = !o["remote_id"].isNull();
        g_dots.push_back(d);
      }
    }
  } else if (g_tab == TAB_ALERTS) {
    JsonDocument ad;
    if (httpGetJson("/api/v1/alerts", ad)) {
      g_alerts.clear();
      for (JsonObject a : ad.as<JsonArray>()) {
        if (g_alerts.size() >= 6) break;
        AlertRow r;
        r.id = String(a["id"] | "");
        r.sev = String(a["severity"] | "info");
        r.title = String(a["title"] | "");
        r.detail = String(a["detail"] | "");
        r.devId = String(a["device_id"] | "");
        g_alerts.push_back(r);
      }
    }
  } else if (g_tab == TAB_TRACKERS) {
    JsonDocument td;
    if (httpGetJson("/api/v1/trackers", td)) {
      g_trackers.clear();
      for (JsonObject t : td.as<JsonArray>()) {
        if (g_trackers.size() >= 6) break;
        TrackerRow r;
        r.id = String(t["id"] | "");
        r.kind = String(t["kind"] | "Tracker");
        r.trend = String(t["trend"] | "steady");
        r.rssi = t["rssi"] | -90;
        r.best = t["best_rssi"] | -90;
        r.durS = t["duration_s"] | 0;
        g_trackers.push_back(r);
      }
    }
  } else if (g_tab == TAB_GEIGER && !g_huntId.isEmpty()) {
    JsonDocument hd;
    if (httpGetJson("/api/v1/hunt?id=" + g_huntId, hd)) {
      g_huntRssi  = hd["observation"]["rssi"] | -95;
      g_huntBest  = hd["observation"]["best_rssi"] | g_huntRssi;
      g_huntName  = String(hd["observation"]["name"] | g_huntId);
      g_huntTrend = String(hd["trend"] | "steady");
      g_huntHist.clear();
      for (JsonObject s : hd["history"].as<JsonArray>()) g_huntHist.push_back(s["rssi"] | -95);
    }
  }
  g_dirty = true;
}

// --- 320x240 Cyberdeck Rendering ---
static void drawScreen() {
  digitalWrite(TDECK_LORA_CS, HIGH);
  digitalWrite(TDECK_SD_CS, HIGH);
  g_tft.startWrite();
  g_tft.fillScreen(C_BG);

  // Header bar (22px)
  g_tft.fillRect(0, 0, 320, 22, C_PANEL);
  g_tft.drawFastHLine(0, 21, 320, C_BORDER);
  g_tft.setTextSize(1);
  g_tft.setTextColor(C_ACCENT);
  g_tft.setCursor(6, 7);
  g_tft.print(g_pagerMode ? "RAYSCOUT PAGER 915MHz" : "RAYSCOUT T-DECK v0.6");

  int bat = readBatteryPct();
  bool gpsOk = g_gps.location.isValid() && g_gps.location.age() < 10000;
  g_tft.setCursor(168, 7);
  g_tft.setTextColor(gpsOk ? C_OK : C_MUTED);
  g_tft.print(gpsOk ? "GPS " : "--- ");
  g_tft.setTextColor(g_loraReady ? C_PURPLE : C_MUTED);
  g_tft.print(g_loraReady ? "LR " : "-- ");
  g_tft.setTextColor(C_TEXT);
  if (bat >= 0) g_tft.printf("BAT:%d%%", bat);

  if (g_pagerMode) {
    // Off-Grid 915 MHz LoRa Alert Pager View
    g_tft.fillRect(0, 22, 320, 22, 0x10C4);
    g_tft.setTextColor(C_WARN);
    g_tft.setCursor(6, 29);
    g_tft.print("OFF-GRID LORA RX (906.875MHz) | [P]=Hub [C]=Setup");
    int y = 50;
    if (g_pagerLog.empty()) {
      g_tft.setTextColor(C_MUTED);
      g_tft.setCursor(28, 120);
      g_tft.print("Listening for Orbic LoRa alerts & Meshtastic...");
    } else {
      for (size_t i = 0; i < g_pagerLog.size() && y < 218; i++) {
        const auto &m = g_pagerLog[i];
        bool isHigh = m.text.indexOf("HIGH") >= 0;
        g_tft.fillRoundRect(6, y, 308, 30, 4, C_PANEL);
        g_tft.fillRect(6, y, 4, 30, isHigh ? C_HIGH : C_ACCENT);
        g_tft.setTextColor(isHigh ? C_HIGH : C_TEXT);
        g_tft.setCursor(14, y + 5);
        g_tft.print(m.text.substring(0, 46));
        g_tft.setTextColor(C_MUTED);
        g_tft.setCursor(14, y + 17);
        g_tft.printf("RSSI: %.0f dBm  SNR: %.1f dB", m.rssi, m.snr);
        y += 34;
      }
    }
    g_tft.endWrite();
    g_dirty = false;
    return;
  }

  // EFF Rayhunter Sentinel Banner (22px)
  uint16_t rhBg  = g_st.rhHigh > 0 ? 0x4800 : (g_st.rhWarns > 0 ? 0x41E0 : (g_st.rhReachable ? 0x09C4 : C_PANEL));
  uint16_t rhCol = g_st.rhHigh > 0 ? C_HIGH : (g_st.rhWarns > 0 ? C_WARN : (g_st.rhReachable ? C_OK : C_MUTED));
  g_tft.fillRect(0, 22, 320, 22, rhBg);
  g_tft.fillRect(0, 22, 4, 22, rhCol);
  g_tft.setTextColor(rhCol);
  g_tft.setCursor(10, 29);
  if (!g_st.online) g_tft.print("ORBIC HUB OFFLINE ([C]=Wi-Fi, [P]=LoRa Pager)");
  else if (!g_st.rhReachable) g_tft.print("EFF RAYHUNTER: OFFLINE");
  else if (g_st.rhHigh > 0) g_tft.printf("RAYHUNTER HIGH ALERT (%d)!", g_st.rhHigh);
  else if (g_st.rhWarns > 0) g_tft.printf("RAYHUNTER WARN (%d)", g_st.rhWarns);
  else g_tft.print(g_st.rhRec ? "EFF RAYHUNTER: ALL CLEAR • REC" : "EFF RAYHUNTER: ALL CLEAR");
  if (g_st.online && g_st.rhBatt >= 0) {
    g_tft.setTextColor(C_TEXT);
    g_tft.setCursor(256, 29);
    g_tft.printf("ORB:%d%%", g_st.rhBatt);
  }

  // Body area: y = 46..212 (166px)
  if (g_tab == TAB_RADAR) {
    int cx = 92, cy = 129, maxR = 72;
    for (int i = 1; i <= 3; i++) g_tft.drawCircle(cx, cy, maxR * i / 3, C_BORDER);
    g_tft.drawFastHLine(cx - maxR, cy, maxR * 2, C_BORDER);
    g_tft.drawFastVLine(cx, cy - maxR, maxR * 2, C_BORDER);
    for (const auto &d : g_dots) {
      int r = constrain(d.rssi, -100, -30);
      int dist = max(8, (int)(((float)(r + 30) / -70.0f) * maxR));
      float ang = ((hashStr(d.id) % 3600) / 3600.0f) * 6.28318f;
      uint16_t col = d.drone ? C_ORANGE : (d.type == "BLE" ? C_PURPLE : (d.type == "LTE" ? C_OK : C_ACCENT));
      g_tft.fillCircle(cx + (int)(cosf(ang) * dist), cy + (int)(sinf(ang) * dist), d.drone ? 4 : 2, col);
    }
    g_tft.fillCircle(cx, cy, 3, C_ACCENT);

    // Right stats column (x=182..314)
    struct StatCard { const char *k; String v; uint16_t c; };
    StatCard sc[5] = {
      {"WI-FI APs", String(g_st.wifi), C_ACCENT},
      {"BLE DEVS",  String(g_st.ble),  C_PURPLE},
      {"CELL/LORA", String(g_st.cell) + " / " + String(g_st.lora), C_OK},
      {"DRIVE",     String(g_st.driveMi, 1) + "mi " + String(g_st.netPerMin, 0) + "/m", C_TEXT},
      {"ALERTS",    String(g_st.alertsOpen), g_st.alertsOpen > 0 ? C_HIGH : C_OK}
    };
    for (int i = 0; i < 5; i++) {
      int y = 50 + i * 32;
      g_tft.fillRoundRect(182, y, 132, 28, 4, C_PANEL);
      g_tft.drawRoundRect(182, y, 132, 28, 4, C_BORDER);
      g_tft.setTextColor(C_MUTED); g_tft.setCursor(188, y + 4);  g_tft.print(sc[i].k);
      g_tft.setTextColor(sc[i].c); g_tft.setCursor(188, y + 16); g_tft.print(sc[i].v);
    }
  } else if (g_tab == TAB_ALERTS) {
    if (g_alerts.empty()) {
      g_tft.setTextColor(C_MUTED); g_tft.setCursor(55, 125); g_tft.print("No alerts yet.");
    } else {
      for (size_t i = 0; i < g_alerts.size() && i < 5; i++) {
        int y = 50 + (int)i * 32;
        bool sel = ((int)i == g_selIdx);
        uint16_t acc = g_alerts[i].sev == "high" ? C_HIGH : (g_alerts[i].sev == "warn" ? C_WARN : C_ACCENT);
        g_tft.fillRoundRect(6, y, 308, 28, 4, C_PANEL);
        g_tft.drawRoundRect(6, y, 308, 28, 4, sel ? C_ACCENT : C_BORDER);
        g_tft.fillRect(6, y, 4, 28, acc);
        g_tft.setTextColor(acc); g_tft.setCursor(14, y + 4); g_tft.print(g_alerts[i].title.substring(0, 44));
        g_tft.setTextColor(C_MUTED); g_tft.setCursor(14, y + 16); g_tft.print(g_alerts[i].detail.substring(0, 48));
      }
    }
  } else if (g_tab == TAB_TRACKERS) {
    if (g_trackers.empty()) {
      g_tft.setTextColor(C_MUTED); g_tft.setCursor(28, 125); g_tft.print("No BLE Trackers (AirTag/Tile) seen yet.");
    } else {
      for (size_t i = 0; i < g_trackers.size() && i < 5; i++) {
        int y = 50 + (int)i * 32;
        bool sel = ((int)i == g_selIdx);
        uint16_t tc = g_trackers[i].trend == "closer" ? C_HIGH : (g_trackers[i].trend == "away" ? C_OK : C_ACCENT);
        g_tft.fillRoundRect(6, y, 308, 28, 4, C_PANEL);
        g_tft.drawRoundRect(6, y, 308, 28, 4, sel ? C_OK : C_BORDER);
        g_tft.setTextColor(C_TEXT); g_tft.setCursor(12, y + 4); g_tft.print(g_trackers[i].kind + " " + g_trackers[i].id);
        g_tft.setTextColor(tc); g_tft.setCursor(12, y + 16);
        g_tft.printf("%d dBm [%s]  Enter=HUNT", g_trackers[i].rssi, g_trackers[i].trend.c_str());
      }
    }
  } else if (g_tab == TAB_GEIGER) {
    if (g_huntId.isEmpty()) {
      g_tft.setTextColor(C_MUTED); g_tft.setCursor(24, 120); g_tft.print("Select a Tracker/Alert + Enter to Hunt!");
    } else {
      g_tft.setTextColor(C_ACCENT); g_tft.setCursor(10, 52); g_tft.print("HUNT: " + g_huntName.substring(0, 20) + " (" + g_huntId + ")");
      uint16_t rc = g_huntRssi >= -55 ? C_HIGH : (g_huntRssi >= -75 ? C_WARN : C_OK);
      g_tft.setTextSize(3); g_tft.setTextColor(rc); g_tft.setCursor(80, 72); g_tft.printf("%d dBm", g_huntRssi);
      g_tft.setTextSize(1);
      int pct = constrain((g_huntRssi + 100) * 100 / 65, 4, 100);
      g_tft.drawRoundRect(10, 106, 300, 16, 4, C_BORDER);
      g_tft.fillRoundRect(12, 108, 296 * pct / 100, 12, 3, rc);

      // Rolling RSSI sparkline
      g_tft.fillRect(10, 130, 300, 74, C_PANEL);
      g_tft.drawRect(10, 130, 300, 74, C_BORDER);
      for (size_t i = 1; i < g_huntHist.size(); i++) {
        int x0 = 14 + (int)((i - 1) * 292 / max((size_t)1, g_huntHist.size() - 1));
        int x1 = 14 + (int)(i * 292 / max((size_t)1, g_huntHist.size() - 1));
        int y0 = 200 - constrain((g_huntHist[i - 1] + 100) * 66 / 65, 2, 66);
        int y1 = 200 - constrain((g_huntHist[i] + 100) * 66 / 65, 2, 66);
        g_tft.drawLine(x0, y0, x1, y1, C_OK);
      }
    }
  }

  // Bottom tab bar (26px, y=214..240)
  const char *tabs[4] = {"1:RADAR", "2:ALERT", "3:TRACK", "4:HUNT"};
  g_tft.fillRect(0, 214, 320, 26, C_PANEL);
  g_tft.drawFastHLine(0, 214, 320, C_BORDER);
  for (int i = 0; i < 4; i++) {
    bool act = ((int)g_tab == i);
    if (act) {
      g_tft.fillRect(i * 80 + 1, 215, 78, 24, 0x1148);
      g_tft.drawRect(i * 80 + 1, 215, 78, 24, C_ACCENT);
    }
    g_tft.setTextColor(act ? C_ACCENT : C_MUTED);
    g_tft.setCursor(i * 80 + 16, 223);
    g_tft.print(tabs[i]);
  }
  g_tft.endWrite();
  g_dirty = false;
}

static void handleInputs() {
  char k = readKeyboard();
  uint8_t up = digitalRead(TDECK_TB_UP), dn = digitalRead(TDECK_TB_DOWN);
  uint8_t lt = digitalRead(TDECK_TB_LEFT), rt = digitalRead(TDECK_TB_RIGHT);
  uint8_t ck = digitalRead(TDECK_TB_CLICK);

  bool goUp = (up == LOW && g_tbPrevUp == HIGH) || k == 'w' || k == 'W';
  bool goDn = (dn == LOW && g_tbPrevDn == HIGH) || k == 's' || k == 'S';
  bool goLt = (lt == LOW && g_tbPrevLt == HIGH);
  bool goRt = (rt == LOW && g_tbPrevRt == HIGH);
  bool goOk = (ck == LOW && g_tbPrevClk == HIGH) || k == '\r' || k == '\n';
  g_tbPrevUp = up; g_tbPrevDn = dn; g_tbPrevLt = lt; g_tbPrevRt = rt; g_tbPrevClk = ck;

  if (k == '1') { g_tab = TAB_RADAR; g_selIdx = 0; g_dirty = true; }
  else if (k == '2') { g_tab = TAB_ALERTS; g_selIdx = 0; pollOrbicHub(); }
  else if (k == '3') { g_tab = TAB_TRACKERS; g_selIdx = 0; pollOrbicHub(); }
  else if (k == '4') { g_tab = TAB_GEIGER; pollOrbicHub(); }
  else if (k == 'b' || k == 'B') { g_brightLevel = (g_brightLevel + 1) % 3; applyBacklight(); }
  else if (k == 'c' || k == 'C') { runSetupMode(); }
  else if (k == 'p' || k == 'P') {
    g_pagerMode = !g_pagerMode;
    saveConfig();
    if (!g_pagerMode && WiFi.status() != WL_CONNECTED) WiFi.begin(g_ssid.c_str(), g_pass.c_str());
    g_dirty = true;
  }

  if (goLt) { g_tab = (DeckTab)(((int)g_tab + 3) % 4); g_selIdx = 0; g_dirty = true; }
  if (goRt) { g_tab = (DeckTab)(((int)g_tab + 1) % 4); g_selIdx = 0; g_dirty = true; }
  if (goUp) { g_selIdx = max(0, g_selIdx - 1); g_dirty = true; }
  if (goDn) { g_selIdx = min(4, g_selIdx + 1); g_dirty = true; }
  if (goOk) {
    if (g_tab == TAB_TRACKERS && (size_t)g_selIdx < g_trackers.size()) {
      g_huntId = g_trackers[g_selIdx].id;
      g_huntName = g_trackers[g_selIdx].kind;
      g_tab = TAB_GEIGER;
      pollOrbicHub();
    } else if (g_tab == TAB_ALERTS && (size_t)g_selIdx < g_alerts.size() && !g_alerts[g_selIdx].devId.isEmpty()) {
      g_huntId = g_alerts[g_selIdx].devId;
      g_huntName = g_alerts[g_selIdx].title;
      g_tab = TAB_GEIGER;
      pollOrbicHub();
    }
  }
}

void setup() {
  Serial.begin(115200);

  // 1. CRITICAL: Power on T-Deck peripheral rail first!
  pinMode(TDECK_POWERON, OUTPUT);
  digitalWrite(TDECK_POWERON, HIGH);
  delay(500);

  // 2. Deselect ALL 3 shared SPI devices before SPI.begin()
  pinMode(TDECK_TFT_CS, OUTPUT);  digitalWrite(TDECK_TFT_CS, HIGH);
  pinMode(TDECK_SD_CS, OUTPUT);   digitalWrite(TDECK_SD_CS, HIGH);
  pinMode(TDECK_LORA_CS, OUTPUT); digitalWrite(TDECK_LORA_CS, HIGH);
  pinMode(TDECK_TFT_BL, OUTPUT);

  pinMode(TDECK_TB_UP, INPUT_PULLUP);
  pinMode(TDECK_TB_DOWN, INPUT_PULLUP);
  pinMode(TDECK_TB_LEFT, INPUT_PULLUP);
  pinMode(TDECK_TB_RIGHT, INPUT_PULLUP);
  pinMode(TDECK_TB_CLICK, INPUT_PULLUP);
  g_tbPrevUp  = digitalRead(TDECK_TB_UP);
  g_tbPrevDn  = digitalRead(TDECK_TB_DOWN);
  g_tbPrevLt  = digitalRead(TDECK_TB_LEFT);
  g_tbPrevRt  = digitalRead(TDECK_TB_RIGHT);
  g_tbPrevClk = digitalRead(TDECK_TB_CLICK);

  Wire.begin(TDECK_I2C_SDA, TDECK_I2C_SCL);
  SPI.begin(TDECK_SPI_SCK, TDECK_SPI_MISO, TDECK_SPI_MOSI);

  g_tft.init();
  g_tft.setRotation(1);
  applyBacklight();

  // Boot splash
  g_tft.fillScreen(C_BG);
  g_tft.setTextColor(C_ACCENT); g_tft.setTextSize(2); g_tft.setCursor(38, 86);
  g_tft.print("RAYSCOUT T-DECK v0.6");
  g_tft.setTextColor(C_MUTED); g_tft.setTextSize(1); g_tft.setCursor(46, 118);
  g_tft.print("Orbic RC400L Pocket Cyberdeck + LoRa");

  loadConfig();
  Serial1.begin(g_gpsBaud, SERIAL_8N1, TDECK_GPS_RX, TDECK_GPS_TX);
  initLoRa();

  // Hold trackball click at boot OR unconfigured SSID -> Setup
  if (digitalRead(TDECK_TB_CLICK) == LOW || (!g_pagerMode && g_ssid == "Orbic-Speed-4G")) {
    runSetupMode();
  }

  if (!g_pagerMode) {
    g_tft.setCursor(46, 138);
    g_tft.setTextColor(C_OK);
    g_tft.print("Joining Orbic: " + g_ssid);
    WiFi.mode(WIFI_STA);
    WiFi.begin(g_ssid.c_str(), g_pass.c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 10000) {
      drainGPS();
      delay(150);
    }
    if (WiFi.status() == WL_CONNECTED) {
      pollOrbicHub();
    }
  }
  g_dirty = true;
}

void loop() {
  drainGPS();
  pollLoRaRx();
  handleInputs();

  uint32_t now = millis();
  if (!g_pagerMode) {
    uint32_t pollInt = (g_tab == TAB_GEIGER) ? TDECK_GEIGER_MS : TDECK_POLL_MS;
    if ((now - g_lastPoll) >= pollInt) {
      g_lastPoll = now;
      if (WiFi.status() != WL_CONNECTED) {
        WiFi.reconnect();
      } else {
        pollOrbicHub();
      }
    }
    // Every 14s (outside fast Geiger hunting), sweep BLE 5.0 + push BLE/LoRa/GPS batch to Orbic
    if (g_tab != TAB_GEIGER && (now - g_lastSensorSync) >= 14000) {
      g_lastSensorSync = now;
      runQuickBLEScan();
      pushSensorBatchToOrbic();
    }
  }

  if (g_dirty) drawScreen();
  delay(20);
}
