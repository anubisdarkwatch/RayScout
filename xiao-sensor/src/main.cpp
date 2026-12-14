#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Update.h>
#include <esp_wifi.h>
#include <NimBLEDevice.h>
#include <ArduinoJson.h>
#include <TinyGPSPlus.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <vector>

#include "config.h"

static Adafruit_SSD1306 g_oled(128, 64, &Wire, -1);
static bool g_oledReady = false;
static int g_hubWifiCnt = 0, g_hubBleCnt = 0, g_hubCellCnt = 0, g_lastAlertLvl = 0;
static bool g_lastSyncOK = false;

#ifdef ENABLE_LORA_SX1262
#include <SPI.h>
#include <RadioLib.h>
SX1262 loraRadio = new Module(LORA_CS_PIN, LORA_DIO1_PIN, LORA_RST_PIN, LORA_BUSY_PIN);
volatile bool loraRxFlag = false;
bool loraReady = false;

#if defined(ESP32)
ICACHE_RAM_ATTR
#endif
void onLoRaRx() {
  loraRxFlag = true;
}
#endif

// Runtime configuration stored in ESP32 NVS (editable via RayScout-Setup captive portal)
struct RuntimeConfig {
  String ssid;
  String pass;
  String apPass;
  String hubUrl;
  String nodeId;
  String role; // "all", "ble_probe", "lora_gps", "pager"
};

static RuntimeConfig g_cfg;
static Preferences g_prefs;
static int g_syncFailures = 0;

struct SensorObs {
  String type;          // "BLE", "WIFI_PROBE", "LORA"
  String id;            // MAC or LoRa node/packet ID
  String name;          // BLE name, probed SSID, or LoRa telemetry summary
  String authMode;
  int channel;
  int frequency;
  int rssi;
  String mfgId;
  String trackerTag;    // e.g. "airtag_separated"
  String ridHex;        // Raw ASTM F3411 BLE 0xFFFA Service Data hex
  std::vector<String> serviceUuids;
  String source;
};

struct ProbeRecord {
  uint8_t mac[6];
  char ssid[33];
  int8_t rssi;
  uint8_t ch;
};

#define PROBE_RING_SIZE 48
static ProbeRecord g_probeRing[PROBE_RING_SIZE];
static volatile size_t g_probeHead = 0;

static std::vector<SensorObs> g_batch;
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t g_deauthFrames = 0;
static volatile uint8_t g_currentWifiCh = 1;

static TinyGPSPlus g_gps;
static bool g_gpsEverSeen = false;

// --- LED & Optional Piezo Buzzer Feedback ---
static void setLED(bool on) {
#if STATUS_LED_ACTIVE_LOW
  digitalWrite(STATUS_LED_PIN, on ? LOW : HIGH);
#else
  digitalWrite(STATUS_LED_PIN, on ? HIGH : LOW);
#endif
}

static void chirpBuzzer(int freqHz, int durationMs) {
#if BUZZER_PIN >= 0
  tone(BUZZER_PIN, freqHz, durationMs);
  delay(durationMs + 20);
  noTone(BUZZER_PIN);
#else
  (void)freqHz;
  (void)durationMs;
#endif
}

static void signalFeedback(int alertLevel) {
  if (alertLevel >= 2) {
    // High alert: rapid triple blink + urgent double beep
    for (int i = 0; i < 3; i++) {
      setLED(true);
      chirpBuzzer(2800, 90);
      setLED(false);
      delay(60);
    }
  } else if (alertLevel == 1) {
    // Warn alert: double blink + single chirp
    for (int i = 0; i < 2; i++) {
      setLED(true);
      delay(100);
      setLED(false);
      delay(80);
    }
    chirpBuzzer(1900, 80);
  } else {
    // Clean sync heartbeat: single brief blink
    setLED(true);
    delay(60);
    setLED(false);
  }
}

static String formatMac(const uint8_t *mac) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

static String toHex(const std::string &bytes) {
  static const char hexChars[] = "0123456789ABCDEF";
  String out;
  out.reserve(bytes.size() * 2);
  for (uint8_t b : bytes) {
    out += hexChars[(b >> 4) & 0x0F];
    out += hexChars[b & 0x0F];
  }
  return out;
}

static void initOLED() {
  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
  Wire.beginTransmission(OLED_I2C_ADDR);
  if (Wire.endTransmission() != 0) {
    return; // No OLED attached on D4/D5 — skip silently.
  }
  if (g_oled.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR)) {
    g_oledReady = true;
    g_oled.clearDisplay();
    g_oled.setTextColor(SSD1306_WHITE);
    g_oled.setTextSize(1);
    g_oled.setCursor(0, 0);
    g_oled.println("RAYSCOUT v0.5 HUD");
    g_oled.println(g_cfg.nodeId);
    g_oled.println("Booting radios...");
    g_oled.display();
    Serial.println("[OLED] SSD1306 128x64 auto-detected on GPIO5/6");
  }
}

static void updateOLED(const char *phase) {
  if (!g_oledReady) return;
  g_oled.clearDisplay();
  g_oled.setTextSize(1);
  g_oled.setCursor(0, 0);
  g_oled.printf("RAYSCOUT [%s]\n", g_lastSyncOK ? "LINK" : "SCAN");
  g_oled.printf("ID:%s\n", g_cfg.nodeId.substring(0, 14).c_str());
  g_oled.printf("W:%d B:%d C:%d\n", g_hubWifiCnt, g_hubBleCnt, g_hubCellCnt);
  g_oled.printf("GPS:%s ", (g_gps.location.isValid() && g_gps.location.age() < 10000) ? "LOCK" : "--");
#ifdef ENABLE_LORA_SX1262
  g_oled.printf("LR:%s\n", loraReady ? "OK" : "NO");
#else
  g_oled.println("LR:--");
#endif
  if (g_lastAlertLvl >= 2) g_oled.println("!! HIGH ALERT !!");
  else if (g_lastAlertLvl == 1) g_oled.println("! WARN ALERT !");
  else g_oled.printf("Phase: %s\n", phase);
  g_oled.display();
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

static bool hasSavedWifiPass() {
  return !g_cfg.pass.isEmpty() && g_cfg.pass != "change-me-passphrase";
}

static bool isConfigured() {
  return !g_cfg.ssid.isEmpty() && g_cfg.ssid != "Orbic-Speed-4G";
}

static void loadRuntimeConfig() {
  g_prefs.begin("rayscout", true);
  g_cfg.ssid   = g_prefs.getString("ssid", ORBIC_WIFI_SSID);
  g_cfg.pass   = g_prefs.getString("pass", ORBIC_WIFI_PASS);
  g_cfg.apPass = g_prefs.getString("ap_pass", SETUP_AP_PASS);
  if (g_cfg.apPass.length() < 8) g_cfg.apPass = SETUP_AP_PASS;
  g_cfg.hubUrl = g_prefs.getString("hub_url", ORBIC_HUB_URL);
  g_cfg.nodeId = g_prefs.getString("node_id", NODE_ID);
  g_cfg.role   = g_prefs.getString("role", SENSOR_ROLE);
  g_prefs.end();
}

static void saveRuntimeConfig(const String &ssid, const String &pass, const String &apPass,
                              const String &hubUrl, const String &nodeId, const String &role) {
  g_prefs.begin("rayscout", false);
  g_prefs.putString("ssid", ssid);
  g_prefs.putString("pass", pass);
  if (apPass.length() >= 8) g_prefs.putString("ap_pass", apPass);
  g_prefs.putString("hub_url", hubUrl);
  g_prefs.putString("node_id", nodeId);
  g_prefs.putString("role", role);
  g_prefs.end();
}

// --- Captive Portal Wi-Fi Setup (WPA2-Protected, Zero Password Leakage!) ---
static void runCaptiveSetupPortal() {
  String apPass = g_cfg.apPass.length() >= 8 ? g_cfg.apPass : String(SETUP_AP_PASS);
  Serial.printf("[Setup] Launching WPA2 setup AP '%s' (pass: %s) on 192.168.4.1...\n",
                SETUP_AP_SSID, apPass.c_str());
  if (g_oledReady) {
    g_oled.clearDisplay();
    g_oled.setTextSize(1);
    g_oled.setCursor(0, 0);
    g_oled.println("RAYSCOUT SETUP AP");
    g_oled.println("SSID: " SETUP_AP_SSID);
    g_oled.printf("PASS: %s\n", apPass.c_str());
    g_oled.println("URL: 192.168.4.1");
    g_oled.display();
  }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(SETUP_AP_SSID, apPass.c_str());
  delay(200);

  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());

  WebServer web(80);
  bool saved = false;

  auto sendForm = [&]() {
    String passHint = hasSavedWifiPass()
        ? "Leave blank to keep saved password"
        : "Enter Orbic Wi-Fi password";
    String reqAttr = hasSavedWifiPass() ? "" : " required";
    String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<title>RayScout XIAO Setup</title><style>body{font-family:monospace;background:#0b0f14;color:#dce6f2;padding:20px;max-width:460px;margin:auto}"
                  "input{width:100%;padding:10px;margin:6px 0 14px;background:#121821;color:#fff;border:1px solid #233042;border-radius:6px;box-sizing:border-box}"
                  "button{width:100%;padding:12px;background:#0c4a6e;color:#fff;border:1px solid #38bdf8;border-radius:6px;font-weight:bold;font-size:15px}</style></head><body>"
                  "<h2 style='color:#38bdf8'>RayScout XIAO S3 Setup</h2>"
                  "<p style='color:#8294aa'>Enter your Orbic RC400L 2.4 GHz hotspot Wi-Fi credentials. Saved permanently in NVS flash. Passwords are never echoed back.</p>"
                  "<form method='POST' action='/save'>"
                  "<label>Orbic Wi-Fi SSID</label><input name='ssid' value='" + htmlEscape(g_cfg.ssid) + "' required>"
                  "<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='' placeholder='" + passHint + "'" + reqAttr + ">"
                  "<label>Orbic Hub Ingest URL</label><input name='hub_url' value='" + htmlEscape(g_cfg.hubUrl) + "' required>"
                  "<label>Sensor Node ID</label><input name='node_id' value='" + htmlEscape(g_cfg.nodeId) + "' required>"
                  "<label>Sensor Role (for Multi-XIAO rigs)</label>"
                  "<select name='role' style='width:100%;padding:10px;margin:6px 0 14px;background:#121821;color:#fff;border:1px solid #233042;border-radius:6px'>"
                  "<option value='all'" + String(g_cfg.role == "all" ? " selected" : "") + ">All Radios (BLE + Probes + LoRa)</option>"
                  "<option value='ble_probe'" + String(g_cfg.role == "ble_probe" ? " selected" : "") + ">Dedicated BLE + Wi-Fi Probes (Fast)</option>"
                  "<option value='lora_gps'" + String(g_cfg.role == "lora_gps" ? " selected" : "") + ">Dedicated LoRa + Hardware GPS</option>"
                  "<option value='pager'" + String(g_cfg.role == "pager" ? " selected" : "") + ">Pocket LoRa Alert Pager (915 MHz RX)</option>"
                  "</select>"
                  "<label>Setup AP Password (optional, min 8 chars)</label><input name='ap_pass' type='password' value='' minlength='8' placeholder='Leave blank to keep current'>"
                  "<button type='submit'>Save &amp; Reboot</button></form></body></html>";
    web.send(200, "text/html", html);
  };

  web.on("/", HTTP_GET, sendForm);
  web.onNotFound(sendForm);
  web.on("/save", HTTP_POST, [&]() {
    String s = web.arg("ssid");
    String p = web.arg("pass");
    String ap = web.arg("ap_pass");
    String u = web.arg("hub_url");
    String n = web.arg("node_id");
    String r = web.arg("role");
    s.trim(); u.trim(); n.trim(); r.trim();
    if (r.isEmpty()) r = "all";
    // Preserve existing saved Wi-Fi password when left blank
    if (p.isEmpty() && hasSavedWifiPass()) {
      p = g_cfg.pass;
    }
    if (!ap.isEmpty() && ap.length() < 8) {
      web.send(400, "text/plain", "Setup AP password must be at least 8 characters.");
      return;
    }
    if (!s.isEmpty() && !u.isEmpty() && (r == "pager" || !p.isEmpty())) {
      saveRuntimeConfig(s, p, ap, u, n.isEmpty() ? String(NODE_ID) : n, r);
      web.send(200, "text/html", "<html><body style='font-family:monospace;background:#0b0f14;color:#22c55e;padding:24px'><h2>Saved!</h2><p>Rebooting XIAO to connect to your Orbic hotspot...</p></body></html>");
      saved = true;
    } else {
      web.send(400, "text/plain", "SSID, Wi-Fi password, and Hub URL are required.");
    }
  });

  web.begin();
  const uint32_t start = millis();
  uint32_t lastBlink = 0;
  bool ledState = false;

  while (!saved && (millis() - start) < SETUP_PORTAL_MS) {
    dns.processNextRequest();
    web.handleClient();
    if (millis() - lastBlink > 400) {
      ledState = !ledState;
      setLED(ledState);
      lastBlink = millis();
    }
    delay(10);
  }

  web.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);
  setLED(false);

  if (saved) {
    delay(800);
    ESP.restart();
  }
}

static void addOrUpdateObs(const SensorObs &item) {
  for (auto &ex : g_batch) {
    if (ex.type == item.type && ex.id == item.id) {
      if (item.rssi > ex.rssi) ex.rssi = item.rssi;
      if (ex.name.isEmpty() && !item.name.isEmpty()) ex.name = item.name;
      if (ex.mfgId.isEmpty() && !item.mfgId.isEmpty()) ex.mfgId = item.mfgId;
      if (ex.trackerTag.isEmpty() && !item.trackerTag.isEmpty()) ex.trackerTag = item.trackerTag;
      if (ex.ridHex.isEmpty() && !item.ridHex.isEmpty()) ex.ridHex = item.ridHex;
      for (const auto &u : item.serviceUuids) {
        bool exists = false;
        for (const auto &eu : ex.serviceUuids) {
          if (eu.equalsIgnoreCase(u)) { exists = true; break; }
        }
        if (!exists && ex.serviceUuids.size() < 8) ex.serviceUuids.push_back(u);
      }
      return;
    }
  }
  if (g_batch.size() < MAX_BATCH_OBS) {
    g_batch.push_back(item);
  }
}

// --- Phase 1: BLE 5.0 Scanner (with AirTag Continuity & OpenDroneID 0xFFFA Capture) ---
class RayScoutBLECallbacks : public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice *dev) override {
    SensorObs o;
    o.type = "BLE";
    o.id = String(dev->getAddress().toString().c_str());
    o.id.toUpperCase();
    o.name = dev->haveName() ? String(dev->getName().c_str()) : "";
    o.authMode = "[BLE]";
    o.channel = 37;
    o.frequency = 2402;
    o.rssi = dev->getRSSI();
    o.source = "xiao_ble";

    if (dev->haveManufacturerData()) {
      std::string md = dev->getManufacturerData();
      if (md.size() >= 2) {
        uint16_t companyId = (uint8_t)md[0] | ((uint16_t)(uint8_t)md[1] << 8);
        char hexBuf[8];
        snprintf(hexBuf, sizeof(hexBuf), "0x%04X", companyId);
        o.mfgId = String(hexBuf);

        // Zero-Noise Apple FindMy / AirTag Continuity detection:
        // Company ID 0x004C + Continuity type 0x12 (FindMy) + length 0x19 (25 bytes = separated tracker).
        // Normal nearby iPhones/MacBooks/AirPods use different Continuity types (0x07, 0x09, 0x10, etc.).
        if (companyId == 0x004C && md.size() >= 4 && (uint8_t)md[2] == 0x12 && (uint8_t)md[3] == 0x19) {
          o.trackerTag = "airtag_separated";
        }
      }
    }

    int uuidCount = dev->getServiceUUIDCount();
    for (int i = 0; i < uuidCount && i < 4; i++) {
      o.serviceUuids.push_back(String(dev->getServiceUUID(i).toString().c_str()));
    }
    int sdCount = dev->getServiceDataCount();
    for (int i = 0; i < sdCount && i < 4; i++) {
      String su = String(dev->getServiceDataUUID(i).toString().c_str());
      o.serviceUuids.push_back(su);
      String upperSu = su;
      upperSu.toUpperCase();
      // Capture raw ASTM F3411 / OpenDroneID BLE Service Data (UUID 0xFFFA).
      if (upperSu.indexOf("FFFA") >= 0) {
        std::string sd = dev->getServiceData(i);
        if (sd.size() >= 25) {
          o.ridHex = toHex(sd);
        }
      }
    }

    addOrUpdateObs(o);
  }
};

static void runBLEScanPhase() {
  NimBLEDevice::init("");
  NimBLEScan *scan = NimBLEDevice::getScan();
  static RayScoutBLECallbacks cb;
  scan->setAdvertisedDeviceCallbacks(&cb, false);
  scan->setActiveScan(true);
  scan->setInterval(45);
  scan->setWindow(30);
  scan->start(BLE_SCAN_SECONDS, false);
  scan->clearResults();
  NimBLEDevice::deinit(true);
}

// --- Phase 2: 2.4 GHz Wi-Fi Promiscuous Probe & Deauth Sniffer ---
static void wifiPromiscuousCB(void *buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_MGMT) return;

  const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *payload = pkt->payload;
  const int len = pkt->rx_ctrl.sig_len;
  if (len < 24) return;

  uint8_t frameType = (payload[0] & 0x0C) >> 2;
  uint8_t subType   = (payload[0] & 0xF0) >> 4;
  if (frameType != 0) return;

  // Deauth (12) or Disassociation (10)
  if (subType == 12 || subType == 10) {
    g_deauthFrames++;
    return;
  }

  // Probe Request (4) — zero heap allocation inside promiscuous callback
  if (subType == 4) {
    const uint8_t *srcMac = payload + 10;
    ProbeRecord rec{};
    memcpy(rec.mac, srcMac, 6);
    rec.rssi = (int8_t)pkt->rx_ctrl.rssi;
    rec.ch = g_currentWifiCh;

    if (len > 26 && payload[24] == 0) {
      uint8_t ssidLen = payload[25];
      if (ssidLen > 0 && ssidLen <= 32 && (26 + ssidLen) <= len) {
        memcpy(rec.ssid, payload + 26, ssidLen);
        rec.ssid[ssidLen] = '\0';
      }
    }

    portENTER_CRITICAL(&g_mux);
    if (g_probeHead < PROBE_RING_SIZE) {
      g_probeRing[g_probeHead++] = rec;
    }
    portEXIT_CRITICAL(&g_mux);
  }
}

static void runWiFiSniffPhase() {
  portENTER_CRITICAL(&g_mux);
  g_probeHead = 0;
  portEXIT_CRITICAL(&g_mux);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  delay(50);

  wifi_promiscuous_filter_t filt = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(&wifiPromiscuousCB);
  esp_wifi_set_promiscuous(true);

  static const uint8_t hopChannels[] = {1, 6, 11, 2, 7, 3, 8, 4, 9, 5, 10};
  const uint32_t start = millis();
  size_t idx = 0;
  while ((millis() - start) < WIFI_SNIFF_MS) {
    g_currentWifiCh = hopChannels[idx % sizeof(hopChannels)];
    esp_wifi_set_channel(g_currentWifiCh, WIFI_SECOND_CHAN_NONE);
    idx++;
    delay(250);
  }

  esp_wifi_set_promiscuous(false);
  esp_wifi_set_promiscuous_rx_cb(nullptr);

  for (size_t i = 0; i < g_probeHead; i++) {
    const ProbeRecord &rec = g_probeRing[i];
    SensorObs o;
    o.type = "WIFI_PROBE";
    o.id = formatMac(rec.mac);
    o.name = String(rec.ssid);
    o.authMode = "[PROBE]";
    o.channel = rec.ch;
    o.frequency = 2407 + (rec.ch * 5);
    o.rssi = rec.rssi;
    o.source = "xiao_probe";
    addOrUpdateObs(o);
  }
  g_probeHead = 0;
}

// --- Background UART GPS Drain ---
static void drainGPS() {
  while (Serial1.available() > 0) {
    if (g_gps.encode(Serial1.read())) {
      g_gpsEverSeen = true;
    }
  }
}

// --- Optional Wio-SX1262 LoRa Support (Alert Relay + Meshtastic Header Monitor) ---
#ifdef ENABLE_LORA_SX1262
static void initLoRa() {
  SPI.begin(LORA_SCK_PIN, LORA_MISO_PIN, LORA_MOSI_PIN, LORA_CS_PIN);
  int state = loraRadio.begin(
      LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR,
      LORA_SYNC_WORD, LORA_TX_POWER_DBM, LORA_PREAMBLE_LEN, LORA_TCXO_VOLTAGE);
  if (state == RADIOLIB_ERR_NONE) {
    loraRadio.setDio2AsRfSwitch(true);
    loraRadio.setDio1Action(onLoRaRx);
    loraRadio.startReceive();
    loraReady = true;
    Serial.println("[LoRa] Wio-SX1262 initialized on 906.875 MHz");
  } else {
    Serial.printf("[LoRa] SX1262 init failed (code %d)\n", state);
  }
}

static void pollLoRaPassiveRx() {
  if (!loraReady || !loraRxFlag) return;
  loraRxFlag = false;

  uint8_t buf[192];
  size_t len = loraRadio.getPacketLength();
  if (len >= sizeof(buf)) len = sizeof(buf) - 1;
  int state = loraRadio.readData(buf, len);
  if (state == RADIOLIB_ERR_NONE && len > 0) {
    buf[len] = '\0';
    SensorObs o;
    o.type = "LORA";
    o.channel = 0;
    o.frequency = (int)LORA_FREQ_MHZ;
    o.rssi = (int)loraRadio.getRSSI();
    o.source = "xiao_lora";

    String rawTxt = String((const char *)buf);
    if (rawTxt.startsWith("RS|")) {
      // Incoming RayScout 915 MHz LoRa Peer Mesh alert -> forward intact to local Orbic Hub!
      o.id = "MESH-LORA-" + String(millis() % 100000);
      o.name = rawTxt;
      o.authMode = "[RAYSCOUT-MESH]";
    } else if (len >= 16) {
      // Standard Meshtastic LoRa header is 16 bytes:
      // [0..3]=to (LE), [4..7]=from (LE), [8..11]=id (LE), [12]=flags (hopLimit bits 0..2)
      uint32_t toNode   = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
      uint32_t fromNode = (uint32_t)buf[4] | ((uint32_t)buf[5] << 8) | ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 24);
      uint8_t hopLim    = buf[12] & 0x07;
      char idBuf[24];
      snprintf(idBuf, sizeof(idBuf), "MESH-!%08lx", (unsigned long)fromNode);
      o.id = String(idBuf);
      char metaBuf[64];
      snprintf(metaBuf, sizeof(metaBuf), "to:!%08lx %uB hop:%u SNR:%.1f",
               (unsigned long)toNode, (unsigned)len, hopLim, loraRadio.getSNR());
      o.name = String(metaBuf);
      o.authMode = "[MESHTASTIC]";
    } else {
      char idBuf[24];
      snprintf(idBuf, sizeof(idBuf), "LORA-%02X%02X%02X%02X",
               buf[0], len > 1 ? buf[1] : 0, len > 2 ? buf[2] : 0, len > 3 ? buf[3] : 0);
      o.id = String(idBuf);
      o.name = String("LoRa ") + String(len) + "B SNR:" + String(loraRadio.getSNR(), 1);
      o.authMode = "[LORA-915]";
    }
    addOrUpdateObs(o);
  }
  loraRadio.startReceive();
}

static void transmitLoRaAlert(const String &msg) {
  if (!loraReady) return;
  Serial.printf("[LoRa TX] Relaying alert: %s\n", msg.c_str());
  loraRadio.standby();
  String txBuf = msg;
  int state = loraRadio.transmit(txBuf);
  if (state != RADIOLIB_ERR_NONE) {
    Serial.printf("[LoRa TX] Failed (code %d)\n", state);
  }
  loraRadio.startReceive();
}

static void runLoRaPagerLoop() {
  static String lastAlert = "Listening 906.875MHz";
  static int rxCount = 0;
  static float lastRssi = 0;

  if (loraReady && loraRxFlag) {
    loraRxFlag = false;
    uint8_t buf[180];
    size_t len = loraRadio.getPacketLength();
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    int st = loraRadio.readData(buf, len);
    if (st == RADIOLIB_ERR_NONE && len > 0) {
      buf[len] = '\0';
      rxCount++;
      lastRssi = loraRadio.getRSSI();
      String txt = String((const char *)buf);
      if (txt.startsWith("RS|")) {
        lastAlert = txt.substring(3);
      } else {
        lastAlert = String("LoRa ") + String(len) + "B";
      }
      Serial.printf("[Pager RX #%d] RSSI=%.0f | %s\n", rxCount, lastRssi, lastAlert.c_str());
      signalFeedback(txt.indexOf("HIGH") >= 0 ? 2 : 1);
    }
    loraRadio.startReceive();
  }

  if (g_oledReady) {
    g_oled.clearDisplay();
    g_oled.setTextSize(1);
    g_oled.setCursor(0, 0);
    g_oled.printf("RAYSCOUT PAGER #%d\n", rxCount);
    g_oled.printf("915MHz RSSI: %.0fdBm\n", lastRssi);
    g_oled.println("--------------------");
    g_oled.println(lastAlert.substring(0, 60));
    g_oled.display();
  }
  delay(150);
}
#endif

// --- Wireless OTA Update Window (POST /ota with raw firmware.bin over Orbic Wi-Fi) ---
static void serveOTAWindow(uint32_t windowMs) {
  WiFiServer otaSrv(80);
  otaSrv.begin();
  uint32_t start = millis();
  while ((millis() - start) < windowMs) {
    WiFiClient client = otaSrv.available();
    if (!client) {
      delay(20);
      continue;
    }
    client.setTimeout(15000);
    String reqLine = client.readStringUntil('\n');
    size_t contentLen = 0;
    while (client.connected()) {
      String hdr = client.readStringUntil('\n');
      hdr.trim();
      if (hdr.length() == 0) break;
      String low = hdr;
      low.toLowerCase();
      if (low.startsWith("content-length:")) {
        contentLen = (size_t)hdr.substring(15).toInt();
      }
    }
    if (reqLine.startsWith("POST /ota") && contentLen > 0) {
      Serial.printf("[OTA] Receiving %u bytes over Wi-Fi...\n", (unsigned)contentLen);
      updateOLED("OTA Flash...");
      if (Update.begin(contentLen)) {
        uint8_t buf[1024];
        size_t written = 0;
        while (written < contentLen && client.connected()) {
          size_t avail = client.available();
          if (avail > 0) {
            size_t toRead = avail > sizeof(buf) ? sizeof(buf) : avail;
            if (written + toRead > contentLen) toRead = contentLen - written;
            size_t n = client.readBytes(buf, toRead);
            if (n > 0) {
              Update.write(buf, n);
              written += n;
            }
          } else {
            delay(5);
          }
        }
        if (Update.end(true)) {
          client.print("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nOTA OK, rebooting...\n");
          client.stop();
          delay(400);
          ESP.restart();
        } else {
          client.print("HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\n\r\nOTA end failed\n");
        }
      } else {
        client.print("HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\n\r\nOTA begin failed\n");
      }
    } else {
      client.print("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nRayScout XIAO v0.5 OTA Ready (POST /ota)\n");
    }
    client.stop();
    break;
  }
  otaSrv.stop();
}

// --- Phase 3: Sync JSON Batch to Orbic RC400L Hub ---
static void syncWithOrbicHub() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(g_cfg.ssid.c_str(), g_cfg.pass.c_str());

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < WIFI_CONNECT_TMO_MS) {
    drainGPS();
    delay(150);
  }
  if (WiFi.status() != WL_CONNECTED) {
    g_syncFailures++;
    Serial.printf("[Sync] Orbic AP '%s' unreachable (%d)\n",
                  g_cfg.ssid.c_str(), g_syncFailures);
    // Security: Once configured with a real Orbic SSID, NEVER auto-launch the Setup AP
    // when the Orbic is temporarily unreachable or deauth-jammed. Hold BOOT (B) at power-on
    // to intentionally re-enter the WPA2-protected setup portal.
    if (!isConfigured() && g_syncFailures >= SETUP_FAIL_THRESHOLD) {
      g_syncFailures = 0;
      runCaptiveSetupPortal();
    }
    WiFi.disconnect(true);
    return;
  }
  g_syncFailures = 0;

  JsonDocument doc;
  doc["node_id"] = g_cfg.nodeId;
  doc["role"] = g_cfg.role;
#ifdef ENABLE_LORA_SX1262
  doc["has_lora"] = loraReady;
#else
  doc["has_lora"] = false;
#endif
  doc["has_gps"] = g_gpsEverSeen;
  doc["has_oled"] = g_oledReady;
  doc["uptime_sec"] = millis() / 1000;
  doc["deauth_frames"] = (uint32_t)g_deauthFrames;

  if (g_gps.location.isValid() && g_gps.location.age() < 10000) {
    JsonObject gpsObj = doc["gps"].to<JsonObject>();
    gpsObj["lat"] = g_gps.location.lat();
    gpsObj["lon"] = g_gps.location.lng();
    gpsObj["alt"] = g_gps.altitude.isValid() ? g_gps.altitude.meters() : 0.0;
    gpsObj["acc"] = g_gps.hdop.isValid() ? (g_gps.hdop.hdop() * 5.0) : 8.0;
    gpsObj["valid"] = true;
    gpsObj["source"] = "xiao_gps";
  }

  JsonArray arr = doc["observations"].to<JsonArray>();
  for (const auto &o : g_batch) {
    JsonObject obj = arr.add<JsonObject>();
    obj["type"] = o.type;
    obj["id"] = o.id;
    obj["name"] = o.name;
    obj["auth_mode"] = o.authMode;
    obj["channel"] = o.channel;
    obj["frequency"] = o.frequency;
    obj["rssi"] = o.rssi;
    obj["source"] = o.source;
    if (!o.mfgId.isEmpty()) obj["mfg_id"] = o.mfgId;
    if (!o.trackerTag.isEmpty()) obj["tracker_tag"] = o.trackerTag;
    if (!o.ridHex.isEmpty()) obj["rid_hex"] = o.ridHex;
    if (!o.serviceUuids.empty()) {
      JsonArray uuids = obj["service_uuids"].to<JsonArray>();
      for (const auto &u : o.serviceUuids) uuids.add(u);
    }
  }

  String payload;
  serializeJson(doc, payload);

  HTTPClient http;
  http.begin(g_cfg.hubUrl);
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(4000);
  int code = http.POST(payload);
  if (code >= 200 && code < 300) {
    String respBody = http.getString();
    Serial.printf("[Sync] Sent %u obs, %lu deauths -> HTTP %d\n",
                  (unsigned)g_batch.size(), (unsigned long)g_deauthFrames, code);
    g_batch.clear();
    g_deauthFrames = 0;

    int alertLevel = 0;
    JsonDocument respDoc;
    if (deserializeJson(respDoc, respBody) == DeserializationError::Ok) {
      alertLevel = respDoc["alert_level"] | 0;
      g_hubWifiCnt = respDoc["total_wifi"] | g_hubWifiCnt;
      g_hubBleCnt  = respDoc["total_ble"]  | g_hubBleCnt;
      g_hubCellCnt = respDoc["total_cell"] | g_hubCellCnt;
      g_lastAlertLvl = alertLevel;
      g_lastSyncOK = true;
#ifdef ENABLE_LORA_SX1262
      JsonArray alerts = respDoc["lora_alerts"].as<JsonArray>();
      for (JsonVariant v : alerts) {
        transmitLoRaAlert(v.as<String>());
      }
#endif
    }
    updateOLED("Synced");
    signalFeedback(alertLevel);
  } else {
    g_lastSyncOK = false;
    Serial.printf("[Sync] POST failed: HTTP %d\n", code);
  }
  http.end();
  // Brief Wi-Fi OTA service window so the Orbic dashboard can push firmware.bin wirelessly.
  serveOTAWindow(1200);
  WiFi.disconnect(true);
}

void setup() {
  Serial.begin(115200);
  pinMode(STATUS_LED_PIN, OUTPUT);
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  setLED(true);
  delay(800);
  setLED(false);

  loadRuntimeConfig();
  initOLED();
  Serial.printf("\n=== RayScout XIAO Sensor v0.5 (%s, role=%s) ===\n", g_cfg.nodeId.c_str(), g_cfg.role.c_str());

  // Hold BOOT button during power-on (or leave placeholder Wi-Fi when not in pager mode) to launch Setup Portal.
  if (digitalRead(BOOT_BUTTON_PIN) == LOW || (g_cfg.role != "pager" && g_cfg.ssid == "Orbic-Speed-4G")) {
    updateOLED("Setup AP");
    runCaptiveSetupPortal();
  }

  // Initialize optional UART GPS on XIAO free pins (RX=44, TX=43).
  Serial1.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

#ifdef ENABLE_LORA_SX1262
  initLoRa();
#endif
  updateOLED("Ready");
}

void loop() {
#ifdef ENABLE_LORA_SX1262
  if (g_cfg.role == "pager") {
    runLoRaPagerLoop();
    return;
  }
#endif
  drainGPS();
#ifdef ENABLE_LORA_SX1262
  pollLoRaPassiveRx();
#endif

  if (g_cfg.role != "lora_gps") {
    // 1) BLE 5.0 scan window (AirTag Continuity + OpenDroneID 0xFFFA + UUIDs)
    updateOLED("BLE Scan");
    runBLEScanPhase();
    drainGPS();

    // 2) 2.4 GHz Wi-Fi promiscuous probe + deauth window
    updateOLED("WiFi Sniff");
    runWiFiSniffPhase();
    drainGPS();
  } else {
    // Dedicated LoRa + GPS node: dwell silently listening for LoRa packets & GPS fixes
    updateOLED("LoRa+GPS");
    for (int i = 0; i < 40; i++) {
      drainGPS();
#ifdef ENABLE_LORA_SX1262
      pollLoRaPassiveRx();
#endif
      delay(100);
    }
  }

#ifdef ENABLE_LORA_SX1262
  pollLoRaPassiveRx();
#endif

  // 3) Sync batch to Orbic RC400L + receive LoRa relay alerts & LED/buzzer/OLED status
  updateOLED("Syncing");
  syncWithOrbicHub();
}
