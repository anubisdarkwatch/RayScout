package lcd

import (
	"fmt"
	"strings"

	"rayscout/internal/model"
)

// ScreenID identifies one of the 4 Lopaka-designed Orbic LCD screens.
type ScreenID int

const (
	ScreenSplash ScreenID = 0 // Lopaka drawScreen_1: 116x116 RayScout Owl Logo
	ScreenStatus ScreenID = 1 // Lopaka drawScreen_2: Main Status (ALL CLEAR, W/B/C, ALR/BAT)
	ScreenAlerts ScreenID = 2 // Lopaka drawScreen_3: Active Alert Details
	ScreenNode   ScreenID = 3 // Lopaka drawScreen_4: Node / LTE / Mesh / GPS / QMDL
)

const ScreenCount = 4

// Name returns a human-friendly screen label for API/UI status.
func (id ScreenID) Name() string {
	switch id {
	case ScreenSplash:
		return "Owl Splash"
	case ScreenStatus:
		return "Status"
	case ScreenAlerts:
		return "Alerts"
	case ScreenNode:
		return "Node Info"
	default:
		return "Unknown"
	}
}

// Snapshot holds live RayScout + EFF Rayhunter telemetry needed to render any LCD screen.
type Snapshot struct {
	NodeName          string
	WiFi              int
	BLE               int
	Cell              int
	AlertsOpen        int
	MaxSeverity       model.Severity
	Alerts            []model.Alert
	AlertIndex        int
	BatteryPct        int // -1 if unknown
	BatteryPlugged    bool
	Carrier           string
	CellTech          string // LTE, 5G, 3G, GSM
	MeshPeers         int
	GPSValid          bool
	RayhunterOK       bool
	RayhunterWarnings int
	RayhunterHigh     int
	QMDLBytes         int64
	CoexistRayhunter  bool
}

// RenderScreen renders the requested Lopaka screen into c using live Snapshot data.
func RenderScreen(c *Canvas, screen ScreenID, s Snapshot) {
	switch screen {
	case ScreenSplash:
		renderSplash(c)
	case ScreenStatus:
		renderStatus(c, s)
	case ScreenAlerts:
		renderAlerts(c, s)
	case ScreenNode:
		renderNode(c, s)
	default:
		renderStatus(c, s)
	}
}

// drawTopBar renders a sleek 12px status bar in rows 0..11 when full-screen mode is used
// (or leaves rows 0..15 painted with a representative status preview for the Web UI while
// the hardware writer skips rows 0..15 in Rayhunter Coexist mode).
func drawTopBar(c *Canvas, s Snapshot) {
	barCol := ColGreen
	if s.MaxSeverity == model.SeverityHigh || s.RayhunterHigh > 0 {
		barCol = ColRed
	} else if s.MaxSeverity == model.SeverityWarn || s.RayhunterWarnings > 0 {
		barCol = ColAmber
	}
	if s.CoexistRayhunter {
		// Hardware writer seeks to row 16 so EFF Rayhunter's own native strip stays untouched.
		// In the in-memory frame (used for Web UI preview), render a subtle matching strip.
		c.FillRect(0, 0, Width, 12, barCol)
		c.FillRect(0, 12, Width, 4, ColBlack)
		return
	}
	c.FillRect(0, 0, Width, 10, barCol)
	c.FillRect(0, 10, Width, 6, ColBlack)
}

func drawPageDots(c *Canvas, active ScreenID) {
	// 3 subtle page dots for operational screens (Status, Alerts, Node) at y=119.
	dotW := 10
	gap := 6
	totalW := 3*dotW + 2*gap
	startX := (Width - totalW) / 2
	for i := 0; i < 3; i++ {
		col := ColDim
		if ScreenID(i+1) == active {
			col = ColCyan
		}
		c.FillRect(startX+i*(dotW+gap), 119, dotW, 2, col)
	}
}

// renderSplash implements Lopaka drawScreen_1:
// 116x116 RayScout Owl Logo centered at (6, 0) on pure black.
func renderSplash(c *Canvas) {
	c.Fill(ColBlack)
	px, w, h := loadOwlLogo()
	if len(px) > 0 {
		c.DrawRGB565Bitmap(6, 0, w, h, px)
		return
	}
	// Fallback if image decode ever fails.
	c.DrawStringCentered("RAYSCOUT", 52, ColCyan, 2)
}

// renderStatus implements Lopaka drawScreen_2:
//
//	y=21: ALL CLEAR (0x0761 green; shifts to amber WARN ALERT / red HIGH ALERT)
//	y=50: W:142  B:38  C:6 (0x05FA cyan)
//	y=78: ALR:0   BAT:84% (0x05FA cyan)
func renderStatus(c *Canvas, s Snapshot) {
	c.Fill(ColBlack)
	drawTopBar(c, s)

	headline := "ALL CLEAR"
	headCol := ColGreen
	if s.MaxSeverity == model.SeverityHigh || s.RayhunterHigh > 0 {
		headline = "HIGH ALERT"
		headCol = ColRed
	} else if s.MaxSeverity == model.SeverityWarn || s.RayhunterWarnings > 0 {
		headline = "WARN ALERT"
		headCol = ColAmber
	}
	c.DrawStringCentered(headline, 21, headCol, 1)

	countsLine := fmt.Sprintf("W:%d  B:%d  C:%d", s.WiFi, s.BLE, s.Cell)
	if len(countsLine) > 19 {
		countsLine = fmt.Sprintf("W:%d B:%d C:%d", s.WiFi, s.BLE, s.Cell)
	}
	c.DrawStringCentered(countsLine, 50, ColCyan, 1)

	alrBatt := fmt.Sprintf("ALR:%d   BAT:%s", s.AlertsOpen, formatBattery(s.BatteryPct, s.BatteryPlugged))
	if len(alrBatt) > 19 {
		alrBatt = fmt.Sprintf("ALR:%d  BAT:%s", s.AlertsOpen, formatBattery(s.BatteryPct, s.BatteryPlugged))
	}
	if len(alrBatt) > 19 {
		alrBatt = fmt.Sprintf("ALR:%d BAT:%s", s.AlertsOpen, formatBattery(s.BatteryPct, s.BatteryPlugged))
	}
	c.DrawStringCentered(alrBatt, 78, ColCyan, 1)

	drawPageDots(c, ScreenStatus)
}

// renderAlerts implements Lopaka drawScreen_3:
//
//	y=36: HIGH ALERT (red/amber/cyan depending on severity)
//	y=58: Fake Cell Detected (alert title in 0x05FA cyan)
//	y=81: 12:44  #1 of 3 (timestamp + alert index in 0x05FA cyan)
func renderAlerts(c *Canvas, s Snapshot) {
	c.Fill(ColBlack)
	drawTopBar(c, s)

	list := selectDisplayAlerts(s.Alerts)
	if len(list) == 0 {
		c.DrawStringCentered("NO ALERTS", 36, ColGreen, 1)
		c.DrawStringCentered("Spectrum Clear", 58, ColCyan, 1)
		c.DrawStringCentered("Passive Watch Active", 81, ColDim, 1)
		drawPageDots(c, ScreenAlerts)
		return
	}

	idx := s.AlertIndex
	if idx < 0 {
		idx = 0
	}
	idx = idx % len(list)
	al := list[idx]

	sevText := "INFO ALERT"
	sevCol := ColCyan
	switch al.Severity {
	case model.SeverityHigh:
		sevText = "HIGH ALERT"
		sevCol = ColRed
	case model.SeverityWarn:
		sevText = "WARN ALERT"
		sevCol = ColAmber
	}
	c.DrawStringCentered(sevText, 36, sevCol, 1)

	title := cleanASCII(al.Title)
	if title == "" {
		title = strings.ToUpper(cleanASCII(al.Category))
	}
	if title == "" {
		title = "RF Anomaly"
	}
	line1, line2 := wrapTwoLines(title, 19)
	if line2 == "" {
		c.DrawStringCentered(line1, 58, ColCyan, 1)
	} else {
		c.DrawStringCentered(line1, 53, ColCyan, 1)
		c.DrawStringCentered(line2, 64, ColCyan, 1)
	}

	ts := "--:--"
	if !al.Timestamp.IsZero() {
		ts = al.Timestamp.Local().Format("15:04")
	}
	meta := fmt.Sprintf("%s  #%d of %d", ts, idx+1, len(list))
	c.DrawStringCentered(meta, 81, ColCyan, 1)

	drawPageDots(c, ScreenAlerts)
}

// renderNode implements Lopaka drawScreen_4:
//
//	y=18: RayScout-Orbic4 (node name)
//	y=37: LTE: HOLOGRAM   (tech + carrier)
//	y=58: MESH:2  GPS:FIX (mesh peers + GPS state)
//	y=83: BAT:84%  QMDL:12M (battery + QMDL capture size)
func renderNode(c *Canvas, s Snapshot) {
	c.Fill(ColBlack)
	drawTopBar(c, s)

	name := cleanASCII(strings.TrimSpace(s.NodeName))
	if name == "" {
		name = "RayScout-Orbic"
	}
	// Shorten default long suffix gracefully to keep clean bezel margins on 128px.
	if len(name) > 19 {
		name = strings.Replace(name, "-RC400L", "", 1)
	}
	c.DrawStringCentered(name, 18, ColCyan, 1)

	tech := cleanASCII(strings.ToUpper(strings.TrimSpace(s.CellTech)))
	if tech == "" {
		tech = "LTE"
	}
	carrier := formatCarrierShort(s.Carrier, s.RayhunterOK, 19-len(tech)-2)
	c.DrawStringCentered(fmt.Sprintf("%s: %s", tech, carrier), 37, ColCyan, 1)

	gpsStr := "NO"
	if s.GPSValid {
		gpsStr = "FIX"
	}
	c.DrawStringCentered(fmt.Sprintf("MESH:%d  GPS:%s", s.MeshPeers, gpsStr), 58, ColCyan, 1)

	battQmdl := fmt.Sprintf("BAT:%s  QMDL:%s", formatBattery(s.BatteryPct, s.BatteryPlugged), formatBytesShort(s.QMDLBytes))
	if len(battQmdl) > 19 {
		battQmdl = fmt.Sprintf("BAT:%s QMDL:%s", formatBattery(s.BatteryPct, s.BatteryPlugged), formatBytesShort(s.QMDLBytes))
	}
	c.DrawStringCentered(battQmdl, 83, ColCyan, 1)

	drawPageDots(c, ScreenNode)
}

func selectDisplayAlerts(all []model.Alert) []model.Alert {
	if len(all) == 0 {
		return nil
	}
	// Prefer unacknowledged alerts first so open threats always take priority.
	open := make([]model.Alert, 0, len(all))
	for _, a := range all {
		if !a.Acked {
			open = append(open, a)
		}
	}
	if len(open) > 0 {
		return open
	}
	return all
}

func formatBattery(pct int, plugged bool) string {
	if pct < 0 {
		return "--"
	}
	if plugged {
		return fmt.Sprintf("%d%%+", pct)
	}
	return fmt.Sprintf("%d%%", pct)
}

func formatBytesShort(b int64) string {
	if b <= 0 {
		return "0K"
	}
	if b >= 1024*1024*1024 {
		return fmt.Sprintf("%.1fG", float64(b)/(1024*1024*1024))
	}
	if b >= 1024*1024 {
		return fmt.Sprintf("%dM", b/(1024*1024))
	}
	if b >= 1024 {
		return fmt.Sprintf("%dK", b/1024)
	}
	return fmt.Sprintf("%dB", b)
}

func cleanASCII(s string) string {
	var b strings.Builder
	b.Grow(len(s))
	for i := 0; i < len(s); i++ {
		ch := s[i]
		if ch >= 0x20 && ch <= 0x7E {
			b.WriteByte(ch)
		} else if ch == '\t' || ch == '\n' {
			b.WriteByte(' ')
		}
	}
	return strings.TrimSpace(b.String())
}

// wrapTwoLines splits text cleanly at a word boundary into at most 2 lines of maxChars each.
func wrapTwoLines(s string, maxChars int) (string, string) {
	s = strings.Join(strings.Fields(s), " ")
	if len(s) <= maxChars {
		return s, ""
	}
	cut := strings.LastIndex(s[:maxChars+1], " ")
	if cut <= 3 {
		cut = maxChars
	}
	l1 := strings.TrimSpace(s[:cut])
	l2 := strings.TrimSpace(s[cut:])
	if len(l2) > maxChars {
		l2 = strings.TrimSpace(l2[:maxChars-1]) + "."
	}
	return l1, l2
}

// formatCarrierShort trims verbose carrier names ("VERIZON WIRELESS HOLOGRAM" -> "VZW/HOLOGRAM")
// so they fit comfortably with bezel margin on the 128px screen.
func formatCarrierShort(raw string, rayhunterOK bool, maxLen int) string {
	c := strings.Join(strings.Fields(cleanASCII(strings.ToUpper(raw))), " ")
	if c == "" {
		if rayhunterOK {
			return "MONITORING"
		}
		return "SEARCHING"
	}
	if maxLen < 6 {
		maxLen = 14
	}
	if len(c) <= maxLen {
		return c
	}
	for _, drop := range []string{" WIRELESS", " COMMUNICATIONS", " MOBILITY", " NETWORKS", " TELECOM", " USA", " INC", " LLC"} {
		c = strings.ReplaceAll(c, drop, "")
	}
	c = strings.Join(strings.Fields(c), " ")
	if len(c) <= maxLen {
		return c
	}
	if strings.Contains(c, "VERIZON ") {
		c = strings.Replace(c, "VERIZON ", "VZW/", 1)
	}
	if len(c) <= maxLen {
		return c
	}
	return strings.TrimSpace(c[:maxLen-1]) + "."
}
