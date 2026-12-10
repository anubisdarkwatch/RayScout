//go:build linux

package lcd

import (
	"bufio"
	"context"
	"encoding/binary"
	"fmt"
	"log"
	"os"
	"os/exec"
	"strconv"
	"strings"
	"sync"
	"time"
	"unsafe"
)

const (
	fbDevicePath = "/dev/fb0"
	fbBlankPath  = "/sys/class/graphics/fb0/blank"
	lcdSysBase   = "/sys/devices/78b6000.spi/spi_master/spi1/spi1.0"
)

// HasFramebuffer reports whether /dev/fb0 is present on this Linux host.
func HasFramebuffer() bool {
	_, err := os.Stat(fbDevicePath)
	return err == nil
}

// WakeDisplay turns the Orbic RC400L ST7735S backlight on immediately.
// Avoiding repeated sleep_mode/blank toggles prevents ST7735S register inversion on rapid wakes.
func WakeDisplay() {
	_ = os.WriteFile(lcdSysBase+"/bl_gpio", []byte("1\n"), 0o644)
}

// ReinitDisplay performs a safe full ST7735S wake sequence (used on startup takeover and explicit Wake).
func ReinitDisplay() {
	_ = os.WriteFile(fbBlankPath, []byte("0\n"), 0o644)
	_ = os.WriteFile(lcdSysBase+"/init", []byte("1\n"), 0o644)
	time.Sleep(150 * time.Millisecond)
	_ = os.WriteFile(lcdSysBase+"/sleep_mode", []byte("1\n"), 0o644)
	time.Sleep(150 * time.Millisecond)
	_ = os.WriteFile(lcdSysBase+"/display_on", []byte("1\n"), 0o644)
	_ = os.WriteFile(lcdSysBase+"/bl_gpio", []byte("1\n"), 0o644)
}

// SleepDisplay turns off the Orbic ST7735S backlight cleanly without resetting panel registers
// (prevents color inversion when woken rapidly by button presses or alerts).
func SleepDisplay() {
	_ = os.WriteFile(lcdSysBase+"/bl_gpio", []byte("0\n"), 0o644)
}

// TakeoverStockUI stops the stock Orbic Qt hotspot menu processes without touching
// EFF Rayhunter (rayhunter-daemon stays untouched and continues capturing + drawing its top bar).
func TakeoverStockUI() {
	if !HasFramebuffer() {
		return
	}
	script := `for p in $(ps | awk '/start_qt_daemon|qt_daemon|qt_process|orbic_app/ && !/awk/ {print $1}'); do kill -9 "$p" 2>/dev/null; done`
	_ = exec.Command("/bin/sh", "-c", script).Run()
	time.Sleep(150 * time.Millisecond)
	ReinitDisplay()
}

// RestoreStockUI restarts the stock Orbic hotspot LCD UI when the RayScout HUD is turned off.
func RestoreStockUI() {
	if !HasFramebuffer() {
		return
	}
	script := `if [ -x /etc/init.d/start_qt_daemon ]; then /etc/init.d/start_qt_daemon start >/dev/null 2>&1 & fi`
	_ = exec.Command("/bin/sh", "-c", script).Run()
}

// WriteFramebuffer writes rows [startY, Height) from Canvas directly to /dev/fb0.
// Passing startY = 16 preserves EFF Rayhunter's native top status bar in rows 0..15.
func WriteFramebuffer(c *Canvas, startY int) error {
	if startY < 0 {
		startY = 0
	}
	if startY >= Height {
		return nil
	}
	data := c.SliceRows(startY)
	f, err := os.OpenFile(fbDevicePath, os.O_WRONLY, 0)
	if err != nil {
		return err
	}
	defer f.Close()

	offset := int64(startY * Width * 2)
	if _, err := f.WriteAt(data, offset); err != nil {
		return err
	}
	return nil
}

// ReadOrbicBattery reads live millivolt battery telemetry directly from the Orbic RC400L
// kernel charger driver (/sys/kernel/chg_info/voltage_battery) so the LCD shows smooth 1%..100%
// progress instead of EFF Rayhunter's coarse 25% bar steps (0/25/50/75/100).
// Returns (pct, plugged, ok). If not running on an Orbic kernel, ok is false.
func ReadOrbicBattery() (pct int, plugged bool, ok bool) {
	raw, err := os.ReadFile("/sys/kernel/chg_info/voltage_battery")
	if err != nil {
		return -1, false, false
	}
	fields := strings.Fields(string(raw))
	if len(fields) == 0 {
		return -1, false, false
	}
	mv, err := strconv.Atoi(fields[0])
	if err != nil || mv < 2500 || mv > 4600 {
		return -1, false, false
	}
	if b, err := os.ReadFile("/sys/class/power_supply/usb/online"); err == nil {
		plugged = strings.TrimSpace(string(b)) == "1"
	} else if b, err := os.ReadFile("/sys/kernel/chg_info/chg_en"); err == nil {
		plugged = strings.TrimSpace(string(b)) == "1"
	}
	return liIonMillivoltsToPct(mv), plugged, true
}

// ReadHotspotCredentials reads the Orbic RC400L's active Wi-Fi SSID & passphrase
// directly from hostapd config (/tmp/hostapd_wlan0.conf or /data/misc/wifi/hostapd.conf).
func ReadHotspotCredentials() (ssid, pass string) {
	paths := []string{
		"/tmp/hostapd_wlan0.conf",
		"/data/misc/wifi/hostapd.conf",
		"/etc/hostapd.conf",
	}
	for _, p := range paths {
		f, err := os.Open(p)
		if err != nil {
			continue
		}
		sc := bufio.NewScanner(f)
		for sc.Scan() {
			line := strings.TrimSpace(sc.Text())
			if line == "" || strings.HasPrefix(line, "#") {
				continue
			}
			if ssid == "" && strings.HasPrefix(line, "ssid=") {
				ssid = strings.TrimSpace(strings.TrimPrefix(line, "ssid="))
			} else if pass == "" && strings.HasPrefix(line, "wpa_passphrase=") {
				pass = strings.TrimSpace(strings.TrimPrefix(line, "wpa_passphrase="))
			}
		}
		_ = f.Close()
		if ssid != "" && pass != "" {
			return ssid, pass
		}
	}
	return ssid, pass
}

// ListenButtons watches Linux /dev/input/event0..7 for hardware button presses & releases.
// Supports both 32-bit (Orbic ARMv7, 16-byte input_event) and 64-bit (24-byte input_event) kernels.
// Short presses fire on release (<800ms); Menu button long-presses fire immediately at 800ms hold.
// Note: On Orbic RC400L, the front Power button emits both event0 (code 116) and event2 (code 110);
// code 110 is ignored so Power fires once cleanly via code 116 without double-triggering.
func ListenButtons(ctx context.Context, onKey func(code uint16, longPress bool)) {
	if onKey == nil {
		return
	}
	evSize := 16
	typeOff := 8
	if unsafe.Sizeof(uintptr(0)) == 8 {
		evSize = 24
		typeOff = 16
	}

	const longPressDur = 800 * time.Millisecond

	for i := 0; i < 8; i++ {
		path := fmt.Sprintf("/dev/input/event%d", i)
		f, err := os.Open(path)
		if err != nil {
			continue
		}
		go func(devPath string, file *os.File) {
			defer file.Close()
			go func() {
				<-ctx.Done()
				_ = file.Close()
			}()

			buf := make([]byte, evSize)
			var (
				mu          sync.Mutex
				pressedAt   time.Time
				pressedCode uint16
				longFired   bool
				holdTimer   *time.Timer
				lastAction  time.Time
			)
			for {
				n, err := file.Read(buf)
				if err != nil {
					mu.Lock()
					if holdTimer != nil {
						holdTimer.Stop()
					}
					mu.Unlock()
					return
				}
				if n < evSize {
					continue
				}
				evType := binary.LittleEndian.Uint16(buf[typeOff : typeOff+2])
				evCode := binary.LittleEndian.Uint16(buf[typeOff+2 : typeOff+4])
				evVal := int32(binary.LittleEndian.Uint32(buf[typeOff+4 : typeOff+8]))
				if evType != 1 { // EV_KEY only
					continue
				}
				// Ignore Orbic event2 (powerkey) duplicate code 110 — event0 emits KEY_POWER (116).
				if evCode == keyCodePowerDup {
					continue
				}

				now := time.Now()
				if evVal == 1 { // Key down
					mu.Lock()
					pressedAt = now
					pressedCode = evCode
					longFired = false
					if holdTimer != nil {
						holdTimer.Stop()
						holdTimer = nil
					}
					// Never arm a long-press action on Power (holding Power triggers hardware shutdown).
					if evCode != keyCodePower {
						codeCopy := evCode
						holdTimer = time.AfterFunc(longPressDur, func() {
							mu.Lock()
							if pressedCode != codeCopy || pressedAt.IsZero() {
								mu.Unlock()
								return
							}
							longFired = true
							lastAction = time.Now()
							mu.Unlock()
							log.Printf("lcd: hardware button LONG press on %s (keycode=%d)", devPath, codeCopy)
							onKey(codeCopy, true)
						})
					}
					mu.Unlock()
				} else if evVal == 0 { // Key up
					mu.Lock()
					if holdTimer != nil {
						holdTimer.Stop()
						holdTimer = nil
					}
					wasLong := longFired
					heldFor := now.Sub(pressedAt)
					validRelease := !pressedAt.IsZero() && pressedCode == evCode
					pressedAt = time.Time{}
					longFired = false
					debounced := now.Sub(lastAction) < 160*time.Millisecond
					if validRelease && !wasLong && !debounced && heldFor < longPressDur {
						lastAction = now
						mu.Unlock()
						log.Printf("lcd: hardware button short press on %s (keycode=%d)", devPath, evCode)
						onKey(evCode, false)
					} else {
						mu.Unlock()
					}
				}
			}
		}(path, f)
	}
}
