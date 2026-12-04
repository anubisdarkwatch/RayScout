package notify

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"encoding/xml"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"strings"
	"sync"
	"time"

	"rayscout/internal/config"
	"rayscout/internal/model"
)

const defaultPushoverEndpoint = "https://api.pushover.net/1/messages.json"

// Dispatcher fans out filtered alerts and live OpenDroneID drones to
// ntfy (ntfy.sh / self-hosted), Pushover, ATAK/WinTAK CoT UDP, Discord, and Telegram.
type Dispatcher struct {
	mu               sync.Mutex
	httpClient       *http.Client
	pushoverEndpoint string
	lastPush         map[string]time.Time
}

func NewDispatcher() *Dispatcher {
	return &Dispatcher{
		httpClient:       &http.Client{Timeout: 8 * time.Second},
		pushoverEndpoint: defaultPushoverEndpoint,
		lastPush:         make(map[string]time.Time),
	}
}

// SetPushoverEndpoint overrides the Pushover API endpoint (primarily for unit tests).
func (d *Dispatcher) SetPushoverEndpoint(endpoint string) {
	d.mu.Lock()
	defer d.mu.Unlock()
	if strings.TrimSpace(endpoint) != "" {
		d.pushoverEndpoint = strings.TrimSpace(endpoint)
	}
}

// CategoryGroup maps an internal alert category to a user-facing notification toggle group.
func CategoryGroup(cat string) string {
	switch strings.ToLower(strings.TrimSpace(cat)) {
	case "rayhunter", "cell_anomaly":
		return "rayhunter"
	case "alpr", "surveillance", "signature":
		return "alpr"
	case "evil_twin", "pineapple", "deauth":
		return "wifi_attack"
	case "tracker", "co_moving":
		return "trackers"
	case "mesh_lora", "mesh_peer":
		return "mesh"
	case "remote_id":
		return "drones"
	case "watchlist":
		return "watchlist"
	case "low_battery":
		return "battery"
	default:
		return "alpr"
	}
}

func severityRank(sev model.Severity) int {
	switch strings.ToLower(string(sev)) {
	case "high":
		return 3
	case "warn":
		return 2
	case "info":
		return 1
	default:
		return 1
	}
}

// ShouldNotify reports whether an alert passes the user's configured minimum severity
// and category filter checkboxes.
func ShouldNotify(cfg config.Config, a model.Alert) bool {
	minSev := model.Severity(strings.ToLower(strings.TrimSpace(cfg.NotifyMinSeverity)))
	if minSev == "" {
		minSev = model.SeverityWarn
	}
	if severityRank(a.Severity) < severityRank(minSev) {
		return false
	}
	if len(cfg.NotifyCategories) == 0 {
		return true
	}
	group := CategoryGroup(a.Category)
	for _, enabled := range cfg.NotifyCategories {
		if strings.EqualFold(strings.TrimSpace(enabled), group) || strings.EqualFold(strings.TrimSpace(enabled), a.Category) {
			return true
		}
	}
	return false
}

func (d *Dispatcher) allowPush(cfg config.Config, a model.Alert) bool {
	cd := cfg.NotifyCooldownS
	if cd <= 0 {
		return true
	}
	key := strings.ToLower(a.Category) + "|" + strings.ToUpper(a.DeviceID) + "|" + a.Title
	now := time.Now().UTC()

	d.mu.Lock()
	defer d.mu.Unlock()
	if prev, ok := d.lastPush[key]; ok && now.Sub(prev) < time.Duration(cd)*time.Second {
		return false
	}
	if len(d.lastPush) > 512 {
		cutoff := now.Add(-time.Duration(cd) * time.Second)
		for k, ts := range d.lastPush {
			if ts.Before(cutoff) {
				delete(d.lastPush, k)
			}
		}
	}
	d.lastPush[key] = now
	return true
}

// SendAlert delivers an alert to all configured channels after applying
// severity/category filters and per-alert push cooldown.
func (d *Dispatcher) SendAlert(cfg config.Config, a model.Alert) {
	if !ShouldNotify(cfg, a) {
		return
	}
	if !d.allowPush(cfg, a) {
		return
	}
	if cfg.NtfyURL != "" {
		_ = d.SendNtfy(cfg, a)
	}
	if cfg.PushoverAppToken != "" && cfg.PushoverUserKey != "" {
		_ = d.SendPushover(cfg, a)
	}
	if cfg.ATAKHost != "" && a.GPS != nil && a.GPS.Valid {
		cot := BuildAlertCoT(a, cfg.DeviceName)
		_ = SendUDP(cfg.ATAKHost, cfg.ATAKPort, cot)
	}
	if cfg.DiscordWebhook != "" {
		_ = d.SendDiscord(cfg.DiscordWebhook, a)
	}
	if cfg.TelegramBotToken != "" && cfg.TelegramChatID != "" {
		_ = d.SendTelegram(cfg.TelegramBotToken, cfg.TelegramChatID, a)
	}
}

// SendNtfy pushes a rich notification to ntfy.sh or a self-hosted ntfy server,
// including optional Bearer/Basic auth, emoji tags, priority, and a clickable GPS map link.
func (d *Dispatcher) SendNtfy(cfg config.Config, a model.Alert) error {
	target := strings.TrimSpace(cfg.NtfyURL)
	if target == "" {
		return fmt.Errorf("ntfy_url not configured")
	}

	var body strings.Builder
	body.WriteString(a.Detail)
	if a.DeviceID != "" {
		body.WriteString("\nDevice: " + a.DeviceID)
	}
	if a.GPS != nil && a.GPS.Valid {
		fmt.Fprintf(&body, "\nGPS: %.5f, %.5f", a.GPS.Latitude, a.GPS.Longitude)
	}
	if cfg.DeviceName != "" {
		body.WriteString("\nHub: " + cfg.DeviceName)
	}

	req, err := http.NewRequest(http.MethodPost, target, strings.NewReader(body.String()))
	if err != nil {
		return err
	}

	title := fmt.Sprintf("RayScout [%s]: %s", strings.ToUpper(string(a.Severity)), a.Title)
	if cfg.DeviceName != "" {
		title = fmt.Sprintf("[%s] %s (%s)", strings.ToUpper(string(a.Severity)), a.Title, cfg.DeviceName)
	}
	req.Header.Set("Title", sanitizeHeader(title))
	req.Header.Set("Tags", ntfyTagsForAlert(a))
	switch a.Severity {
	case model.SeverityHigh:
		req.Header.Set("Priority", "urgent")
	case model.SeverityWarn:
		req.Header.Set("Priority", "high")
	default:
		req.Header.Set("Priority", "default")
	}
	if a.GPS != nil && a.GPS.Valid {
		req.Header.Set("Click", fmt.Sprintf("https://maps.google.com/?q=%.6f,%.6f", a.GPS.Latitude, a.GPS.Longitude))
	}
	if tok := strings.TrimSpace(cfg.NtfyToken); tok != "" {
		if strings.Contains(tok, ":") && !strings.HasPrefix(tok, "tk_") {
			req.Header.Set("Authorization", "Basic "+base64.StdEncoding.EncodeToString([]byte(tok)))
		} else {
			req.Header.Set("Authorization", "Bearer "+tok)
		}
	}

	resp, err := d.httpClient.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 300 {
		msg, _ := io.ReadAll(io.LimitReader(resp.Body, 256))
		return fmt.Errorf("ntfy HTTP %d: %s", resp.StatusCode, strings.TrimSpace(string(msg)))
	}
	return nil
}

// SendPushover pushes a notification via Pushover API (https://api.pushover.net/1/messages.json),
// supporting custom per-category sounds, Emergency DND-bypass priority, and clickable GPS map links.
func (d *Dispatcher) SendPushover(cfg config.Config, a model.Alert) error {
	appTok := strings.TrimSpace(cfg.PushoverAppToken)
	userKey := strings.TrimSpace(cfg.PushoverUserKey)
	if appTok == "" || userKey == "" {
		return fmt.Errorf("pushover_app_token and pushover_user_key required")
	}

	var msg strings.Builder
	msg.WriteString(a.Detail)
	if a.DeviceID != "" {
		msg.WriteString("\nDevice: " + a.DeviceID)
	}
	if a.GPS != nil && a.GPS.Valid {
		fmt.Fprintf(&msg, "\nGPS: %.5f, %.5f", a.GPS.Latitude, a.GPS.Longitude)
	}
	if cfg.DeviceName != "" {
		msg.WriteString("\nHub: " + cfg.DeviceName)
	}

	title := fmt.Sprintf("RayScout [%s]: %s", strings.ToUpper(string(a.Severity)), a.Title)
	if len(title) > 250 {
		title = title[:250]
	}

	form := url.Values{}
	form.Set("token", appTok)
	form.Set("user", userKey)
	form.Set("title", title)
	form.Set("message", msg.String())
	if dev := strings.TrimSpace(cfg.PushoverDevice); dev != "" {
		form.Set("device", dev)
	}

	// Priority mapping: HIGH can optionally escalate to Emergency (2) to break through DND/Silent.
	switch a.Severity {
	case model.SeverityHigh:
		if cfg.PushoverEmergency {
			form.Set("priority", "2")
			form.Set("retry", "60")
			form.Set("expire", "600")
		} else {
			form.Set("priority", "1")
		}
	case model.SeverityWarn:
		form.Set("priority", "0")
	default:
		form.Set("priority", "-1")
	}

	if sound := pushoverSoundForAlert(cfg, a); sound != "" {
		form.Set("sound", sound)
	}
	if a.GPS != nil && a.GPS.Valid {
		form.Set("url", fmt.Sprintf("https://maps.google.com/?q=%.6f,%.6f", a.GPS.Latitude, a.GPS.Longitude))
		form.Set("url_title", "Open GPS Location in Google Maps")
	}
	if !a.Timestamp.IsZero() {
		form.Set("timestamp", fmt.Sprintf("%d", a.Timestamp.Unix()))
	}

	d.mu.Lock()
	endpoint := d.pushoverEndpoint
	d.mu.Unlock()

	resp, err := d.httpClient.PostForm(endpoint, form)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 300 {
		body, _ := io.ReadAll(io.LimitReader(resp.Body, 256))
		return fmt.Errorf("pushover HTTP %d: %s", resp.StatusCode, strings.TrimSpace(string(body)))
	}
	return nil
}

func ntfyTagsForAlert(a model.Alert) string {
	switch CategoryGroup(a.Category) {
	case "rayhunter":
		return "rotating_light,satellite"
	case "alpr":
		return "camera,eyes"
	case "wifi_attack":
		return "warning,radio"
	case "trackers":
		return "mag,footsteps"
	case "mesh":
		return "satellite_antenna,link"
	case "drones":
		return "airplane,radar"
	case "watchlist":
		return "star,bell"
	case "battery":
		return "battery,zap"
	default:
		if a.Severity == model.SeverityHigh {
			return "rotating_light"
		}
		return "warning"
	}
}

func pushoverSoundForAlert(cfg config.Config, a model.Alert) string {
	if s := strings.TrimSpace(a.Sound); s != "" && !strings.EqualFold(s, "auto") {
		return s
	}
	if s := strings.TrimSpace(cfg.PushoverSound); s != "" && !strings.EqualFold(s, "auto") {
		return s
	}
	switch CategoryGroup(a.Category) {
	case "rayhunter":
		return "siren"
	case "alpr":
		return "alien"
	case "wifi_attack":
		return "bugle"
	case "trackers":
		return "persistent"
	case "mesh":
		return "intermission"
	case "drones":
		return "spacealarm"
	case "watchlist":
		return "cosmic"
	case "battery":
		return "falling"
	default:
		return "pushover"
	}
}

func sanitizeHeader(s string) string {
	s = strings.ReplaceAll(s, "\r", " ")
	s = strings.ReplaceAll(s, "\n", " ")
	return strings.TrimSpace(s)
}

// SendDroneCoT broadcasts an ASTM F3411 OpenDroneID drone (and operator if present) to ATAK.
func (d *Dispatcher) SendDroneCoT(cfg config.Config, obs model.Observation) {
	if cfg.ATAKHost == "" || obs.RemoteID == nil {
		return
	}
	ri := obs.RemoteID
	if ri.HasLocation {
		uid := "RAYSCOUT-DRONE-" + sanitizeUID(ri.BasicID)
		if ri.BasicID == "" {
			uid = "RAYSCOUT-DRONE-" + sanitizeUID(obs.ID)
		}
		callsign := "UAV " + ri.BasicID
		if ri.BasicID == "" {
			callsign = "UAV " + obs.ID
		}
		remarks := fmt.Sprintf("RayScout OpenDroneID | MAC=%s Speed=%.1fm/s Alt=%.1fm", obs.ID, ri.SpeedMS, ri.DroneAltM)
		cot := BuildCoTXML(uid, "a-u-A-M-H-Q", callsign, remarks, ri.DroneLat, ri.DroneLon, ri.DroneAltM, 2*time.Minute)
		_ = SendUDP(cfg.ATAKHost, cfg.ATAKPort, cot)
	}
	if ri.HasOperator {
		uid := "RAYSCOUT-PILOT-" + sanitizeUID(obs.ID)
		callsign := "PILOT " + obs.ID
		remarks := fmt.Sprintf("RayScout Drone Operator for %s (%s)", ri.BasicID, obs.ID)
		cot := BuildCoTXML(uid, "a-u-G-U-C", callsign, remarks, ri.OperatorLat, ri.OperatorLon, 0, 2*time.Minute)
		_ = SendUDP(cfg.ATAKHost, cfg.ATAKPort, cot)
	}
}

// BuildAlertCoT formats a RayScout Alert as standard ATAK Cursor-on-Target v2.0 XML.
func BuildAlertCoT(a model.Alert, deviceName string) []byte {
	cotType := "a-u-G"
	switch a.Category {
	case "rayhunter", "evil_twin", "pineapple", "deauth", "cell_anomaly":
		cotType = "a-h-G" // Hostile / Threat ground event
	case "alpr", "surveillance":
		cotType = "a-s-G-E-S" // Suspect Ground Equipment - Sensor / ALPR / Surveillance Camera
	case "mesh_lora", "mesh_peer":
		if a.Severity == model.SeverityHigh {
			cotType = "a-h-G"
		} else {
			cotType = "a-s-G"
		}
	case "tracker", "co_moving", "watchlist":
		cotType = "a-s-G" // Suspect ground event
	case "remote_id":
		cotType = "a-u-A-M-H-Q" // UAS / Drone
	}
	lat, lon, alt := 0.0, 0.0, 0.0
	if a.GPS != nil && a.GPS.Valid {
		lat, lon, alt = a.GPS.Latitude, a.GPS.Longitude, a.GPS.Altitude
	}
	uid := "RAYSCOUT-" + sanitizeUID(a.ID)
	callsign := fmt.Sprintf("RS:%s", a.Title)
	if len(callsign) > 36 {
		callsign = callsign[:36]
	}
	remarks := fmt.Sprintf("[%s] %s | %s (via %s)", strings.ToUpper(string(a.Severity)), a.Title, a.Detail, deviceName)
	return BuildCoTXML(uid, cotType, callsign, remarks, lat, lon, alt, 10*time.Minute)
}

// BuildCoTXML builds a clean CoT 2.0 XML event packet.
func BuildCoTXML(uid, cotType, callsign, remarks string, lat, lon, hae float64, staleAfter time.Duration) []byte {
	now := time.Now().UTC()
	stale := now.Add(staleAfter)
	ts := now.Format("2006-01-02T15:04:05.00Z")
	staleTS := stale.Format("2006-01-02T15:04:05.00Z")

	var b bytes.Buffer
	fmt.Fprintf(&b, `<?xml version="1.0" encoding="UTF-8"?>`+"\n")
	fmt.Fprintf(&b, `<event version="2.0" uid="%s" type="%s" how="m-g" time="%s" start="%s" stale="%s">`,
		xmlEsc(uid), xmlEsc(cotType), ts, ts, staleTS)
	fmt.Fprintf(&b, `<point lat="%.7f" lon="%.7f" hae="%.1f" ce="15.0" le="15.0"/>`, lat, lon, hae)
	fmt.Fprintf(&b, `<detail><contact callsign="%s"/><remarks>%s</remarks></detail></event>`,
		xmlEsc(callsign), xmlEsc(remarks))
	return b.Bytes()
}

// SendUDP writes a CoT XML datagram to host:port (works with both unicast and ATAK multicast 239.2.3.1:6969).
func SendUDP(host string, port int, payload []byte) error {
	if host == "" {
		return nil
	}
	if port <= 0 {
		port = 6969
	}
	addr := net.JoinHostPort(strings.TrimSpace(host), fmt.Sprintf("%d", port))
	conn, err := net.DialTimeout("udp", addr, 2*time.Second)
	if err != nil {
		return err
	}
	defer conn.Close()
	_, err = conn.Write(payload)
	return err
}

// SendDiscord posts a color-coded embed to a Discord webhook URL.
func (d *Dispatcher) SendDiscord(webhookURL string, a model.Alert) error {
	color := 3447003 // blue
	if a.Severity == model.SeverityWarn {
		color = 16098851 // amber
	} else if a.Severity == model.SeverityHigh {
		color = 15680580 // red
	}
	desc := a.Detail
	if a.GPS != nil && a.GPS.Valid {
		desc += fmt.Sprintf("\nLocation: https://maps.google.com/?q=%.6f,%.6f", a.GPS.Latitude, a.GPS.Longitude)
	}
	payload := map[string]any{
		"username": "RayScout RF Hub",
		"embeds": []map[string]any{
			{
				"title":       fmt.Sprintf("[%s] %s", strings.ToUpper(string(a.Severity)), a.Title),
				"description": desc,
				"color":       color,
				"timestamp":   a.Timestamp.UTC().Format(time.RFC3339),
			},
		},
	}
	raw, _ := json.Marshal(payload)
	resp, err := d.httpClient.Post(webhookURL, "application/json", bytes.NewReader(raw))
	if err != nil {
		return err
	}
	resp.Body.Close()
	if resp.StatusCode >= 300 {
		return fmt.Errorf("discord HTTP %d", resp.StatusCode)
	}
	return nil
}

// SendTelegram sends a formatted alert via Telegram Bot API.
func (d *Dispatcher) SendTelegram(botToken, chatID string, a model.Alert) error {
	text := fmt.Sprintf("RayScout [%s]: %s\n%s", strings.ToUpper(string(a.Severity)), a.Title, a.Detail)
	if a.GPS != nil && a.GPS.Valid {
		text += fmt.Sprintf("\nhttps://maps.google.com/?q=%.6f,%.6f", a.GPS.Latitude, a.GPS.Longitude)
	}
	body, _ := json.Marshal(map[string]string{
		"chat_id": chatID,
		"text":    text,
	})
	endpoint := fmt.Sprintf("https://api.telegram.org/bot%s/sendMessage", strings.TrimSpace(botToken))
	resp, err := d.httpClient.Post(endpoint, "application/json", bytes.NewReader(body))
	if err != nil {
		return err
	}
	resp.Body.Close()
	if resp.StatusCode >= 300 {
		return fmt.Errorf("telegram HTTP %d", resp.StatusCode)
	}
	return nil
}

func xmlEsc(s string) string {
	var b bytes.Buffer
	_ = xml.EscapeText(&b, []byte(s))
	return b.String()
}

func sanitizeUID(s string) string {
	s = strings.TrimSpace(s)
	if s == "" {
		return fmt.Sprintf("%d", time.Now().UnixNano())
	}
	var b strings.Builder
	for _, r := range s {
		if (r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9') || r == '-' || r == '_' {
			b.WriteRune(r)
		} else {
			b.WriteByte('_')
		}
	}
	return b.String()
}
