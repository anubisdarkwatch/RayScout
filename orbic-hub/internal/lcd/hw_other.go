//go:build !linux

package lcd

import "context"

// HasFramebuffer reports whether /dev/fb0 is available (false on non-Linux hosts).
func HasFramebuffer() bool {
	return false
}

// WakeDisplay is a no-op on non-Linux hosts.
func WakeDisplay() {}

// ReinitDisplay is a no-op on non-Linux hosts.
func ReinitDisplay() {}

// SleepDisplay is a no-op on non-Linux hosts.
func SleepDisplay() {}

// TakeoverStockUI is a no-op on non-Linux hosts.
func TakeoverStockUI() {}

// RestoreStockUI is a no-op on non-Linux hosts.
func RestoreStockUI() {}

// WriteFramebuffer is a no-op on non-Linux hosts (Web UI preview uses in-memory Canvas).
func WriteFramebuffer(c *Canvas, startY int) error {
	return nil
}

// ReadOrbicBattery returns ok=false on non-Linux hosts so callers use Rayhunter's reported battery.
func ReadOrbicBattery() (pct int, plugged bool, ok bool) {
	return -1, false, false
}

// ReadHotspotCredentials returns sample credentials on non-Linux desktop preview hosts.
func ReadHotspotCredentials() (ssid, pass string) {
	return "RayScout-DemoAP", "demo-pass"
}

// ListenButtons is a no-op on non-Linux hosts.
func ListenButtons(ctx context.Context, onKey func(code uint16, longPress bool)) {}
