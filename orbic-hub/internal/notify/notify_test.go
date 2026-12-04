package notify

import (
	"io"
	"net/http"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"rayscout/internal/config"
	"rayscout/internal/model"
)

type roundTripFunc func(*http.Request) (*http.Response, error)

func (f roundTripFunc) RoundTrip(r *http.Request) (*http.Response, error) { return f(r) }

func okResponse(req *http.Request) *http.Response {
	return &http.Response{
		StatusCode: http.StatusOK,
		Body:       io.NopCloser(strings.NewReader(`{"status":1}`)),
		Header:     make(http.Header),
		Request:    req,
	}
}

func TestShouldNotifyFiltering(t *testing.T) {
	cfg := *config.Default()
	cfg.NotifyMinSeverity = "warn"
	cfg.NotifyCategories = []string{"rayhunter", "alpr", "watchlist"}

	cases := []struct {
		name string
		a    model.Alert
		want bool
	}{
		{"high rayhunter allowed", model.Alert{Severity: model.SeverityHigh, Category: "rayhunter"}, true},
		{"warn cell anomaly maps to rayhunter", model.Alert{Severity: model.SeverityWarn, Category: "cell_anomaly"}, true},
		{"warn alpr allowed", model.Alert{Severity: model.SeverityWarn, Category: "alpr"}, true},
		{"info alpr filtered by min severity", model.Alert{Severity: model.SeverityInfo, Category: "alpr"}, false},
		{"high deauth filtered by disabled category", model.Alert{Severity: model.SeverityHigh, Category: "deauth"}, false},
		{"warn watchlist allowed", model.Alert{Severity: model.SeverityWarn, Category: "watchlist"}, true},
		{"warn low_battery filtered when battery disabled", model.Alert{Severity: model.SeverityWarn, Category: "low_battery"}, false},
	}

	for _, tc := range cases {
		if got := ShouldNotify(cfg, tc.a); got != tc.want {
			t.Errorf("%s: got %v, want %v", tc.name, got, tc.want)
		}
	}

	// HIGH-only mode should suppress WARN.
	cfg.NotifyMinSeverity = "high"
	if ShouldNotify(cfg, model.Alert{Severity: model.SeverityWarn, Category: "rayhunter"}) {
		t.Fatal("expected WARN to be suppressed when NotifyMinSeverity=high")
	}

	// Empty NotifyCategories should default to allowing all categories.
	cfg.NotifyMinSeverity = "info"
	cfg.NotifyCategories = nil
	if !ShouldNotify(cfg, model.Alert{Severity: model.SeverityInfo, Category: "low_battery"}) {
		t.Fatal("expected INFO low_battery to pass when categories empty and min=info")
	}
}

func TestSendNtfyRichPayloadAndAuth(t *testing.T) {
	var gotAuth, gotTitle, gotTags, gotPriority, gotClick, gotBody string
	d := NewDispatcher()
	d.httpClient = &http.Client{
		Transport: roundTripFunc(func(r *http.Request) (*http.Response, error) {
			gotAuth = r.Header.Get("Authorization")
			gotTitle = r.Header.Get("Title")
			gotTags = r.Header.Get("Tags")
			gotPriority = r.Header.Get("Priority")
			gotClick = r.Header.Get("Click")
			b, _ := io.ReadAll(r.Body)
			gotBody = string(b)
			return okResponse(r), nil
		}),
	}

	cfg := *config.Default()
	cfg.DeviceName = "Orbic-Field-1"
	cfg.NtfyURL = "https://ntfy.example.test/rayscout-test"
	cfg.NtfyToken = "tk_secret123"

	a := model.Alert{
		ID:        "a1",
		Timestamp: time.Now().UTC(),
		Severity:  model.SeverityHigh,
		Category:  "alpr",
		Title:     "Flock Safety ALPR",
		Detail:    "Detected B4:1E:52",
		DeviceID:  "B4:1E:52:AA:BB:CC",
		GPS:       &model.GPSFix{Latitude: 30.2672, Longitude: -97.7431, Valid: true},
	}

	if err := d.SendNtfy(cfg, a); err != nil {
		t.Fatalf("SendNtfy error: %v", err)
	}
	if gotAuth != "Bearer tk_secret123" {
		t.Fatalf("expected Bearer auth, got %q", gotAuth)
	}
	if !strings.Contains(gotTitle, "Flock Safety ALPR") || !strings.Contains(gotTitle, "Orbic-Field-1") {
		t.Fatalf("unexpected Title: %q", gotTitle)
	}
	if gotTags != "camera,eyes" {
		t.Fatalf("expected camera,eyes tags, got %q", gotTags)
	}
	if gotPriority != "urgent" {
		t.Fatalf("expected urgent priority, got %q", gotPriority)
	}
	if !strings.Contains(gotClick, "maps.google.com/?q=30.267200,-97.743100") {
		t.Fatalf("expected Google Maps Click URL, got %q", gotClick)
	}
	if !strings.Contains(gotBody, "B4:1E:52:AA:BB:CC") {
		t.Fatalf("expected device ID in body, got %q", gotBody)
	}

	// Verify user:pass automatically switches to Basic auth.
	cfg.NtfyToken = "admin:superpass"
	if err := d.SendNtfy(cfg, a); err != nil {
		t.Fatalf("SendNtfy basic auth error: %v", err)
	}
	if !strings.HasPrefix(gotAuth, "Basic ") {
		t.Fatalf("expected Basic auth for user:pass, got %q", gotAuth)
	}
}

func TestSendPushoverRichPayloadAndCooldown(t *testing.T) {
	var hits atomic.Int32
	var lastForm map[string]string
	d := NewDispatcher()
	d.SetPushoverEndpoint("https://pushover.example.test/1/messages.json")
	d.httpClient = &http.Client{
		Transport: roundTripFunc(func(r *http.Request) (*http.Response, error) {
			hits.Add(1)
			_ = r.ParseForm()
			lastForm = map[string]string{
				"token":    r.FormValue("token"),
				"user":     r.FormValue("user"),
				"device":   r.FormValue("device"),
				"title":    r.FormValue("title"),
				"message":  r.FormValue("message"),
				"priority": r.FormValue("priority"),
				"retry":    r.FormValue("retry"),
				"expire":   r.FormValue("expire"),
				"sound":    r.FormValue("sound"),
				"url":      r.FormValue("url"),
			}
			return okResponse(r), nil
		}),
	}

	cfg := *config.Default()
	cfg.DeviceName = "Orbic-Primary"
	cfg.PushoverAppToken = "app-token-xyz"
	cfg.PushoverUserKey = "user-key-abc"
	cfg.PushoverDevice = "iphone"
	cfg.PushoverSound = "auto"
	cfg.PushoverEmergency = true
	cfg.NotifyCooldownS = 60

	alert := model.Alert{
		ID:        "rh-1",
		Timestamp: time.Now().UTC(),
		Severity:  model.SeverityHigh,
		Category:  "rayhunter",
		Title:     "EFF Rayhunter Cellular Warning",
		Detail:    "Possible 2G downgrade detected",
		DeviceID:  "310410_1234",
		GPS:       &model.GPSFix{Latitude: 30.2672, Longitude: -97.7431, Valid: true},
	}

	d.SendAlert(cfg, alert)
	// Second identical alert within cooldown must be suppressed.
	d.SendAlert(cfg, alert)

	if hits.Load() != 1 {
		t.Fatalf("expected 1 pushover request due to cooldown, got %d", hits.Load())
	}
	if lastForm["token"] != "app-token-xyz" || lastForm["user"] != "user-key-abc" || lastForm["device"] != "iphone" {
		t.Fatalf("unexpected pushover credentials/device: %+v", lastForm)
	}
	if lastForm["priority"] != "2" || lastForm["retry"] != "60" || lastForm["expire"] != "600" {
		t.Fatalf("expected emergency priority=2 with retry/expire, got %+v", lastForm)
	}
	if lastForm["sound"] != "siren" {
		t.Fatalf("expected auto sound 'siren' for rayhunter, got %q", lastForm["sound"])
	}
	if !strings.Contains(lastForm["url"], "maps.google.com/?q=30.267200,-97.743100") {
		t.Fatalf("expected Google Maps URL, got %q", lastForm["url"])
	}

	// Custom watchlist alert with explicit sound override should pass and use its custom sound.
	wlAlert := model.Alert{
		ID:        "wl-1",
		Timestamp: time.Now().UTC(),
		Severity:  model.SeverityWarn,
		Category:  "watchlist",
		Title:     "Watchlist: Target Van",
		Detail:    "Matched custom pattern",
		DeviceID:  "AA:BB:CC:11:22:33",
		Sound:     "cosmic",
	}
	d.SendAlert(cfg, wlAlert)
	if hits.Load() != 2 {
		t.Fatalf("expected second distinct alert to push, got %d hits", hits.Load())
	}
	if lastForm["sound"] != "cosmic" || lastForm["priority"] != "0" {
		t.Fatalf("expected custom sound 'cosmic' and priority '0', got %+v", lastForm)
	}
}
