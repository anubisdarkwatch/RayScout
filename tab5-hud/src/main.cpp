#include <Arduino.h>
#include <esp_random.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <M5Unified.h>
#include <vector>
#include <math.h>

#include "config.h"
#include "rayscout_owl_logo.h"

// ============================================================================
//  RayScout OS v0.7 — CAIRN-Inspired HD Touch UI for M5Stack Tab5 (1280x720)
//  Left Icon Rail • Smooth Fonts • 6-Card Home Bento • Spectrum Waterfall
//  RF Radar • Quick Panel Sliders • 1W Speaker Geiger Foxhunt
// ============================================================================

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

enum CairnScreen {
  SCR_HOME = 0,
  SCR_ALERTS = 1,
  SCR_NODES = 2,
  SCR_SPECTRUM = 3,
  SCR_RADAR = 4,
  SCR_QUICK = 5
};

struct HudStatus {
  bool hubOnline = false;
  int wifi = 0, cell = 0, ble = 0, probe = 0, lora = 0, totalObs = 0, alertsOpen = 0;
  float driveMiles = 0.0f, netPerMin = 0.0f;
  long uptimeS = 0;
  bool gpsValid = false;
  double gpsLat = 0.0, gpsLon = 0.0;
  bool rhReachable = false, rhRecording = false;
  int rhHigh = 0, rhWarns = 0, rhBatt = -1;
  String rhLatestWarn;
  int xiaoCount = 0;
};

struct HudRadarDot { String id, name, type; int rssi = -90; bool isDrone = false; };
struct HudAlertItem { String id, severity, title, detail, deviceId; };
struct HudTrackerItem { String id, kind, trend; int rssi = -90, bestRssi = -90; long durationS = 0; };

static M5Canvas g_canvas(&M5.Display);
static bool g_canvasReady = false;
static Preferences g_prefs;
static String g_ssid, g_pass, g_hubBase;
static CairnScreen g_scr = SCR_HOME;
static int g_nodeTab = 0; // 0=Trackers, 1=Live RF
static bool g_audioEnabled = true;
static uint8_t g_brightness = 85; // 15..100%
static uint8_t g_volume     = 65; // 0..100%

static HudStatus g_st;
static std::vector<HudRadarDot> g_dots;
static std::vector<HudAlertItem> g_alerts;
static std::vector<HudTrackerItem> g_trackers;

// Spectrum + Thermal Waterfall + Geiger Hunt state
static String g_huntId, g_huntName, g_huntTrend = "steady";
static int g_huntRssi = -95, g_huntBest = -95;
static const int WF_ROWS = 32;
static const int WF_COLS = 64;
static std::vector<int> g_specTrace;
static uint8_t g_waterfall[WF_ROWS][WF_COLS];

static uint32_t g_lastGeigerTick = 0;
static uint32_t g_lastPoll = 0;
static uint32_t g_lastAlertBeepId = 0;
static volatile bool g_dirty = true;
static volatile bool g_pollNow = false;
static volatile bool g_inSetup = false;
static volatile bool g_pendingHighBeep = false;
static SemaphoreHandle_t g_dataMux = nullptr;

// Smooth touch-scroll & gesture state
static int g_nodesScroll = 0;
static int g_alertsScroll = 0;
static bool g_touchDown = false;
static bool g_touchDragging = false;
static bool g_touchHandledOnPress = false;
static int g_touchStartX = 0, g_touchStartY = 0, g_touchAccumY = 0;

static inline const lgfx::IFont *pickFont(bool hd, const lgfx::IFont *a, const lgfx::IFont *b) { return hd ? a : b; }

static uint32_t hashStr(const String &s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
  return h;
}

static void applyHardwarePrefs() {
  M5.Display.setBrightness(map(constrain(g_brightness, 15, 100), 15, 100, 35, 255));
  M5.Speaker.setVolume(g_audioEnabled ? map(constrain(g_volume, 0, 100), 0, 100, 0, 230) : 0);
}

static void loadConfig() {
  g_prefs.begin("rs_hud", true);
  g_ssid         = g_prefs.getString("ssid", ORBIC_WIFI_SSID);
  g_pass         = g_prefs.getString("pass", ORBIC_WIFI_PASS);
  g_hubBase      = g_prefs.getString("hub", ORBIC_HUB_BASE);
  g_brightness   = g_prefs.getUChar("br", 85);
  g_volume       = g_prefs.getUChar("vol", 65);
  g_audioEnabled = g_prefs.getBool("sfx", true);
  g_prefs.end();
}

static void saveConfig() {
  g_prefs.begin("rs_hud", false);
  g_prefs.putString("ssid", g_ssid);
  g_prefs.putString("pass", g_pass);
  g_prefs.putString("hub", g_hubBase);
  g_prefs.putUChar("br", g_brightness);
  g_prefs.putUChar("vol", g_volume);
  g_prefs.putBool("sfx", g_audioEnabled);
  g_prefs.end();
}

static void pushWaterfallSample(int rssi) {
  g_specTrace.push_back(rssi);
  if (g_specTrace.size() > WF_COLS) g_specTrace.erase(g_specTrace.begin());
  for (int r = WF_ROWS - 1; r > 0; r--) memcpy(g_waterfall[r], g_waterfall[r - 1], WF_COLS);
  for (int c = 0; c < WF_COLS; c++) {
    int val = (c < (int)g_specTrace.size()) ? g_specTrace[c] : -105;
    g_waterfall[0][c] = (uint8_t)constrain((val + 105) * 255 / 65, 0, 255);
  }
}

static uint16_t heatColor(uint8_t v) {
  if (v < 35)  return C_BG;
  if (v < 95)  return M5.Display.color565(12, 48 + (v - 35) * 2, 110 + (v - 35) * 2);
  if (v < 165) return M5.Display.color565(90 + (v - 95) * 2, 60, 210);
  return M5.Display.color565(245, 160 - (v - 165), 40);
}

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

static void runSetupPortal() {
  String setupApPass = generateSetupPasscode();
  bool hasSavedPass = !g_pass.isEmpty() && g_pass != "change-me-to-orbic-password";
  Serial.printf("[Setup] Tab5 WPA2 AP '%s' pass=%s\n", HUD_SETUP_AP_SSID, setupApPass.c_str());

  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  M5.Display.fillScreen(C_BG);
  M5.Display.fillRoundRect(W / 2 - (hd ? 360 : 146), H / 2 - (hd ? 185 : 92), hd ? 720 : 292, hd ? 370 : 184, 16, C_CARD);
  M5.Display.drawRoundRect(W / 2 - (hd ? 360 : 146), H / 2 - (hd ? 185 : 92), hd ? 720 : 292, hd ? 370 : 184, 16, C_TEAL);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setFont(&fonts::DejaVu24);
  M5.Display.setTextSize(hd ? 2 : 1);
  M5.Display.setTextColor(C_TEAL, C_CARD);
  M5.Display.drawString("RAYSCOUT TAB5 SETUP", W / 2, H / 2 - (hd ? 105 : 52));
  M5.Display.setTextSize(1);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
  M5.Display.setTextColor(C_TEXT, C_CARD);
  M5.Display.drawString("1. Join Wi-Fi: " HUD_SETUP_AP_SSID, W / 2, H / 2 - (hd ? 24 : 12));
  M5.Display.setTextColor(C_AMBER, C_CARD);
  M5.Display.drawString("   WPA2 Pass: " + setupApPass, W / 2, H / 2 + (hd ? 26 : 14));
  M5.Display.setTextColor(C_GREEN, C_CARD);
  M5.Display.drawString("2. Open http://192.168.4.1", W / 2, H / 2 + (hd ? 86 : 44));
  M5.Display.setTextDatum(TL_DATUM);

  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(HUD_SETUP_AP_SSID, setupApPass.c_str());
  delay(200);

  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());
  WebServer srv(80);
  bool done = false;

  auto page = [&]() {
    String passHint = hasSavedPass ? "Leave blank to keep saved password" : "Enter Orbic Wi-Fi password";
    String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<title>RayScout Tab5 Setup</title><style>body{font-family:monospace;background:#050709;color:#f1f5f9;padding:20px;max-width:460px;margin:auto}"
                  "input{width:100%;padding:10px;margin:6px 0 14px;background:#12161b;color:#fff;border:1px solid #282f38;border-radius:8px;box-sizing:border-box}"
                  "button{width:100%;padding:12px;background:#0b3430;color:#1ce5c3;border:1px solid #1ce5c3;border-radius:8px;font-weight:bold}</style></head><body>"
                  "<h2 style='color:#1ce5c3'>RayScout OS // Tab5 HUD Setup</h2><form method='POST' action='/save'>"
                  "<label>Orbic Wi-Fi SSID</label><input name='ssid' value='" + htmlEscape(g_ssid) + "' required>"
                  "<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='' placeholder='" + passHint + "'>"
                  "<label>RayScout Hub URL</label><input name='hub' value='" + htmlEscape(g_hubBase) + "' required>"
                  "<button type='submit'>Save &amp; Reboot</button></form></body></html>";
    srv.send(200, "text/html", html);
  };
  srv.on("/", HTTP_GET, page);
  srv.onNotFound(page);
  srv.on("/save", HTTP_POST, [&]() {
    String s = srv.arg("ssid"), p = srv.arg("pass"), h = srv.arg("hub");
    s.trim(); h.trim();
    if (!s.isEmpty() && !h.isEmpty()) {
      g_ssid = s;
      if (!p.isEmpty() || !hasSavedPass) g_pass = p;
      g_hubBase = h;
      saveConfig();
      srv.send(200, "text/html", "<html><body style='background:#050709;color:#1ce5c3;font-family:monospace;padding:24px'><h2>Saved! Rebooting Tab5...</h2></body></html>");
      done = true;
    } else srv.send(400, "text/plain", "Missing fields");
  });
  srv.begin();
  while (!done) { dns.processNextRequest(); srv.handleClient(); delay(10); }
  delay(700);
  ESP.restart();
}

static bool httpGetJson(const String &path, JsonDocument &doc) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.begin(g_hubBase + path);
  http.setTimeout(2500);
  int code = http.GET();
  if (code != 200) { http.end(); return false; }
  String body = http.getString();
  http.end();
  return deserializeJson(doc, body) == DeserializationError::Ok;
}

static void pollOrbicHub() {
  if (g_inSetup) return;
  if (WiFi.status() != WL_CONNECTED) {
    static uint32_t lastReconnect = 0;
    if (millis() - lastReconnect > 10000) {
      lastReconnect = millis();
      WiFi.begin(g_ssid.c_str(), g_pass.c_str());
    }
    if (g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(50)) == pdTRUE) {
      g_st.hubOnline = false;
      xSemaphoreGive(g_dataMux);
    }
    g_dirty = true;
    return;
  }

  // Snapshot UI screen & target under short lock so HTTP never blocks UI/touch.
  CairnScreen scr = SCR_HOME;
  int nodeTab = 0;
  String huntId;
  if (g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    scr = g_scr;
    nodeTab = g_nodeTab;
    huntId = g_huntId;
    xSemaphoreGive(g_dataMux);
  }

  JsonDocument doc;
  if (!httpGetJson("/api/v1/status", doc)) {
    if (g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(50)) == pdTRUE) {
      g_st.hubOnline = false;
      xSemaphoreGive(g_dataMux);
    }
    g_dirty = true;
    return;
  }

  HudStatus st;
  st.hubOnline    = true;
  st.wifi         = doc["stats"]["wifi"] | 0;
  st.cell         = doc["stats"]["cell"] | 0;
  st.ble          = doc["stats"]["ble"] | 0;
  st.probe        = doc["stats"]["probe"] | 0;
  st.lora         = doc["stats"]["lora"] | 0;
  st.totalObs     = doc["stats"]["total_obs"] | 0;
  st.alertsOpen   = doc["stats"]["alerts_open"] | 0;
  st.driveMiles   = doc["drive"]["distance_mi"] | 0.0f;
  st.netPerMin    = doc["drive"]["networks_per_min"] | 0.0f;
  st.uptimeS      = doc["uptime_s"] | 0;
  st.gpsValid     = doc["gps"]["valid"] | false;
  st.gpsLat       = doc["gps"]["lat"] | 0.0;
  st.gpsLon       = doc["gps"]["lon"] | 0.0;
  st.rhReachable  = doc["rayhunter"]["reachable"] | false;
  st.rhRecording  = doc["rayhunter"]["active_recording"] | false;
  st.rhHigh       = doc["rayhunter"]["high_warnings"] | 0;
  st.rhWarns      = doc["rayhunter"]["warning_count"] | 0;
  st.rhBatt       = doc["rayhunter"]["battery_level"] | -1;
  st.rhLatestWarn = String(doc["rayhunter"]["latest_warning"] | "");
  int xc = 0;
  for (JsonObject c : doc["companions"].as<JsonArray>()) if (c["connected"] | false) xc++;
  st.xiaoCount = xc;

  bool gotAlerts = false, gotTrackers = false, gotDots = false, gotHunt = false;
  std::vector<HudAlertItem> alerts;
  std::vector<HudTrackerItem> trackers;
  std::vector<HudRadarDot> dots;
  int peak = -102;
  int huntRssi = -95, huntBest = -95;
  String huntName, huntTrend = "steady";

  if (scr == SCR_HOME || scr == SCR_ALERTS) {
    JsonDocument ad;
    if (httpGetJson("/api/v1/alerts?limit=24", ad)) {
      gotAlerts = true;
      for (JsonObject a : ad.as<JsonArray>()) {
        if (alerts.size() >= 24) break;
        HudAlertItem it;
        it.id = String(a["id"]|""); it.severity = String(a["severity"]|"info");
        it.title = String(a["title"]|""); it.detail = String(a["detail"]|""); it.deviceId = String(a["device_id"]|"");
        alerts.push_back(it);
      }
    }
  }
  if (scr == SCR_HOME || scr == SCR_NODES) {
    JsonDocument td;
    if (httpGetJson("/api/v1/trackers", td)) {
      gotTrackers = true;
      for (JsonObject t : td.as<JsonArray>()) {
        if (trackers.size() >= 24) break;
        HudTrackerItem ti;
        ti.id = String(t["id"]|""); ti.kind = String(t["kind"]|"Tracker"); ti.trend = String(t["trend"]|"steady");
        ti.rssi = t["rssi"]|-90; ti.bestRssi = t["best_rssi"]|-90; ti.durationS = t["duration_s"]|0;
        trackers.push_back(ti);
      }
    }
  }
  if (scr == SCR_RADAR || scr == SCR_NODES || (scr == SCR_SPECTRUM && huntId.isEmpty())) {
    JsonDocument od;
    if (httpGetJson("/api/v1/observations?limit=60", od)) {
      gotDots = true;
      for (JsonObject o : od.as<JsonArray>()) {
        HudRadarDot d; d.id = String(o["id"]|""); d.name = String(o["name"]|""); d.type = String(o["type"]|"WIFI");
        d.rssi = o["rssi"]|-90; d.isDrone = !o["remote_id"].isNull();
        if (d.rssi > peak) peak = d.rssi;
        dots.push_back(d);
      }
    }
  }
  if (scr == SCR_SPECTRUM && !huntId.isEmpty()) {
    JsonDocument hd;
    if (httpGetJson("/api/v1/hunt?id=" + huntId, hd)) {
      gotHunt = true;
      huntRssi  = hd["observation"]["rssi"] | -95;
      huntBest  = hd["observation"]["best_rssi"] | huntRssi;
      huntName  = String(hd["observation"]["name"] | huntId);
      huntTrend = String(hd["trend"] | "steady");
    }
  }

  // Commit fresh snapshot atomically in < 1 ms.
  if (g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(100)) == pdTRUE) {
    g_st = st;
    if (gotAlerts) {
      g_alerts = std::move(alerts);
      if (!g_alerts.empty() && g_alerts[0].severity == "high") {
        uint32_t h = hashStr(g_alerts[0].id);
        if (h != g_lastAlertBeepId) { g_lastAlertBeepId = h; g_pendingHighBeep = true; }
      }
    }
    if (gotTrackers) g_trackers = std::move(trackers);
    if (gotDots) {
      g_dots = std::move(dots);
      if (g_huntId.isEmpty()) pushWaterfallSample(peak);
    }
    if (gotHunt && g_huntId == huntId) {
      g_huntRssi = huntRssi; g_huntBest = huntBest; g_huntName = huntName; g_huntTrend = huntTrend;
      pushWaterfallSample(g_huntRssi);
    }
    xSemaphoreGive(g_dataMux);
  }
  g_dirty = true;
}

static void hubPollTask(void *param) {
  (void)param;
  for (;;) {
    uint32_t now = millis();
    uint32_t interval = (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty()) ? HUD_GEIGER_POLL_MS : HUD_POLL_MS;
    if (!g_inSetup && (g_pollNow || (now - g_lastPoll) >= interval)) {
      g_pollNow = false;
      g_lastPoll = millis();
      pollOrbicHub();
    }
    vTaskDelay(pdMS_TO_TICKS(40));
  }
}

// ============================================================================
//  CAIRN HD Vector Icons & Chrome (Scales seamlessly 1280x720 Tab5 & 320x240)
// ============================================================================
static void drawRailIcon(int idx, int cx, int cy, int s, uint16_t col) {
  switch (idx) {
    case 0: // Home house
      g_canvas.drawLine(cx - 8*s, cy, cx, cy - 8*s, col);
      g_canvas.drawLine(cx, cy - 8*s, cx + 8*s, cy, col);
      g_canvas.drawRect(cx - 6*s, cy, 12*s, 8*s, col);
      g_canvas.drawRect(cx - 2*s, cy + 3*s, 4*s, 5*s, col);
      break;
    case 1: // Alerts bell
      g_canvas.drawRoundRect(cx - 7*s, cy - 7*s, 14*s, 12*s, 3*s, col);
      g_canvas.fillRect(cx - s/2, cy - 4*s, max(1, s), 5*s, col);
      g_canvas.fillCircle(cx, cy + 2*s, max(1, s), col);
      break;
    case 2: // Nodes / Trackers
      g_canvas.drawCircle(cx - 4*s, cy - 3*s, 3*s, col);
      g_canvas.drawCircle(cx + 4*s, cy - 2*s, 2*s, col);
      g_canvas.drawRoundRect(cx - 8*s, cy + 2*s, 8*s, 5*s, 2*s, col);
      g_canvas.drawRoundRect(cx + 1*s, cy + 2*s, 7*s, 5*s, 2*s, col);
      break;
    case 3: // Spectrum / Geiger waveform
      g_canvas.drawLine(cx - 9*s, cy, cx - 5*s, cy, col);
      g_canvas.drawLine(cx - 5*s, cy, cx - 2*s, cy - 7*s, col);
      g_canvas.drawLine(cx - 2*s, cy - 7*s, cx + 2*s, cy + 7*s, col);
      g_canvas.drawLine(cx + 2*s, cy + 7*s, cx + 5*s, cy - 2*s, col);
      g_canvas.drawLine(cx + 5*s, cy - 2*s, cx + 9*s, cy, col);
      break;
    case 4: // Radar / GPS crosshair
      g_canvas.drawCircle(cx, cy, 7*s, col);
      g_canvas.drawCircle(cx, cy, 2*s, col);
      g_canvas.drawFastHLine(cx - 10*s, cy, 4*s, col);
      g_canvas.drawFastHLine(cx + 7*s, cy, 4*s, col);
      g_canvas.drawFastVLine(cx, cy - 10*s, 4*s, col);
      g_canvas.drawFastVLine(cx, cy + 7*s, 4*s, col);
      break;
    case 5: // Quick Panel / Gear
      g_canvas.drawCircle(cx, cy, 5*s, col);
      g_canvas.drawCircle(cx, cy, 2*s, col);
      for (int a = 0; a < 8; a++) {
        float r = a * 0.7854f;
        g_canvas.drawLine(cx + cosf(r)*6*s, cy + sinf(r)*6*s, cx + cosf(r)*8*s, cy + sinf(r)*8*s, col);
      }
      break;
  }
}

static void drawCairnChrome(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int s = hd ? 2 : 1;
  int slotH = H / 6;

  // Left Vertical Side-Rail
  g_canvas.fillRect(0, 0, railW, H, C_RAIL);
  g_canvas.drawFastVLine(railW - 1, 0, H, C_BORDER);

  for (int i = 0; i < 6; i++) {
    int y = i * slotH;
    bool act = ((int)g_scr == i);
    if (act) {
      g_canvas.fillRect(0, y + 8*s, 3*s, slotH - 16*s, C_TEAL);
      g_canvas.fillRoundRect(8*s, y + 8*s, railW - 16*s, slotH - 16*s, 8*s, C_TEAL_BG);
    }
    drawRailIcon(i, railW / 2, y + slotH / 2, s, act ? C_TEAL : C_MUTED);

    if (i == 1 && g_st.alertsOpen > 0) {
      g_canvas.fillRoundRect(railW - 22*s, y + 6*s, 18*s, 13*s, 6*s, C_CORAL);
      g_canvas.setFont(pickFont(hd, &fonts::Font2, &fonts::Font0));
      g_canvas.setTextColor(C_TEXT, C_CORAL); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString(String(min(99, g_st.alertsOpen)), railW - 13*s, y + 12*s);
      g_canvas.setTextDatum(TL_DATUM);
    }
    if (i == 2 && !g_trackers.empty()) {
      g_canvas.fillRoundRect(railW - 24*s, y + 6*s, 20*s, 13*s, 6*s, C_PINK);
      g_canvas.setFont(pickFont(hd, &fonts::Font2, &fonts::Font0));
      g_canvas.setTextColor(C_BG, C_PINK); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString("+" + String(g_trackers.size()), railW - 14*s, y + 12*s);
      g_canvas.setTextDatum(TL_DATUM);
    }
    if (i == 4 && g_st.gpsValid) {
      g_canvas.fillCircle(railW - 14*s, y + 14*s, 4*s, C_GREEN);
    }
  }

  // Top Status Bar
  g_canvas.fillRect(railW, 0, W - railW, topH, C_RAIL);
  g_canvas.drawFastHLine(railW, topH - 1, W - railW, C_BORDER);
  const char *titles[6] = {"RayScout-Tab5", "Alerts", "Nodes & Trackers", "Spectrum & Geiger", "RF Radar", "Quick Panel"};
  int iconY = (topH - RAYSCOUT_OWL_ICON_SIZE) / 2;
  int iconX = railW + (hd ? 16 : 6);
  g_canvas.pushImage(iconX, iconY, RAYSCOUT_OWL_ICON_SIZE, RAYSCOUT_OWL_ICON_SIZE, (const uint16_t *)RAYSCOUT_OWL_ICON_565);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
  g_canvas.setTextColor(g_scr == SCR_HOME ? C_TEAL : C_TEXT, C_RAIL);
  g_canvas.setTextDatum(ML_DATUM);
  g_canvas.drawString(titles[(int)g_scr], iconX + RAYSCOUT_OWL_ICON_SIZE + (hd ? 14 : 6), topH / 2);

  // Right status cluster with graphical battery cell
  int rx = W - (hd ? 20 : 8);
  int bat = M5.Power.getBatteryLevel();
  int bw = hd ? 48 : 20, bh = hd ? 24 : 11;
  g_canvas.drawRoundRect(rx - bw, (topH - bh) / 2, bw, bh, 4, C_MUTED);
  g_canvas.fillRect(rx, (topH - bh/2) / 2, hd ? 4 : 2, bh / 2, C_MUTED);
  int fw = max(4, (bw - 8) * constrain(bat, 5, 100) / 100);
  g_canvas.fillRect(rx - bw + 4, (topH - bh) / 2 + 4, fw, bh - 8, bat < 25 ? C_CORAL : C_GREEN);
  rx -= (bw + (hd ? 16 : 6));

  g_canvas.setTextDatum(MR_DATUM);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
  g_canvas.setTextColor(C_TEXT, C_RAIL);
  g_canvas.drawString(String(bat) + "%", rx, topH / 2);
  rx -= (hd ? 70 : 30);

  g_canvas.setTextColor(g_st.gpsValid ? C_GREEN : C_DIM, C_RAIL);
  g_canvas.drawString(g_st.gpsValid ? "GPS:FIX" : "GPS:--", rx, topH / 2);
  rx -= (hd ? 110 : 42);

  g_canvas.setTextColor(g_st.hubOnline ? C_TEAL : C_AMBER, C_RAIL);
  g_canvas.drawString(g_st.hubOnline ? "HUB:OK" : "HUB:OFF", rx, topH / 2);
  g_canvas.setTextDatum(TL_DATUM);
}

static void drawHomeScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6;
  int x0 = railW + pad, cwTotal = W - x0 - pad;

  // Giant CAIRN Hero Header
  uint16_t rhCol = g_st.rhHigh > 0 ? C_CORAL : (g_st.rhWarns > 0 ? C_AMBER : (g_st.rhReachable ? C_TEXT : C_MUTED));
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font4));
  g_canvas.setTextSize(hd ? 2 : 1);
  g_canvas.setTextColor(rhCol, C_BG);
  g_canvas.setCursor(x0 + 4, topH + (hd ? 14 : 4));
  if (!g_st.hubOnline) g_canvas.print("OFFLINE");
  else if (g_st.rhHigh > 0) g_canvas.print("HIGH ALERT");
  else if (g_st.rhWarns > 0) g_canvas.print("WARNING " + String(g_st.rhWarns));
  else g_canvas.print("ALL CLEAR");
  g_canvas.setTextSize(1);

  g_canvas.setTextDatum(TR_DATUM);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font0));
  g_canvas.setTextColor(g_st.rhRecording ? C_GREEN : C_MUTED, C_BG);
  g_canvas.drawString(g_st.rhRecording ? "EFF RAYHUNTER | LIVE REC" : "EFF RAYHUNTER", W - pad, topH + (hd ? 18 : 6));
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
  g_canvas.setTextColor(C_MUTED, C_BG);
  g_canvas.drawString("Orbic: " + (g_st.rhBatt >= 0 ? String(g_st.rhBatt) + "%" : "--") +
                        " | XIAO: " + String(g_st.xiaoCount) +
                        " | " + String(g_st.driveMiles, 1) + " mi | " + String(g_st.netPerMin, 0) + "/min",
                        W - pad, topH + (hd ? 56 : 20));
  g_canvas.setTextDatum(TL_DATUM);

  // 6 CAIRN Rounded Bento Cards (3 cols x 2 rows)
  int gap = hd ? 16 : 5;
  int cw = (cwTotal - gap * 2) / 3;
  int r1y = topH + (hd ? 116 : 40);
  int ch = (H - r1y - pad - gap) / 2;
  int r2y = r1y + ch + gap;
  int rad = hd ? 16 : 7;

  auto cardBox = [&](int col, int row, const char *hdr, uint16_t dotCol) -> int {
    int cx = x0 + col * (cw + gap);
    int cy = (row == 0) ? r1y : r2y;
    g_canvas.fillRoundRect(cx, cy, cw, ch, rad, C_CARD);
    g_canvas.drawRoundRect(cx, cy, cw, ch, rad, C_BORDER);
    g_canvas.fillCircle(cx + (hd ? 24 : 9), cy + (hd ? 26 : 10), hd ? 7 : 3, dotCol);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + (hd ? 42 : 16), cy + (hd ? 17 : 7));
    g_canvas.print(hdr);
    return cx;
  };

  // 1. BATTERY
  {
    int cx = cardBox(0, 0, "BATTERY", C_GREEN);
    int bat = M5.Power.getBatteryLevel();
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font4));
    g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 68 : 22));
    g_canvas.print(String(bat) + "%");
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 132 : 48));
    g_canvas.print("Orbic Hub: " + (g_st.rhBatt >= 0 ? String(g_st.rhBatt) + "%" : "--"));
    g_canvas.drawLine(cx + (hd ? 22 : 8), r1y + ch - (hd ? 28 : 12), cx + cw - (hd ? 22 : 8), r1y + ch - (hd ? 18 : 8), C_GREEN);
  }
  // 2. ALERTS
  {
    int cx = cardBox(1, 0, "ALERTS", C_BLUE);
    if (g_st.alertsOpen > 0) {
      g_canvas.fillRoundRect(cx + cw - (hd ? 64 : 24), r1y + (hd ? 14 : 5), hd ? 48 : 18, hd ? 30 : 12, hd ? 15 : 6, C_CORAL);
      g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
      g_canvas.setTextColor(C_TEXT, C_CORAL); g_canvas.setTextDatum(MC_DATUM);
      g_canvas.drawString(String(min(99, g_st.alertsOpen)), cx + cw - (hd ? 40 : 15), r1y + (hd ? 29 : 11));
      g_canvas.setTextDatum(TL_DATUM);
    }
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    if (!g_alerts.empty()) {
      g_canvas.setTextColor(C_TEAL, C_CARD); g_canvas.setCursor(cx + (hd ? 20 : 7), r1y + (hd ? 66 : 24));
      g_canvas.print(g_alerts[0].title.substring(0, hd ? 24 : 12));
      g_canvas.setTextColor(C_MUTED, C_CARD); g_canvas.setCursor(cx + (hd ? 20 : 7), r1y + (hd ? 98 : 36));
      g_canvas.print(g_alerts[0].detail.substring(0, hd ? 28 : 12));
      if (g_alerts.size() > 1 && hd) {
        g_canvas.setTextColor(C_AMBER, C_CARD); g_canvas.setCursor(cx + 20, r1y + 144);
        g_canvas.print(g_alerts[1].title.substring(0, 24));
      }
    } else {
      g_canvas.setTextColor(C_GREEN, C_CARD); g_canvas.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 84 : 32));
      g_canvas.print("No active threats");
    }
  }
  // 3. NODES
  {
    int cx = cardBox(2, 0, "SPECTRUM", C_PINK);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font4));
    g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 68 : 22));
    g_canvas.print(g_st.totalObs);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 130 : 48));
    g_canvas.printf("WiFi:%d  BLE:%d", g_st.wifi, g_st.ble);
    g_canvas.setTextColor(C_PINK, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 162 : 60));
    g_canvas.printf("Trackers: %u", (unsigned)g_trackers.size());
  }
  // 4. GPS
  {
    int cx = cardBox(0, 1, "GPS", C_GREEN);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font2));
    g_canvas.setTextColor(g_st.gpsValid ? C_GREEN : C_MUTED, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 66 : 22));
    g_canvas.print(g_st.gpsValid ? "Fix" : "No Fix");
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 128 : 44));
    if (g_st.gpsValid) {
      g_canvas.printf("%.5f", g_st.gpsLat);
      g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 158 : 56));
      g_canvas.printf("%.5f", g_st.gpsLon);
    } else g_canvas.print("NMEA :10110 / XIAO");
  }
  // 5. RADIO
  {
    int cx = cardBox(1, 1, "RADIO", C_AMBER);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font2));
    g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 66 : 22));
    g_canvas.print("906.875");
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 128 : 44));
    g_canvas.printf("Cell:%d  LoRa:%d", g_st.cell, g_st.lora);
    g_canvas.setTextColor(C_TEAL, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 158 : 56));
    g_canvas.printf("Probes: %d  Nodes: %d", g_st.probe, g_st.xiaoCount);
  }
  // 6. NETWORK
  {
    int cx = cardBox(2, 1, "NETWORK", C_TEAL);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font0));
    g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 70 : 24));
    g_canvas.print(g_ssid.substring(0, 16));
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    g_canvas.setTextColor(g_st.hubOnline ? C_GREEN : C_AMBER, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 120 : 42));
    g_canvas.print(g_st.hubOnline ? "Orbic Hub Linked" : "Connecting...");
    g_canvas.setTextColor(C_BLUE, C_CARD);
    g_canvas.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 154 : 56));
    g_canvas.print(g_audioEnabled ? "Speaker: Active" : "Speaker: Muted");
  }
}

static void drawScrollFooter(int W, int H, int railW, int scrollIdx, int visibleCnt, int totalCnt) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6, x0 = railW + pad, w = W - x0 - pad;
  int barH = hd ? 54 : 26, by = H - barH - (hd ? 10 : 4);
  g_canvas.fillRoundRect(x0, by, w, barH, hd ? 10 : 5, C_RAIL);
  g_canvas.drawRoundRect(x0, by, w, barH, hd ? 10 : 5, C_BORDER);

  int first = totalCnt > 0 ? (scrollIdx + 1) : 0;
  int last  = min(totalCnt, scrollIdx + visibleCnt);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
  g_canvas.setTextColor(C_MUTED, C_RAIL);
  g_canvas.setTextDatum(ML_DATUM);
  g_canvas.drawString(String(first) + "-" + String(last) + " of " + String(totalCnt) + (hd ? "  |  Swipe list or tap buttons" : ""), x0 + (hd ? 16 : 6), by + barH / 2);

  int btnW = hd ? 132 : 52, btnH = barH - (hd ? 10 : 4), btnY = by + (hd ? 5 : 2);
  int dnX = x0 + w - btnW - (hd ? 8 : 4);
  int upX = dnX - btnW - (hd ? 10 : 4);
  bool canUp = (scrollIdx > 0);
  bool canDn = (scrollIdx + visibleCnt < totalCnt);

  g_canvas.fillRoundRect(upX, btnY, btnW, btnH, hd ? 8 : 4, canUp ? C_TEAL_BG : C_CARD);
  g_canvas.drawRoundRect(upX, btnY, btnW, btnH, hd ? 8 : 4, canUp ? C_TEAL : C_BORDER);
  g_canvas.setTextDatum(MC_DATUM); g_canvas.setTextColor(canUp ? C_TEXT : C_DIM, canUp ? C_TEAL_BG : C_CARD);
  g_canvas.drawString(hd ? "UP ^" : "UP", upX + btnW / 2, btnY + btnH / 2);

  g_canvas.fillRoundRect(dnX, btnY, btnW, btnH, hd ? 8 : 4, canDn ? C_TEAL_BG : C_CARD);
  g_canvas.drawRoundRect(dnX, btnY, btnW, btnH, hd ? 8 : 4, canDn ? C_TEAL : C_BORDER);
  g_canvas.setTextColor(canDn ? C_TEXT : C_DIM, canDn ? C_TEAL_BG : C_CARD);
  g_canvas.drawString(hd ? "DOWN v" : "DN", dnX + btnW / 2, btnY + btnH / 2);
  g_canvas.setTextDatum(TL_DATUM);
}

static void drawScrollbarTrack(int x, int yTop, int trackH, int scrollIdx, int visibleCnt, int totalCnt, bool hd) {
  if (totalCnt <= visibleCnt || trackH < 20) return;
  int tw = hd ? 8 : 4;
  g_canvas.fillRoundRect(x, yTop, tw, trackH, tw / 2, C_CARD_HI);
  int thumbH = max(hd ? 34 : 14, trackH * visibleCnt / totalCnt);
  int maxScroll = max(1, totalCnt - visibleCnt);
  int thumbY = yTop + (trackH - thumbH) * constrain(scrollIdx, 0, maxScroll) / maxScroll;
  g_canvas.fillRoundRect(x, thumbY, tw, thumbH, tw / 2, C_TEAL);
}

static void drawAlertsScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6, sbW = hd ? 16 : 8, x0 = railW + pad, w = W - x0 - pad - sbW;
  int barReserve = hd ? 72 : 34;
  int rowH = hd ? 82 : 38, gap = hd ? 10 : 4, yTop = topH + pad;
  int availH = H - yTop - barReserve;
  int visCnt = max(1, availH / (rowH + gap));
  int total = (int)g_alerts.size();
  int maxScroll = max(0, total - visCnt);
  g_alertsScroll = constrain(g_alertsScroll, 0, maxScroll);

  if (g_alerts.empty()) {
    g_canvas.setTextDatum(MC_DATUM); g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
    g_canvas.setTextColor(C_GREEN, C_BG);
    g_canvas.drawString("All clear - 0 alerts", railW + (W - railW) / 2, (topH + H) / 2);
    g_canvas.setTextDatum(TL_DATUM); return;
  }
  int y = yTop;
  for (int i = g_alertsScroll; i < total && (i - g_alertsScroll) < visCnt; i++) {
    const auto &a = g_alerts[i];
    uint16_t bc = a.severity == "high" ? C_CORAL : (a.severity == "warn" ? C_AMBER : C_BLUE);
    g_canvas.fillRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_CARD);
    g_canvas.drawRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_BORDER);
    g_canvas.fillCircle(x0 + (hd ? 38 : 16), y + rowH / 2, hd ? 22 : 10, bc);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    g_canvas.setTextColor(C_BG, bc); g_canvas.setTextDatum(MC_DATUM);
    g_canvas.drawString(a.severity == "high" ? "HI" : (a.severity == "warn" ? "WN" : "IN"), x0 + (hd ? 38 : 16), y + rowH / 2);
    g_canvas.setTextDatum(TL_DATUM);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); g_canvas.setTextColor(C_TEXT, C_CARD);
    g_canvas.setCursor(x0 + (hd ? 76 : 32), y + (hd ? 14 : 4)); g_canvas.print(a.title.substring(0, hd ? 48 : 26));
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.setCursor(x0 + (hd ? 76 : 32), y + (hd ? 48 : 22)); g_canvas.print(a.detail.substring(0, hd ? 70 : 34));
    y += rowH + gap;
  }
  drawScrollbarTrack(x0 + w + (hd ? 6 : 2), yTop, availH - gap, g_alertsScroll, visCnt, total, hd);
  drawScrollFooter(W, H, railW, g_alertsScroll, visCnt, total);
}

static void drawNodesScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6, sbW = hd ? 16 : 8, x0 = railW + pad, fullW = W - x0 - pad, w = fullW - sbW;
  int pillH = hd ? 52 : 24;
  g_canvas.fillRoundRect(x0, topH + pad, fullW, pillH, hd ? 12 : 6, C_CARD);
  g_canvas.drawRoundRect(x0, topH + pad, fullW, pillH, hd ? 12 : 6, C_BORDER);
  int hw = fullW / 2;
  g_canvas.fillRoundRect(x0 + 4 + g_nodeTab * hw, topH + pad + 4, hw - 8, pillH - 8, hd ? 10 : 5, C_TEAL_BG);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextDatum(MC_DATUM);
  g_canvas.setTextColor(g_nodeTab == 0 ? C_TEAL : C_MUTED); g_canvas.drawString("BLE Trackers (" + String(g_trackers.size()) + ")", x0 + hw / 2, topH + pad + pillH / 2);
  g_canvas.setTextColor(g_nodeTab == 1 ? C_TEAL : C_MUTED); g_canvas.drawString("Live RF Spectrum (" + String(g_dots.size()) + ")", x0 + hw + hw / 2, topH + pad + pillH / 2);
  g_canvas.setTextDatum(TL_DATUM);

  int barReserve = hd ? 72 : 34;
  int rowH = hd ? 76 : 34, gap = hd ? 10 : 4, yTop = topH + pad + pillH + (hd ? 12 : 6);
  int availH = H - yTop - barReserve;
  int visCnt = max(1, availH / (rowH + gap));
  int total = (g_nodeTab == 0) ? (int)g_trackers.size() : (int)g_dots.size();
  int maxScroll = max(0, total - visCnt);
  g_nodesScroll = constrain(g_nodesScroll, 0, maxScroll);

  int y = yTop;
  if (g_nodeTab == 0) {
    if (g_trackers.empty()) {
      g_canvas.setTextDatum(MC_DATUM); g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
      g_canvas.setTextColor(C_MUTED, C_BG);
      g_canvas.drawString("No AirTag / Tile / SmartTag detected yet", railW + (W - railW) / 2, (topH + H) / 2);
      g_canvas.setTextDatum(TL_DATUM);
      drawScrollFooter(W, H, railW, 0, visCnt, 0);
      return;
    }
    for (int i = g_nodesScroll; i < total && (i - g_nodesScroll) < visCnt; i++) {
      const auto &t = g_trackers[i];
      uint16_t tc = t.trend == "closer" ? C_CORAL : (t.trend == "away" ? C_GREEN : C_TEAL);
      g_canvas.fillRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_CARD);
      g_canvas.drawRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_BORDER);
      g_canvas.fillCircle(x0 + (hd ? 28 : 12), y + rowH / 2, hd ? 10 : 4, tc);
      g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); g_canvas.setTextColor(C_TEXT, C_CARD);
      g_canvas.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 12 : 3)); g_canvas.print(t.kind + "  " + t.id);
      g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(tc, C_CARD);
      g_canvas.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 46 : 20)); g_canvas.printf("%d dBm (best %d) [%s] | Tap to Hunt ->", t.rssi, t.bestRssi, t.trend.c_str());
      y += rowH + gap;
    }
  } else {
    for (int i = g_nodesScroll; i < total && (i - g_nodesScroll) < visCnt; i++) {
      const auto &d = g_dots[i];
      uint16_t col = d.isDrone ? C_ORANGE : (d.type == "BLE" ? C_PINK : (d.type == "LTE" ? C_GREEN : C_BLUE));
      g_canvas.fillRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_CARD);
      g_canvas.drawRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_BORDER);
      g_canvas.fillCircle(x0 + (hd ? 28 : 12), y + rowH / 2, hd ? 10 : 4, col);
      g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); g_canvas.setTextColor(C_TEXT, C_CARD);
      g_canvas.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 12 : 3)); g_canvas.print((d.name.length() ? d.name : d.id).substring(0, 32));
      g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(C_MUTED, C_CARD);
      g_canvas.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 46 : 20)); g_canvas.print(d.type + " | " + d.id);
      g_canvas.setTextDatum(MR_DATUM); g_canvas.setTextColor(C_TEAL, C_CARD);
      g_canvas.drawString(String(d.rssi) + " dBm", x0 + w - (hd ? 20 : 8), y + rowH / 2);
      g_canvas.setTextDatum(TL_DATUM);
      y += rowH + gap;
    }
  }
  drawScrollbarTrack(x0 + w + (hd ? 6 : 2), yTop, availH - gap, g_nodesScroll, visCnt, total, hd);
  drawScrollFooter(W, H, railW, g_nodesScroll, visCnt, total);
}

static void drawSpectrumScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6, x0 = railW + pad, w = W - x0 - pad;
  int gap = hd ? 12 : 4, mw = (w - gap * 3) / 4, mh = hd ? 80 : 32, my = topH + pad;
  int nowVal = g_specTrace.empty() ? -98 : g_specTrace.back();
  int bestVal = g_huntId.isEmpty() ? nowVal : g_huntBest;

  struct MBox { const char *k; String v; uint16_t c; };
  MBox mb[4] = {
    {"NOW dBm", String(nowVal), C_TEXT},
    {"PEAK dBm", String(bestVal), C_AMBER},
    {"TREND", g_huntId.isEmpty() ? "LIVE" : g_huntTrend, g_huntTrend == "closer" ? C_CORAL : C_TEAL},
    {"MODE", g_huntId.isEmpty() ? "BAND" : "GEIGER", C_GREEN}
  };
  for (int i = 0; i < 4; i++) {
    int bx = x0 + i * (mw + gap);
    g_canvas.fillRoundRect(bx, my, mw, mh, hd ? 12 : 5, C_CARD);
    g_canvas.drawRoundRect(bx, my, mw, mh, hd ? 12 : 5, C_BORDER);
    g_canvas.setTextDatum(TC_DATUM);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(C_MUTED, C_CARD);
    g_canvas.drawString(mb[i].k, bx + mw / 2, my + (hd ? 12 : 4));
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); g_canvas.setTextColor(mb[i].c, C_CARD);
    g_canvas.drawString(mb[i].v, bx + mw / 2, my + (hd ? 42 : 14));
  }
  g_canvas.setTextDatum(TL_DATUM);

  int gy = my + mh + (hd ? 34 : 16);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(C_TEAL, C_BG);
  g_canvas.setCursor(x0 + 4, my + mh + (hd ? 8 : 3));
  g_canvas.print(g_huntId.isEmpty() ? "Live Peak RF Oscilloscope & Thermal Waterfall (Tap any Tracker/Node to Geiger Hunt)"
                                      : ("HUNTING: " + g_huntName + " (" + g_huntId + ")"));

  int remH = H - gy - pad;
  int gh = remH * 52 / 100;
  g_canvas.fillRoundRect(x0, gy, w, gh, hd ? 12 : 6, C_BG);
  g_canvas.drawRoundRect(x0, gy, w, gh, hd ? 12 : 6, C_BORDER);
  for (int x = x0 + 10; x < x0 + w - 10; x += (hd ? 14 : 6)) g_canvas.drawFastHLine(x, gy + gh / 4, hd ? 7 : 3, C_AMBER);
  for (size_t i = 1; i < g_specTrace.size(); i++) {
    int x1 = x0 + 16 + (int)((i - 1) * (w - 32) / max(1, WF_COLS - 1));
    int x2 = x0 + 16 + (int)(i * (w - 32) / max(1, WF_COLS - 1));
    int y1 = gy + gh - 8 - constrain((g_specTrace[i - 1] + 105) * (gh - 16) / 65, 2, gh - 16);
    int y2 = gy + gh - 8 - constrain((g_specTrace[i] + 105) * (gh - 16) / 65, 2, gh - 16);
    g_canvas.drawLine(x1, y1, x2, y2, C_TEAL);
    if (hd) g_canvas.drawLine(x1, y1 + 1, x2, y2 + 1, C_TEAL);
  }

  int wy = gy + gh + (hd ? 12 : 5), wh = H - wy - pad;
  g_canvas.fillRoundRect(x0, wy, w, wh, hd ? 12 : 6, C_BG);
  g_canvas.drawRoundRect(x0, wy, w, wh, hd ? 12 : 6, C_BORDER);
  int cw = max(2, (w - 12) / WF_COLS), ch = max(2, (wh - 12) / WF_ROWS);
  for (int r = 0; r < WF_ROWS && (wy + 6 + r * ch) < (wy + wh - 6); r++) {
    for (int c = 0; c < WF_COLS; c++) {
      uint8_t v = g_waterfall[r][c];
      if (v >= 35) g_canvas.fillRect(x0 + 6 + c * cw, wy + 6 + r * ch, cw, ch, heatColor(v));
    }
  }
}

static void drawRadarScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int cx = railW + (W - railW) / 2, cy = topH + (H - topH) / 2;
  int maxR = min(W - railW, H - topH) * 42 / 100;
  for (int i = 1; i <= 4; i++) g_canvas.drawCircle(cx, cy, maxR * i / 4, C_BORDER);
  g_canvas.drawFastHLine(cx - maxR, cy, maxR * 2, C_BORDER);
  g_canvas.drawFastVLine(cx, cy - maxR, maxR * 2, C_BORDER);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(C_TEAL, C_BG);
  g_canvas.setTextDatum(MC_DATUM); g_canvas.drawString("N", cx, cy - maxR - (hd ? 16 : 8));
  g_canvas.setTextDatum(TL_DATUM);

  for (const auto &d : g_dots) {
    int r = constrain(d.rssi, -100, -30);
    int dist = max(14, (int)(((float)(r + 30) / -70.0f) * maxR));
    float ang = ((hashStr(d.id) % 3600) / 3600.0f) * 6.28318f;
    uint16_t col = d.isDrone ? C_ORANGE : (d.type == "BLE" ? C_PINK : (d.type == "LTE" ? C_GREEN : C_BLUE));
    g_canvas.fillCircle(cx + (int)(cosf(ang) * dist), cy + (int)(sinf(ang) * dist), d.isDrone ? (hd ? 10 : 5) : (hd ? 6 : 3), col);
  }
  g_canvas.fillCircle(cx, cy, hd ? 9 : 4, C_TEAL);
  g_canvas.fillCircle(cx, cy, hd ? 4 : 2, C_TEXT);

  int px = railW + (hd ? 24 : 8), py = H - (hd ? 56 : 28);
  g_canvas.fillRoundRect(px, py, hd ? 240 : 112, hd ? 38 : 20, hd ? 19 : 10, C_CARD);
  g_canvas.drawRoundRect(px, py, hd ? 240 : 112, hd ? 38 : 20, hd ? 19 : 10, C_BORDER);
  g_canvas.setTextDatum(MC_DATUM); g_canvas.setTextColor(C_TEXT, C_CARD);
  g_canvas.drawString(String(g_dots.size()) + " signals live", px + (hd ? 120 : 56), py + (hd ? 19 : 10));
  g_canvas.setTextDatum(TL_DATUM);
}

static void drawQuickPanelScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 24 : 8, x0 = railW + pad, w = W - x0 - pad, h = H - topH - pad * 2;
  g_canvas.fillRoundRect(x0, topH + pad, w, h, hd ? 20 : 10, C_RAIL);
  g_canvas.drawRoundRect(x0, topH + pad, w, h, hd ? 20 : 10, C_BORDER);

  struct QTile { const char *name; const char *sub; bool on; };
  QTile tiles[4] = {
    {"Wi-Fi",   g_st.hubOnline ? "Connected" : "Setup", g_st.hubOnline},
    {"Audio",   g_audioEnabled ? "Speaker On" : "Muted", g_audioEnabled},
    {"Sync",    "Poll Now",                              false},
    {"Setup",   "Wi-Fi AP",                              false}
  };
  int gap = hd ? 16 : 6;
  int tw = (w - pad * 2 - gap * 3) / 4, th = hd ? 140 : 54, ty = topH + pad * 2;
  for (int i = 0; i < 4; i++) {
    int tx = x0 + pad + i * (tw + gap);
    uint16_t bg = tiles[i].on ? C_TEAL_BG : C_CARD;
    g_canvas.fillRoundRect(tx, ty, tw, th, hd ? 16 : 8, bg);
    g_canvas.drawRoundRect(tx, ty, tw, th, hd ? 16 : 8, tiles[i].on ? C_TEAL : C_BORDER);
    g_canvas.fillCircle(tx + (hd ? 28 : 12), ty + (hd ? 30 : 14), hd ? 10 : 4, tiles[i].on ? C_TEAL : C_MUTED);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); g_canvas.setTextColor(C_TEXT, bg);
    g_canvas.setCursor(tx + (hd ? 20 : 6), ty + (hd ? 64 : 24)); g_canvas.print(tiles[i].name);
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(tiles[i].on ? C_TEAL : C_MUTED, bg);
    g_canvas.setCursor(tx + (hd ? 20 : 6), ty + (hd ? 102 : 41)); g_canvas.print(tiles[i].sub);
  }

  auto drawSlider = [&](int y, const char *lbl, uint8_t pct) {
    g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(C_MUTED, C_RAIL);
    g_canvas.setTextDatum(ML_DATUM); g_canvas.drawString(lbl, x0 + pad, y);
    int sx = x0 + pad + (hd ? 110 : 42), sw = w - pad * 2 - (hd ? 210 : 84);
    int bh = hd ? 16 : 6, kr = hd ? 20 : 7;
    g_canvas.fillRoundRect(sx, y - bh / 2, sw, bh, bh / 2, C_CARD_HI);
    int fw = max(bh, sw * pct / 100);
    g_canvas.fillRoundRect(sx, y - bh / 2, fw, bh, bh / 2, C_TEAL);
    g_canvas.fillCircle(sx + fw, y, kr, C_TEXT);
    g_canvas.setTextDatum(MR_DATUM); g_canvas.setTextColor(C_TEXT, C_RAIL);
    g_canvas.drawString(String(pct) + "%", x0 + w - pad, y);
    g_canvas.setTextDatum(TL_DATUM);
  };
  drawSlider(ty + th + (hd ? 80 : 34),  "BRIGHT", g_brightness);
  drawSlider(ty + th + (hd ? 164 : 68), "VOLUME", g_volume);

  int fy = topH + pad + h - (hd ? 56 : 26);
  g_canvas.drawFastHLine(x0 + pad, fy - (hd ? 18 : 6), w - pad * 2, C_BORDER);
  g_canvas.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); g_canvas.setTextColor(C_MUTED, C_RAIL);
  g_canvas.setCursor(x0 + pad, fy);
  g_canvas.printf("RayScout OS v0.8 | Nodes: %d | Orbic %d%%", g_st.totalObs, g_st.rhBatt >= 0 ? g_st.rhBatt : 0);
}

static void renderScreen() {
  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  int railW = hd ? 108 : 42;
  int topH  = hd ? 56  : 24;

  if (g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(40)) != pdTRUE) return;
  g_canvas.fillRect(railW, topH, W - railW, H - topH, C_BG);
  drawCairnChrome(W, H, railW, topH);
  switch (g_scr) {
    case SCR_HOME:     drawHomeScreen(W, H, railW, topH); break;
    case SCR_ALERTS:   drawAlertsScreen(W, H, railW, topH); break;
    case SCR_NODES:    drawNodesScreen(W, H, railW, topH); break;
    case SCR_SPECTRUM: drawSpectrumScreen(W, H, railW, topH); break;
    case SCR_RADAR:    drawRadarScreen(W, H, railW, topH); break;
    case SCR_QUICK:    drawQuickPanelScreen(W, H, railW, topH); break;
  }
  xSemaphoreGive(g_dataMux);
  if (g_canvasReady) g_canvas.pushSprite(0, 0);
  g_dirty = false;
}

static void switchScreen(CairnScreen next) {
  if (g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(50)) == pdTRUE) {
    g_scr = next;
    xSemaphoreGive(g_dataMux);
  } else {
    g_scr = next;
  }
  if (g_audioEnabled) M5.Speaker.tone(720, 28);
  g_dirty = true;
  g_pollNow = true;
}

static void handleTouch() {
  auto t = M5.Touch.getDetail();
  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  int railW = hd ? 108 : 42, topH = hd ? 56 : 24, pad = hd ? 20 : 6;
  int railHitW = railW + (hd ? 20 : 8); // generous edge hit zone

  // 1. Touch down: handle Side-Rail IMMEDIATELY (zero-latency 1-tap switching!)
  if (t.wasPressed()) {
    g_touchDown = true;
    g_touchDragging = false;
    g_touchHandledOnPress = false;
    g_touchStartX = t.x;
    g_touchStartY = t.y;
    g_touchAccumY = t.y;

    if (t.x < railHitW) {
      g_touchHandledOnPress = true;
      int slot = constrain((t.y - (hd ? 8 : 2)) * 6 / max(1, H - (hd ? 16 : 4)), 0, 5);
      switchScreen((CairnScreen)slot);
      return;
    }
    return;
  }

  // 2. Continuous drag while finger is down (sliders + smooth list swipe-to-scroll!)
  if (t.isPressed() && g_touchDown && !g_touchHandledOnPress) {
    if (g_scr == SCR_QUICK) {
      int qPad = hd ? 24 : 8, x0 = railW + qPad, w = W - x0 - qPad;
      int ty = topH + qPad * 2, th = hd ? 140 : 54;
      int sx = x0 + qPad + (hd ? 110 : 42), sw = w - qPad * 2 - (hd ? 210 : 84);
      int y1 = ty + th + (hd ? 80 : 34), y2 = ty + th + (hd ? 164 : 68);
      if (abs(t.y - y1) < (hd ? 44 : 18)) {
        g_touchDragging = true;
        uint8_t nb = (uint8_t)constrain((t.x - sx) * 100 / max(1, sw), 15, 100);
        if (nb != g_brightness) { g_brightness = nb; applyHardwarePrefs(); g_dirty = true; }
        return;
      } else if (abs(t.y - y2) < (hd ? 44 : 18)) {
        g_touchDragging = true;
        uint8_t nv = (uint8_t)constrain((t.x - sx) * 100 / max(1, sw), 0, 100);
        if (nv != g_volume) { g_volume = nv; applyHardwarePrefs(); g_dirty = true; }
        return;
      }
    }

    if (g_scr == SCR_NODES || g_scr == SCR_ALERTS) {
      int totalDy = t.y - g_touchStartY;
      if (abs(totalDy) > (hd ? 22 : 10)) g_touchDragging = true;
      if (g_touchDragging) {
        int stepPx = hd ? 58 : 26;
        int dy = t.y - g_touchAccumY;
        if (abs(dy) >= stepPx) {
          int deltaRows = -(dy / stepPx); // swipe finger UP -> scroll list DOWN
          g_touchAccumY += (dy / stepPx) * stepPx;
          if (g_scr == SCR_NODES) g_nodesScroll = max(0, g_nodesScroll + deltaRows);
          else g_alertsScroll = max(0, g_alertsScroll + deltaRows);
          g_dirty = true;
        }
      }
    }
    return;
  }

  // 3. Touch release: save dragged sliders OR process clean taps
  if (t.wasReleased() && g_touchDown) {
    bool wasDrag = g_touchDragging;
    bool alreadyDone = g_touchHandledOnPress;
    int tx = t.x, ty = t.y;
    g_touchDown = false;
    g_touchDragging = false;
    g_touchHandledOnPress = false;

    if (alreadyDone) return;
    if (wasDrag) {
      if (g_scr == SCR_QUICK) saveConfig();
      return;
    }

    // Home Bento Card shortcuts (tap any card to jump straight in!)
    if (g_scr == SCR_HOME && ty > topH + (hd ? 110 : 40)) {
      int x0 = railW + pad, w = W - x0 - pad;
      int col = constrain((tx - x0) * 3 / max(1, w), 0, 2);
      int row = (ty < topH + (hd ? 110 : 40) + (H - topH - (hd ? 130 : 46)) / 2) ? 0 : 1;
      if (row == 0 && col == 1) switchScreen(SCR_ALERTS);
      else if (row == 0 && col == 2) switchScreen(SCR_NODES);
      else if (row == 1 && col == 0) switchScreen(SCR_RADAR);
      else if (row == 1 && col == 1) switchScreen(SCR_SPECTRUM);
      else if (row == 1 && col == 2) switchScreen(SCR_QUICK);
      return;
    }

    // Shared Scroll Footer UP / DOWN button hit-test for Nodes & Alerts
    if (g_scr == SCR_NODES || g_scr == SCR_ALERTS) {
      int barH = hd ? 54 : 26, by = H - barH - (hd ? 10 : 4);
      if (ty >= by - (hd ? 8 : 2)) {
        int x0 = railW + pad, w = W - x0 - pad;
        int btnW = hd ? 132 : 52;
        int dnX = x0 + w - btnW - (hd ? 8 : 4);
        int upX = dnX - btnW - (hd ? 10 : 4);
        int pageStep = hd ? 4 : 3;
        if (tx >= upX - 8 && tx <= upX + btnW + 4) {
          if (g_scr == SCR_NODES) g_nodesScroll = max(0, g_nodesScroll - pageStep);
          else g_alertsScroll = max(0, g_alertsScroll - pageStep);
          if (g_audioEnabled) M5.Speaker.tone(820, 20);
          g_dirty = true;
          return;
        } else if (tx >= dnX - 4 && tx <= dnX + btnW + 8) {
          if (g_scr == SCR_NODES) g_nodesScroll += pageStep;
          else g_alertsScroll += pageStep;
          if (g_audioEnabled) M5.Speaker.tone(640, 20);
          g_dirty = true;
          return;
        }
        return;
      }
    }

    if (g_scr == SCR_NODES) {
      int pillH = hd ? 52 : 24;
      if (ty >= topH + pad - 6 && ty <= topH + pad + pillH + 6) {
        int newTab = (tx < railW + (W - railW) / 2) ? 0 : 1;
        if (g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(50)) == pdTRUE) {
          g_nodeTab = newTab;
          xSemaphoreGive(g_dataMux);
        } else g_nodeTab = newTab;
        g_nodesScroll = 0;
        if (g_audioEnabled) M5.Speaker.tone(760, 22);
        g_dirty = true;
        g_pollNow = true;
        return;
      }
      int rowH = (hd ? 76 : 34) + (hd ? 10 : 4);
      int yTop = topH + pad + pillH + (hd ? 12 : 6);
      int visIdx = (ty - yTop) / rowH;
      int idx = g_nodesScroll + visIdx;
      if (visIdx >= 0 && g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(50)) == pdTRUE) {
        bool started = false;
        if (g_nodeTab == 0 && idx >= 0 && idx < (int)g_trackers.size()) {
          g_huntId = g_trackers[idx].id; g_huntName = g_trackers[idx].kind; g_scr = SCR_SPECTRUM; started = true;
        } else if (g_nodeTab == 1 && idx >= 0 && idx < (int)g_dots.size()) {
          g_huntId = g_dots[idx].id; g_huntName = g_dots[idx].name.length() ? g_dots[idx].name : g_dots[idx].id;
          g_scr = SCR_SPECTRUM; started = true;
        }
        xSemaphoreGive(g_dataMux);
        if (started) {
          if (g_audioEnabled) M5.Speaker.tone(880, 35);
          g_dirty = true;
          g_pollNow = true;
        }
      }
    } else if (g_scr == SCR_ALERTS) {
      int rowH = (hd ? 82 : 38) + (hd ? 10 : 4);
      int visIdx = (ty - (topH + pad)) / rowH;
      int idx = g_alertsScroll + visIdx;
      if (visIdx >= 0 && g_dataMux && xSemaphoreTake(g_dataMux, pdMS_TO_TICKS(50)) == pdTRUE) {
        bool started = false;
        if (idx >= 0 && idx < (int)g_alerts.size() && !g_alerts[idx].deviceId.isEmpty()) {
          g_huntId = g_alerts[idx].deviceId; g_huntName = g_alerts[idx].title; g_scr = SCR_SPECTRUM; started = true;
        }
        xSemaphoreGive(g_dataMux);
        if (started) {
          if (g_audioEnabled) M5.Speaker.tone(880, 35);
          g_dirty = true;
          g_pollNow = true;
        }
      }
    } else if (g_scr == SCR_QUICK) {
      int qPad = hd ? 24 : 8, x0 = railW + qPad, w = W - x0 - qPad;
      int tyRow = topH + qPad * 2, th = hd ? 140 : 54;
      if (ty >= tyRow && ty <= tyRow + th) {
        int ti = constrain((tx - x0 - qPad) * 4 / max(1, w - qPad * 2), 0, 3);
        if (ti == 0 || ti == 3) { g_inSetup = true; runSetupPortal(); g_inSetup = false; }
        else if (ti == 1) { g_audioEnabled = !g_audioEnabled; applyHardwarePrefs(); saveConfig(); g_dirty = true; }
        else if (ti == 2) { if (g_audioEnabled) M5.Speaker.tone(820, 25); g_pollNow = true; }
      } else {
        int sx = x0 + qPad + (hd ? 110 : 42), sw = w - qPad * 2 - (hd ? 210 : 84);
        int y1 = tyRow + th + (hd ? 80 : 34), y2 = tyRow + th + (hd ? 164 : 68);
        if (abs(ty - y1) < (hd ? 44 : 18)) {
          g_brightness = constrain((tx - sx) * 100 / max(1, sw), 15, 100);
          applyHardwarePrefs(); saveConfig(); g_dirty = true;
        } else if (abs(ty - y2) < (hd ? 44 : 18)) {
          g_volume = constrain((tx - sx) * 100 / max(1, sw), 0, 100);
          applyHardwarePrefs(); saveConfig(); g_dirty = true;
        }
      }
    }
  }
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(1);
  g_dataMux = xSemaphoreCreateMutex();
  g_canvas.setPsram(true);
  g_canvas.setColorDepth(16);
  g_canvasReady = (g_canvas.createSprite(M5.Display.width(), M5.Display.height()) != nullptr);

#ifdef RAYSCOUT_TAB5
  WiFi.setPins(12, 13, 11, 10, 9, 8, 15);
#endif

  loadConfig();
  applyHardwarePrefs();

  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  // RayScout Official Owl Logo Boot Splash (Full 24-bit JPEG)
  M5.Display.fillScreen(0x0000);
  int lx = (W - RAYSCOUT_OWL_SPLASH_SIZE) / 2;
  int ly = H / 2 - RAYSCOUT_OWL_SPLASH_SIZE / 2 - (hd ? 34 : 16);
  M5.Display.drawJpg(RAYSCOUT_OWL_SPLASH_JPG, RAYSCOUT_OWL_SPLASH_JPG_LEN, lx, ly);
  M5.Display.drawRoundRect(lx - 3, ly - 3, RAYSCOUT_OWL_SPLASH_SIZE + 6, RAYSCOUT_OWL_SPLASH_SIZE + 6, 16, C_BORDER);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font0));
  M5.Display.setTextColor(C_TEAL, 0x0000); M5.Display.drawString("RF SENTINEL v0.9  //  " + g_ssid, W / 2, ly + RAYSCOUT_OWL_SPLASH_SIZE + (hd ? 40 : 18));
  M5.Display.setTextDatum(TL_DATUM);

  delay(800);
  M5.update();
  if (M5.Touch.getCount() > 0 || g_ssid == "Orbic-Speed-4G") {
    g_inSetup = true;
    runSetupPortal();
    g_inSetup = false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(g_ssid.c_str(), g_pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 10000) delay(200);
  if (g_audioEnabled) M5.Speaker.tone(920, 80);

  // Launch dedicated background HTTP poller on Core 0 so Core 1 UI/Touch runs lag-free at 60 Hz!
  g_pollNow = true;
  xTaskCreatePinnedToCore(hubPollTask, "rs_poll", 12288, nullptr, 1, nullptr, 0);
  renderScreen();
}

void loop() {
  M5.update();
  handleTouch();

  if (g_pendingHighBeep) {
    g_pendingHighBeep = false;
    if (g_audioEnabled) M5.Speaker.tone(1100, 180);
  }

  // Native 1W Speaker Geiger tick loop while hunting on Spectrum screen
  if (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty() && g_audioEnabled) {
    uint32_t now = millis();
    int clamped = constrain(g_huntRssi, -95, -35);
    float norm = (float)(clamped + 95) / 60.0f;
    uint32_t tickDelay = (uint32_t)(1100.0f - norm * 960.0f);
    if ((now - g_lastGeigerTick) >= tickDelay) {
      g_lastGeigerTick = now;
      M5.Speaker.tone(420 + (int)(norm * 980), 40);
    }
  }

  if (g_dirty) renderScreen();
  delay(12);
}
