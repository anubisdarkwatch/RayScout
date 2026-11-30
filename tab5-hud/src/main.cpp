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

// Palette matching RayScout Tactical Dark Theme (RGB565)
static const uint16_t COL_BG      = 0x0861; // #0b0f14
static const uint16_t COL_PANEL   = 0x10C4; // #121821
static const uint16_t COL_BORDER  = 0x2188; // #233042
static const uint16_t COL_TEXT    = 0xDF3E; // #dce6f2
static const uint16_t COL_MUTED   = 0x84B5; // #8294aa
static const uint16_t COL_ACCENT  = 0x3DFF; // #38bdf8
static const uint16_t COL_OK      = 0x262B; // #22c55e
static const uint16_t COL_WARN    = 0xFCE1; // #f59e0b
static const uint16_t COL_HIGH    = 0xEA28; // #ef4444
static const uint16_t COL_PURPLE  = 0xAA9E; // #a855f7
static const uint16_t COL_ORANGE  = 0xFC87; // #fb923c

enum HudTab { TAB_RADAR = 0, TAB_ALERTS = 1, TAB_TRACKERS = 2, TAB_GEIGER = 3 };

struct HudStatus {
  bool hubOnline = false;
  int wifi = 0, cell = 0, ble = 0, probe = 0, lora = 0, gpsTagged = 0, alertsOpen = 0;
  float driveMiles = 0.0f, netPerMin = 0.0f;
  bool gpsValid = false;
  double gpsLat = 0.0, gpsLon = 0.0;
  bool rhReachable = false, rhRecording = false;
  int rhHigh = 0, rhWarns = 0, rhBatt = -1;
  String rhLatestWarn;
  int xiaoCount = 0;
};

struct HudRadarDot {
  String id, name, type;
  int rssi = -90;
  bool isDrone = false;
};

struct HudAlertItem {
  String id, severity, title, detail, deviceId;
};

struct HudTrackerItem {
  String id, kind, trend;
  int rssi = -90, bestRssi = -90, cellCount = 0;
  long durationS = 0;
};

static Preferences g_prefs;
static String g_ssid, g_pass, g_hubBase;
static HudTab g_tab = TAB_RADAR;
static bool g_audioEnabled = true;
static HudStatus g_st;
static std::vector<HudRadarDot> g_dots;
static std::vector<HudAlertItem> g_alerts;
static std::vector<HudTrackerItem> g_trackers;

// Geiger Foxhunt state
static String g_huntId = "";
static String g_huntName = "";
static String g_huntTrend = "steady";
static int g_huntRssi = -95;
static int g_huntBest = -95;
static std::vector<int> g_huntHist;
static uint32_t g_lastGeigerTick = 0;
static uint32_t g_lastPoll = 0;
static uint32_t g_lastAlertBeepId = 0;
static bool g_dirty = true;

static uint32_t hashStr(const String &s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) {
    h ^= (uint8_t)s[i];
    h *= 16777619u;
  }
  return h;
}

static void loadConfig() {
  g_prefs.begin("rs_hud", true);
  g_ssid    = g_prefs.getString("ssid", ORBIC_WIFI_SSID);
  g_pass    = g_prefs.getString("pass", ORBIC_WIFI_PASS);
  g_hubBase = g_prefs.getString("hub", ORBIC_HUB_BASE);
  g_prefs.end();
}

static void saveConfig(const String &s, const String &p, const String &h) {
  g_prefs.begin("rs_hud", false);
  g_prefs.putString("ssid", s);
  g_prefs.putString("pass", p);
  g_prefs.putString("hub", h);
  g_prefs.end();
}

static void runSetupPortal() {
  int W = M5.Display.width(), H = M5.Display.height();
  M5.Display.fillScreen(COL_BG);
  M5.Display.setTextColor(COL_ACCENT, COL_BG);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setTextSize(W >= 800 ? 3 : 2);
  M5.Display.drawString("RAYSCOUT TAB5 SETUP", W / 2, H / 3 - 20);
  M5.Display.setTextColor(COL_TEXT, COL_BG);
  M5.Display.setTextSize(W >= 800 ? 2 : 1);
  M5.Display.drawString("1. Join Wi-Fi: " HUD_SETUP_AP_SSID, W / 2, H / 2);
  M5.Display.drawString("2. Open http://192.168.4.1", W / 2, H / 2 + (W >= 800 ? 36 : 20));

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
                  "<title>RayScout Tab5 HUD Setup</title><style>body{font-family:monospace;background:#0b0f14;color:#dce6f2;padding:20px;max-width:460px;margin:auto}"
                  "input{width:100%;padding:10px;margin:6px 0 14px;background:#121821;color:#fff;border:1px solid #233042;border-radius:6px;box-sizing:border-box}"
                  "button{width:100%;padding:12px;background:#0c4a6e;color:#fff;border:1px solid #38bdf8;border-radius:6px;font-weight:bold}</style></head><body>"
                  "<h2 style='color:#38bdf8'>RayScout Tab5 HUD Setup</h2><form method='POST' action='/save'>"
                  "<label>Orbic Wi-Fi SSID</label><input name='ssid' value='" + g_ssid + "' required>"
                  "<label>Orbic Wi-Fi Password</label><input name='pass' type='password' value='" + g_pass + "' required>"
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
      saveConfig(s, p, h);
      srv.send(200, "text/html", "<html><body style='background:#0b0f14;color:#22c55e;font-family:monospace;padding:24px'><h2>Saved! Rebooting Tab5 HUD...</h2></body></html>");
      done = true;
    } else {
      srv.send(400, "text/plain", "Missing fields");
    }
  });
  srv.begin();
  while (!done) {
    dns.processNextRequest();
    srv.handleClient();
    delay(10);
  }
  delay(800);
  ESP.restart();
}

static bool httpGetJson(const String &path, JsonDocument &doc) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.begin(g_hubBase + path);
  http.setTimeout(2500);
  int code = http.GET();
  if (code != 200) {
    http.end();
    return false;
  }
  String body = http.getString();
  http.end();
  return deserializeJson(doc, body) == DeserializationError::Ok;
}

static void pollOrbicHub() {
  JsonDocument doc;
  if (!httpGetJson("/api/v1/status", doc)) {
    g_st.hubOnline = false;
    g_dirty = true;
    return;
  }
  g_st.hubOnline  = true;
  g_st.wifi       = doc["stats"]["wifi"] | 0;
  g_st.cell       = doc["stats"]["cell"] | 0;
  g_st.ble        = doc["stats"]["ble"] | 0;
  g_st.probe      = doc["stats"]["probe"] | 0;
  g_st.lora       = doc["stats"]["lora"] | 0;
  g_st.gpsTagged  = doc["stats"]["gps_tagged"] | 0;
  g_st.alertsOpen = doc["stats"]["alerts_open"] | 0;
  g_st.driveMiles = doc["drive"]["distance_mi"] | 0.0f;
  g_st.netPerMin  = doc["drive"]["networks_per_min"] | 0.0f;

  g_st.gpsValid   = doc["gps"]["valid"] | false;
  g_st.gpsLat     = doc["gps"]["lat"] | 0.0;
  g_st.gpsLon     = doc["gps"]["lon"] | 0.0;

  g_st.rhReachable  = doc["rayhunter"]["reachable"] | false;
  g_st.rhRecording  = doc["rayhunter"]["active_recording"] | false;
  g_st.rhHigh       = doc["rayhunter"]["high_warnings"] | 0;
  g_st.rhWarns      = doc["rayhunter"]["warning_count"] | 0;
  g_st.rhBatt       = doc["rayhunter"]["battery_level"] | -1;
  g_st.rhLatestWarn = String(doc["rayhunter"]["latest_warning"] | "");

  int xCount = 0;
  JsonArray comps = doc["companions"].as<JsonArray>();
  for (JsonObject c : comps) {
    if (c["connected"] | false) xCount++;
  }
  g_st.xiaoCount = xCount;

  if (g_tab == TAB_RADAR) {
    JsonDocument obsDoc;
    if (httpGetJson("/api/v1/observations?limit=60", obsDoc)) {
      g_dots.clear();
      for (JsonObject o : obsDoc.as<JsonArray>()) {
        HudRadarDot d;
        d.id = String(o["id"] | "");
        d.name = String(o["name"] | "");
        d.type = String(o["type"] | "WIFI");
        d.rssi = o["rssi"] | -90;
        d.isDrone = !o["remote_id"].isNull();
        g_dots.push_back(d);
      }
    }
  } else if (g_tab == TAB_ALERTS) {
    JsonDocument alDoc;
    if (httpGetJson("/api/v1/alerts", alDoc)) {
      g_alerts.clear();
      for (JsonObject a : alDoc.as<JsonArray>()) {
        if (g_alerts.size() >= 10) break;
        HudAlertItem item;
        item.id = String(a["id"] | "");
        item.severity = String(a["severity"] | "info");
        item.title = String(a["title"] | "");
        item.detail = String(a["detail"] | "");
        item.deviceId = String(a["device_id"] | "");
        g_alerts.push_back(item);
      }
      if (!g_alerts.empty() && g_audioEnabled && g_alerts[0].severity == "high") {
        uint32_t h = hashStr(g_alerts[0].id);
        if (h != g_lastAlertBeepId) {
          g_lastAlertBeepId = h;
          M5.Speaker.tone(1100, 180);
        }
      }
    }
  } else if (g_tab == TAB_TRACKERS) {
    JsonDocument trDoc;
    if (httpGetJson("/api/v1/trackers", trDoc)) {
      g_trackers.clear();
      for (JsonObject t : trDoc.as<JsonArray>()) {
        if (g_trackers.size() >= 10) break;
        HudTrackerItem ti;
        ti.id = String(t["id"] | "");
        ti.kind = String(t["kind"] | "Tracker");
        ti.trend = String(t["trend"] | "steady");
        ti.rssi = t["rssi"] | -90;
        ti.bestRssi = t["best_rssi"] | -90;
        ti.cellCount = t["cell_count"] | 0;
        ti.durationS = t["duration_s"] | 0;
        g_trackers.push_back(ti);
      }
    }
  } else if (g_tab == TAB_GEIGER && !g_huntId.isEmpty()) {
    JsonDocument hDoc;
    if (httpGetJson("/api/v1/hunt?id=" + g_huntId, hDoc)) {
      g_huntRssi  = hDoc["observation"]["rssi"] | -95;
      g_huntBest  = hDoc["observation"]["best_rssi"] | g_huntRssi;
      g_huntName  = String(hDoc["observation"]["name"] | g_huntId);
      g_huntTrend = String(hDoc["trend"] | "steady");
      g_huntHist.clear();
      for (JsonObject s : hDoc["history"].as<JsonArray>()) {
        g_huntHist.push_back(s["rssi"] | -95);
      }
    }
  }
  g_dirty = true;
}

static void drawHeaderAndBanner(int W, int H, int &topY) {
  bool hd = (W >= 800);
  int hdrH = hd ? 56 : 28;
  M5.Display.fillRect(0, 0, W, hdrH, COL_PANEL);
  M5.Display.drawFastHLine(0, hdrH - 1, W, COL_BORDER);

  M5.Display.setTextDatum(ML_DATUM);
  M5.Display.setTextSize(hd ? 3 : 1);
  M5.Display.setTextColor(COL_ACCENT, COL_PANEL);
  M5.Display.drawString("RAYSCOUT HUD v0.5", hd ? 18 : 6, hdrH / 2);

  // Right-side status pills
  M5.Display.setTextDatum(MR_DATUM);
  M5.Display.setTextSize(hd ? 2 : 1);
  String rightTxt = String(g_st.hubOnline ? "HUB:OK " : "HUB:OFF ") +
                    (g_st.gpsValid ? "GPS:LOCK " : "GPS:-- ") +
                    "XIAO:" + String(g_st.xiaoCount) +
                    (g_audioEnabled ? " [SFX:ON]" : " [MUTE]");
  M5.Display.setTextColor(g_st.hubOnline ? COL_OK : COL_WARN, COL_PANEL);
  M5.Display.drawString(rightTxt, W - (hd ? 16 : 6), hdrH / 2);

  // EFF Rayhunter Sentinel Banner
  int rhH = hd ? 54 : 26;
  uint16_t rhBg = g_st.rhHigh > 0 ? 0x4800 : (g_st.rhWarns > 0 ? 0x41E0 : (g_st.rhReachable ? 0x09C4 : COL_PANEL));
  uint16_t rhAcc = g_st.rhHigh > 0 ? COL_HIGH : (g_st.rhWarns > 0 ? COL_WARN : (g_st.rhReachable ? COL_OK : COL_MUTED));
  M5.Display.fillRect(0, hdrH, W, rhH, rhBg);
  M5.Display.fillRect(0, hdrH, hd ? 8 : 4, rhH, rhAcc);
  M5.Display.drawFastHLine(0, hdrH + rhH - 1, W, COL_BORDER);

  M5.Display.setTextDatum(ML_DATUM);
  M5.Display.setTextColor(rhAcc, rhBg);
  M5.Display.setTextSize(hd ? 2 : 1);
  String rhTxt = "EFF RAYHUNTER: ";
  if (!g_st.rhReachable) rhTxt += "OFFLINE";
  else if (g_st.rhHigh > 0) rhTxt += "HIGH ALERT (" + String(g_st.rhHigh) + ")";
  else if (g_st.rhWarns > 0) rhTxt += "WARN (" + String(g_st.rhWarns) + ")";
  else rhTxt += g_st.rhRecording ? "ALL CLEAR • REC" : "ALL CLEAR";
  M5.Display.drawString(rhTxt, hd ? 20 : 10, hdrH + rhH / 2);

  M5.Display.setTextDatum(MR_DATUM);
  M5.Display.setTextColor(COL_TEXT, rhBg);
  String battTxt = "Orbic: " + (g_st.rhBatt >= 0 ? String(g_st.rhBatt) + "%" : "--") +
                   " | Tab5: " + String(M5.Power.getBatteryLevel()) + "%";
  M5.Display.drawString(battTxt, W - (hd ? 16 : 6), hdrH + rhH / 2);

  topY = hdrH + rhH + (hd ? 10 : 4);
}

static void drawBottomTabs(int W, int H) {
  bool hd = (W >= 800);
  int barH = hd ? 72 : 34;
  int y = H - barH;
  const char *labels[4] = {"RADAR", "ALERTS", "TRACKERS", "GEIGER"};
  int bw = W / 4;
  M5.Display.fillRect(0, y, W, barH, COL_PANEL);
  M5.Display.drawFastHLine(0, y, W, COL_BORDER);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setTextSize(hd ? 2 : 1);
  for (int i = 0; i < 4; i++) {
    bool act = ((int)g_tab == i);
    uint16_t bg = act ? 0x1148 : COL_PANEL;
    M5.Display.fillRect(i * bw + 2, y + 2, bw - 4, barH - 4, bg);
    if (act) M5.Display.drawRect(i * bw + 2, y + 2, bw - 4, barH - 4, COL_ACCENT);
    M5.Display.setTextColor(act ? COL_ACCENT : COL_MUTED, bg);
    M5.Display.drawString(labels[i], i * bw + bw / 2, y + barH / 2);
  }
}

static void drawRadarTab(int W, int H, int topY, int botY) {
  bool hd = (W >= 800);
  int areaH = botY - topY;
  int radarW = hd ? (W * 55) / 100 : W;
  int cx = radarW / 2;
  int cy = topY + areaH / 2;
  int maxR = min(radarW, areaH) * 43 / 100;

  // Radar rings
  for (int i = 1; i <= 4; i++) {
    M5.Display.drawCircle(cx, cy, (maxR * i) / 4, COL_BORDER);
  }
  M5.Display.drawFastHLine(cx - maxR, cy, maxR * 2, COL_BORDER);
  M5.Display.drawFastVLine(cx, cy - maxR, maxR * 2, COL_BORDER);

  // Plot RF signals by RSSI
  for (const auto &d : g_dots) {
    int rssi = constrain(d.rssi, -100, -30);
    int dist = max(10, (int)(((float)(rssi - (-30)) / -70.0f) * maxR));
    float ang = ((hashStr(d.id) % 3600) / 3600.0f) * 6.28318f;
    int px = cx + (int)(cosf(ang) * dist);
    int py = cy + (int)(sinf(ang) * dist);
    uint16_t col = COL_ACCENT;
    int r = hd ? 5 : 3;
    if (d.isDrone) { col = COL_ORANGE; r = hd ? 8 : 5; }
    else if (d.type == "BLE") col = COL_PURPLE;
    else if (d.type == "LTE" || d.type == "NR" || d.type == "GSM") { col = COL_OK; r = hd ? 7 : 4; }
    else if (d.type == "WIFI_PROBE") col = COL_WARN;
    M5.Display.fillCircle(px, py, r, col);
  }
  M5.Display.fillCircle(cx, cy, hd ? 7 : 4, COL_ACCENT);
  M5.Display.fillCircle(cx, cy, hd ? 3 : 2, TFT_WHITE);

  // Right-side telemetry cards on HD 1280x720 screens
  if (hd) {
    int sx = radarW + 14;
    int cw = (W - sx - 24) / 2;
    int ch = (areaH - 36) / 3;
    struct Metric { const char *lbl; String val; uint16_t col; };
    Metric cards[6] = {
      {"WI-FI APs", String(g_st.wifi), COL_ACCENT},
      {"BLE DEVICES", String(g_st.ble), COL_PURPLE},
      {"CELL TOWERS", String(g_st.cell), COL_OK},
      {"PROBES / LORA", String(g_st.probe) + " / " + String(g_st.lora), COL_WARN},
      {"DRIVE TELEMETRY", String(g_st.driveMiles, 1) + "mi " + String(g_st.netPerMin, 0) + "/m", COL_TEXT},
      {"OPEN ALERTS", String(g_st.alertsOpen), g_st.alertsOpen > 0 ? COL_HIGH : COL_OK}
    };
    for (int i = 0; i < 6; i++) {
      int x = sx + (i % 2) * (cw + 12);
      int y = topY + (i / 2) * (ch + 12);
      M5.Display.fillRoundRect(x, y, cw, ch, 10, COL_PANEL);
      M5.Display.drawRoundRect(x, y, cw, ch, 10, COL_BORDER);
      M5.Display.setTextDatum(TL_DATUM);
      M5.Display.setTextSize(2);
      M5.Display.setTextColor(COL_MUTED, COL_PANEL);
      M5.Display.drawString(cards[i].lbl, x + 14, y + 14);
      M5.Display.setTextSize(3);
      M5.Display.setTextColor(cards[i].col, COL_PANEL);
      M5.Display.drawString(cards[i].val, x + 14, y + ch / 2);
    }
  }
}

static void drawAlertsTab(int W, int H, int topY, int botY) {
  bool hd = (W >= 800);
  int rowH = hd ? 72 : 34;
  M5.Display.setTextDatum(ML_DATUM);
  if (g_alerts.empty()) {
    M5.Display.setTextDatum(MC_DATUM);
    M5.Display.setTextSize(hd ? 2 : 1);
    M5.Display.setTextColor(COL_MUTED, COL_BG);
    M5.Display.drawString("No active alerts. Tap bottom tabs to switch views.", W / 2, (topY + botY) / 2);
    return;
  }
  int y = topY;
  for (size_t i = 0; i < g_alerts.size() && (y + rowH) <= botY; i++) {
    const auto &a = g_alerts[i];
    uint16_t acc = a.severity == "high" ? COL_HIGH : (a.severity == "warn" ? COL_WARN : COL_ACCENT);
    M5.Display.fillRoundRect(12, y, W - 24, rowH - 8, 8, COL_PANEL);
    M5.Display.fillRect(12, y, 6, rowH - 8, acc);
    M5.Display.setTextSize(hd ? 2 : 1);
    M5.Display.setTextColor(acc, COL_PANEL);
    M5.Display.drawString("[" + a.severity + "] " + a.title.substring(0, 48), 28, y + (hd ? 20 : 10));
    if (hd) {
      M5.Display.setTextColor(COL_MUTED, COL_PANEL);
      M5.Display.drawString(a.detail.substring(0, 74), 28, y + 46);
    }
    y += rowH;
  }
}

static void drawTrackersTab(int W, int H, int topY, int botY) {
  bool hd = (W >= 800);
  int rowH = hd ? 72 : 34;
  M5.Display.setTextDatum(ML_DATUM);
  if (g_trackers.empty()) {
    M5.Display.setTextDatum(MC_DATUM);
    M5.Display.setTextSize(hd ? 2 : 1);
    M5.Display.setTextColor(COL_MUTED, COL_BG);
    M5.Display.drawString("No BLE Trackers (AirTag / Tile / SmartTag) detected yet.", W / 2, (topY + botY) / 2);
    return;
  }
  int y = topY;
  for (size_t i = 0; i < g_trackers.size() && (y + rowH) <= botY; i++) {
    const auto &t = g_trackers[i];
    uint16_t tc = t.trend == "closer" ? COL_HIGH : (t.trend == "away" ? COL_OK : COL_ACCENT);
    M5.Display.fillRoundRect(12, y, W - 24, rowH - 8, 8, COL_PANEL);
    M5.Display.drawRoundRect(12, y, W - 24, rowH - 8, 8, COL_BORDER);
    M5.Display.setTextSize(hd ? 2 : 1);
    M5.Display.setTextColor(COL_TEXT, COL_PANEL);
    M5.Display.drawString(t.kind + "  " + t.id, 24, y + (hd ? 22 : 12));
    M5.Display.setTextColor(tc, COL_PANEL);
    M5.Display.drawString(String(t.rssi) + " dBm  [" + t.trend + "]  TAP TO HUNT ->", 24, y + (hd ? 48 : 24));
    y += rowH;
  }
}

static void drawGeigerTab(int W, int H, int topY, int botY) {
  bool hd = (W >= 800);
  M5.Display.setTextDatum(MC_DATUM);
  if (g_huntId.isEmpty()) {
    M5.Display.setTextSize(hd ? 2 : 1);
    M5.Display.setTextColor(COL_MUTED, COL_BG);
    M5.Display.drawString("Tap any Tracker or Alert to lock RF Geiger Foxhunt!", W / 2, (topY + botY) / 2);
    return;
  }
  M5.Display.setTextSize(hd ? 2 : 1);
  M5.Display.setTextColor(COL_ACCENT, COL_BG);
  M5.Display.drawString("HUNTING: " + g_huntName + " (" + g_huntId + ")", W / 2, topY + (hd ? 24 : 12));

  M5.Display.setTextSize(hd ? 6 : 3);
  uint16_t rc = g_huntRssi >= -55 ? COL_HIGH : (g_huntRssi >= -75 ? COL_WARN : COL_OK);
  M5.Display.setTextColor(rc, COL_BG);
  M5.Display.drawString(String(g_huntRssi) + " dBm", W / 2, topY + (hd ? 105 : 50));

  // Signal progress bar
  int bx = hd ? 80 : 16, bw = W - bx * 2, by = topY + (hd ? 165 : 80), bh = hd ? 34 : 16;
  M5.Display.drawRoundRect(bx, by, bw, bh, 8, COL_BORDER);
  int pct = constrain((g_huntRssi + 100) * 100 / 65, 4, 100);
  M5.Display.fillRoundRect(bx + 2, by + 2, (bw - 4) * pct / 100, bh - 4, 6, rc);

  // Rolling sparkline box
  int gx = bx, gy = by + bh + (hd ? 24 : 10), gw = bw, gh = botY - gy - (hd ? 20 : 8);
  if (gh > 40) {
    M5.Display.fillRect(gx, gy, gw, gh, COL_PANEL);
    M5.Display.drawRect(gx, gy, gw, gh, COL_BORDER);
    for (size_t i = 1; i < g_huntHist.size(); i++) {
      int x0 = gx + (int)((i - 1) * gw / max((size_t)1, g_huntHist.size() - 1));
      int x1 = gx + (int)(i * gw / max((size_t)1, g_huntHist.size() - 1));
      int y0 = gy + gh - constrain((g_huntHist[i - 1] + 100) * gh / 65, 4, gh - 4);
      int y1 = gy + gh - constrain((g_huntHist[i] + 100) * gh / 65, 4, gh - 4);
      M5.Display.drawLine(x0, y0, x1, y1, COL_OK);
    }
  }
}

static void renderScreen() {
  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  int botY = H - (hd ? 76 : 38);
  int topY = 0;

  M5.Display.startWrite();
  M5.Display.fillScreen(COL_BG);
  drawHeaderAndBanner(W, H, topY);
  switch (g_tab) {
    case TAB_RADAR:    drawRadarTab(W, H, topY, botY); break;
    case TAB_ALERTS:   drawAlertsTab(W, H, topY, botY); break;
    case TAB_TRACKERS: drawTrackersTab(W, H, topY, botY); break;
    case TAB_GEIGER:   drawGeigerTab(W, H, topY, botY); break;
  }
  drawBottomTabs(W, H);
  M5.Display.endWrite();
  g_dirty = false;
}

static void handleTouch() {
  auto t = M5.Touch.getDetail();
  if (!t.wasPressed()) return;
  int W = M5.Display.width(), H = M5.Display.height();
  bool hd = (W >= 800);
  int hdrH = hd ? 56 : 28;
  int barH = hd ? 72 : 34;

  // Top-right tap toggles speaker mute
  if (t.y < hdrH && t.x > (W * 70 / 100)) {
    g_audioEnabled = !g_audioEnabled;
    if (g_audioEnabled) M5.Speaker.tone(880, 60);
    g_dirty = true;
    return;
  }
  // Bottom tab bar
  if (t.y >= (H - barH)) {
    int idx = constrain(t.x / (W / 4), 0, 3);
    g_tab = (HudTab)idx;
    if (g_audioEnabled) M5.Speaker.tone(660, 35);
    pollOrbicHub();
    return;
  }
  // Tap a tracker or alert row to launch Geiger Foxhunt!
  int topY = hdrH + (hd ? 64 : 30);
  int rowH = hd ? 72 : 34;
  int rowIdx = (t.y - topY) / rowH;
  if (rowIdx >= 0) {
    if (g_tab == TAB_TRACKERS && (size_t)rowIdx < g_trackers.size()) {
      g_huntId = g_trackers[rowIdx].id;
      g_huntName = g_trackers[rowIdx].kind;
      g_tab = TAB_GEIGER;
      pollOrbicHub();
    } else if (g_tab == TAB_ALERTS && (size_t)rowIdx < g_alerts.size() && !g_alerts[rowIdx].deviceId.isEmpty()) {
      g_huntId = g_alerts[rowIdx].deviceId;
      g_huntName = g_alerts[rowIdx].title;
      g_tab = TAB_GEIGER;
      pollOrbicHub();
    }
  }
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(1); // Landscape 1280x720 on Tab5 (or 320x240 on CoreS3)
  M5.Speaker.setVolume(160);

#ifdef RAYSCOUT_TAB5
  // M5Stack Tab5 ESP32-P4 -> ESP32-C6 Wi-Fi 6 co-processor SDIO2 pin mapping
  WiFi.setPins(12, 13, 11, 10, 9, 8, 15);
#endif

  loadConfig();
  int W = M5.Display.width(), H = M5.Display.height();
  M5.Display.fillScreen(COL_BG);
  M5.Display.setTextDatum(MC_DATUM);
  M5.Display.setTextColor(COL_ACCENT, COL_BG);
  M5.Display.setTextSize(W >= 800 ? 4 : 2);
  M5.Display.drawString("RAYSCOUT HUD v0.5", W / 2, H / 2 - 20);
  M5.Display.setTextSize(W >= 800 ? 2 : 1);
  M5.Display.setTextColor(COL_MUTED, COL_BG);
  M5.Display.drawString("Connecting to Orbic Wi-Fi: " + g_ssid, W / 2, H / 2 + 28);

  // Hold touch during boot or unconfigured SSID -> Setup Portal
  delay(800);
  M5.update();
  if (M5.Touch.getCount() > 0 || g_ssid == "Orbic-Speed-4G") {
    runSetupPortal();
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(g_ssid.c_str(), g_pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - t0) < 12000) {
    delay(200);
  }
  if (WiFi.status() != WL_CONNECTED) {
    runSetupPortal();
  }
  if (g_audioEnabled) M5.Speaker.tone(920, 90);
  pollOrbicHub();
}

void loop() {
  M5.update();
  handleTouch();

  uint32_t now = millis();
  uint32_t interval = (g_tab == TAB_GEIGER) ? HUD_GEIGER_POLL_MS : HUD_POLL_MS;
  if ((now - g_lastPoll) >= interval) {
    g_lastPoll = now;
    pollOrbicHub();
  }

  // Native 1W Speaker Geiger tick loop in Foxhunt Mode
  if (g_tab == TAB_GEIGER && !g_huntId.isEmpty() && g_audioEnabled) {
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
