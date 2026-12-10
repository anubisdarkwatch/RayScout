package server

import (
	"encoding/json"
	"io"
	"net/http"
	"strings"

	"rayscout/internal/config"
	"rayscout/internal/lcd"
)

func (s *Server) handleLCDStatus(w http.ResponseWriter, r *http.Request) {
	if s.lcd == nil {
		writeJSON(w, http.StatusOK, lcd.StatusInfo{})
		return
	}
	writeJSON(w, http.StatusOK, s.lcd.Status())
}

func (s *Server) handleLCDToggle(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	if s.lcd == nil {
		writeJSON(w, http.StatusServiceUnavailable, map[string]any{"ok": false, "error": "lcd controller not initialized"})
		return
	}
	var req struct {
		Enabled          *bool `json:"enabled"`
		CoexistRayhunter *bool `json:"coexist_rayhunter"`
		HidePassword     *bool `json:"hide_password"`
		InvertColors     *bool `json:"invert_colors"`
		AutoCycleSec     *int  `json:"auto_cycle_s"`
		IdleSleepSec     *int  `json:"idle_sleep_s"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 4096)).Decode(&req); err != nil && err != io.EOF {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}

	s.cfg.Update(func(c *config.Config) {
		if req.Enabled != nil {
			c.LCDHudEnabled = *req.Enabled
		}
		if req.CoexistRayhunter != nil {
			c.LCDCoexistRayhunter = *req.CoexistRayhunter
		}
		if req.HidePassword != nil {
			c.LCDHidePassword = *req.HidePassword
		}
		if req.InvertColors != nil {
			c.LCDInvertColors = *req.InvertColors
		}
		if req.AutoCycleSec != nil && *req.AutoCycleSec >= 0 && *req.AutoCycleSec <= 300 {
			c.LCDAutoCycleS = *req.AutoCycleSec
		}
		if req.IdleSleepSec != nil && *req.IdleSleepSec >= 0 && *req.IdleSleepSec <= 3600 {
			c.LCDIdleSleepS = *req.IdleSleepSec
		}
	})
	if s.cfgPath != "" {
		_ = s.cfg.Save(s.cfgPath)
	}

	if req.CoexistRayhunter != nil {
		s.lcd.SetCoexistRayhunter(*req.CoexistRayhunter)
	}
	if req.HidePassword != nil {
		s.lcd.SetHidePassword(*req.HidePassword)
	}
	if req.InvertColors != nil {
		s.lcd.SetInvertColors(*req.InvertColors)
	}
	if req.AutoCycleSec != nil {
		s.lcd.SetAutoCycleSec(*req.AutoCycleSec)
	}
	if req.IdleSleepSec != nil {
		s.lcd.SetIdleSleepSec(*req.IdleSleepSec)
	}
	if req.Enabled != nil {
		s.lcd.SetEnabled(*req.Enabled)
	}

	writeJSON(w, http.StatusOK, map[string]any{
		"ok":     true,
		"status": s.lcd.Status(),
	})
}

func (s *Server) handleLCDScreen(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "POST required", http.StatusMethodNotAllowed)
		return
	}
	if s.lcd == nil {
		writeJSON(w, http.StatusServiceUnavailable, map[string]any{"ok": false, "error": "lcd controller not initialized"})
		return
	}
	var req struct {
		Action string `json:"action"` // "next", "prev", "wake"
		Screen *int   `json:"screen"` // 0=Splash, 1=Status, 2=Alerts, 3=Node
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 1024)).Decode(&req); err != nil && err != io.EOF {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}

	switch strings.ToLower(strings.TrimSpace(req.Action)) {
	case "next":
		s.lcd.NextScreen()
	case "prev":
		s.lcd.PrevScreen()
	case "wake":
		s.lcd.Wake()
	default:
		if req.Screen != nil {
			s.lcd.SetScreen(lcd.ScreenID(*req.Screen))
		} else {
			s.lcd.NextScreen()
		}
	}

	writeJSON(w, http.StatusOK, map[string]any{
		"ok":     true,
		"status": s.lcd.Status(),
	})
}

func (s *Server) handleLCDFrame(w http.ResponseWriter, r *http.Request) {
	if s.lcd == nil {
		http.Error(w, "lcd controller not initialized", http.StatusNotFound)
		return
	}
	frame := s.lcd.FrameBytes()
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Cache-Control", "no-store")
	_, _ = w.Write(frame)
}
