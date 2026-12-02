package notify

import (
	"bytes"
	"encoding/json"
	"encoding/xml"
	"fmt"
	"net"
	"net/http"
	"strings"
	"time"

	"rayscout/internal/config"
	"rayscout/internal/model"
)

// Dispatcher fans out high/warn alerts and live OpenDroneID drones to
// ATAK/WinTAK (Cursor-on-Target UDP XML), Discord, and Telegram.
type Dispatcher struct {
	httpClient *http.Client
}

func NewDispatcher() *Dispatcher {
	return &Dispatcher{
		httpClient: &http.Client{Timeout: 8 * time.Second},
	}
}

// SendAlert delivers an alert to all configured channels (ATAK, Discord, Telegram).
func (d *Dispatcher) SendAlert(cfg config.Config, a model.Alert) {
	if a.Severity != model.SeverityHigh && a.Severity != model.SeverityWarn {
		return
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
	case "tracker", "co_moving":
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
