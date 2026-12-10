package lcd

import (
	"fmt"
	"strings"

	"rayscout/internal/model"
)

// ScreenID identifies one of the 4 Orbic RC400L LCD HUD screens.
type ScreenID int

const (
	ScreenSplash ScreenID = 0 // Screen 1: 116x116 RayScout Owl Logo + tactical corner frame
	ScreenStatus ScreenID = 1 // Screen 2: Tactical Status Banner + Wi-Fi/BLE/Cell tiles + ALR/BAT bar
	ScreenAlerts ScreenID = 2 // Screen 3: Active Alert Detail Card (auto-pops on HIGH alert)
	ScreenNode   ScreenID = 3 // Screen 4: Node / LTE Carrier / Mesh / GPS / Battery / QMDL
	ScreenWiFi   ScreenID = 4 // Screen 5: Orbic Wi-Fi SSID, Password / Admin & Dashboard IP
)

const ScreenCount = 5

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
	case ScreenWiFi:
		return "Wi-Fi & Access"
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
	HotspotSSID       string
	HotspotPass       string
	HidePassword      bool
	Toast             string
	CoexistRayhunter  bool
}

// RenderScreen renders the requested Orbic tactical screen into c using live Snapshot data.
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
	case ScreenWiFi:
		renderWiFi(c, s)
	default:
		renderStatus(c, s)
	}
	if s.Toast != "" && screen != ScreenSplash {
		c.DrawCard(10, 92, 108, 20, ColGreenDark, ColGreen)
		c.DrawStringCenteredIn(s.Toast, 10, 98, 108, ColWhite, 1)
	}
}

// drawTopBar renders a sleek status strip in rows 0..11 when full-screen mode is active,
// or a representative thin strip in the in-memory Web UI preview while the Linux hardware
// writer preserves rows 0..15 untouched for EFF Rayhunter's own native green/red bar.
func drawTopBar(c *Canvas, s Snapshot) {
	barCol := ColGreen
	if s.MaxSeverity == model.SeverityHigh || s.RayhunterHigh > 0 {
		barCol = ColRed
	} else if s.MaxSeverity == model.SeverityWarn || s.RayhunterWarnings > 0 {
		barCol = ColAmber
	}
	if s.CoexistRayhunter {
		// In Web UI preview, show a thin top bar mimicking EFF Rayhunter's live indicator.
		c.FillRect(0, 0, Width, 4, barCol)
		c.FillRect(0, 4, Width, RayhunterStripHeight-4, ColBlack)
		return
	}
	c.FillRect(0, 0, Width, 12, ColCard)
	c.FillRect(0, 0, Width, 2, barCol)
	c.DrawString("RAYSCOUT", 5, 4, ColCyan, 1)
	rhTag := "RH:OK"
	rhCol := ColGreen
	if !s.RayhunterOK {
		rhTag = "RH:--"
		rhCol = ColDim
	} else if s.RayhunterHigh > 0 {
		rhTag = "RH:HI"
		rhCol = ColRed
	} else if s.RayhunterWarnings > 0 {
		rhTag = "RH:WN"
		rhCol = ColAmber
	}
	c.DrawString(rhTag, Width-MeasureString(rhTag, 1)-5, 4, rhCol, 1)
	c.DrawHLine(0, 13, Width, ColBorder)
}

func drawPageDots(c *Canvas, active ScreenID) {
	// 5 sleek bottom page bars (Status, Alerts, Node, Wi-Fi, Owl) centered at y=120.
	order := []ScreenID{ScreenStatus, ScreenAlerts, ScreenNode, ScreenWiFi, ScreenSplash}
	dotW := 10
	gap := 4
	totalW := len(order)*dotW + (len(order)-1)*gap
	startX := (Width - totalW) / 2
	for i, sc := range order {
		col := ColDim
		h := 2
		y := 121
		if sc == active {
			col = ColCyan
			h = 3
			y = 120
		}
		c.FillRect(startX+i*(dotW+gap), y, dotW, h, col)
	}
}

// drawKeyIcon draws a tiny 9x7 pixel key glyph.
func drawKeyIcon(c *Canvas, x, y int, col uint16) {
	c.DrawRect(x, y+1, 4, 5, col)
	c.DrawHLine(x+4, y+3, 5, col)
	c.SetPixel(x+6, y+4, col)
	c.SetPixel(x+8, y+4, col)
	c.SetPixel(x+8, y+5, col)
}

// drawBatteryIcon draws a crisp 15x9 pixel battery gauge with color-coded fill bar.
func drawBatteryIcon(c *Canvas, x, y, pct int, plugged bool) {
	bodyW := 13
	bodyH := 9
	borderCol := ColCyan
	fillCol := ColGreen
	if pct >= 0 && pct <= 20 {
		fillCol = ColRed
		borderCol = ColRedBright
	} else if pct >= 0 && pct <= 40 {
		fillCol = ColAmber
	}
	// Outer battery shell + right terminal nub
	c.DrawRect(x, y, bodyW, bodyH, borderCol)
	c.FillRect(x+bodyW, y+2, 2, bodyH-4, borderCol)

	if pct > 0 {
		clamped := pct
		if clamped > 100 {
			clamped = 100
		}
		fillW := (clamped*(bodyW-4) + 50) / 100
		if fillW < 1 {
			fillW = 1
		}
		if fillW > bodyW-4 {
			fillW = bodyW - 4
		}
		c.FillRect(x+2, y+2, fillW, bodyH-4, fillCol)
	}
	if plugged {
		// Tiny white bolt dot in center when charging on USB
		c.SetPixel(x+6, y+3, ColWhite)
		c.SetPixel(x+5, y+4, ColWhite)
		c.SetPixel(x+6, y+4, ColWhite)
		c.SetPixel(x+7, y+4, ColWhite)
		c.SetPixel(x+6, y+5, ColWhite)
	}
}

// drawShieldIcon draws a tiny 7x7 checkmark/shield glyph.
func drawShieldIcon(c *Canvas, x, y int, col uint16) {
	c.DrawHLine(x+1, y, 5, col)
	c.DrawVLine(x, y+1, 3, col)
	c.DrawVLine(x+6, y+1, 3, col)
	c.SetPixel(x+1, y+4, col)
	c.SetPixel(x+5, y+4, col)
	c.SetPixel(x+2, y+5, col)
	c.SetPixel(x+4, y+5, col)
	c.SetPixel(x+3, y+6, col)
	// Tiny checkmark inside
	c.SetPixel(x+2, y+3, ColWhite)
	c.SetPixel(x+3, y+4, ColWhite)
	c.SetPixel(x+4, y+2, ColWhite)
}

// drawWarnIcon draws a tiny 7x7 warning triangle with '!'.
func drawWarnIcon(c *Canvas, x, y int, col uint16) {
	c.SetPixel(x+3, y, col)
	c.SetPixel(x+2, y+1, col)
	c.SetPixel(x+4, y+1, col)
	c.SetPixel(x+1, y+2, col)
	c.SetPixel(x+5, y+2, col)
	c.SetPixel(x+1, y+3, col)
	c.SetPixel(x+5, y+3, col)
	c.SetPixel(x, y+4, col)
	c.SetPixel(x+6, y+4, col)
	c.SetPixel(x, y+5, col)
	c.SetPixel(x+6, y+5, col)
	c.DrawHLine(x, y+6, 7, col)
	// Exclamation point
	c.DrawVLine(x+3, y+2, 2, ColWhite)
	c.SetPixel(x+3, y+5, ColWhite)
}

// drawSignalBars draws 4 ascending cellular signal bars (11x8).
func drawSignalBars(c *Canvas, x, y int, active bool) {
	col := ColCyan
	if !active {
		col = ColDim
	}
	c.FillRect(x, y+6, 2, 2, col)
	c.FillRect(x+3, y+4, 2, 4, col)
	c.FillRect(x+6, y+2, 2, 6, col)
	c.FillRect(x+9, y, 2, 8, col)
}

// renderSplash renders Screen 1: the 116x116 RayScout Owl Logo framed by crisp cyan HUD brackets.
func renderSplash(c *Canvas) {
	c.Fill(ColBlack)
	px, w, h := loadOwlLogo()
	if len(px) > 0 {
		c.DrawRGB565Bitmap(6, 4, w, h, px)
	} else {
		c.DrawStringCentered("RAYSCOUT", 54, ColCyan, 2)
	}
	// Subtle tactical L-brackets in the 4 corners of the 128x128 display.
	const b = 10
	c.DrawHLine(2, 2, b, ColCyan)
	c.DrawVLine(2, 2, b, ColCyan)
	c.DrawHLine(Width-2-b, 2, b, ColCyan)
	c.DrawVLine(Width-3, 2, b, ColCyan)
	c.DrawHLine(2, Height-3, b, ColCyan)
	c.DrawVLine(2, Height-2-b, b, ColCyan)
	c.DrawHLine(Width-2-b, Height-3, b, ColCyan)
	c.DrawVLine(Width-3, Height-2-b, b, ColCyan)
}

// renderStatus renders Screen 2:
//
//	[y=17..35]  Status banner pill (ALL CLEAR / WARN ALERT / HIGH ALERT + icon)
//	[y=40..75]  3 side-by-side metric tiles (WIFI / BLE / CELL)
//	[y=81..111] Bottom telemetry bar (ALR badge + Battery gauge %)
//	[y=120]     Page indicator bars
func renderStatus(c *Canvas, s Snapshot) {
	c.Fill(ColBlack)
	drawTopBar(c, s)

	// 1. Top Threat Status Pill
	headline := "ALL CLEAR"
	headCol := ColGreen
	pillFill := ColGreenDark
	pillBorder := ColGreen
	isThreat := false
	if s.MaxSeverity == model.SeverityHigh || s.RayhunterHigh > 0 {
		headline = "HIGH ALERT"
		headCol = ColRedBright
		pillFill = ColRedDark
		pillBorder = ColRed
		isThreat = true
	} else if s.MaxSeverity == model.SeverityWarn || s.RayhunterWarnings > 0 {
		headline = "WARN ALERT"
		headCol = ColAmber
		pillFill = ColAmberDark
		pillBorder = ColAmber
		isThreat = true
	}
	c.DrawCard(5, 17, 118, 19, pillFill, pillBorder)
	tw := MeasureString(headline, 1)
	totalW := 10 + tw
	startX := 5 + (118-totalW)/2
	if isThreat {
		drawWarnIcon(c, startX, 23, pillBorder)
	} else {
		drawShieldIcon(c, startX, 23, pillBorder)
	}
	c.DrawString(headline, startX+10, 23, headCol, 1)

	// 2. Three Tactical Metric Tiles: WIFI | BLE | CELL
	tiles := []struct {
		label string
		val   string
		col   uint16
	}{
		{"WIFI", formatCompactCount(s.WiFi), ColCyan},
		{"BLE", formatCompactCount(s.BLE), ColSky},
		{"CELL", formatCompactCount(s.Cell), ColGreen},
	}
	tileW := 36
	tileGap := 5
	tileX0 := 5
	for i, t := range tiles {
		tx := tileX0 + i*(tileW+tileGap)
		c.DrawCard(tx, 41, tileW, 35, ColCard, ColBorder)
		// Colored 2px top accent bar inside each tile
		c.FillRect(tx+2, 42, tileW-4, 2, t.col)
		c.DrawStringCenteredIn(t.label, tx, 48, tileW, t.col, 1)
		c.DrawStringCenteredIn(t.val, tx, 61, tileW, ColWhite, 1)
	}

	// 3. Bottom Bar: Alerts + Battery Gauge
	c.DrawCard(5, 82, 118, 30, ColCard, ColBorder)
	c.DrawVLine(58, 86, 22, ColBorder)

	// Left half: Open Alerts
	c.DrawStringCenteredIn("ALERTS", 7, 86, 49, ColDim, 1)
	alrCol := ColGreen
	if s.AlertsOpen > 0 {
		alrCol = ColAmber
		if s.MaxSeverity == model.SeverityHigh || s.RayhunterHigh > 0 {
			alrCol = ColRedBright
		}
	}
	c.DrawStringCenteredIn(fmt.Sprintf("%d", s.AlertsOpen), 7, 98, 49, alrCol, 1)

	// Right half: Battery Icon + %
	c.DrawStringCenteredIn("BATTERY", 60, 86, 61, ColDim, 1)
	battTxt := formatBatteryPlain(s.BatteryPct)
	bw := 18 + MeasureString(battTxt, 1)
	bx := 60 + (61-bw)/2
	drawBatteryIcon(c, bx, 97, s.BatteryPct, s.BatteryPlugged)
	c.DrawString(battTxt, bx+18, 98, ColWhite, 1)

	drawPageDots(c, ScreenStatus)
}

// renderAlerts renders Screen 3:
//
//	[y=17..35]  Severity Banner Pill (HIGH ALERT / WARN ALERT / NO ALERTS)
//	[y=41..86]  Main Alert Card (Category tag + 2-line wrapped title)
//	[y=91..111] Footer Pill (Timestamp + #1 / N counter)
func renderAlerts(c *Canvas, s Snapshot) {
	c.Fill(ColBlack)
	drawTopBar(c, s)

	list := selectDisplayAlerts(s.Alerts)
	if len(list) == 0 {
		c.DrawCard(5, 17, 118, 19, ColGreenDark, ColGreen)
		tw := MeasureString("NO ALERTS", 1)
		sx := 5 + (118-(10+tw))/2
		drawShieldIcon(c, sx, 23, ColGreen)
		c.DrawString("NO ALERTS", sx+10, 23, ColGreen, 1)

		c.DrawCard(5, 42, 118, 44, ColCard, ColBorder)
		c.DrawStringCenteredIn("Spectrum Clear", 5, 53, 118, ColWhite, 1)
		c.DrawStringCenteredIn("Passive Watch Active", 5, 67, 118, ColCyan, 1)

		c.DrawCard(5, 92, 118, 20, ColCardAlt, ColBorder)
		rhLine := "Rayhunter: Active"
		if !s.RayhunterOK {
			rhLine = "Rayhunter: Standby"
		}
		c.DrawStringCenteredIn(rhLine, 5, 98, 118, ColDim, 1)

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
	pillFill := ColCyanDark
	pillBorder := ColCyan
	switch al.Severity {
	case model.SeverityHigh:
		sevText = "HIGH ALERT"
		sevCol = ColRedBright
		pillFill = ColRedDark
		pillBorder = ColRed
	case model.SeverityWarn:
		sevText = "WARN ALERT"
		sevCol = ColAmber
		pillFill = ColAmberDark
		pillBorder = ColAmber
	}

	// 1. Severity Header Banner
	c.DrawCard(5, 17, 118, 19, pillFill, pillBorder)
	tw := MeasureString(sevText, 1)
	sx := 5 + (118-(10+tw))/2
	drawWarnIcon(c, sx, 23, pillBorder)
	c.DrawString(sevText, sx+10, 23, sevCol, 1)

	// 2. Main Alert Detail Card
	c.DrawCard(5, 41, 118, 46, ColCard, pillBorder)
	cat := strings.ToUpper(strings.ReplaceAll(cleanASCII(al.Category), "_", " "))
	if cat == "" {
		cat = "RF ALERT"
	}
	c.DrawStringCenteredIn(cat, 5, 46, 118, ColCyan, 1)
	c.DrawHLine(14, 56, 100, ColBorder)

	title := cleanASCII(al.Title)
	if title == "" {
		title = "RF Anomaly Detected"
	}
	line1, line2 := wrapTwoLines(title, 18)
	if line2 == "" {
		c.DrawStringCenteredIn(line1, 5, 67, 118, ColWhite, 1)
	} else {
		c.DrawStringCenteredIn(line1, 5, 61, 118, ColWhite, 1)
		c.DrawStringCenteredIn(line2, 5, 73, 118, ColWhite, 1)
	}

	// 3. Footer Meta Pill (Time + HOLD:ACK cue + Alert Counter)
	c.DrawCard(5, 92, 118, 20, ColCardAlt, ColBorder)
	ts := "--:--"
	if !al.Timestamp.IsZero() {
		ts = al.Timestamp.Local().Format("15:04")
	}
	cntStr := fmt.Sprintf("%d/%d", idx+1, len(list))
	c.DrawString(ts, 9, 98, ColCyan, 1)
	cue := "HOLD:ACK"
	cueX := 43
	if len(cntStr) > 3 {
		cue = "H:ACK"
		cueX = 46
	}
	c.DrawString(cue, cueX, 98, ColDim, 1)
	c.DrawString(cntStr, 119-MeasureString(cntStr, 1), 98, ColWhite, 1)

	drawPageDots(c, ScreenAlerts)
}

// renderNode renders Screen 4:
//
//	[y=17..33]  Node Name Banner Pill
//	[y=37..57]  Cellular Tech + Carrier Card (with 4-bar signal icon)
//	[y=62..85]  Split Cards: MESH peers | GPS fix
//	[y=90..112] Bottom Card: Battery Gauge + QMDL Capture Size
func renderNode(c *Canvas, s Snapshot) {
	c.Fill(ColBlack)
	drawTopBar(c, s)

	// 1. Node Name Banner
	name := cleanASCII(strings.TrimSpace(s.NodeName))
	if name == "" {
		name = "RayScout-Orbic"
	}
	if len(name) > 18 {
		name = strings.Replace(name, "-RC400L", "", 1)
	}
	c.DrawCard(5, 17, 118, 17, ColCyanDark, ColCyan)
	c.DrawStringCenteredIn(name, 5, 22, 118, ColWhite, 1)

	// 2. Cellular Carrier Card
	tech := cleanASCII(strings.ToUpper(strings.TrimSpace(s.CellTech)))
	if tech == "" {
		tech = "LTE"
	}
	hasCell := strings.TrimSpace(s.Carrier) != "" || s.Cell > 0
	carrier := formatCarrierShort(s.Carrier, s.RayhunterOK, 12)
	c.DrawCard(5, 38, 118, 20, ColCard, ColBorder)
	drawSignalBars(c, 9, 44, hasCell)
	c.DrawString(tech+":", 23, 45, ColCyan, 1)
	c.DrawString(carrier, 23+MeasureString(tech+":", 1)+2, 45, ColWhite, 1)

	// 3. Split Row: MESH | GPS
	c.DrawCard(5, 62, 57, 24, ColCard, ColBorder)
	c.DrawStringCenteredIn("MESH", 5, 65, 57, ColDim, 1)
	meshCol := ColWhite
	if s.MeshPeers > 0 {
		meshCol = ColGreen
	}
	c.DrawStringCenteredIn(fmt.Sprintf("%d", s.MeshPeers), 5, 75, 57, meshCol, 1)

	c.DrawCard(66, 62, 57, 24, ColCard, ColBorder)
	c.DrawStringCenteredIn("GPS", 66, 65, 57, ColDim, 1)
	gpsStr := "NO"
	gpsCol := ColDim
	if s.GPSValid {
		gpsStr = "FIX"
		gpsCol = ColGreen
	}
	c.DrawStringCenteredIn(gpsStr, 66, 75, 57, gpsCol, 1)

	// 4. Bottom Row: Battery + QMDL Size
	c.DrawCard(5, 90, 118, 22, ColCardAlt, ColBorder)
	c.DrawVLine(64, 93, 16, ColBorder)

	// Left: Battery icon + %
	battTxt := formatBatteryPlain(s.BatteryPct)
	bw := 17 + MeasureString(battTxt, 1)
	bx := 6 + (57-bw)/2
	drawBatteryIcon(c, bx, 96, s.BatteryPct, s.BatteryPlugged)
	c.DrawString(battTxt, bx+17, 97, ColWhite, 1)

	// Right: QMDL size
	qmdlStr := "Q:" + formatBytesShort(s.QMDLBytes)
	c.DrawStringCenteredIn(qmdlStr, 66, 97, 56, ColCyan, 1)

	drawPageDots(c, ScreenNode)
}

// renderWiFi renders Screen 5:
//
//	[y=17..33]  WIFI & ACCESS Header Pill (with key icon)
//	[y=37..61]  SSID Card
//	[y=65..89]  PASS / ADMIN Card (respects HidePassword privacy mode)
//	[y=93..112] Dashboard URL bar (192.168.1.1:8090)
func renderWiFi(c *Canvas, s Snapshot) {
	c.Fill(ColBlack)
	drawTopBar(c, s)

	// 1. Header Pill
	c.DrawCard(5, 17, 118, 17, ColCyanDark, ColCyan)
	hdr := "WIFI & ACCESS"
	tw := MeasureString(hdr, 1)
	sx := 5 + (118-(12+tw))/2
	drawKeyIcon(c, sx, 22, ColCyan)
	c.DrawString(hdr, sx+12, 22, ColWhite, 1)

	// 2. SSID Card
	c.DrawCard(5, 38, 118, 23, ColCard, ColBorder)
	c.DrawStringCenteredIn("WIFI SSID", 5, 41, 118, ColDim, 1)
	ssid := cleanASCII(strings.TrimSpace(s.HotspotSSID))
	if ssid == "" {
		ssid = "(Unavailable)"
	}
	c.DrawStringCenteredIn(ssid, 5, 51, 118, ColWhite, 1)

	// 3. Password / Admin Card
	c.DrawCard(5, 65, 118, 24, ColCard, ColBorder)
	c.DrawStringCenteredIn("PASS / ADMIN", 5, 68, 118, ColCyan, 1)
	if s.HidePassword {
		c.DrawStringCenteredIn("******** (HIDDEN)", 5, 78, 118, ColAmber, 1)
	} else {
		pw := cleanASCII(strings.TrimSpace(s.HotspotPass))
		if pw == "" {
			pw = "(Check Web UI)"
		}
		c.DrawStringCenteredIn(pw, 5, 78, 118, ColGreen, 1)
	}

	// 4. Dashboard IP Footer
	c.DrawCard(5, 93, 118, 19, ColCardAlt, ColBorder)
	c.DrawStringCenteredIn("192.168.1.1:8090", 5, 99, 118, ColCyan, 1)

	drawPageDots(c, ScreenWiFi)
}

func selectDisplayAlerts(all []model.Alert) []model.Alert {
	if len(all) == 0 {
		return nil
	}
	open := make([]model.Alert, 0, len(all))
	for _, a := range all {
		if !a.Acked {
			open = append(open, a)
		}
	}
	return open
}

func formatCompactCount(n int) string {
	if n >= 10000 {
		return fmt.Sprintf("%dk", n/1000)
	}
	if n >= 1000 {
		return fmt.Sprintf("%.1fk", float64(n)/1000.0)
	}
	return fmt.Sprintf("%d", n)
}

func formatBatteryPlain(pct int) string {
	if pct < 0 {
		return "--"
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
// so they fit comfortably inside the cellular carrier card.
func formatCarrierShort(raw string, rayhunterOK bool, maxLen int) string {
	c := strings.Join(strings.Fields(cleanASCII(strings.ToUpper(raw))), " ")
	if c == "" {
		if rayhunterOK {
			return "MONITORING"
		}
		return "SEARCHING"
	}
	if maxLen < 6 {
		maxLen = 12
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
