package lcd

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"testing"
	"time"

	"rayscout/internal/model"
)

func TestOwlSplashRendersPixels(t *testing.T) {
	var c Canvas
	RenderScreen(&c, ScreenSplash, Snapshot{})

	nonBlack := 0
	for y := 0; y < 116; y++ {
		for x := 6; x < 122; x++ {
			if c.Pixel(x, y) != ColBlack {
				nonBlack++
			}
		}
	}
	if nonBlack < 4000 {
		t.Fatalf("expected crisp 116x116 Owl splash logo, got only %d non-black pixels", nonBlack)
	}
	// Bottom center between the cyan corner brackets should remain pure black.
	for x := 20; x < Width-20; x++ {
		if c.Pixel(x, 125) != ColBlack {
			t.Fatalf("expected pure black between corner brackets at (%d, 125)", x)
		}
	}
}

func TestLopakaStatusAlertsAndNodeScreens(t *testing.T) {
	snap := Snapshot{
		NodeName:         "RayScout-Orbic4",
		WiFi:             142,
		BLE:              38,
		Cell:             6,
		AlertsOpen:       0,
		BatteryPct:       84,
		Carrier:          "HOLOGRAM",
		CellTech:         "LTE",
		MeshPeers:        2,
		GPSValid:         true,
		RayhunterOK:      true,
		QMDLBytes:        12 * 1024 * 1024,
		CoexistRayhunter: true,
	}

	var c Canvas
	// Screen 2: Main Status (ALL CLEAR in 0x0761 green, stats in 0x05FA cyan)
	RenderScreen(&c, ScreenStatus, snap)
	foundGreen := false
	foundCyan := false
	for y := 21; y < 28; y++ {
		for x := 0; x < Width; x++ {
			if c.Pixel(x, y) == ColGreen {
				foundGreen = true
			}
		}
	}
	for y := 50; y < 86; y++ {
		for x := 0; x < Width; x++ {
			if c.Pixel(x, y) == ColCyan {
				foundCyan = true
			}
		}
	}
	if !foundGreen || !foundCyan {
		t.Fatalf("ScreenStatus missing Lopaka colors: green=%v cyan=%v", foundGreen, foundCyan)
	}

	// Screen 3: Alerts (HIGH ALERT banner in red + white title inside alert card)
	snap.AlertsOpen = 3
	snap.MaxSeverity = model.SeverityHigh
	snap.Alerts = []model.Alert{
		{
			ID:        "a1",
			Timestamp: time.Date(2026, 12, 10, 12, 44, 0, 0, time.UTC),
			Severity:  model.SeverityHigh,
			Category:  "rayhunter",
			Title:     "EFF Rayhunter Cellular Warning",
		},
	}
	RenderScreen(&c, ScreenAlerts, snap)
	foundRed := false
	for y := 17; y < 36; y++ {
		for x := 0; x < Width; x++ {
			if c.Pixel(x, y) == ColRed || c.Pixel(x, y) == ColRedBright {
				foundRed = true
			}
		}
	}
	if !foundRed {
		t.Fatalf("ScreenAlerts expected red HIGH ALERT banner at y=17..35")
	}

	// Screen 4: Node Info
	RenderScreen(&c, ScreenNode, snap)
	nodeCyan := 0
	for y := 18; y < 92; y++ {
		for x := 0; x < Width; x++ {
			if c.Pixel(x, y) == ColCyan {
				nodeCyan++
			}
		}
	}
	if nodeCyan < 150 {
		t.Fatalf("ScreenNode expected telemetry text pixels, got %d", nodeCyan)
	}
}

func TestHUDAutoAlertPopupAndButtonCycle(t *testing.T) {
	var alerts []model.Alert
	hud := NewHUD(true, true, false, 0, 0, func() Snapshot {
		return Snapshot{
			NodeName: "RayScout-Orbic4",
			WiFi:     12,
			BLE:      4,
			Cell:     2,
			Alerts:   alerts,
		}
	})

	// Starts on Owl Splash when enabled.
	if hud.Status().Screen != ScreenSplash {
		t.Fatalf("expected initial ScreenSplash, got %v", hud.Status().Screen)
	}

	// Hardware Menu press exits splash to Status.
	hud.HandleHardwareKey(139)
	if hud.Status().Screen != ScreenStatus {
		t.Fatalf("expected ScreenStatus after Menu press, got %v", hud.Status().Screen)
	}

	// Next press goes to Alerts, then Node, then Wi-Fi & Access, then Owl Splash, then wraps to Status.
	hud.HandleHardwareKey(139)
	if hud.Status().Screen != ScreenAlerts {
		t.Fatalf("expected ScreenAlerts, got %v", hud.Status().Screen)
	}
	hud.HandleHardwareKey(139)
	if hud.Status().Screen != ScreenNode {
		t.Fatalf("expected ScreenNode, got %v", hud.Status().Screen)
	}
	hud.HandleHardwareKey(139)
	if hud.Status().Screen != ScreenWiFi {
		t.Fatalf("expected ScreenWiFi in 5-screen cycle, got %v", hud.Status().Screen)
	}
	hud.HandleHardwareKey(139)
	if hud.Status().Screen != ScreenSplash {
		t.Fatalf("expected ScreenSplash in 5-screen cycle, got %v", hud.Status().Screen)
	}
	hud.HandleHardwareKey(139)
	if hud.Status().Screen != ScreenStatus {
		t.Fatalf("expected wrap to ScreenStatus, got %v", hud.Status().Screen)
	}

	// Injecting a new HIGH alert should auto-popup ScreenAlerts on tick().
	alerts = []model.Alert{
		{ID: "high-1", Severity: model.SeverityHigh, Title: "IMSI Catcher Suspected", Timestamp: time.Now()},
	}
	hud.tick()
	if hud.Status().Screen != ScreenAlerts {
		t.Fatalf("expected auto-popup to ScreenAlerts on HIGH alert, got %v", hud.Status().Screen)
	}

	// FrameBytes must always be exact 128x128 RGB565 length (32,768 bytes).
	if got := len(hud.FrameBytes()); got != FrameBytes {
		t.Fatalf("expected %d frame bytes, got %d", FrameBytes, got)
	}
}

func TestWrapTwoLinesAndCarrierShort(t *testing.T) {
	l1, l2 := wrapTwoLines("EFF Rayhunter Cellular Warning", 19)
	if l1 != "EFF Rayhunter" || l2 != "Cellular Warning" {
		t.Fatalf("unexpected wrap: %q / %q", l1, l2)
	}
	if got := formatCarrierShort("Verizon Wireless Hologram", true, 14); got != "VZW/HOLOGRAM" {
		t.Fatalf("formatCarrierShort(Verizon Wireless Hologram) = %q, want VZW/HOLOGRAM", got)
	}
	if got := formatCarrierShort("AT&T Mobility", true, 14); got != "AT&T MOBILITY" {
		t.Fatalf("formatCarrierShort(AT&T Mobility) = %q", got)
	}
}

func TestFormatBytesShort(t *testing.T) {
	cases := []struct {
		in   int64
		want string
	}{
		{0, "0K"},
		{512, "512B"},
		{4096, "4K"},
		{12 * 1024 * 1024, "12M"},
		{1610612736, "1.5G"},
	}
	for _, tc := range cases {
		if got := formatBytesShort(tc.in); got != tc.want {
			t.Errorf("formatBytesShort(%d) = %q, want %q", tc.in, got, tc.want)
		}
	}
}

func TestExportPreviewGrid(t *testing.T) {
	outPath := os.Getenv("RAYSCOUT_LCD_PREVIEW_OUT")
	if outPath == "" {
		return
	}
	snap := Snapshot{
		NodeName:         "RayScout-Orbic-3",
		WiFi:             190,
		BLE:              38,
		Cell:             6,
		AlertsOpen:       0,
		BatteryPct:       84,
		BatteryPlugged:   true,
		Carrier:          "Verizon Wireless Hologram",
		CellTech:         "LTE",
		MeshPeers:        2,
		GPSValid:         true,
		RayhunterOK:      true,
		QMDLBytes:        19 * 1024 * 1024,
		HotspotSSID:      "Orbic-RC400L-8A12",
		HotspotPass:      "a1b2c3d4",
		CoexistRayhunter: true,
	}
	alertSnap := snap
	alertSnap.AlertsOpen = 3
	alertSnap.MaxSeverity = model.SeverityHigh
	alertSnap.Alerts = []model.Alert{
		{ID: "a1", Timestamp: time.Date(2026, 12, 10, 12, 44, 0, 0, time.Local), Severity: model.SeverityHigh, Category: "rayhunter", Title: "EFF Rayhunter Cellular Warning"},
		{ID: "a2", Timestamp: time.Date(2026, 12, 10, 12, 40, 0, 0, time.Local), Severity: model.SeverityWarn, Category: "alpr", Title: "Flock ALPR Camera"},
		{ID: "a3", Timestamp: time.Date(2026, 12, 10, 12, 35, 0, 0, time.Local), Severity: model.SeverityWarn, Category: "tracker", Title: "Co-Moving BLE Tag"},
	}

	screens := []struct {
		id   ScreenID
		snap Snapshot
	}{
		{ScreenSplash, snap},
		{ScreenStatus, snap},
		{ScreenAlerts, alertSnap},
		{ScreenNode, snap},
		{ScreenWiFi, snap},
	}

	scale := 2
	pad := 16
	panelW := Width * scale
	panelH := Height * scale
	imgW := len(screens)*panelW + (len(screens)+1)*pad
	imgH := panelH + 2*pad
	img := image.NewRGBA(image.Rect(0, 0, imgW, imgH))
	bg := color.RGBA{11, 16, 23, 255}
	border := color.RGBA{45, 75, 105, 255}
	for y := 0; y < imgH; y++ {
		for x := 0; x < imgW; x++ {
			img.SetRGBA(x, y, bg)
		}
	}

	var c Canvas
	for idx, sc := range screens {
		RenderScreen(&c, sc.id, sc.snap)
		ox := pad + idx*(panelW+pad)
		oy := pad
		// 1px border around each 256x256 simulated Orbic LCD
		for bx := ox - 1; bx <= ox+panelW; bx++ {
			img.SetRGBA(bx, oy-1, border)
			img.SetRGBA(bx, oy+panelH, border)
		}
		for by := oy - 1; by <= oy+panelH; by++ {
			img.SetRGBA(ox-1, by, border)
			img.SetRGBA(ox+panelW, by, border)
		}
		for y := 0; y < Height; y++ {
			for x := 0; x < Width; x++ {
				v := c.Pixel(x, y)
				r := uint8(((v >> 11) & 0x1F) * 255 / 31)
				g := uint8(((v >> 5) & 0x3F) * 255 / 63)
				b := uint8((v & 0x1F) * 255 / 31)
				col := color.RGBA{r, g, b, 255}
				for dy := 0; dy < scale; dy++ {
					for dx := 0; dx < scale; dx++ {
						img.SetRGBA(ox+x*scale+dx, oy+y*scale+dy, col)
					}
				}
			}
		}
	}

	f, err := os.Create(outPath)
	if err != nil {
		t.Fatalf("create preview: %v", err)
	}
	defer f.Close()
	if err := png.Encode(f, img); err != nil {
		t.Fatalf("encode preview: %v", err)
	}
}
