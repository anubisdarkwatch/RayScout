package server

import (
	"encoding/json"
	"io"
	"net"
	"net/http"
	"os"
	"os/exec"
	"strings"
)

const (
	doomBinPath  = "/data/doom/doom"
	doomWadPath  = "/data/doom/doom1.wad"
	doomUDPAddr  = "127.0.0.1:6666"
	doomFBPath   = "/dev/fb0"
	doomFrameLen = 128 * 128 * 2 // 16-bit RGB565 128x128 Orbic ST7735S framebuffer
)

var doomKeyMap = map[string]byte{
	"up":    0xad, // KEY_UPARROW
	"down":  0xaf, // KEY_DOWNARROW
	"left":  0xac, // KEY_LEFTARROW
	"right": 0xae, // KEY_RIGHTARROW
	"fire":  0x9d, // KEY_RCTRL
	"use":   0x20, // Space
	"run":   0xb6, // KEY_RSHIFT
	"sl":    ',',  // Strafe Left
	"sr":    '.',  // Strafe Right
	"enter": 13,   // KEY_ENTER
	"esc":   27,   // KEY_ESCAPE
	"tab":   9,    // Automap
	"1":     '1',
	"2":     '2',
	"3":     '3',
	"4":     '4',
	"5":     '5',
	"6":     '6',
	"7":     '7',
}

func isDoomInstalled() bool {
	if _, err := os.Stat(doomBinPath); err != nil {
		return false
	}
	if _, err := os.Stat(doomWadPath); err != nil {
		return false
	}
	return true
}

func isDoomRunning() bool {
	out, err := exec.Command("/bin/sh", "-c", "ps | grep -v grep | grep -q '/data/doom/doom\\|\\./doom'").CombinedOutput()
	_ = out
	return err == nil
}

func (s *Server) handleDoomStatus(w http.ResponseWriter, r *http.Request) {
	installed := isDoomInstalled()
	running := false
	if installed {
		running = isDoomRunning()
	}
	writeJSON(w, http.StatusOK, map[string]any{
		"installed": installed,
		"running":   running,
	})
}

func (s *Server) handleDoomStart(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	if !isDoomInstalled() {
		writeJSON(w, http.StatusNotFound, map[string]any{"ok": false, "error": "/data/doom/doom or doom1.wad not installed"})
		return
	}
	if s.lcd != nil {
		s.lcd.PauseForDoom()
	}
	script := `for p in $(ps | awk '/start_qt_daemon|qt_daemon|qt_process|rayhunter-daemon|orbic_app/ && !/awk/ {print $1}'); do kill -9 "$p" 2>/dev/null; done
killall -9 doom 2>/dev/null || true
sleep 1
echo 0 > /sys/class/graphics/fb0/blank 2>/dev/null || true
echo 1 > /sys/devices/78b6000.spi/spi_master/spi1/spi1.0/sleep_mode 2>/dev/null || true
sleep 1
echo 1 > /sys/devices/78b6000.spi/spi_master/spi1/spi1.0/display_on 2>/dev/null || true
echo 1 > /sys/devices/78b6000.spi/spi_master/spi1/spi1.0/bl_gpio 2>/dev/null || true
cd /data/doom || exit 1
nohup ./doom -warp 1 1 -skill 2 > /tmp/doom.log 2>&1 </dev/null &
sleep 1`
	if err := exec.Command("/bin/sh", "-c", script).Run(); err != nil {
		writeJSON(w, http.StatusInternalServerError, map[string]any{"ok": false, "error": err.Error()})
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "running": isDoomRunning()})
}

func (s *Server) handleDoomStop(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	if s.lcd != nil && s.lcd.Enabled() {
		script := `killall -9 doom 2>/dev/null || true
sleep 1
if [ -x /etc/init.d/rayhunter_daemon ]; then /etc/init.d/rayhunter_daemon start >/dev/null 2>&1 || true; fi`
		_ = exec.Command("/bin/sh", "-c", script).Run()
		s.lcd.ResumeAfterDoom()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "running": false})
		return
	}
	script := `killall -9 doom 2>/dev/null || true
sleep 1
if [ -x /etc/init.d/start_qt_daemon ]; then /etc/init.d/start_qt_daemon start >/dev/null 2>&1 & fi
if [ -x /etc/init.d/rayhunter_daemon ]; then /etc/init.d/rayhunter_daemon start >/dev/null 2>&1 || true; fi`
	_ = exec.Command("/bin/sh", "-c", script).Run()
	if s.lcd != nil {
		s.lcd.ResumeAfterDoom()
	}
	writeJSON(w, http.StatusOK, map[string]any{"ok": true, "running": false})
}

func (s *Server) handleDoomKey(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	var req struct {
		Key  string `json:"key"`
		Down bool   `json:"down"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 512)).Decode(&req); err != nil {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}
	code, ok := doomKeyMap[strings.ToLower(strings.TrimSpace(req.Key))]
	if !ok {
		http.Error(w, "unknown key", http.StatusBadRequest)
		return
	}
	act := byte('U')
	if req.Down {
		act = byte('D')
	}
	conn, err := net.Dial("udp", doomUDPAddr)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	_, _ = conn.Write([]byte{act, code})
	_ = conn.Close()
	w.WriteHeader(http.StatusNoContent)
}

func (s *Server) handleDoomFrame(w http.ResponseWriter, r *http.Request) {
	f, err := os.Open(doomFBPath)
	if err != nil {
		http.Error(w, "fb0 unavailable", http.StatusNotFound)
		return
	}
	defer f.Close()
	buf := make([]byte, doomFrameLen)
	n, err := io.ReadFull(f, buf)
	if err != nil && n == 0 {
		http.Error(w, "fb0 read error", http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Cache-Control", "no-store")
	_, _ = w.Write(buf[:n])
}
