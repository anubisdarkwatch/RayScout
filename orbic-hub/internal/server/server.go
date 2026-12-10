package server

import (
	"embed"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"rayscout/internal/collectors"
	"rayscout/internal/config"
	"rayscout/internal/detect"
	"rayscout/internal/export"
	"rayscout/internal/lcd"
	"rayscout/internal/model"
	"rayscout/internal/notify"
	"rayscout/internal/store"
)

//go:embed web/*
var webFS embed.FS

// Server exposes the RayScout Web UI, Companion S3 ingest API, Phone GPS bridge,
// session store endpoints, map radar data, and WiGLE/WDGWars/Wardrift exporters.
type Server struct {
	cfg       *config.Config
	cfgPath   string
	engine    *detect.Engine
	gps       *collectors.GPSManager
	rayhunter *collectors.RayhunterBridge
	sessions  *store.SessionStore
	lcd       *lcd.HUD
	demoMode  bool
	startedAt time.Time
}

// SetLCD attaches the native Orbic RC400L 128x128 LCD HUD controller.
func (s *Server) SetLCD(h *lcd.HUD) {
	s.lcd = h
}

func New(cfg *config.Config, cfgPath string, engine *detect.Engine, gps *collectors.GPSManager, rh *collectors.RayhunterBridge, sess *store.SessionStore, demoMode bool) *Server {
	return &Server{
		cfg:       cfg,
		cfgPath:   cfgPath,
		engine:    engine,
		gps:       gps,
		rayhunter: rh,
		sessions:  sess,
		demoMode:  demoMode,
		startedAt: time.Now().UTC(),
	}
}

func (s *Server) Handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("/", s.handleIndex)
	mux.HandleFunc("/logo.jpg", s.handleLogo)
	mux.HandleFunc("/manifest.json", s.handleManifest)
	mux.HandleFunc("/sw.js", s.handleServiceWorker)
	mux.HandleFunc("/api/v1/status", s.handleStatus)
	mux.HandleFunc("/api/v1/observations", s.handleObservations)
	mux.HandleFunc("/api/v1/hunt", s.handleHunt)
	mux.HandleFunc("/api/v1/analytics", s.handleAnalytics)
	mux.HandleFunc("/api/v1/alerts", s.handleAlerts)
	mux.HandleFunc("/api/v1/alerts/ack", s.handleAckAlert)
	mux.HandleFunc("/api/v1/whitelist", s.handleWhitelist)
	mux.HandleFunc("/api/v1/gps", s.handleGPS)
	mux.HandleFunc("/api/v1/ingest", s.handleIngest)
	mux.HandleFunc("/api/v1/mesh/ingest", s.handleMeshIngest)
	mux.HandleFunc("/api/v1/companion/ota", s.handleCompanionOTA)
	mux.HandleFunc("/api/v1/map", s.handleMapData)
	mux.HandleFunc("/api/v1/trackers", s.handleTrackers)
	mux.HandleFunc("/api/v1/probes", s.handleProbes)
	mux.HandleFunc("/api/v1/trusted-networks", s.handleTrustedNetworks)
	mux.HandleFunc("/api/v1/watchlist", s.handleWatchlist)
	mux.HandleFunc("/api/v1/notify/test", s.handleNotifyTest)
	mux.HandleFunc("/api/v1/sessions", s.handleSessions)
	mux.HandleFunc("/api/v1/sessions/new", s.handleNewSession)
	mux.HandleFunc("/api/v1/sessions/export", s.handleExportSession)
	mux.HandleFunc("/api/v1/sessions/replay", s.handleSessionReplay)
	mux.HandleFunc("/api/v1/export/wigle.csv", s.handleExportWiGLE)
	mux.HandleFunc("/api/v1/export/session.geojson", s.handleExportGeoJSON)
	mux.HandleFunc("/api/v1/export/session.kml", s.handleExportKML)
	mux.HandleFunc("/api/v1/upload/wigle", s.handleUploadWiGLE)
	mux.HandleFunc("/api/v1/upload/wdgwars", s.handleUploadWDGWars)
	mux.HandleFunc("/api/v1/upload/wardrift", s.handleUploadWardrift)
	mux.HandleFunc("/api/v1/upload/all", s.handleUploadAll)
	mux.HandleFunc("/api/v1/rules", s.handleRules)
	mux.HandleFunc("/api/v1/config", s.handleConfig)
	mux.HandleFunc("/api/v1/doom/status", s.handleDoomStatus)
	mux.HandleFunc("/api/v1/doom/start", s.handleDoomStart)
	mux.HandleFunc("/api/v1/doom/stop", s.handleDoomStop)
	mux.HandleFunc("/api/v1/doom/key", s.handleDoomKey)
	mux.HandleFunc("/api/v1/doom/frame", s.handleDoomFrame)
	mux.HandleFunc("/api/v1/lcd/status", s.handleLCDStatus)
	mux.HandleFunc("/api/v1/lcd/toggle", s.handleLCDToggle)
	mux.HandleFunc("/api/v1/lcd/screen", s.handleLCDScreen)
	mux.HandleFunc("/api/v1/lcd/frame", s.handleLCDFrame)
	return withCORS(mux)
}

func (s *Server) handleIndex(w http.ResponseWriter, r *http.Request) {
	if r.URL.Path != "/" {
		http.NotFound(w, r)
		return
	}
	data, err := webFS.ReadFile("web/index.html")
	if err != nil {
		http.Error(w, "UI unavailable", http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	_, _ = w.Write(data)
}

func (s *Server) handleLogo(w http.ResponseWriter, r *http.Request) {
	data, err := webFS.ReadFile("web/logo.jpg")
	if err != nil {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Content-Type", "image/jpeg")
	w.Header().Set("Cache-Control", "public, max-age=86400")
	_, _ = w.Write(data)
}

func (s *Server) handleManifest(w http.ResponseWriter, r *http.Request) {
	data, err := webFS.ReadFile("web/manifest.json")
	if err != nil {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Content-Type", "application/manifest+json; charset=utf-8")
	_, _ = w.Write(data)
}

func (s *Server) handleServiceWorker(w http.ResponseWriter, r *http.Request) {
	data, err := webFS.ReadFile("web/sw.js")
	if err != nil {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Content-Type", "application/javascript; charset=utf-8")
	w.Header().Set("Service-Worker-Allowed", "/")
	_, _ = w.Write(data)
}

func (s *Server) handleHunt(w http.ResponseWriter, r *http.Request) {
	id := strings.TrimSpace(r.URL.Query().Get("id"))
	if id == "" {
		http.Error(w, "missing id query param", http.StatusBadRequest)
		return
	}
	info, ok := s.engine.DeviceHunt(id)
	if !ok {
		http.Error(w, "device not found", http.StatusNotFound)
		return
	}
	writeJSON(w, http.StatusOK, info)
}

func (s *Server) handleAnalytics(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, http.StatusOK, s.engine.Analytics())
}

func (s *Server) handleSessionReplay(w http.ResponseWriter, r *http.Request) {
	id := strings.TrimSpace(r.URL.Query().Get("id"))
	curID := ""
	if s.sessions != nil {
		curID = s.sessions.CurrentID()
	}
	if id == "" || id == curID {
		obs := s.engine.Observations("", 600)
		gpsObs := make([]model.Observation, 0, len(obs))
		for _, o := range obs {
			if o.GPS != nil && o.GPS.Valid {
				gpsObs = append(gpsObs, o)
			}
		}
		writeJSON(w, http.StatusOK, model.SessionReplay{
			SessionID:    curID,
			Track:        s.engine.TrackPoints(),
			Observations: gpsObs,
			Alerts:       s.engine.Alerts(),
		})
		return
	}
	if s.sessions == nil {
		writeJSON(w, http.StatusOK, model.SessionReplay{SessionID: id})
		return
	}
	rep, err := s.sessions.LoadReplay(id)
	if err != nil {
		http.Error(w, err.Error(), http.StatusNotFound)
		return
	}
	writeJSON(w, http.StatusOK, rep)
}

func (s *Server) handleNotifyTest(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	snap := s.cfg.Snapshot()
	gps := s.gps.Current()
	if gps == nil || !gps.Valid {
		gps = &model.GPSFix{Latitude: 30.2672, Longitude: -97.7431, Altitude: 150, Valid: true}
	}
	testAlert := model.Alert{
		ID:        fmt.Sprintf("test-%d", time.Now().Unix()),
		Timestamp: time.Now().UTC(),
		Severity:  model.SeverityWarn,
		Category:  "watchlist",
		Title:     "RayScout Test Alert",
		Detail:    fmt.Sprintf("Test notification from %s (v1.1.0). Push notifications are working!", snap.DeviceName),
		GPS:       gps,
	}
	disp := notify.NewDispatcher()
	results := map[string]string{}
	if snap.NtfyURL != "" {
		if err := disp.SendNtfy(snap, testAlert); err != nil {
			results["ntfy"] = "error: " + err.Error()
		} else {
			results["ntfy"] = "sent"
		}
	}
	if snap.PushoverAppToken != "" && snap.PushoverUserKey != "" {
		if err := disp.SendPushover(snap, testAlert); err != nil {
			results["pushover"] = "error: " + err.Error()
		} else {
			results["pushover"] = "sent"
		}
	}
	if snap.ATAKHost != "" {
		if err := notify.SendUDP(snap.ATAKHost, snap.ATAKPort, notify.BuildAlertCoT(testAlert, snap.DeviceName)); err != nil {
			results["atak"] = "error: " + err.Error()
		} else {
			results["atak"] = fmt.Sprintf("sent UDP CoT to %s:%d", snap.ATAKHost, snap.ATAKPort)
		}
	}
	if snap.DiscordWebhook != "" {
		if err := disp.SendDiscord(snap.DiscordWebhook, testAlert); err != nil {
			results["discord"] = "error: " + err.Error()
		} else {
			results["discord"] = "sent"
		}
	}
	if snap.TelegramBotToken != "" && snap.TelegramChatID != "" {
		if err := disp.SendTelegram(snap.TelegramBotToken, snap.TelegramChatID, testAlert); err != nil {
			results["telegram"] = "error: " + err.Error()
		} else {
			results["telegram"] = "sent"
		}
	}
	if len(results) == 0 {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": "configure ntfy, Pushover, ATAK, Discord, or Telegram in Settings first"})
		return
	}
	allOK := true
	for _, v := range results {
		if strings.HasPrefix(v, "error:") {
			allOK = false
			break
		}
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": allOK, "results": results})
}

func (s *Server) handleCompanionOTA(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	ipStr := strings.TrimSpace(r.URL.Query().Get("ip"))
	if ipStr == "" {
		if comps := s.engine.Companions(); len(comps) > 0 {
			ipStr = comps[0].LastRemoteIP
		}
	}
	ip := net.ParseIP(ipStr)
	if ip == nil || (!ip.IsPrivate() && !ip.IsLoopback()) {
		http.Error(w, "target XIAO must be a local LAN IP", http.StatusBadRequest)
		return
	}
	defer r.Body.Close()
	body := io.LimitReader(r.Body, 4*1024*1024) // max 4 MB ESP32 firmware.bin
	targetURL := fmt.Sprintf("http://%s/ota", ip.String())
	req, err := http.NewRequestWithContext(r.Context(), http.MethodPost, targetURL, body)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	req.Header.Set("Content-Type", "application/octet-stream")
	if r.ContentLength > 0 {
		req.ContentLength = r.ContentLength
	}
	client := &http.Client{Timeout: 60 * time.Second}
	resp, err := client.Do(req)
	if err != nil {
		writeJSON(w, http.StatusBadGateway, map[string]any{"ok": false, "error": "failed reaching XIAO OTA at " + targetURL + ": " + err.Error()})
		return
	}
	defer resp.Body.Close()
	msg, _ := io.ReadAll(io.LimitReader(resp.Body, 2048))
	if resp.StatusCode >= 300 {
		writeJSON(w, http.StatusBadGateway, map[string]any{"ok": false, "error": fmt.Sprintf("XIAO returned HTTP %d: %s", resp.StatusCode, strings.TrimSpace(string(msg)))})
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "target": targetURL, "response": strings.TrimSpace(string(msg))})
}

func (s *Server) handleStatus(w http.ResponseWriter, r *http.Request) {
	snap := s.cfg.Snapshot()
	var currentCell *model.Observation
	for _, rt := range []string{"LTE", "NR", "WCDMA", "GSM"} {
		if list := s.engine.Observations(rt, 1); len(list) > 0 {
			if currentCell == nil || list[0].LastSeen.After(currentCell.LastSeen) {
				cp := list[0]
				currentCell = &cp
			}
		}
	}
	rhStatus := s.rayhunter.Status()
	if pct, plugged, ok := lcd.ReadOrbicBattery(); ok {
		rhStatus.BatteryLevel = pct
		rhStatus.BatteryPlugged = plugged
	}
	var lcdStatus any
	if s.lcd != nil {
		lcdStatus = s.lcd.Status()
	}
	resp := map[string]any{
		"version":      "1.3.5",
		"demo_mode":    s.demoMode,
		"uptime_s":     int64(time.Since(s.startedAt).Seconds()),
		"device_name":  snap.DeviceName,
		"session_id":   s.sessions.CurrentID(),
		"stats":        s.engine.Stats(),
		"drive":        s.engine.DriveTelemetry(),
		"gps":          s.gps.Current(),
		"companion":    s.engine.CompanionStatus(),
		"companions":   s.engine.Companions(),
		"mesh_peers":   s.engine.MeshPeers(),
		"rayhunter":    rhStatus,
		"current_cell": currentCell,
		"lcd":          lcdStatus,
		"integrations": map[string]bool{
			"wigle_configured":    snap.WiGLEAuthToken != "",
			"wdgwars_configured":  snap.WDGWarsToken != "",
			"wardrift_configured": snap.WardriftUsername != "" && snap.WardriftPassword != "",
			"ntfy_configured":     snap.NtfyURL != "",
			"pushover_configured": snap.PushoverAppToken != "" && snap.PushoverUserKey != "",
			"discord_configured":  snap.DiscordWebhook != "",
			"telegram_configured": snap.TelegramBotToken != "" && snap.TelegramChatID != "",
			"atak_configured":     snap.ATAKHost != "",
			"mesh_configured":     snap.PeerHubURL != "",
		},
	}
	writeJSON(w, http.StatusOK, resp)
}

func (s *Server) handleMeshIngest(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	snap := s.cfg.Snapshot()
	if snap.PeerSyncToken != "" && r.Header.Get("X-RayScout-Token") != snap.PeerSyncToken {
		http.Error(w, "unauthorized mesh token", http.StatusUnauthorized)
		return
	}
	var batch model.MeshIngestBatch
	if err := json.NewDecoder(io.LimitReader(r.Body, 512*1024)).Decode(&batch); err != nil {
		http.Error(w, "invalid mesh json: "+err.Error(), http.StatusBadRequest)
		return
	}
	remoteIP := r.RemoteAddr
	if host, _, err := net.SplitHostPort(remoteIP); err == nil {
		remoteIP = host
	}
	accepted := s.engine.IngestMeshPeer(batch, remoteIP)
	writeJSON(w, http.StatusOK, map[string]any{
		"status":   "ok",
		"accepted": accepted,
		"peers":    len(s.engine.MeshPeers()),
	})
}

func (s *Server) handleObservations(w http.ResponseWriter, r *http.Request) {
	filterType := r.URL.Query().Get("type")
	limit := 200
	if raw := r.URL.Query().Get("limit"); raw != "" {
		if v, err := strconv.Atoi(raw); err == nil && v > 0 && v <= 2000 {
			limit = v
		}
	}
	writeJSON(w, http.StatusOK, s.engine.Observations(filterType, limit))
}

func (s *Server) handleAlerts(w http.ResponseWriter, r *http.Request) {
	alerts := s.engine.Alerts()
	if raw := r.URL.Query().Get("limit"); raw != "" {
		if v, err := strconv.Atoi(raw); err == nil && v > 0 && v < len(alerts) {
			alerts = alerts[:v]
		}
	}
	writeJSON(w, http.StatusOK, alerts)
}

func (s *Server) handleAckAlert(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	var req struct {
		ID  string `json:"id"`
		All bool   `json:"all"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 4096)).Decode(&req); err != nil {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}
	if req.All || req.ID == "*" {
		n := s.engine.AckAllAlerts()
		writeJSON(w, http.StatusOK, map[string]any{"acked": true, "count": n})
		return
	}
	ok := s.engine.AckAlert(req.ID)
	writeJSON(w, http.StatusOK, map[string]any{"acked": ok})
}

func (s *Server) handleWhitelist(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	var req struct {
		MAC string `json:"mac"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 4096)).Decode(&req); err != nil {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}
	mac := strings.ToUpper(strings.TrimSpace(req.MAC))
	if mac == "" {
		http.Error(w, "mac required", http.StatusBadRequest)
		return
	}
	s.cfg.Update(func(c *config.Config) {
		for _, existing := range c.WhitelistMACs {
			if existing == mac {
				return
			}
		}
		c.WhitelistMACs = append(c.WhitelistMACs, mac)
	})
	if s.cfgPath != "" {
		_ = s.cfg.Save(s.cfgPath)
	}
	writeJSON(w, http.StatusOK, map[string]any{"whitelisted": mac})
}

func (s *Server) handleGPS(w http.ResponseWriter, r *http.Request) {
	if r.Method == http.MethodGet {
		writeJSON(w, http.StatusOK, s.gps.Current())
		return
	}
	if r.Method != http.MethodPost {
		http.Error(w, "GET or POST required", http.StatusMethodNotAllowed)
		return
	}
	var fix model.GPSFix
	if err := json.NewDecoder(io.LimitReader(r.Body, 8192)).Decode(&fix); err != nil {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}
	if fix.Source == "" {
		fix.Source = "phone_bridge"
	}
	fix.Valid = fix.Latitude != 0 || fix.Longitude != 0
	fix.Timestamp = time.Now().UTC()
	s.gps.Update(fix)
	writeJSON(w, http.StatusOK, map[string]any{"status": "ok", "gps": s.gps.Current()})
}

func (s *Server) handleIngest(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	var batch model.CompanionIngestBatch
	if err := json.NewDecoder(io.LimitReader(r.Body, 512*1024)).Decode(&batch); err != nil {
		http.Error(w, "invalid ingest json: "+err.Error(), http.StatusBadRequest)
		return
	}
	if batch.GPS != nil && batch.GPS.Valid {
		batch.GPS.Source = "xiao_gps"
		batch.GPS.Timestamp = time.Now().UTC()
		s.gps.Update(*batch.GPS)
	}
	host, _, _ := net.SplitHostPort(r.RemoteAddr)
	if host == "" {
		host = r.RemoteAddr
	}
	resp := s.engine.IngestCompanionBatch(batch, host, s.gps.Current())
	writeJSON(w, http.StatusOK, resp)
}

func (s *Server) handleMapData(w http.ResponseWriter, r *http.Request) {
	allObs := s.engine.Observations("", 400)
	var nodes []model.Observation
	var drones []model.Observation
	for _, o := range allObs {
		if o.RemoteID != nil && (o.RemoteID.HasLocation || o.RemoteID.HasOperator) {
			drones = append(drones, o)
		}
		if o.GPS != nil && o.GPS.Valid {
			nodes = append(nodes, o)
		}
	}
	var geoAlerts []model.Alert
	for _, a := range s.engine.Alerts() {
		if a.GPS != nil && a.GPS.Valid {
			geoAlerts = append(geoAlerts, a)
		}
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"gps":    s.gps.Current(),
		"track":  s.engine.TrackPoints(),
		"nodes":  nodes,
		"drones": drones,
		"alerts": geoAlerts,
	})
}

func (s *Server) handleSessions(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, http.StatusOK, s.sessions.List())
}

func (s *Server) handleNewSession(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	id, err := s.engine.StartNewSession()
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"status": "ok", "session_id": id})
}

func (s *Server) handleExportSession(w http.ResponseWriter, r *http.Request) {
	id := strings.TrimSpace(r.URL.Query().Get("id"))
	if id == "" || s.sessions == nil {
		http.Error(w, "session id required", http.StatusBadRequest)
		return
	}
	obs, _, err := s.sessions.Load(id)
	if err != nil {
		http.Error(w, err.Error(), http.StatusNotFound)
		return
	}
	snap := s.cfg.Snapshot()
	data, rows, err := export.BuildWiGLECSV(obs, snap.DeviceName)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	filename := id + "_wigle.csv"
	w.Header().Set("Content-Type", "text/csv; charset=utf-8")
	w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, filename))
	w.Header().Set("X-RayScout-Rows", strconv.Itoa(rows))
	_, _ = w.Write(data)
}

func (s *Server) handleExportWiGLE(w http.ResponseWriter, r *http.Request) {
	snap := s.cfg.Snapshot()
	data, rows, err := export.BuildWiGLECSV(s.engine.Observations("", 0), snap.DeviceName)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	filename := fmt.Sprintf("rayscout_%s.csv", time.Now().UTC().Format("20060102_150405"))
	s.archiveExport(filename, data)

	w.Header().Set("Content-Type", "text/csv; charset=utf-8")
	w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, filename))
	w.Header().Set("X-RayScout-Rows", strconv.Itoa(rows))
	_, _ = w.Write(data)
}

func (s *Server) handleExportGeoJSON(w http.ResponseWriter, r *http.Request) {
	data, err := export.BuildGeoJSON(s.engine.Observations("", 0), s.engine.Alerts())
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	filename := fmt.Sprintf("rayscout_%s.geojson", time.Now().UTC().Format("20060102_150405"))
	w.Header().Set("Content-Type", "application/geo+json; charset=utf-8")
	w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, filename))
	_, _ = w.Write(data)
}

func (s *Server) handleExportKML(w http.ResponseWriter, r *http.Request) {
	sessID := s.sessions.CurrentID()
	if sessID == "" {
		sessID = "RayScout-" + time.Now().UTC().Format("20060102_150405")
	}
	data := export.BuildKML(sessID, s.engine.TrackPoints(), s.engine.Observations("", 0), s.engine.Alerts())
	filename := fmt.Sprintf("rayscout_%s.kml", time.Now().UTC().Format("20060102_150405"))
	w.Header().Set("Content-Type", "application/vnd.google-earth.kml+xml; charset=utf-8")
	w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, filename))
	_, _ = w.Write(data)
}

func (s *Server) handleTrackers(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, http.StatusOK, s.engine.Trackers())
}

func (s *Server) handleProbes(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, http.StatusOK, s.engine.ProbeProfiles())
}

func (s *Server) handleTrustedNetworks(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		writeJSON(w, http.StatusOK, s.cfg.Snapshot().TrustedNetworks)
	case http.MethodPost:
		var req struct {
			SSID             string `json:"ssid"`
			BSSID            string `json:"bssid"`
			RequireEncrypted bool   `json:"require_encrypted"`
		}
		if err := json.NewDecoder(io.LimitReader(r.Body, 8192)).Decode(&req); err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
		ssid := strings.TrimSpace(req.SSID)
		bssid := strings.ToUpper(strings.TrimSpace(req.BSSID))
		if ssid == "" {
			http.Error(w, "ssid required", http.StatusBadRequest)
			return
		}
		s.cfg.Update(func(c *config.Config) {
			for i := range c.TrustedNetworks {
				if strings.EqualFold(c.TrustedNetworks[i].SSID, ssid) {
					if bssid != "" {
						for _, b := range c.TrustedNetworks[i].AllowedBSSIDs {
							if strings.EqualFold(b, bssid) {
								return
							}
						}
						c.TrustedNetworks[i].AllowedBSSIDs = append(c.TrustedNetworks[i].AllowedBSSIDs, bssid)
					}
					return
				}
			}
			tn := model.TrustedNetwork{SSID: ssid, RequireEncrypted: req.RequireEncrypted}
			if bssid != "" {
				tn.AllowedBSSIDs = []string{bssid}
			}
			c.TrustedNetworks = append(c.TrustedNetworks, tn)
		})
		if s.cfgPath != "" {
			_ = s.cfg.Save(s.cfgPath)
		}
		writeJSON(w, http.StatusOK, map[string]any{"status": "trusted", "trusted_networks": s.cfg.Snapshot().TrustedNetworks})
	case http.MethodDelete:
		ssid := strings.TrimSpace(r.URL.Query().Get("ssid"))
		s.cfg.Update(func(c *config.Config) {
			out := c.TrustedNetworks[:0]
			for _, tn := range c.TrustedNetworks {
				if !strings.EqualFold(tn.SSID, ssid) {
					out = append(out, tn)
				}
			}
			c.TrustedNetworks = out
		})
		if s.cfgPath != "" {
			_ = s.cfg.Save(s.cfgPath)
		}
		writeJSON(w, http.StatusOK, map[string]any{"status": "removed"})
	default:
		http.Error(w, "GET, POST, or DELETE required", http.StatusMethodNotAllowed)
	}
}

func (s *Server) handleWatchlist(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		writeJSON(w, http.StatusOK, s.cfg.Snapshot().Watchlist)
	case http.MethodPost:
		var req struct {
			Label    string         `json:"label"`
			Pattern  string         `json:"pattern"`
			Severity model.Severity `json:"severity"`
			Sound    string         `json:"sound"`
		}
		if err := json.NewDecoder(io.LimitReader(r.Body, 8192)).Decode(&req); err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
		pattern := strings.TrimSpace(req.Pattern)
		if pattern == "" {
			http.Error(w, "pattern required (MAC, OUI, SSID, BLE name, or keyword)", http.StatusBadRequest)
			return
		}
		label := strings.TrimSpace(req.Label)
		if label == "" {
			label = pattern
		}
		sev := req.Severity
		if sev != model.SeverityHigh && sev != model.SeverityWarn && sev != model.SeverityInfo {
			sev = model.SeverityWarn
		}
		rule := model.WatchlistRule{
			ID:       fmt.Sprintf("wl-%d", time.Now().UnixNano()),
			Label:    label,
			Pattern:  pattern,
			Severity: sev,
			Sound:    strings.TrimSpace(req.Sound),
		}
		s.cfg.Update(func(c *config.Config) {
			for i := range c.Watchlist {
				if strings.EqualFold(c.Watchlist[i].Pattern, pattern) {
					c.Watchlist[i].Label = label
					c.Watchlist[i].Severity = sev
					c.Watchlist[i].Sound = rule.Sound
					return
				}
			}
			c.Watchlist = append(c.Watchlist, rule)
		})
		if s.cfgPath != "" {
			_ = s.cfg.Save(s.cfgPath)
		}
		writeJSON(w, http.StatusOK, map[string]any{"status": "saved", "watchlist": s.cfg.Snapshot().Watchlist})
	case http.MethodDelete:
		id := strings.TrimSpace(r.URL.Query().Get("id"))
		pattern := strings.TrimSpace(r.URL.Query().Get("pattern"))
		s.cfg.Update(func(c *config.Config) {
			out := c.Watchlist[:0]
			for _, wl := range c.Watchlist {
				if (id != "" && wl.ID == id) || (pattern != "" && strings.EqualFold(wl.Pattern, pattern)) {
					continue
				}
				out = append(out, wl)
			}
			c.Watchlist = out
		})
		if s.cfgPath != "" {
			_ = s.cfg.Save(s.cfgPath)
		}
		writeJSON(w, http.StatusOK, map[string]any{"status": "removed", "watchlist": s.cfg.Snapshot().Watchlist})
	default:
		http.Error(w, "GET, POST, or DELETE required", http.StatusMethodNotAllowed)
	}
}

func (s *Server) handleUploadAll(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	snap := s.cfg.Snapshot()
	data, rows, err := export.BuildWiGLECSV(s.engine.Observations("", 0), snap.DeviceName)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	if rows == 0 {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": "no GPS-tagged observations available to upload"})
		return
	}
	filename := fmt.Sprintf("rayscout_%s.csv", time.Now().UTC().Format("20060102_150405"))
	results := make([]map[string]any, 0, 3)

	if snap.WiGLEAuthToken != "" {
		res, err := export.UploadWiGLE(r.Context(), data, filename, rows, snap.WiGLEAuthToken, snap.WiGLEDonate)
		item := map[string]any{"target": "WiGLE", "ok": err == nil, "result": res}
		if err != nil {
			item["error"] = err.Error()
		}
		results = append(results, item)
	}
	if snap.WDGWarsToken != "" {
		res, err := export.UploadWDGWars(r.Context(), data, filename, rows, snap.WDGWarsURL, snap.WDGWarsToken)
		item := map[string]any{"target": "WDGWars", "ok": err == nil, "result": res}
		if err != nil {
			item["error"] = err.Error()
		}
		results = append(results, item)
	}
	if snap.WardriftUsername != "" && snap.WardriftPassword != "" {
		res, err := export.UploadWardrift(r.Context(), data, filename, rows, snap.WardriftURL, snap.WardriftLoginPath, snap.WardriftUploadPath, snap.WardriftUsername, snap.WardriftPassword)
		item := map[string]any{"target": "Wardrift", "ok": err == nil, "result": res}
		if err != nil {
			item["error"] = err.Error()
		}
		results = append(results, item)
	}
	if len(results) == 0 {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": "no upload platforms configured yet (set WiGLE, WDGWars, or Wardrift in Settings)"})
		return
	}
	s.archiveExport(filename, data)
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "rows": rows, "results": results})
}

func (s *Server) handleUploadWiGLE(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	snap := s.cfg.Snapshot()
	data, rows, err := export.BuildWiGLECSV(s.engine.Observations("", 0), snap.DeviceName)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	filename := fmt.Sprintf("rayscout_%s.csv", time.Now().UTC().Format("20060102_150405"))
	res, err := export.UploadWiGLE(r.Context(), data, filename, rows, snap.WiGLEAuthToken, snap.WiGLEDonate)
	if err != nil {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error(), "result": res})
		return
	}
	s.archiveExport(filename, data)
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "result": res})
}

func (s *Server) handleUploadWDGWars(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	snap := s.cfg.Snapshot()
	data, rows, err := export.BuildWiGLECSV(s.engine.Observations("", 0), snap.DeviceName)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	filename := fmt.Sprintf("rayscout_%s.csv", time.Now().UTC().Format("20060102_150405"))
	res, err := export.UploadWDGWars(r.Context(), data, filename, rows, snap.WDGWarsURL, snap.WDGWarsToken)
	if err != nil {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error(), "result": res})
		return
	}
	s.archiveExport(filename, data)
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "result": res})
}

func (s *Server) handleUploadWardrift(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	snap := s.cfg.Snapshot()
	data, rows, err := export.BuildWiGLECSV(s.engine.Observations("", 0), snap.DeviceName)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	filename := fmt.Sprintf("rayscout_%s.csv", time.Now().UTC().Format("20060102_150405"))
	res, err := export.UploadWardrift(
		r.Context(), data, filename, rows,
		snap.WardriftURL, snap.WardriftLoginPath, snap.WardriftUploadPath,
		snap.WardriftUsername, snap.WardriftPassword,
	)
	if err != nil {
		writeJSON(w, http.StatusBadRequest, map[string]any{"ok": false, "error": err.Error(), "result": res})
		return
	}
	s.archiveExport(filename, data)
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "result": res})
}

func (s *Server) handleRules(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		writeJSON(w, http.StatusOK, s.engine.Rules())
	case http.MethodPut, http.MethodPost:
		raw, err := io.ReadAll(io.LimitReader(r.Body, 256*1024))
		if err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
		if err := s.engine.SaveAndReloadRules(s.cfg.Snapshot().RulesPath, raw); err != nil {
			http.Error(w, "invalid rules json: "+err.Error(), http.StatusBadRequest)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"status": "reloaded", "count": len(s.engine.Rules().Rules)})
	default:
		http.Error(w, "GET or PUT required", http.StatusMethodNotAllowed)
	}
}

func (s *Server) handleConfig(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodGet:
		snap := s.cfg.Snapshot()
		cats := snap.NotifyCategories
		if len(cats) == 0 {
			cats = config.DefaultNotifyCategories()
		}
		minSev := snap.NotifyMinSeverity
		if minSev == "" {
			minSev = "warn"
		}
		poSound := snap.PushoverSound
		if poSound == "" {
			poSound = "auto"
		}
		writeJSON(w, http.StatusOK, map[string]any{
			"device_name":             snap.DeviceName,
			"wifi_interface":          snap.WiFiInterface,
			"rayhunter_url":           snap.RayhunterURL,
			"rayhunter_forward_gps":   snap.RayhunterForwardGPS,
			"lcd_hud_enabled":         snap.LCDHudEnabled,
			"lcd_coexist_rayhunter":   snap.LCDCoexistRayhunter,
			"lcd_hide_password":       snap.LCDHidePassword,
			"lcd_auto_cycle_s":        snap.LCDAutoCycleS,
			"lcd_idle_sleep_s":        snap.LCDIdleSleepS,
			"comoving_min_cells":      snap.CoMovingMinCells,
			"comoving_min_dist_m":     snap.CoMovingMinDistM,
			"comoving_min_duration_s": snap.CoMovingMinDurationS,
			"deauth_alert_threshold":  snap.DeauthAlertThreshold,
			"wigle_donate":            snap.WiGLEDonate,
			"wigle_configured":        snap.WiGLEAuthToken != "",
			"wdgwars_url":             snap.WDGWarsURL,
			"wdgwars_configured":      snap.WDGWarsToken != "",
			"wardrift_url":            snap.WardriftURL,
			"wardrift_login_path":     snap.WardriftLoginPath,
			"wardrift_upload_path":    snap.WardriftUploadPath,
			"wardrift_username":       snap.WardriftUsername,
			"wardrift_configured":     snap.WardriftUsername != "" && snap.WardriftPassword != "",
			"ntfy_url":                snap.NtfyURL,
			"ntfy_token_configured":   snap.NtfyToken != "",
			"pushover_configured":     snap.PushoverAppToken != "" && snap.PushoverUserKey != "",
			"pushover_user_key":       snap.PushoverUserKey,
			"pushover_device":         snap.PushoverDevice,
			"pushover_sound":          poSound,
			"pushover_emergency":      snap.PushoverEmergency,
			"notify_min_severity":     minSev,
			"notify_categories":       cats,
			"notify_cooldown_s":       snap.NotifyCooldownS,
			"low_battery_pct":         snap.LowBatteryPct,
			"atak_host":               snap.ATAKHost,
			"atak_port":               snap.ATAKPort,
			"discord_configured":      snap.DiscordWebhook != "",
			"telegram_configured":     snap.TelegramBotToken != "" && snap.TelegramChatID != "",
			"telegram_chat_id":        snap.TelegramChatID,
			"peer_hub_url":            snap.PeerHubURL,
			"peer_sync_configured":    snap.PeerSyncToken != "",
			"whitelist_macs":          snap.WhitelistMACs,
			"watchlist":               snap.Watchlist,
		})
	case http.MethodPut, http.MethodPost:
		var patch struct {
			DeviceName           *string  `json:"device_name"`
			PeerHubURL           *string  `json:"peer_hub_url"`
			PeerSyncToken        *string  `json:"peer_sync_token"`
			WiGLEAuthToken       *string  `json:"wigle_auth_token"`
			WiGLEDonate          *bool    `json:"wigle_donate"`
			WDGWarsURL           *string  `json:"wdgwars_url"`
			WDGWarsToken         *string  `json:"wdgwars_token"`
			WardriftURL          *string  `json:"wardrift_url"`
			WardriftLoginPath    *string  `json:"wardrift_login_path"`
			WardriftUploadPath   *string  `json:"wardrift_upload_path"`
			WardriftUsername     *string  `json:"wardrift_username"`
			WardriftPassword     *string  `json:"wardrift_password"`
			NtfyURL              *string  `json:"ntfy_url"`
			NtfyToken            *string  `json:"ntfy_token"`
			ClearNtfyToken       *bool    `json:"clear_ntfy_token"`
			PushoverAppToken     *string  `json:"pushover_app_token"`
			PushoverUserKey      *string  `json:"pushover_user_key"`
			PushoverDevice       *string  `json:"pushover_device"`
			PushoverSound        *string  `json:"pushover_sound"`
			PushoverEmergency    *bool    `json:"pushover_emergency"`
			NotifyMinSeverity    *string  `json:"notify_min_severity"`
			NotifyCategories     []string `json:"notify_categories"`
			NotifyCategoriesSet  bool     `json:"notify_categories_set"`
			NotifyCooldownS      *int     `json:"notify_cooldown_s"`
			LowBatteryPct        *int     `json:"low_battery_pct"`
			ATAKHost             *string  `json:"atak_host"`
			ATAKPort             *int     `json:"atak_port"`
			DiscordWebhook       *string  `json:"discord_webhook"`
			TelegramBotToken     *string  `json:"telegram_bot_token"`
			TelegramChatID       *string  `json:"telegram_chat_id"`
			CoMovingMinCells     *int     `json:"comoving_min_cells"`
			CoMovingMinDistM     *float64 `json:"comoving_min_dist_m"`
			DeauthAlertThreshold *int     `json:"deauth_alert_threshold"`
			RayhunterForwardGPS  *bool    `json:"rayhunter_forward_gps"`
			LCDHudEnabled        *bool    `json:"lcd_hud_enabled"`
			LCDCoexistRayhunter  *bool    `json:"lcd_coexist_rayhunter"`
			LCDHidePassword      *bool    `json:"lcd_hide_password"`
			LCDAutoCycleS        *int     `json:"lcd_auto_cycle_s"`
			LCDIdleSleepS        *int     `json:"lcd_idle_sleep_s"`
		}
		if err := json.NewDecoder(io.LimitReader(r.Body, 32*1024)).Decode(&patch); err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
		s.cfg.Update(func(c *config.Config) {
			if patch.DeviceName != nil && *patch.DeviceName != "" {
				c.DeviceName = *patch.DeviceName
			}
			if patch.PeerHubURL != nil {
				c.PeerHubURL = strings.TrimSpace(*patch.PeerHubURL)
			}
			if patch.PeerSyncToken != nil && *patch.PeerSyncToken != "" {
				c.PeerSyncToken = strings.TrimSpace(*patch.PeerSyncToken)
			}
			if patch.WiGLEAuthToken != nil && *patch.WiGLEAuthToken != "" {
				c.WiGLEAuthToken = strings.TrimSpace(*patch.WiGLEAuthToken)
			}
			if patch.WiGLEDonate != nil {
				c.WiGLEDonate = *patch.WiGLEDonate
			}
			if patch.WDGWarsURL != nil && *patch.WDGWarsURL != "" {
				c.WDGWarsURL = strings.TrimSpace(*patch.WDGWarsURL)
			}
			if patch.WDGWarsToken != nil && *patch.WDGWarsToken != "" {
				c.WDGWarsToken = strings.TrimSpace(*patch.WDGWarsToken)
			}
			if patch.WardriftURL != nil && *patch.WardriftURL != "" {
				c.WardriftURL = strings.TrimSpace(*patch.WardriftURL)
			}
			if patch.WardriftLoginPath != nil && *patch.WardriftLoginPath != "" {
				c.WardriftLoginPath = strings.TrimSpace(*patch.WardriftLoginPath)
			}
			if patch.WardriftUploadPath != nil && *patch.WardriftUploadPath != "" {
				c.WardriftUploadPath = strings.TrimSpace(*patch.WardriftUploadPath)
			}
			if patch.WardriftUsername != nil {
				c.WardriftUsername = strings.TrimSpace(*patch.WardriftUsername)
			}
			if patch.WardriftPassword != nil && *patch.WardriftPassword != "" {
				c.WardriftPassword = *patch.WardriftPassword
			}
			if patch.NtfyURL != nil {
				c.NtfyURL = strings.TrimSpace(*patch.NtfyURL)
			}
			if patch.ClearNtfyToken != nil && *patch.ClearNtfyToken {
				c.NtfyToken = ""
			}
			if patch.NtfyToken != nil && *patch.NtfyToken != "" {
				c.NtfyToken = strings.TrimSpace(*patch.NtfyToken)
			}
			if patch.PushoverAppToken != nil && *patch.PushoverAppToken != "" {
				c.PushoverAppToken = strings.TrimSpace(*patch.PushoverAppToken)
			}
			if patch.PushoverUserKey != nil {
				c.PushoverUserKey = strings.TrimSpace(*patch.PushoverUserKey)
			}
			if patch.PushoverDevice != nil {
				c.PushoverDevice = strings.TrimSpace(*patch.PushoverDevice)
			}
			if patch.PushoverSound != nil {
				c.PushoverSound = strings.TrimSpace(*patch.PushoverSound)
			}
			if patch.PushoverEmergency != nil {
				c.PushoverEmergency = *patch.PushoverEmergency
			}
			if patch.NotifyMinSeverity != nil {
				v := strings.ToLower(strings.TrimSpace(*patch.NotifyMinSeverity))
				if v == "high" || v == "warn" || v == "info" {
					c.NotifyMinSeverity = v
				}
			}
			if patch.NotifyCategoriesSet || patch.NotifyCategories != nil {
				clean := make([]string, 0, len(patch.NotifyCategories))
				for _, cat := range patch.NotifyCategories {
					if t := strings.ToLower(strings.TrimSpace(cat)); t != "" {
						clean = append(clean, t)
					}
				}
				c.NotifyCategories = clean
			}
			if patch.NotifyCooldownS != nil && *patch.NotifyCooldownS >= 0 && *patch.NotifyCooldownS <= 86400 {
				c.NotifyCooldownS = *patch.NotifyCooldownS
			}
			if patch.LowBatteryPct != nil && *patch.LowBatteryPct >= 0 && *patch.LowBatteryPct <= 80 {
				c.LowBatteryPct = *patch.LowBatteryPct
			}
			if patch.ATAKHost != nil {
				c.ATAKHost = strings.TrimSpace(*patch.ATAKHost)
			}
			if patch.ATAKPort != nil && *patch.ATAKPort > 0 {
				c.ATAKPort = *patch.ATAKPort
			}
			if patch.DiscordWebhook != nil && *patch.DiscordWebhook != "" {
				c.DiscordWebhook = strings.TrimSpace(*patch.DiscordWebhook)
			}
			if patch.TelegramBotToken != nil && *patch.TelegramBotToken != "" {
				c.TelegramBotToken = strings.TrimSpace(*patch.TelegramBotToken)
			}
			if patch.TelegramChatID != nil {
				c.TelegramChatID = strings.TrimSpace(*patch.TelegramChatID)
			}
			if patch.CoMovingMinCells != nil && *patch.CoMovingMinCells > 0 {
				c.CoMovingMinCells = *patch.CoMovingMinCells
			}
			if patch.CoMovingMinDistM != nil && *patch.CoMovingMinDistM > 0 {
				c.CoMovingMinDistM = *patch.CoMovingMinDistM
			}
			if patch.DeauthAlertThreshold != nil && *patch.DeauthAlertThreshold > 0 {
				c.DeauthAlertThreshold = *patch.DeauthAlertThreshold
			}
			if patch.RayhunterForwardGPS != nil {
				c.RayhunterForwardGPS = *patch.RayhunterForwardGPS
			}
			if patch.LCDHudEnabled != nil {
				c.LCDHudEnabled = *patch.LCDHudEnabled
			}
			if patch.LCDCoexistRayhunter != nil {
				c.LCDCoexistRayhunter = *patch.LCDCoexistRayhunter
			}
			if patch.LCDHidePassword != nil {
				c.LCDHidePassword = *patch.LCDHidePassword
			}
			if patch.LCDAutoCycleS != nil && *patch.LCDAutoCycleS >= 0 && *patch.LCDAutoCycleS <= 300 {
				c.LCDAutoCycleS = *patch.LCDAutoCycleS
			}
			if patch.LCDIdleSleepS != nil && *patch.LCDIdleSleepS >= 0 && *patch.LCDIdleSleepS <= 3600 {
				c.LCDIdleSleepS = *patch.LCDIdleSleepS
			}
		})
		if s.lcd != nil {
			if patch.LCDCoexistRayhunter != nil {
				s.lcd.SetCoexistRayhunter(*patch.LCDCoexistRayhunter)
			}
			if patch.LCDHidePassword != nil {
				s.lcd.SetHidePassword(*patch.LCDHidePassword)
			}
			if patch.LCDAutoCycleS != nil {
				s.lcd.SetAutoCycleSec(*patch.LCDAutoCycleS)
			}
			if patch.LCDIdleSleepS != nil {
				s.lcd.SetIdleSleepSec(*patch.LCDIdleSleepS)
			}
			if patch.LCDHudEnabled != nil {
				s.lcd.SetEnabled(*patch.LCDHudEnabled)
			}
		}
		if s.cfgPath != "" {
			_ = s.cfg.Save(s.cfgPath)
		}
		writeJSON(w, http.StatusOK, map[string]any{"status": "saved"})
	default:
		http.Error(w, "GET or PUT required", http.StatusMethodNotAllowed)
	}
}

func (s *Server) archiveExport(filename string, data []byte) {
	dir := s.cfg.Snapshot().DataDir
	if dir == "" {
		return
	}
	_ = os.MkdirAll(dir, 0o755)
	_ = os.WriteFile(filepath.Join(dir, filename), data, 0o644)
}

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(v)
}

func withCORS(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Access-Control-Allow-Origin", "*")
		w.Header().Set("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS")
		w.Header().Set("Access-Control-Allow-Headers", "Content-Type, X-RayScout-Token")
		if r.Method == http.MethodOptions {
			w.WriteHeader(http.StatusNoContent)
			return
		}
		next.ServeHTTP(w, r)
	})
}
