package config

import (
	"encoding/json"
	"os"
	"path/filepath"
	"sync"

	"rayscout/internal/model"
)

// Config holds runtime configuration for the RayScout Orbic Hub.
type Config struct {
	mu sync.RWMutex `json:"-"`

	ListenAddr       string `json:"listen_addr"`
	NMEAListenAddr   string `json:"nmea_listen_addr"` // TCP/UDP NMEA GPS listener (e.g. ":10110")
	DataDir          string `json:"data_dir"`
	RulesPath        string `json:"rules_path"`
	CellBaselinePath string `json:"cell_baseline_path"`

	// Collectors
	WiFiInterface     string `json:"wifi_interface"`
	WiFiScanIntervalS int    `json:"wifi_scan_interval_s"`
	CellATPort        string `json:"cell_at_port"` // Auto-detected if empty
	CellPollIntervalS int    `json:"cell_poll_interval_s"`

	// Rayhunter Integration
	RayhunterURL        string `json:"rayhunter_url"`
	RayhunterForwardGPS bool   `json:"rayhunter_forward_gps"`

	// Native Orbic RC400L 128x128 LCD HUD (/dev/fb0)
	LCDHudEnabled       bool `json:"lcd_hud_enabled"`
	LCDCoexistRayhunter bool `json:"lcd_coexist_rayhunter"` // Preserve top 16px for EFF Rayhunter bar
	LCDHidePassword     bool `json:"lcd_hide_password"`     // Mask Wi-Fi/Admin password on Screen 5 (Video Mode)
	LCDInvertColors     bool `json:"lcd_invert_colors"`     // Software RGB565 invert for ST7735S glass variants
	LCDAutoCycleS       int  `json:"lcd_auto_cycle_s"`      // Optional auto-rotate interval in seconds (0 = button/manual)
	LCDIdleSleepS       int  `json:"lcd_idle_sleep_s"`      // Optional battery-only idle sleep in seconds (0 = always on)

	// Detection Thresholds
	CoMovingMinCells     int     `json:"comoving_min_cells"`      // Distinct cell towers before alerting
	CoMovingMinDistM     float64 `json:"comoving_min_dist_m"`     // Minimum GPS travel distance (meters)
	CoMovingMinDurationS int     `json:"comoving_min_duration_s"` // Minimum time span (seconds)
	DeauthAlertThreshold int     `json:"deauth_alert_threshold"`  // Deauth frames per S3 batch to trigger alert

	// Uploaders & Notifications
	WiGLEAuthToken     string   `json:"wigle_auth_token"`     // Encoded API token from wigle.net/account
	WiGLEDonate        bool     `json:"wigle_donate"`
	WDGWarsURL         string   `json:"wdgwars_url"`          // e.g. https://wdgwars.pl/api/upload-csv
	WDGWarsToken       string   `json:"wdgwars_token"`        // Profile API token
	WardriftURL        string   `json:"wardrift_url"`         // e.g. https://wardrift.net
	WardriftLoginPath  string   `json:"wardrift_login_path"`  // e.g. /api/login
	WardriftUploadPath string   `json:"wardrift_upload_path"` // e.g. /api/upload
	WardriftUsername   string   `json:"wardrift_username"`
	WardriftPassword   string   `json:"wardrift_password"`
	NtfyURL            string                 `json:"ntfy_url"`             // Optional ntfy.sh or self-hosted ntfy topic URL
	NtfyToken          string                 `json:"ntfy_token"`           // Optional Bearer token or user:pass for private ntfy servers
	PushoverAppToken   string                 `json:"pushover_app_token"`   // Optional Pushover Application API token
	PushoverUserKey    string                 `json:"pushover_user_key"`    // Optional Pushover User/Group key
	PushoverDevice     string                 `json:"pushover_device"`      // Optional Pushover target device name
	PushoverSound      string                 `json:"pushover_sound"`       // Optional Pushover sound ("auto", "siren", "alien", "pushover", etc.)
	PushoverEmergency  bool                   `json:"pushover_emergency"`   // Send HIGH alerts as Priority 2 (bypass Silent/DND until acked)
	NotifyMinSeverity  string                 `json:"notify_min_severity"`  // "high", "warn" (default), or "info"
	NotifyCategories   []string               `json:"notify_categories"`    // Enabled notification category groups (empty = all)
	NotifyCooldownS    int                    `json:"notify_cooldown_s"`    // Minimum seconds between identical push notifications (default 60)
	LowBatteryPct      int                    `json:"low_battery_pct"`      // Orbic low-battery alert threshold % (0 disables, default 20)
	ATAKHost           string                 `json:"atak_host"`            // Optional ATAK/WinTAK CoT UDP host or multicast (e.g. 239.2.3.1)
	ATAKPort           int                    `json:"atak_port"`            // Default 6969
	DiscordWebhook     string                 `json:"discord_webhook"`      // Optional Discord webhook URL
	TelegramBotToken   string                 `json:"telegram_bot_token"`   // Optional Telegram Bot token
	TelegramChatID     string                 `json:"telegram_chat_id"`     // Optional Telegram chat ID
	DeviceName         string                 `json:"device_name"`          // Metadata tag written to WiGLE CSV header
	PeerHubURL         string                 `json:"peer_hub_url"`         // Optional upstream Primary RayScout Hub URL (e.g. http://100.x.y.z:8090)
	PeerSyncToken      string                 `json:"peer_sync_token"`      // Optional shared secret for multi-Orbic mesh sync
	WhitelistMACs      []string               `json:"whitelist_macs"`       // Own devices ignored by co-moving detector
	TrustedNetworks    []model.TrustedNetwork `json:"trusted_networks"`     // Known SSIDs/BSSIDs watched for Evil-Twin attacks
	Watchlist          []model.WatchlistRule  `json:"watchlist"`            // Custom MAC/OUI/SSID/BLE/keyword notification triggers
}

// DefaultNotifyCategories lists all supported notification category groups.
func DefaultNotifyCategories() []string {
	return []string{
		"rayhunter",
		"alpr",
		"wifi_attack",
		"trackers",
		"mesh",
		"drones",
		"watchlist",
		"battery",
	}
}

// Default returns sensible defaults tuned for the Orbic RC400L running Rayhunter.
func Default() *Config {
	return &Config{
		ListenAddr:           ":8090",
		NMEAListenAddr:       ":10110",
		DataDir:              "/data/rayscout/data",
		RulesPath:            "/data/rayscout/rules.json",
		CellBaselinePath:     "/data/rayscout/cell_baseline.csv",
		WiFiInterface:        "wlan0",
		WiFiScanIntervalS:    8,
		CellATPort:           "",
		CellPollIntervalS:    10,
		RayhunterURL:         "http://127.0.0.1:8080",
		RayhunterForwardGPS:  true,
		LCDHudEnabled:        true,
		LCDCoexistRayhunter:  true,
		LCDHidePassword:      false,
		LCDAutoCycleS:        0,
		LCDIdleSleepS:        0,
		CoMovingMinCells:     3,
		CoMovingMinDistM:     800,
		CoMovingMinDurationS: 300,
		DeauthAlertThreshold: 15,
		WiGLEDonate:          true,
		WDGWarsURL:           "https://wdgwars.pl/api/upload-csv",
		WardriftURL:          "https://wardrift.net",
		WardriftLoginPath:    "/api/login",
		WardriftUploadPath:   "/api/upload",
		PushoverSound:        "auto",
		NotifyMinSeverity:    "warn",
		NotifyCategories:     DefaultNotifyCategories(),
		NotifyCooldownS:      60,
		LowBatteryPct:        20,
		ATAKPort:             6969,
		DeviceName:           "RayScout-Orbic-RC400L",
		WhitelistMACs:        []string{},
		TrustedNetworks:      []model.TrustedNetwork{},
		Watchlist:            []model.WatchlistRule{},
	}
}

// Load reads config from path, creating defaults if missing.
func Load(path string) (*Config, error) {
	cfg := Default()
	data, err := os.ReadFile(path)
	if err != nil {
		if os.IsNotExist(err) {
			return cfg, nil
		}
		return nil, err
	}
	if err := json.Unmarshal(data, cfg); err != nil {
		return nil, err
	}
	return cfg, nil
}

// Save writes the current config atomically to disk.
func (c *Config) Save(path string) error {
	c.mu.RLock()
	defer c.mu.RUnlock()

	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	data, err := json.MarshalIndent(c, "", "  ")
	if err != nil {
		return err
	}
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, data, 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

// Snapshot returns a thread-safe shallow copy of settings.
func (c *Config) Snapshot() Config {
	c.mu.RLock()
	defer c.mu.RUnlock()
	cp := *c
	cp.WhitelistMACs = append([]string(nil), c.WhitelistMACs...)
	cp.TrustedNetworks = append([]model.TrustedNetwork(nil), c.TrustedNetworks...)
	cp.NotifyCategories = append([]string(nil), c.NotifyCategories...)
	cp.Watchlist = append([]model.WatchlistRule(nil), c.Watchlist...)
	return cp
}

// Update applies a mutation safely under write lock.
func (c *Config) Update(fn func(*Config)) {
	c.mu.Lock()
	defer c.mu.Unlock()
	fn(c)
}

// IsWhitelisted reports whether a normalized MAC address is whitelisted.
func (c *Config) IsWhitelisted(mac string) bool {
	c.mu.RLock()
	defer c.mu.RUnlock()
	for _, w := range c.WhitelistMACs {
		if w == mac {
			return true
		}
	}
	return false
}
