package lcd

import (
	"context"
	"log"
	"sync"
	"time"

	"rayscout/internal/model"
)

const (
	keyCodePower    uint16 = 116 // Orbic event0 (qpnp_pon) KEY_POWER
	keyCodePowerDup uint16 = 110 // Orbic event2 (powerkey) duplicate of front Power button
	keyCodeMenu     uint16 = 10  // Orbic event1 (wps_reset) top/side Menu button
)

// StatusInfo summarizes the current state of the native Orbic LCD HUD for API & Web UI.
type StatusInfo struct {
	Available        bool      `json:"available"`
	Enabled          bool      `json:"enabled"`
	PausedForDoom    bool      `json:"paused_for_doom"`
	Asleep           bool      `json:"asleep"`
	CoexistRayhunter bool      `json:"coexist_rayhunter"`
	HidePassword     bool      `json:"hide_password"`
	InvertColors     bool      `json:"invert_colors"`
	AutoCycleSec     int       `json:"auto_cycle_s"`
	IdleSleepSec     int       `json:"idle_sleep_s"`
	Screen           ScreenID  `json:"screen"`
	ScreenName       string    `json:"screen_name"`
	AlertIndex       int       `json:"alert_index"`
	LastKeyCode      uint16    `json:"last_key_code,omitempty"`
	LastRender       time.Time `json:"last_render,omitempty"`
}

// HUD drives the native 128x128 RGB565 Orbic RC400L LCD using the user's Lopaka Pro screens.
type HUD struct {
	mu               sync.RWMutex
	provider         func() Snapshot
	onAckAlert       func(id string) bool
	onAckAllAlerts   func() int
	onPrivacyToggle  func(hide bool)
	canvas           Canvas
	enabled          bool
	pausedForDoom    bool
	asleep           bool
	coexistRayhunter bool
	hidePassword     bool
	invertColors     bool
	autoCycleSec     int
	idleSleepSec     int
	screen           ScreenID
	alertIndex       int
	splashUntil      time.Time
	toastText        string
	toastUntil       time.Time
	lastCycleAt      time.Time
	lastActivityAt   time.Time
	lastHighAlertID  string
	lastRHHigh       int
	lastKeyCode      uint16
	lastRender       time.Time
	clearTopOnce     bool
	cachedSSID       string
	cachedPass       string
	lastCredRead     time.Time
	wakeCh           chan struct{}
}

// SetAckHandler registers a callback invoked when the user holds the Menu button on Screen 3 (Alerts).
func (h *HUD) SetAckHandler(fn func(id string) bool) {
	h.mu.Lock()
	h.onAckAlert = fn
	h.mu.Unlock()
}

// SetAckAllHandler registers a callback invoked when the user holds the Menu button on Screen 2 (Status) with open alerts.
func (h *HUD) SetAckAllHandler(fn func() int) {
	h.mu.Lock()
	h.onAckAllAlerts = fn
	h.mu.Unlock()
}

// SetPrivacyToggleHandler registers a callback invoked when the user toggles password privacy from the Orbic.
func (h *HUD) SetPrivacyToggleHandler(fn func(hide bool)) {
	h.mu.Lock()
	h.onPrivacyToggle = fn
	h.mu.Unlock()
}

// NewHUD constructs an Orbic LCD HUD controller.
func NewHUD(enabled, coexistRayhunter, hidePassword bool, autoCycleSec, idleSleepSec int, provider func() Snapshot) *HUD {
	if autoCycleSec < 0 {
		autoCycleSec = 0
	}
	if idleSleepSec < 0 {
		idleSleepSec = 0
	}
	now := time.Now()
	h := &HUD{
		provider:         provider,
		enabled:          enabled,
		coexistRayhunter: coexistRayhunter,
		hidePassword:     hidePassword,
		autoCycleSec:     autoCycleSec,
		idleSleepSec:     idleSleepSec,
		screen:           ScreenStatus,
		lastCycleAt:      now,
		lastActivityAt:   now,
		wakeCh:           make(chan struct{}, 4),
	}
	if enabled {
		h.screen = ScreenSplash
		h.splashUntil = time.Now().Add(2500 * time.Millisecond)
		h.clearTopOnce = true
	}
	// Render an initial preview frame immediately so Web UI preview is never blank.
	h.renderLocked(false)
	return h
}

// Run starts the LCD render loop and hardware button listener until ctx is canceled.
func (h *HUD) Run(ctx context.Context) {
	h.mu.RLock()
	startEnabled := h.enabled
	h.mu.RUnlock()

	if startEnabled && HasFramebuffer() {
		log.Printf("lcd: starting Orbic 128x128 native HUD (coexist_rayhunter=%v)", h.CoexistRayhunter())
		TakeoverStockUI()
		h.mu.Lock()
		h.renderLocked(true)
		h.mu.Unlock()
	}

	ListenButtons(ctx, h.HandleHardwareKey)

	ticker := time.NewTicker(1 * time.Second)
	defer ticker.Stop()

	for {
		select {
		case <-ctx.Done():
			return
		case <-h.wakeCh:
			h.tick()
		case <-ticker.C:
			h.tick()
		}
	}
}

func (h *HUD) signal() {
	select {
	case h.wakeCh <- struct{}{}:
	default:
	}
}

func (h *HUD) tick() {
	now := time.Now()

	h.mu.Lock()
	defer h.mu.Unlock()

	if h.pausedForDoom {
		return
	}

	// Transition out of Owl splash after 2.5s.
	if h.screen == ScreenSplash && !h.splashUntil.IsZero() && now.After(h.splashUntil) {
		h.screen = ScreenStatus
		h.splashUntil = time.Time{}
		h.lastCycleAt = now
		h.clearTopOnce = true
	}

	snap := h.fetchSnapshotLocked()

	// Auto-popup Screen 3 (Alerts) whenever a brand-new unacked HIGH alert or Rayhunter HIGH warning arrives.
	if h.enabled {
		newestHighID := ""
		for _, a := range snap.Alerts {
			if !a.Acked && a.Severity == model.SeverityHigh {
				newestHighID = a.ID
				break
			}
		}
		newHighArrived := newestHighID != "" && newestHighID != h.lastHighAlertID
		newRHHigh := snap.RayhunterHigh > h.lastRHHigh
		if newestHighID != "" {
			h.lastHighAlertID = newestHighID
		}
		h.lastRHHigh = snap.RayhunterHigh

		if newHighArrived || newRHHigh {
			h.screen = ScreenAlerts
			h.alertIndex = 0
			h.splashUntil = time.Time{}
			h.lastCycleAt = now
			h.lastActivityAt = now
			h.asleep = false
			if HasFramebuffer() {
				WakeDisplay()
			}
		} else {
			// Battery-saver idle sleep: when configured and running unplugged on battery,
			// sleep the ST7735S backlight after idleSleepSec. USB power keeps it awake.
			if h.idleSleepSec > 0 && !snap.BatteryPlugged {
				if !h.asleep && now.Sub(h.lastActivityAt) >= time.Duration(h.idleSleepSec)*time.Second {
					h.asleep = true
					if HasFramebuffer() {
						SleepDisplay()
					}
				}
			} else if h.asleep {
				// Plugged back in or sleep disabled -> wake automatically.
				h.asleep = false
				h.lastActivityAt = now
				if HasFramebuffer() {
					WakeDisplay()
				}
			}

			if !h.asleep && h.autoCycleSec > 0 && h.screen != ScreenSplash && now.Sub(h.lastCycleAt) >= time.Duration(h.autoCycleSec)*time.Second {
				h.advanceOperationalScreenLocked(snap)
				h.lastCycleAt = now
			}
		}
	}

	h.renderWithSnapshotLocked(snap, h.enabled && !h.asleep && HasFramebuffer())
}

// HandleHardwareKey processes physical Orbic RC400L button events:
//   - Menu short press (event1 code 10): Next screen (and steps forward through alerts)
//   - Power short press (event0 code 116): Previous screen (and steps backward through alerts)
//   - Menu long press (800ms): Context action —
//       * Alerts screen: Acknowledge active alert
//       * Wi-Fi screen: Toggle Hide/Show password (Video Privacy Mode)
//       * Status / Node / Owl: Put LCD to sleep (stealth/battery saver; either button wakes)
func (h *HUD) HandleHardwareKey(code uint16, longPress bool) {
	if code == keyCodePowerDup {
		return
	}

	h.mu.Lock()
	h.lastKeyCode = code
	if !h.enabled || h.pausedForDoom {
		h.mu.Unlock()
		return
	}

	now := time.Now()
	wasAsleep := h.asleep
	h.asleep = false
	h.lastCycleAt = now
	h.lastActivityAt = now

	if wasAsleep {
		// First press of either button wakes the LCD cleanly on the current screen.
		WakeDisplay()
		h.renderLocked(HasFramebuffer())
		h.mu.Unlock()
		return
	}

	if longPress && code != keyCodePower {
		// Long-press on Menu: execute context action for the active screen.
		log.Printf("lcd: long-press action on screen=%s", h.screen.Name())
		switch h.screen {
		case ScreenStatus:
			snap := h.fetchSnapshotLocked()
			list := selectDisplayAlerts(snap.Alerts)
			ackAllFn := h.onAckAllAlerts
			ackFn := h.onAckAlert
			if len(list) > 0 && (ackAllFn != nil || ackFn != nil) {
				h.mu.Unlock()
				n := 0
				if ackAllFn != nil {
					n = ackAllFn()
				} else {
					for _, a := range list {
						if ackFn(a.ID) {
							n++
						}
					}
				}
				h.mu.Lock()
				if n > 0 {
					log.Printf("lcd: acknowledged ALL %d open alert(s) from Status screen", n)
					h.toastText = "ALL ACKED"
					h.toastUntil = time.Now().Add(1500 * time.Millisecond)
					h.alertIndex = 0
				}
				WakeDisplay()
				h.renderLocked(HasFramebuffer())
				h.mu.Unlock()
				return
			}
			// On Status with 0 open alerts, long-press Menu puts LCD to stealth sleep.
			h.asleep = true
			h.mu.Unlock()
			if HasFramebuffer() {
				SleepDisplay()
			}
			return

		case ScreenAlerts:
			snap := h.fetchSnapshotLocked()
			list := selectDisplayAlerts(snap.Alerts)
			ackFn := h.onAckAlert
			if len(list) > 0 && ackFn != nil {
				idx := h.alertIndex % len(list)
				targetID := list[idx].ID
				h.mu.Unlock()
				acked := ackFn(targetID)
				h.mu.Lock()
				if acked {
					log.Printf("lcd: acknowledged alert %s", targetID)
					h.toastText = "ALERT ACKED"
					h.toastUntil = time.Now().Add(1500 * time.Millisecond)
					h.alertIndex = 0
				}
			}
			WakeDisplay()
			h.renderLocked(HasFramebuffer())
			h.mu.Unlock()
			return

		case ScreenWiFi:
			h.hidePassword = !h.hidePassword
			newHide := h.hidePassword
			if newHide {
				h.toastText = "PASS HIDDEN"
			} else {
				h.toastText = "PASS VISIBLE"
			}
			h.toastUntil = now.Add(1500 * time.Millisecond)
			cb := h.onPrivacyToggle
			WakeDisplay()
			h.renderLocked(HasFramebuffer())
			h.mu.Unlock()
			if cb != nil {
				cb(newHide)
			}
			return

		default:
			// Status / Node / Owl: instant stealth LCD sleep!
			h.asleep = true
			h.mu.Unlock()
			if HasFramebuffer() {
				SleepDisplay()
			}
			return
		}
	}

	WakeDisplay()
	snap := h.fetchSnapshotLocked()
	if code == keyCodePower {
		// Power short press: Previous screen (and steps backward through alerts).
		h.retreatScreenInteractiveLocked(snap)
	} else {
		// Menu short press: Next screen (and steps forward through alerts).
		h.advanceScreenInteractiveLocked(snap)
	}
	h.renderWithSnapshotLocked(snap, HasFramebuffer())
	h.mu.Unlock()
}

func (h *HUD) retreatScreenInteractiveLocked(snap Snapshot) {
	prev := h.screen
	h.splashUntil = time.Time{}
	if h.screen == ScreenAlerts && h.alertIndex > 0 {
		h.alertIndex--
		return
	}
	switch h.screen {
	case ScreenSplash:
		h.screen = ScreenWiFi
	case ScreenStatus:
		h.screen = ScreenSplash
	case ScreenAlerts:
		h.screen = ScreenStatus
	case ScreenNode:
		h.screen = ScreenAlerts
	case ScreenWiFi:
		h.screen = ScreenNode
	default:
		h.screen = ScreenStatus
	}
	if prev == ScreenSplash {
		h.clearTopOnce = true
	}
	h.alertIndex = 0
}

func (h *HUD) advanceOperationalScreenLocked(snap Snapshot) {
	switch h.screen {
	case ScreenStatus:
		if len(selectDisplayAlerts(snap.Alerts)) > 0 {
			h.screen = ScreenAlerts
			h.alertIndex = 0
		} else {
			h.screen = ScreenNode
		}
	case ScreenAlerts:
		h.screen = ScreenNode
	default:
		h.screen = ScreenStatus
	}
}

func (h *HUD) advanceScreenInteractiveLocked(snap Snapshot) {
	if h.screen == ScreenSplash {
		h.screen = ScreenStatus
		h.splashUntil = time.Time{}
		h.clearTopOnce = true
		return
	}
	if h.screen == ScreenAlerts {
		list := selectDisplayAlerts(snap.Alerts)
		if len(list) > 1 && h.alertIndex+1 < len(list) {
			h.alertIndex++
			return
		}
	}
	switch h.screen {
	case ScreenStatus:
		h.screen = ScreenAlerts
		h.alertIndex = 0
	case ScreenAlerts:
		h.screen = ScreenNode
	case ScreenNode:
		h.screen = ScreenWiFi
	case ScreenWiFi:
		h.screen = ScreenSplash
		h.splashUntil = time.Time{} // Stay on Owl Splash until next button press or HIGH alert
	default:
		h.screen = ScreenStatus
	}
}

// SetEnabled enables or disables the native Orbic LCD HUD.
func (h *HUD) SetEnabled(en bool) {
	h.mu.Lock()
	prev := h.enabled
	h.enabled = en
	if en && !prev {
		h.screen = ScreenSplash
		h.splashUntil = time.Now().Add(2500 * time.Millisecond)
		h.lastCycleAt = time.Now()
		h.clearTopOnce = true
	}
	paused := h.pausedForDoom
	h.mu.Unlock()

	if HasFramebuffer() && !paused {
		if en && !prev {
			log.Printf("lcd: enabling Orbic native LCD HUD")
			TakeoverStockUI()
		} else if !en && prev {
			log.Printf("lcd: disabling Orbic native LCD HUD — restoring stock Orbic UI")
			RestoreStockUI()
		}
	}
	h.signal()
}

// Enabled reports whether the LCD HUD is enabled.
func (h *HUD) Enabled() bool {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return h.enabled
}

// SetCoexistRayhunter toggles preserving rows 0..15 for EFF Rayhunter's native top bar.
func (h *HUD) SetCoexistRayhunter(coexist bool) {
	h.mu.Lock()
	h.coexistRayhunter = coexist
	h.clearTopOnce = true
	h.mu.Unlock()
	h.signal()
}

// SetHidePassword toggles masking the Orbic Wi-Fi/Admin password on Screen 5 (Video/Privacy Mode).
func (h *HUD) SetHidePassword(hide bool) {
	h.mu.Lock()
	h.hidePassword = hide
	h.mu.Unlock()
	h.signal()
}

// SetInvertColors toggles software RGB565 color inversion for ST7735S panel variants.
func (h *HUD) SetInvertColors(inv bool) {
	h.mu.Lock()
	h.invertColors = inv
	h.mu.Unlock()
	h.signal()
}

// CoexistRayhunter reports whether rows 0..15 are preserved for EFF Rayhunter.
func (h *HUD) CoexistRayhunter() bool {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return h.coexistRayhunter
}

// SetAutoCycleSec configures optional automatic screen rotation in seconds (0 disables).
func (h *HUD) SetAutoCycleSec(sec int) {
	if sec < 0 {
		sec = 0
	}
	if sec > 300 {
		sec = 300
	}
	h.mu.Lock()
	h.autoCycleSec = sec
	h.lastCycleAt = time.Now()
	h.mu.Unlock()
	h.signal()
}

// SetIdleSleepSec configures optional battery-only idle sleep in seconds (0 = always on).
func (h *HUD) SetIdleSleepSec(sec int) {
	if sec < 0 {
		sec = 0
	}
	if sec > 3600 {
		sec = 3600
	}
	h.mu.Lock()
	h.idleSleepSec = sec
	h.lastActivityAt = time.Now()
	if sec == 0 && h.asleep {
		h.asleep = false
		if HasFramebuffer() {
			WakeDisplay()
		}
	}
	h.mu.Unlock()
	h.signal()
}

// SetScreen jumps directly to a specific Lopaka screen (0=Splash, 1=Status, 2=Alerts, 3=Node).
func (h *HUD) SetScreen(id ScreenID) {
	if id < 0 || int(id) >= ScreenCount {
		id = ScreenStatus
	}
	h.mu.Lock()
	prev := h.screen
	h.screen = id
	h.alertIndex = 0
	h.asleep = false
	h.lastCycleAt = time.Now()
	h.lastActivityAt = time.Now()
	if id == ScreenSplash {
		h.splashUntil = time.Time{} // Stay on splash when explicitly chosen via Web UI until next click/button
	} else {
		h.splashUntil = time.Time{}
		if prev == ScreenSplash {
			h.clearTopOnce = true
		}
	}
	en := h.enabled && !h.pausedForDoom
	if en && HasFramebuffer() {
		WakeDisplay()
	}
	h.renderLocked(en && HasFramebuffer())
	h.mu.Unlock()
}

// NextScreen advances to the next screen (and steps through alerts on ScreenAlerts).
func (h *HUD) NextScreen() {
	h.mu.Lock()
	snap := h.fetchSnapshotLocked()
	h.asleep = false
	h.advanceScreenInteractiveLocked(snap)
	now := time.Now()
	h.lastCycleAt = now
	h.lastActivityAt = now
	en := h.enabled && !h.pausedForDoom
	if en && HasFramebuffer() {
		WakeDisplay()
	}
	h.renderWithSnapshotLocked(snap, en && HasFramebuffer())
	h.mu.Unlock()
}

// PrevScreen steps backward to the previous screen.
func (h *HUD) PrevScreen() {
	h.mu.Lock()
	prev := h.screen
	h.asleep = false
	h.splashUntil = time.Time{}
	now := time.Now()
	h.lastCycleAt = now
	h.lastActivityAt = now
	switch h.screen {
	case ScreenSplash:
		h.screen = ScreenWiFi
	case ScreenStatus:
		h.screen = ScreenSplash
	case ScreenAlerts:
		h.screen = ScreenStatus
	case ScreenNode:
		h.screen = ScreenAlerts
	case ScreenWiFi:
		h.screen = ScreenNode
	default:
		h.screen = ScreenStatus
	}
	if prev == ScreenSplash {
		h.clearTopOnce = true
	}
	h.alertIndex = 0
	en := h.enabled && !h.pausedForDoom
	if en && HasFramebuffer() {
		WakeDisplay()
	}
	h.renderLocked(en && HasFramebuffer())
	h.mu.Unlock()
}

// Wake brings the Orbic LCD backlight on immediately (reinitializing panel registers if needed).
func (h *HUD) Wake() {
	if HasFramebuffer() {
		ReinitDisplay()
	}
	h.mu.Lock()
	h.asleep = false
	h.lastActivityAt = time.Now()
	en := h.enabled && !h.pausedForDoom
	h.renderLocked(en && HasFramebuffer())
	h.mu.Unlock()
}

// PauseForDoom suspends LCD HUD writes so DOOM has exclusive control of /dev/fb0.
func (h *HUD) PauseForDoom() {
	h.mu.Lock()
	h.pausedForDoom = true
	h.mu.Unlock()
}

// ResumeAfterDoom resumes the LCD HUD after DOOM exits. Returns true if the HUD
// took back the display (so callers know not to restart stock qt_daemon).
func (h *HUD) ResumeAfterDoom() bool {
	h.mu.Lock()
	h.pausedForDoom = false
	en := h.enabled
	if en {
		h.clearTopOnce = true
		h.screen = ScreenStatus
		h.lastCycleAt = time.Now()
	}
	h.mu.Unlock()

	if en && HasFramebuffer() {
		TakeoverStockUI()
		h.signal()
		return true
	}
	return false
}

// Status returns the current HUD state for the REST API & Web UI.
func (h *HUD) Status() StatusInfo {
	h.mu.RLock()
	defer h.mu.RUnlock()
	return StatusInfo{
		Available:        HasFramebuffer(),
		Enabled:          h.enabled,
		PausedForDoom:    h.pausedForDoom,
		Asleep:           h.asleep,
		CoexistRayhunter: h.coexistRayhunter,
		HidePassword:     h.hidePassword,
		InvertColors:     h.invertColors,
		AutoCycleSec:     h.autoCycleSec,
		IdleSleepSec:     h.idleSleepSec,
		Screen:           h.screen,
		ScreenName:       h.screen.Name(),
		AlertIndex:       h.alertIndex,
		LastKeyCode:      h.lastKeyCode,
		LastRender:       h.lastRender,
	}
}

// FrameBytes returns the latest 128x128 little-endian RGB565 frame (32,768 bytes)
// for live Web UI mirroring (works both on Orbic and in desktop --demo mode).
func (h *HUD) FrameBytes() []byte {
	h.mu.Lock()
	defer h.mu.Unlock()
	// Always render fresh telemetry for preview when HUD isn't actively writing to fb0.
	if !h.enabled || !HasFramebuffer() {
		h.renderLocked(false)
	}
	return h.canvas.Bytes()
}

func (h *HUD) fetchSnapshotLocked() Snapshot {
	var snap Snapshot
	if h.provider != nil {
		snap = h.provider()
	}
	if snap.HotspotSSID == "" && snap.HotspotPass == "" {
		if h.lastCredRead.IsZero() || time.Since(h.lastCredRead) > 15*time.Second {
			h.cachedSSID, h.cachedPass = ReadHotspotCredentials()
			h.lastCredRead = time.Now()
		}
		snap.HotspotSSID = h.cachedSSID
		snap.HotspotPass = h.cachedPass
	}
	snap.AlertIndex = h.alertIndex
	snap.CoexistRayhunter = h.coexistRayhunter
	snap.HidePassword = h.hidePassword
	if h.toastText != "" && time.Now().Before(h.toastUntil) {
		snap.Toast = h.toastText
	} else {
		h.toastText = ""
	}
	// Prefer live Orbic kernel millivolt battery readout over coarse 25% steps when available.
	if pct, plugged, ok := ReadOrbicBattery(); ok {
		snap.BatteryPct = pct
		snap.BatteryPlugged = plugged
	}
	return snap
}

// liIonMillivoltsToPct maps a single-cell Li-Ion battery voltage (mV) to a smooth 0..100% estimate.
func liIonMillivoltsToPct(mv int) int {
	type pt struct{ mv, pct int }
	curve := []pt{
		{3300, 0},
		{3500, 8},
		{3600, 16},
		{3680, 28},
		{3730, 40},
		{3780, 52},
		{3840, 64},
		{3920, 76},
		{4020, 88},
		{4120, 96},
		{4180, 100},
	}
	if mv <= curve[0].mv {
		return 0
	}
	last := curve[len(curve)-1]
	if mv >= last.mv {
		return 100
	}
	for i := 1; i < len(curve); i++ {
		if mv <= curve[i].mv {
			p0, p1 := curve[i-1], curve[i]
			return p0.pct + (mv-p0.mv)*(p1.pct-p0.pct)/(p1.mv-p0.mv)
		}
	}
	return 100
}

func (h *HUD) renderLocked(writeHW bool) {
	snap := h.fetchSnapshotLocked()
	h.renderWithSnapshotLocked(snap, writeHW)
}

func (h *HUD) renderWithSnapshotLocked(snap Snapshot, writeHW bool) {
	RenderScreen(&h.canvas, h.screen, snap)
	h.lastRender = time.Now().UTC()

	if !writeHW {
		return
	}

	var hwCanvas *Canvas
	if h.invertColors {
		var tmp Canvas
		copy(tmp.buf[:], h.canvas.buf[:])
		tmp.InvertColors()
		hwCanvas = &tmp
	} else {
		hwCanvas = &h.canvas
	}

	startY := 0
	if h.screen != ScreenSplash && h.coexistRayhunter {
		if h.clearTopOnce {
			// Clear rows 0..15 to black once right after leaving Owl Splash so
			// EFF Rayhunter can cleanly repaint its top indicator strip.
			var clearCanvas Canvas
			copy(clearCanvas.buf[:], hwCanvas.buf[:])
			topFill := ColBlack
			if h.invertColors {
				topFill = ColWhite
			}
			clearCanvas.FillRect(0, 0, Width, RayhunterStripHeight, topFill)
			_ = WriteFramebuffer(&clearCanvas, 0)
			h.clearTopOnce = false
			return
		}
		startY = RayhunterStripHeight
	}
	_ = WriteFramebuffer(hwCanvas, startY)
}
