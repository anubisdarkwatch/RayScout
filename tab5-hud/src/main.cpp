#include <Arduino.h>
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
static bool g_dirty = true;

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

static void runSetupPortal() {
  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  M5.Display.fillScreen(C_BG);
  M5.Display.fillRoundRect(W / 2 - (hd ? 340 : 140), H / 2 - (hd ? 160 : 80), hd ? 680 : 280, hd ? 320 : 160, 16, C_CARD);
  M5.Display.drawRoundRect(W / 2 - (hd ? 340 : 140), H / 2 - (hd ? 160 : 80), hd ? 680 : 280, hd ? 320 : 160, 16, C_TEAL);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setFont(&fonts::DejaVu24);
  M5.Display.setTextSize(hd ? 2 : 1);
  M5.Display.setTextColor(C_TEAL, C_CARD);
  M5.Display.drawString("RAYSCOUT TAB5 SETUP", W / 2, H / 2 - (hd ? 70 : 35));
  M5.Display.setTextSize(1);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
  M5.Display.setTextColor(C_TEXT, C_CARD);
  M5.Display.drawString("1. Join Wi-Fi: " HUD_SETUP_AP_SSID, W / 2, H / 2 + (hd ? 10 : 5));
  M5.Display.setTextColor(C_GREEN, C_CARD);
  M5.Display.drawString("2. Open http://192.168.4.1", W / 2, H / 2 + (hd ? 64 : 32));
  M5.Display.setTextDatum(TL_DATUM);

  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(HUD_SETUP_AP_SSID);
  delay(200);

  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());
  WebServer srv(80);
  bool done = false;

  auto page = [&]() {
    String html = "<!DOCTYPE html><html><head><meta name='viewport' content='width=device-width,initial-scale=1'>"
                  "<title>RayScout Tab5 Setup</title><style>body{font-family:monospace;background:#050709;color:#f1f5f9;padding:20px;max-width:460px;margin:auto}"
                  "input{width:100%;padding:10px;margin:6px 0 14px;background:#12161b;color:#fff;border:1px solid #282f38;border-radius:8px;box-sizing:border-box}"
                  "button{width:100%;padding:12px;background:#0b3430;color:#1ce5c3;border:1px solid #1ce5c3;border-radius:8px;font-weight:bold}</style></head><body>"
                  "<h2 style='color:#1ce5c3'>RayScout OS // Tab5 HUD Setup</h2><form method='POST' action='/save'>"
                  "<label>Orbic Wi-Fi SSID</label><input name='ssid' value='" + g_ssid + "' required>"
                  "<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='" + g_pass + "'>"
                  "<label>RayScout Hub URL</label><input name='hub' value='" + g_hubBase + "' required>"
                  "<button type='submit'>Save &amp; Reboot</button></form></body></html>";
    srv.send(200, "text/html", html);
  };
  srv.on("/", HTTP_GET, page);
  srv.onNotFound(page);
  srv.on("/save", HTTP_POST, [&]() {
    String s = srv.arg("ssid"), p = srv.arg("pass"), h = srv.arg("hub");
    s.trim(); h.trim();
    if (!s.isEmpty() && !h.isEmpty()) {
      g_ssid = s; g_pass = p; g_hubBase = h;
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
  JsonDocument doc;
  if (!httpGetJson("/api/v1/status", doc)) { g_st.hubOnline = false; g_dirty = true; return; }
  g_st.hubOnline    = true;
  g_st.wifi         = doc["stats"]["wifi"] | 0;
  g_st.cell         = doc["stats"]["cell"] | 0;
  g_st.ble          = doc["stats"]["ble"] | 0;
  g_st.probe        = doc["stats"]["probe"] | 0;
  g_st.lora         = doc["stats"]["lora"] | 0;
  g_st.totalObs     = doc["stats"]["total_obs"] | 0;
  g_st.alertsOpen   = doc["stats"]["alerts_open"] | 0;
  g_st.driveMiles   = doc["drive"]["distance_mi"] | 0.0f;
  g_st.netPerMin    = doc["drive"]["networks_per_min"] | 0.0f;
  g_st.uptimeS      = doc["uptime_s"] | 0;
  g_st.gpsValid     = doc["gps"]["valid"] | false;
  g_st.gpsLat       = doc["gps"]["lat"] | 0.0;
  g_st.gpsLon       = doc["gps"]["lon"] | 0.0;
  g_st.rhReachable  = doc["rayhunter"]["reachable"] | false;
  g_st.rhRecording  = doc["rayhunter"]["active_recording"] | false;
  g_st.rhHigh       = doc["rayhunter"]["high_warnings"] | 0;
  g_st.rhWarns      = doc["rayhunter"]["warning_count"] | 0;
  g_st.rhBatt       = doc["rayhunter"]["battery_level"] | -1;
  g_st.rhLatestWarn = String(doc["rayhunter"]["latest_warning"] | "");
  int xc = 0;
  for (JsonObject c : doc["companions"].as<JsonArray>()) if (c["connected"] | false) xc++;
  g_st.xiaoCount = xc;

  if (g_scr == SCR_HOME || g_scr == SCR_ALERTS) {
    JsonDocument ad;
    if (httpGetJson("/api/v1/alerts", ad)) {
      g_alerts.clear();
      for (JsonObject a : ad.as<JsonArray>()) {
        if (g_alerts.size() >= 8) break;
        HudAlertItem it;
        it.id = String(a["id"]|""); it.severity = String(a["severity"]|"info");
        it.title = String(a["title"]|""); it.detail = String(a["detail"]|""); it.deviceId = String(a["device_id"]|"");
        g_alerts.push_back(it);
      }
      if (!g_alerts.empty() && g_audioEnabled && g_alerts[0].severity == "high") {
        uint32_t h = hashStr(g_alerts[0].id);
        if (h != g_lastAlertBeepId) { g_lastAlertBeepId = h; M5.Speaker.tone(1100, 180); }
      }
    }
  }
  if (g_scr == SCR_HOME || g_scr == SCR_NODES) {
    JsonDocument td;
    if (httpGetJson("/api/v1/trackers", td)) {
      g_trackers.clear();
      for (JsonObject t : td.as<JsonArray>()) {
        if (g_trackers.size() >= 8) break;
        HudTrackerItem ti;
        ti.id = String(t["id"]|""); ti.kind = String(t["kind"]|"Tracker"); ti.trend = String(t["trend"]|"steady");
        ti.rssi = t["rssi"]|-90; ti.bestRssi = t["best_rssi"]|-90; ti.durationS = t["duration_s"]|0;
        g_trackers.push_back(ti);
      }
    }
  }
  if (g_scr == SCR_RADAR || (g_scr == SCR_NODES && g_nodeTab == 1) || (g_scr == SCR_SPECTRUM && g_huntId.isEmpty())) {
    JsonDocument od;
    if (httpGetJson("/api/v1/observations?limit=55", od)) {
      g_dots.clear();
      int peak = -102;
      for (JsonObject o : od.as<JsonArray>()) {
        HudRadarDot d; d.id = String(o["id"]|""); d.name = String(o["name"]|""); d.type = String(o["type"]|"WIFI");
        d.rssi = o["rssi"]|-90; d.isDrone = !o["remote_id"].isNull();
        if (d.rssi > peak) peak = d.rssi;
        g_dots.push_back(d);
      }
      if (g_huntId.isEmpty()) pushWaterfallSample(peak);
    }
  }
  if (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty()) {
    JsonDocument hd;
    if (httpGetJson("/api/v1/hunt?id=" + g_huntId, hd)) {
      g_huntRssi  = hd["observation"]["rssi"] | -95;
      g_huntBest  = hd["observation"]["best_rssi"] | g_huntRssi;
      g_huntName  = String(hd["observation"]["name"] | g_huntId);
      g_huntTrend = String(hd["trend"] | "steady");
      pushWaterfallSample(g_huntRssi);
    }
  }
  g_dirty = true;
}

// ============================================================================
//  CAIRN HD Vector Icons & Chrome (Scales seamlessly 1280x720 Tab5 & 320x240)
// ============================================================================
static void drawRailIcon(int idx, int cx, int cy, int s, uint16_t col) {
  switch (idx) {
    case 0: // Home house
      M5.Display.drawLine(cx - 8*s, cy, cx, cy - 8*s, col);
      M5.Display.drawLine(cx, cy - 8*s, cx + 8*s, cy, col);
      M5.Display.drawRect(cx - 6*s, cy, 12*s, 8*s, col);
      M5.Display.drawRect(cx - 2*s, cy + 3*s, 4*s, 5*s, col);
      break;
    case 1: // Alerts bell
      M5.Display.drawRoundRect(cx - 7*s, cy - 7*s, 14*s, 12*s, 3*s, col);
      M5.Display.fillRect(cx - s/2, cy - 4*s, max(1, s), 5*s, col);
      M5.Display.fillCircle(cx, cy + 2*s, max(1, s), col);
      break;
    case 2: // Nodes / Trackers
      M5.Display.drawCircle(cx - 4*s, cy - 3*s, 3*s, col);
      M5.Display.drawCircle(cx + 4*s, cy - 2*s, 2*s, col);
      M5.Display.drawRoundRect(cx - 8*s, cy + 2*s, 8*s, 5*s, 2*s, col);
      M5.Display.drawRoundRect(cx + 1*s, cy + 2*s, 7*s, 5*s, 2*s, col);
      break;
    case 3: // Spectrum / Geiger waveform
      M5.Display.drawLine(cx - 9*s, cy, cx - 5*s, cy, col);
      M5.Display.drawLine(cx - 5*s, cy, cx - 2*s, cy - 7*s, col);
      M5.Display.drawLine(cx - 2*s, cy - 7*s, cx + 2*s, cy + 7*s, col);
      M5.Display.drawLine(cx + 2*s, cy + 7*s, cx + 5*s, cy - 2*s, col);
      M5.Display.drawLine(cx + 5*s, cy - 2*s, cx + 9*s, cy, col);
      break;
    case 4: // Radar / GPS crosshair
      M5.Display.drawCircle(cx, cy, 7*s, col);
      M5.Display.drawCircle(cx, cy, 2*s, col);
      M5.Display.drawFastHLine(cx - 10*s, cy, 4*s, col);
      M5.Display.drawFastHLine(cx + 7*s, cy, 4*s, col);
      M5.Display.drawFastVLine(cx, cy - 10*s, 4*s, col);
      M5.Display.drawFastVLine(cx, cy + 7*s, 4*s, col);
      break;
    case 5: // Quick Panel / Gear
      M5.Display.drawCircle(cx, cy, 5*s, col);
      M5.Display.drawCircle(cx, cy, 2*s, col);
      for (int a = 0; a < 8; a++) {
        float r = a * 0.7854f;
        M5.Display.drawLine(cx + cosf(r)*6*s, cy + sinf(r)*6*s, cx + cosf(r)*8*s, cy + sinf(r)*8*s, col);
      }
      break;
  }
}

static void drawCairnChrome(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int s = hd ? 2 : 1;
  int slotH = H / 6;

  // Left Vertical Side-Rail
  M5.Display.fillRect(0, 0, railW, H, C_RAIL);
  M5.Display.drawFastVLine(railW - 1, 0, H, C_BORDER);

  for (int i = 0; i < 6; i++) {
    int y = i * slotH;
    bool act = ((int)g_scr == i);
    if (act) {
      M5.Display.fillRect(0, y + 8*s, 3*s, slotH - 16*s, C_TEAL);
      M5.Display.fillRoundRect(8*s, y + 8*s, railW - 16*s, slotH - 16*s, 8*s, C_TEAL_BG);
    }
    drawRailIcon(i, railW / 2, y + slotH / 2, s, act ? C_TEAL : C_MUTED);

    if (i == 1 && g_st.alertsOpen > 0) {
      M5.Display.fillRoundRect(railW - 22*s, y + 6*s, 18*s, 13*s, 6*s, C_CORAL);
      M5.Display.setFont(pickFont(hd, &fonts::Font2, &fonts::Font0));
      M5.Display.setTextColor(C_TEXT, C_CORAL); M5.Display.setTextDatum(MC_DATUM);
      M5.Display.drawString(String(min(99, g_st.alertsOpen)), railW - 13*s, y + 12*s);
      M5.Display.setTextDatum(TL_DATUM);
    }
    if (i == 2 && !g_trackers.empty()) {
      M5.Display.fillRoundRect(railW - 24*s, y + 6*s, 20*s, 13*s, 6*s, C_PINK);
      M5.Display.setFont(pickFont(hd, &fonts::Font2, &fonts::Font0));
      M5.Display.setTextColor(C_BG, C_PINK); M5.Display.setTextDatum(MC_DATUM);
      M5.Display.drawString("+" + String(g_trackers.size()), railW - 14*s, y + 12*s);
      M5.Display.setTextDatum(TL_DATUM);
    }
    if (i == 4 && g_st.gpsValid) {
      M5.Display.fillCircle(railW - 14*s, y + 14*s, 4*s, C_GREEN);
    }
  }

  // Top Status Bar
  M5.Display.fillRect(railW, 0, W - railW, topH, C_RAIL);
  M5.Display.drawFastHLine(railW, topH - 1, W - railW, C_BORDER);
  const char *titles[6] = {"RayScout-Tab5", "Alerts", "Nodes & Trackers", "Spectrum & Geiger", "RF Radar", "Quick Panel"};
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
  M5.Display.setTextColor(g_scr == SCR_HOME ? C_MUTED : C_TEXT, C_RAIL);
  M5.Display.setTextDatum(ML_DATUM);
  M5.Display.drawString(titles[(int)g_scr], railW + (hd ? 24 : 8), topH / 2);

  // Right status cluster with graphical battery cell
  int rx = W - (hd ? 20 : 8);
  int bat = M5.Power.getBatteryLevel();
  int bw = hd ? 48 : 20, bh = hd ? 24 : 11;
  M5.Display.drawRoundRect(rx - bw, (topH - bh) / 2, bw, bh, 4, C_MUTED);
  M5.Display.fillRect(rx, (topH - bh/2) / 2, hd ? 4 : 2, bh / 2, C_MUTED);
  int fw = max(4, (bw - 8) * constrain(bat, 5, 100) / 100);
  M5.Display.fillRect(rx - bw + 4, (topH - bh) / 2 + 4, fw, bh - 8, bat < 25 ? C_CORAL : C_GREEN);
  rx -= (bw + (hd ? 16 : 6));

  M5.Display.setTextDatum(MR_DATUM);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
  M5.Display.setTextColor(C_TEXT, C_RAIL);
  M5.Display.drawString(String(bat) + "%", rx, topH / 2);
  rx -= (hd ? 70 : 30);

  M5.Display.setTextColor(g_st.gpsValid ? C_GREEN : C_DIM, C_RAIL);
  M5.Display.drawString(g_st.gpsValid ? "GPS:FIX" : "GPS:--", rx, topH / 2);
  rx -= (hd ? 110 : 42);

  M5.Display.setTextColor(g_st.hubOnline ? C_TEAL : C_AMBER, C_RAIL);
  M5.Display.drawString(g_st.hubOnline ? "HUB:OK" : "HUB:OFF", rx, topH / 2);
  M5.Display.setTextDatum(TL_DATUM);
}

static void drawHomeScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6;
  int x0 = railW + pad, cwTotal = W - x0 - pad;

  // Giant CAIRN Hero Header
  uint16_t rhCol = g_st.rhHigh > 0 ? C_CORAL : (g_st.rhWarns > 0 ? C_AMBER : (g_st.rhReachable ? C_TEXT : C_MUTED));
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font4));
  M5.Display.setTextSize(hd ? 2 : 1);
  M5.Display.setTextColor(rhCol, C_BG);
  M5.Display.setCursor(x0 + 4, topH + (hd ? 14 : 4));
  if (!g_st.hubOnline) M5.Display.print("OFFLINE");
  else if (g_st.rhHigh > 0) M5.Display.print("HIGH ALERT");
  else if (g_st.rhWarns > 0) M5.Display.print("WARNING " + String(g_st.rhWarns));
  else M5.Display.print("ALL CLEAR");
  M5.Display.setTextSize(1);

  M5.Display.setTextDatum(TR_DATUM);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font0));
  M5.Display.setTextColor(g_st.rhRecording ? C_GREEN : C_MUTED, C_BG);
  M5.Display.drawString(g_st.rhRecording ? "EFF RAYHUNTER • LIVE REC" : "EFF RAYHUNTER", W - pad, topH + (hd ? 18 : 6));
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
  M5.Display.setTextColor(C_MUTED, C_BG);
  M5.Display.drawString("Orbic: " + (g_st.rhBatt >= 0 ? String(g_st.rhBatt) + "%" : "--") +
                        "  •  XIAO: " + String(g_st.xiaoCount) +
                        "  •  " + String(g_st.driveMiles, 1) + " mi  •  " + String(g_st.netPerMin, 0) + "/min",
                        W - pad, topH + (hd ? 56 : 20));
  M5.Display.setTextDatum(TL_DATUM);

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
    M5.Display.fillRoundRect(cx, cy, cw, ch, rad, C_CARD);
    M5.Display.drawRoundRect(cx, cy, cw, ch, rad, C_BORDER);
    M5.Display.fillCircle(cx + (hd ? 24 : 9), cy + (hd ? 26 : 10), hd ? 7 : 3, dotCol);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    M5.Display.setTextColor(C_MUTED, C_CARD);
    M5.Display.setCursor(cx + (hd ? 42 : 16), cy + (hd ? 17 : 7));
    M5.Display.print(hdr);
    return cx;
  };

  // 1. BATTERY
  {
    int cx = cardBox(0, 0, "BATTERY", C_GREEN);
    int bat = M5.Power.getBatteryLevel();
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font4));
    M5.Display.setTextColor(C_TEXT, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 68 : 22));
    M5.Display.print(String(bat) + "%");
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    M5.Display.setTextColor(C_MUTED, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 132 : 48));
    M5.Display.print("Orbic Hub: " + (g_st.rhBatt >= 0 ? String(g_st.rhBatt) + "%" : "--"));
    M5.Display.drawLine(cx + (hd ? 22 : 8), r1y + ch - (hd ? 28 : 12), cx + cw - (hd ? 22 : 8), r1y + ch - (hd ? 18 : 8), C_GREEN);
  }
  // 2. ALERTS
  {
    int cx = cardBox(1, 0, "ALERTS", C_BLUE);
    if (g_st.alertsOpen > 0) {
      M5.Display.fillRoundRect(cx + cw - (hd ? 64 : 24), r1y + (hd ? 14 : 5), hd ? 48 : 18, hd ? 30 : 12, hd ? 15 : 6, C_CORAL);
      M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
      M5.Display.setTextColor(C_TEXT, C_CORAL); M5.Display.setTextDatum(MC_DATUM);
      M5.Display.drawString(String(min(99, g_st.alertsOpen)), cx + cw - (hd ? 40 : 15), r1y + (hd ? 29 : 11));
      M5.Display.setTextDatum(TL_DATUM);
    }
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    if (!g_alerts.empty()) {
      M5.Display.setTextColor(C_TEAL, C_CARD); M5.Display.setCursor(cx + (hd ? 20 : 7), r1y + (hd ? 66 : 24));
      M5.Display.print(g_alerts[0].title.substring(0, hd ? 24 : 12));
      M5.Display.setTextColor(C_MUTED, C_CARD); M5.Display.setCursor(cx + (hd ? 20 : 7), r1y + (hd ? 98 : 36));
      M5.Display.print(g_alerts[0].detail.substring(0, hd ? 28 : 12));
      if (g_alerts.size() > 1 && hd) {
        M5.Display.setTextColor(C_AMBER, C_CARD); M5.Display.setCursor(cx + 20, r1y + 144);
        M5.Display.print(g_alerts[1].title.substring(0, 24));
      }
    } else {
      M5.Display.setTextColor(C_GREEN, C_CARD); M5.Display.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 84 : 32));
      M5.Display.print("No active threats");
    }
  }
  // 3. NODES
  {
    int cx = cardBox(2, 0, "SPECTRUM", C_PINK);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font4));
    M5.Display.setTextColor(C_TEXT, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 68 : 22));
    M5.Display.print(g_st.totalObs);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    M5.Display.setTextColor(C_MUTED, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 130 : 48));
    M5.Display.printf("WiFi:%d  BLE:%d", g_st.wifi, g_st.ble);
    M5.Display.setTextColor(C_PINK, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r1y + (hd ? 162 : 60));
    M5.Display.printf("Trackers: %u", (unsigned)g_trackers.size());
  }
  // 4. GPS
  {
    int cx = cardBox(0, 1, "GPS", C_GREEN);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font2));
    M5.Display.setTextColor(g_st.gpsValid ? C_GREEN : C_MUTED, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 66 : 22));
    M5.Display.print(g_st.gpsValid ? "Fix" : "No Fix");
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    M5.Display.setTextColor(C_MUTED, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 128 : 44));
    if (g_st.gpsValid) {
      M5.Display.printf("%.5f", g_st.gpsLat);
      M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 158 : 56));
      M5.Display.printf("%.5f", g_st.gpsLon);
    } else M5.Display.print("NMEA :10110 / XIAO");
  }
  // 5. RADIO
  {
    int cx = cardBox(1, 1, "RADIO", C_AMBER);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font2));
    M5.Display.setTextColor(C_TEXT, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 66 : 22));
    M5.Display.print("906.875");
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    M5.Display.setTextColor(C_MUTED, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 128 : 44));
    M5.Display.printf("Cell:%d  LoRa:%d", g_st.cell, g_st.lora);
    M5.Display.setTextColor(C_TEAL, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 158 : 56));
    M5.Display.printf("Probes: %d  Nodes: %d", g_st.probe, g_st.xiaoCount);
  }
  // 6. NETWORK
  {
    int cx = cardBox(2, 1, "NETWORK", C_TEAL);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font0));
    M5.Display.setTextColor(C_TEXT, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 70 : 24));
    M5.Display.print(g_ssid.substring(0, 16));
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    M5.Display.setTextColor(g_st.hubOnline ? C_GREEN : C_AMBER, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 120 : 42));
    M5.Display.print(g_st.hubOnline ? "Orbic Hub Linked" : "Connecting...");
    M5.Display.setTextColor(C_BLUE, C_CARD);
    M5.Display.setCursor(cx + (hd ? 22 : 7), r2y + (hd ? 154 : 56));
    M5.Display.print(g_audioEnabled ? "Speaker: Active" : "Speaker: Muted");
  }
}

static void drawAlertsScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6, x0 = railW + pad, w = W - x0 - pad;
  int rowH = hd ? 82 : 38, gap = hd ? 10 : 4, y = topH + pad;
  if (g_alerts.empty()) {
    M5.Display.setTextDatum(MC_DATUM); M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
    M5.Display.setTextColor(C_GREEN, C_BG);
    M5.Display.drawString("All clear - 0 alerts", railW + (W - railW) / 2, (topH + H) / 2);
    M5.Display.setTextDatum(TL_DATUM); return;
  }
  for (size_t i = 0; i < g_alerts.size() && (y + rowH) <= H - pad; i++) {
    const auto &a = g_alerts[i];
    uint16_t bc = a.severity == "high" ? C_CORAL : (a.severity == "warn" ? C_AMBER : C_BLUE);
    M5.Display.fillRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_CARD);
    M5.Display.drawRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_BORDER);
    M5.Display.fillCircle(x0 + (hd ? 38 : 16), y + rowH / 2, hd ? 22 : 10, bc);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0));
    M5.Display.setTextColor(C_BG, bc); M5.Display.setTextDatum(MC_DATUM);
    M5.Display.drawString(a.severity == "high" ? "HI" : (a.severity == "warn" ? "WN" : "IN"), x0 + (hd ? 38 : 16), y + rowH / 2);
    M5.Display.setTextDatum(TL_DATUM);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); M5.Display.setTextColor(C_TEXT, C_CARD);
    M5.Display.setCursor(x0 + (hd ? 76 : 32), y + (hd ? 14 : 4)); M5.Display.print(a.title.substring(0, hd ? 48 : 26));
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(C_MUTED, C_CARD);
    M5.Display.setCursor(x0 + (hd ? 76 : 32), y + (hd ? 48 : 22)); M5.Display.print(a.detail.substring(0, hd ? 70 : 34));
    y += rowH + gap;
  }
}

static void drawNodesScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 20 : 6, x0 = railW + pad, w = W - x0 - pad;
  int pillH = hd ? 48 : 22;
  M5.Display.fillRoundRect(x0, topH + pad, w, pillH, hd ? 12 : 6, C_CARD);
  M5.Display.drawRoundRect(x0, topH + pad, w, pillH, hd ? 12 : 6, C_BORDER);
  int hw = w / 2;
  M5.Display.fillRoundRect(x0 + 4 + g_nodeTab * hw, topH + pad + 4, hw - 8, pillH - 8, hd ? 10 : 5, C_TEAL_BG);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setTextColor(g_nodeTab == 0 ? C_TEAL : C_MUTED); M5.Display.drawString("BLE Trackers (" + String(g_trackers.size()) + ")", x0 + hw / 2, topH + pad + pillH / 2);
  M5.Display.setTextColor(g_nodeTab == 1 ? C_TEAL : C_MUTED); M5.Display.drawString("Live RF Spectrum (" + String(g_dots.size()) + ")", x0 + hw + hw / 2, topH + pad + pillH / 2);
  M5.Display.setTextDatum(TL_DATUM);

  int rowH = hd ? 76 : 34, gap = hd ? 10 : 4, y = topH + pad + pillH + (hd ? 14 : 6);
  if (g_nodeTab == 0) {
    if (g_trackers.empty()) {
      M5.Display.setTextDatum(MC_DATUM); M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2));
      M5.Display.setTextColor(C_MUTED, C_BG);
      M5.Display.drawString("No AirTag / Tile / SmartTag detected yet", railW + (W - railW) / 2, (topH + H) / 2);
      M5.Display.setTextDatum(TL_DATUM); return;
    }
    for (size_t i = 0; i < g_trackers.size() && (y + rowH) <= H - pad; i++) {
      const auto &t = g_trackers[i];
      uint16_t tc = t.trend == "closer" ? C_CORAL : (t.trend == "away" ? C_GREEN : C_TEAL);
      M5.Display.fillRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_CARD);
      M5.Display.drawRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_BORDER);
      M5.Display.fillCircle(x0 + (hd ? 28 : 12), y + rowH / 2, hd ? 10 : 4, tc);
      M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); M5.Display.setTextColor(C_TEXT, C_CARD);
      M5.Display.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 12 : 3)); M5.Display.print(t.kind + "  " + t.id);
      M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(tc, C_CARD);
      M5.Display.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 46 : 20)); M5.Display.printf("%d dBm (best %d)  [%s]  •  Tap to Geiger Hunt ->", t.rssi, t.bestRssi, t.trend.c_str());
      y += rowH + gap;
    }
  } else {
    for (size_t i = 0; i < g_dots.size() && (y + rowH) <= H - pad; i++) {
      const auto &d = g_dots[i];
      uint16_t col = d.isDrone ? C_ORANGE : (d.type == "BLE" ? C_PINK : (d.type == "LTE" ? C_GREEN : C_BLUE));
      M5.Display.fillRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_CARD);
      M5.Display.drawRoundRect(x0, y, w, rowH, hd ? 12 : 6, C_BORDER);
      M5.Display.fillCircle(x0 + (hd ? 28 : 12), y + rowH / 2, hd ? 10 : 4, col);
      M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); M5.Display.setTextColor(C_TEXT, C_CARD);
      M5.Display.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 12 : 3)); M5.Display.print((d.name.length() ? d.name : d.id).substring(0, 32));
      M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(C_MUTED, C_CARD);
      M5.Display.setCursor(x0 + (hd ? 54 : 22), y + (hd ? 46 : 20)); M5.Display.print(d.type + " • " + d.id);
      M5.Display.setTextDatum(MR_DATUM); M5.Display.setTextColor(C_TEAL, C_CARD);
      M5.Display.drawString(String(d.rssi) + " dBm", x0 + w - (hd ? 20 : 8), y + rowH / 2);
      M5.Display.setTextDatum(TL_DATUM);
      y += rowH + gap;
    }
  }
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
    M5.Display.fillRoundRect(bx, my, mw, mh, hd ? 12 : 5, C_CARD);
    M5.Display.drawRoundRect(bx, my, mw, mh, hd ? 12 : 5, C_BORDER);
    M5.Display.setTextDatum(TC_DATUM);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(C_MUTED, C_CARD);
    M5.Display.drawString(mb[i].k, bx + mw / 2, my + (hd ? 12 : 4));
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); M5.Display.setTextColor(mb[i].c, C_CARD);
    M5.Display.drawString(mb[i].v, bx + mw / 2, my + (hd ? 42 : 14));
  }
  M5.Display.setTextDatum(TL_DATUM);

  int gy = my + mh + (hd ? 34 : 16);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(C_TEAL, C_BG);
  M5.Display.setCursor(x0 + 4, my + mh + (hd ? 8 : 3));
  M5.Display.print(g_huntId.isEmpty() ? "Live Peak RF Oscilloscope & Thermal Waterfall (Tap any Tracker/Node to Geiger Hunt)"
                                      : ("HUNTING: " + g_huntName + " (" + g_huntId + ")"));

  int remH = H - gy - pad;
  int gh = remH * 52 / 100;
  M5.Display.fillRoundRect(x0, gy, w, gh, hd ? 12 : 6, C_BG);
  M5.Display.drawRoundRect(x0, gy, w, gh, hd ? 12 : 6, C_BORDER);
  for (int x = x0 + 10; x < x0 + w - 10; x += (hd ? 14 : 6)) M5.Display.drawFastHLine(x, gy + gh / 4, hd ? 7 : 3, C_AMBER);
  for (size_t i = 1; i < g_specTrace.size(); i++) {
    int x1 = x0 + 16 + (int)((i - 1) * (w - 32) / max(1, WF_COLS - 1));
    int x2 = x0 + 16 + (int)(i * (w - 32) / max(1, WF_COLS - 1));
    int y1 = gy + gh - 8 - constrain((g_specTrace[i - 1] + 105) * (gh - 16) / 65, 2, gh - 16);
    int y2 = gy + gh - 8 - constrain((g_specTrace[i] + 105) * (gh - 16) / 65, 2, gh - 16);
    M5.Display.drawLine(x1, y1, x2, y2, C_TEAL);
    if (hd) M5.Display.drawLine(x1, y1 + 1, x2, y2 + 1, C_TEAL);
  }

  int wy = gy + gh + (hd ? 12 : 5), wh = H - wy - pad;
  M5.Display.fillRoundRect(x0, wy, w, wh, hd ? 12 : 6, C_BG);
  M5.Display.drawRoundRect(x0, wy, w, wh, hd ? 12 : 6, C_BORDER);
  int cw = max(2, (w - 12) / WF_COLS), ch = max(2, (wh - 12) / WF_ROWS);
  for (int r = 0; r < WF_ROWS && (wy + 6 + r * ch) < (wy + wh - 6); r++) {
    for (int c = 0; c < WF_COLS; c++) {
      uint8_t v = g_waterfall[r][c];
      if (v >= 35) M5.Display.fillRect(x0 + 6 + c * cw, wy + 6 + r * ch, cw, ch, heatColor(v));
    }
  }
}

static void drawRadarScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int cx = railW + (W - railW) / 2, cy = topH + (H - topH) / 2;
  int maxR = min(W - railW, H - topH) * 42 / 100;
  for (int i = 1; i <= 4; i++) M5.Display.drawCircle(cx, cy, maxR * i / 4, C_BORDER);
  M5.Display.drawFastHLine(cx - maxR, cy, maxR * 2, C_BORDER);
  M5.Display.drawFastVLine(cx, cy - maxR, maxR * 2, C_BORDER);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(C_TEAL, C_BG);
  M5.Display.setTextDatum(MC_DATUM); M5.Display.drawString("N", cx, cy - maxR - (hd ? 16 : 8));
  M5.Display.setTextDatum(TL_DATUM);

  for (const auto &d : g_dots) {
    int r = constrain(d.rssi, -100, -30);
    int dist = max(14, (int)(((float)(r + 30) / -70.0f) * maxR));
    float ang = ((hashStr(d.id) % 3600) / 3600.0f) * 6.28318f;
    uint16_t col = d.isDrone ? C_ORANGE : (d.type == "BLE" ? C_PINK : (d.type == "LTE" ? C_GREEN : C_BLUE));
    M5.Display.fillCircle(cx + (int)(cosf(ang) * dist), cy + (int)(sinf(ang) * dist), d.isDrone ? (hd ? 10 : 5) : (hd ? 6 : 3), col);
  }
  M5.Display.fillCircle(cx, cy, hd ? 9 : 4, C_TEAL);
  M5.Display.fillCircle(cx, cy, hd ? 4 : 2, C_TEXT);

  int px = railW + (hd ? 24 : 8), py = H - (hd ? 56 : 28);
  M5.Display.fillRoundRect(px, py, hd ? 240 : 112, hd ? 38 : 20, hd ? 19 : 10, C_CARD);
  M5.Display.drawRoundRect(px, py, hd ? 240 : 112, hd ? 38 : 20, hd ? 19 : 10, C_BORDER);
  M5.Display.setTextDatum(MC_DATUM); M5.Display.setTextColor(C_TEXT, C_CARD);
  M5.Display.drawString(String(g_dots.size()) + " signals live", px + (hd ? 120 : 56), py + (hd ? 19 : 10));
  M5.Display.setTextDatum(TL_DATUM);
}

static void drawQuickPanelScreen(int W, int H, int railW, int topH) {
  bool hd = (W >= 800);
  int pad = hd ? 24 : 8, x0 = railW + pad, w = W - x0 - pad, h = H - topH - pad * 2;
  M5.Display.fillRoundRect(x0, topH + pad, w, h, hd ? 20 : 10, C_RAIL);
  M5.Display.drawRoundRect(x0, topH + pad, w, h, hd ? 20 : 10, C_BORDER);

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
    M5.Display.fillRoundRect(tx, ty, tw, th, hd ? 16 : 8, bg);
    M5.Display.drawRoundRect(tx, ty, tw, th, hd ? 16 : 8, tiles[i].on ? C_TEAL : C_BORDER);
    M5.Display.fillCircle(tx + (hd ? 28 : 12), ty + (hd ? 30 : 14), hd ? 10 : 4, tiles[i].on ? C_TEAL : C_MUTED);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font2)); M5.Display.setTextColor(C_TEXT, bg);
    M5.Display.setCursor(tx + (hd ? 20 : 6), ty + (hd ? 64 : 24)); M5.Display.print(tiles[i].name);
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(tiles[i].on ? C_TEAL : C_MUTED, bg);
    M5.Display.setCursor(tx + (hd ? 20 : 6), ty + (hd ? 102 : 41)); M5.Display.print(tiles[i].sub);
  }

  auto drawSlider = [&](int y, const char *lbl, uint8_t pct) {
    M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(C_MUTED, C_RAIL);
    M5.Display.setTextDatum(ML_DATUM); M5.Display.drawString(lbl, x0 + pad, y);
    int sx = x0 + pad + (hd ? 110 : 42), sw = w - pad * 2 - (hd ? 210 : 84);
    int bh = hd ? 16 : 6, kr = hd ? 20 : 7;
    M5.Display.fillRoundRect(sx, y - bh / 2, sw, bh, bh / 2, C_CARD_HI);
    int fw = max(bh, sw * pct / 100);
    M5.Display.fillRoundRect(sx, y - bh / 2, fw, bh, bh / 2, C_TEAL);
    M5.Display.fillCircle(sx + fw, y, kr, C_TEXT);
    M5.Display.setTextDatum(MR_DATUM); M5.Display.setTextColor(C_TEXT, C_RAIL);
    M5.Display.drawString(String(pct) + "%", x0 + w - pad, y);
    M5.Display.setTextDatum(TL_DATUM);
  };
  drawSlider(ty + th + (hd ? 80 : 34),  "BRIGHT", g_brightness);
  drawSlider(ty + th + (hd ? 164 : 68), "VOLUME", g_volume);

  int fy = topH + pad + h - (hd ? 56 : 26);
  M5.Display.drawFastHLine(x0 + pad, fy - (hd ? 18 : 6), w - pad * 2, C_BORDER);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu18, &fonts::Font0)); M5.Display.setTextColor(C_MUTED, C_RAIL);
  M5.Display.setCursor(x0 + pad, fy);
  M5.Display.printf("RayScout OS v0.7 • Nodes: %d • Orbic %d%%", g_st.totalObs, g_st.rhBatt >= 0 ? g_st.rhBatt : 0);
}

static void renderScreen() {
  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  int railW = hd ? 108 : 42;
  int topH  = hd ? 56  : 24;

  M5.Display.startWrite();
  M5.Display.fillRect(railW, topH, W - railW, H - topH, C_BG);
  drawCairnChrome(W, H, railW, topH);
  switch (g_scr) {
    case SCR_HOME:     drawHomeScreen(W, H, railW, topH); break;
    case SCR_ALERTS:   drawAlertsScreen(W, H, railW, topH); break;
    case SCR_NODES:    drawNodesScreen(W, H, railW, topH); break;
    case SCR_SPECTRUM: drawSpectrumScreen(W, H, railW, topH); break;
    case SCR_RADAR:    drawRadarScreen(W, H, railW, topH); break;
    case SCR_QUICK:    drawQuickPanelScreen(W, H, railW, topH); break;
  }
  M5.Display.endWrite();
  g_dirty = false;
}

static void handleTouch() {
  auto t = M5.Touch.getDetail();
  if (!t.wasPressed()) return;
  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  int railW = hd ? 108 : 42, topH = hd ? 56 : 24, pad = hd ? 20 : 6;

  // Left CAIRN Side-Rail navigation
  if (t.x < railW) {
    g_scr = (CairnScreen)constrain(t.y / (H / 6), 0, 5);
    if (g_audioEnabled) M5.Speaker.tone(720, 30);
    pollOrbicHub();
    return;
  }
  if (g_scr == SCR_NODES) {
    int pillH = hd ? 48 : 22;
    if (t.y >= topH + pad && t.y <= topH + pad + pillH) {
      g_nodeTab = (t.x < railW + (W - railW) / 2) ? 0 : 1;
      pollOrbicHub(); return;
    }
    int rowH = (hd ? 76 : 34) + (hd ? 10 : 4);
    int idx = (t.y - (topH + pad + pillH + (hd ? 14 : 6))) / rowH;
    if (idx >= 0) {
      if (g_nodeTab == 0 && (size_t)idx < g_trackers.size()) {
        g_huntId = g_trackers[idx].id; g_huntName = g_trackers[idx].kind; g_scr = SCR_SPECTRUM; pollOrbicHub();
      } else if (g_nodeTab == 1 && (size_t)idx < g_dots.size()) {
        g_huntId = g_dots[idx].id; g_huntName = g_dots[idx].name.length() ? g_dots[idx].name : g_dots[idx].id;
        g_scr = SCR_SPECTRUM; pollOrbicHub();
      }
    }
  } else if (g_scr == SCR_ALERTS) {
    int rowH = (hd ? 82 : 38) + (hd ? 10 : 4);
    int idx = (t.y - (topH + pad)) / rowH;
    if (idx >= 0 && (size_t)idx < g_alerts.size() && !g_alerts[idx].deviceId.isEmpty()) {
      g_huntId = g_alerts[idx].deviceId; g_huntName = g_alerts[idx].title; g_scr = SCR_SPECTRUM; pollOrbicHub();
    }
  } else if (g_scr == SCR_QUICK) {
    int qPad = hd ? 24 : 8, x0 = railW + qPad, w = W - x0 - qPad;
    int ty = topH + qPad * 2, th = hd ? 140 : 54;
    if (t.y >= ty && t.y <= ty + th) {
      int ti = constrain((t.x - x0 - qPad) * 4 / max(1, w - qPad * 2), 0, 3);
      if (ti == 0 || ti == 3) runSetupPortal();
      else if (ti == 1) { g_audioEnabled = !g_audioEnabled; applyHardwarePrefs(); saveConfig(); g_dirty = true; }
      else if (ti == 2) pollOrbicHub();
    } else {
      int sx = x0 + qPad + (hd ? 110 : 42), sw = w - qPad * 2 - (hd ? 210 : 84);
      int y1 = ty + th + (hd ? 80 : 34), y2 = ty + th + (hd ? 164 : 68);
      if (abs(t.y - y1) < (hd ? 38 : 16)) {
        g_brightness = constrain((t.x - sx) * 100 / max(1, sw), 15, 100);
        applyHardwarePrefs(); saveConfig(); g_dirty = true;
      } else if (abs(t.y - y2) < (hd ? 38 : 16)) {
        g_volume = constrain((t.x - sx) * 100 / max(1, sw), 0, 100);
        applyHardwarePrefs(); saveConfig(); g_dirty = true;
      }
    }
  }
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(1);

#ifdef RAYSCOUT_TAB5
  WiFi.setPins(12, 13, 11, 10, 9, 8, 15);
#endif

  loadConfig();
  applyHardwarePrefs();

  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  // RayScout Branded Radar Sweep Boot Splash
  int r0 = hd ? 92 : 34;
  int cyS = H / 2 - (hd ? 74 : 28);
  M5.Display.fillScreen(C_BG);
  M5.Display.drawCircle(W/2, cyS, r0, C_TEAL);
  M5.Display.drawCircle(W/2, cyS, r0 * 2 / 3, C_BORDER);
  M5.Display.drawCircle(W/2, cyS, r0 / 3, C_BORDER);
  M5.Display.fillTriangle(W/2, cyS, W/2, cyS - r0 + 4, W/2 + r0 * 8 / 10, cyS - r0 / 2, C_TEAL_BG);
  M5.Display.drawLine(W/2, cyS, W/2 + r0 * 8 / 10, cyS - r0 / 2, C_GREEN);
  M5.Display.fillCircle(W/2, cyS, hd ? 10 : 4, C_GREEN);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu40, &fonts::Font4));
  M5.Display.setTextColor(C_TEXT, C_BG); M5.Display.drawString("RAYSCOUT", W / 2, H / 2 + (hd ? 56 : 24));
  M5.Display.setFont(pickFont(hd, &fonts::DejaVu24, &fonts::Font0));
  M5.Display.setTextColor(C_TEAL, C_BG); M5.Display.drawString("RF SENTINEL v0.7  //  " + g_ssid, W / 2, H / 2 + (hd ? 106 : 46));
  M5.Display.setTextDatum(TL_DATUM);

  delay(800);
  M5.update();
  if (M5.Touch.getCount() > 0 || g_ssid == "Orbic-Speed-4G") {
    runSetupPortal();
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(g_ssid.c_str(), g_pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 12000) delay(200);
  if (WiFi.status() != WL_CONNECTED) runSetupPortal();
  if (g_audioEnabled) M5.Speaker.tone(920, 80);
  pollOrbicHub();
}

void loop() {
  M5.update();
  handleTouch();

  uint32_t now = millis();
  uint32_t interval = (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty()) ? HUD_GEIGER_POLL_MS : HUD_POLL_MS;
  if ((now - g_lastPoll) >= interval) {
    g_lastPoll = now;
    pollOrbicHub();
  }

  // Native 1W Speaker Geiger tick loop while hunting on Spectrum screen
  if (g_scr == SCR_SPECTRUM && !g_huntId.isEmpty() && g_audioEnabled) {
    int clamped = constrain(g_huntRssi, -95, -35);
    float norm = (float)(clamped + 95) / 60.0f;
    uint32_t tickDelay = (uint32_t)(1100.0f - norm * 960.0f);
    if ((now - g_lastGeigerTick) >= tickDelay) {
      g_lastGeigerTick = now;
      M5.Speaker.tone(420 + (int)(norm * 980), 40);
    }
  }

  if (g_dirty) renderScreen();
  delay(20);
}
