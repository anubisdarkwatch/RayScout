package model

import "time"

// RadioType matches WiGLE v1.6 types plus extended sensor telemetry types.
type RadioType string

const (
	RadioWiFi      RadioType = "WIFI"
	RadioBLE       RadioType = "BLE"
	RadioLTE       RadioType = "LTE"
	RadioGSM       RadioType = "GSM"
	RadioWCDMA     RadioType = "WCDMA"
	RadioNR        RadioType = "NR"
	RadioWiFiProbe RadioType = "WIFI_PROBE"
	RadioLoRa      RadioType = "LORA"
)

// GPSFix represents the latest geographic position from any GPS source.
type GPSFix struct {
	Latitude  float64   `json:"lat"`
	Longitude float64   `json:"lon"`
	Altitude  float64   `json:"alt"`
	Accuracy  float64   `json:"acc"`
	Speed     float64   `json:"speed,omitempty"`
	Source    string    `json:"source"`
	Timestamp time.Time `json:"timestamp"`
	Valid     bool      `json:"valid"`
}

// RemoteIDInfo holds decoded ASTM F3411 / OpenDroneID telemetry from Wi-Fi or BLE.
type RemoteIDInfo struct {
	BasicID     string  `json:"basic_id,omitempty"`
	IDType      string  `json:"id_type,omitempty"`
	DroneLat    float64 `json:"drone_lat,omitempty"`
	DroneLon    float64 `json:"drone_lon,omitempty"`
	DroneAltM   float64 `json:"drone_alt_m,omitempty"`
	SpeedMS     float64 `json:"speed_ms,omitempty"`
	HeadingDeg  float64 `json:"heading_deg,omitempty"`
	OperatorLat float64 `json:"operator_lat,omitempty"`
	OperatorLon float64 `json:"operator_lon,omitempty"`
	HasLocation bool    `json:"has_location,omitempty"`
	HasOperator bool    `json:"has_operator,omitempty"`
}

// TrustedNetwork defines a user's legitimate Wi-Fi network for Evil-Twin monitoring.
type TrustedNetwork struct {
	SSID             string   `json:"ssid"`
	AllowedBSSIDs    []string `json:"allowed_bssids"`
	RequireEncrypted bool     `json:"require_encrypted"`
}

// WatchlistRule defines a custom user-defined RF notification trigger
// matching any MAC, OUI, SSID, BLE name, vendor, or keyword.
type WatchlistRule struct {
	ID       string   `json:"id"`
	Label    string   `json:"label"`
	Pattern  string   `json:"pattern"`
	Severity Severity `json:"severity,omitempty"` // "high", "warn" (default), "info"
	Sound    string   `json:"sound,omitempty"`    // Optional Pushover sound override
}

// Observation is a normalized wireless sighting from Orbic or XIAO ESP32-S3.
type Observation struct {
	Type           RadioType     `json:"type"`
	ID             string        `json:"id"`                       // BSSID, BLE MAC, Cell key (MCCMNC_TAC_CID), or LoRa ID
	Name           string        `json:"name"`                     // SSID, BLE device name, or carrier/operator name
	AuthMode       string        `json:"auth_mode"`                // WiGLE AuthMode e.g. [WPA2-PSK-CCMP][ESS], [BLE], LTE
	Channel        int           `json:"channel"`                  // Wi-Fi/BLE channel or 0 for cellular
	Frequency      int           `json:"frequency"`                // MHz (e.g. 2437, 5180, 2402, 906)
	RSSI           int           `json:"rssi"`                     // dBm
	OUI            string        `json:"oui,omitempty"`            // First 3 octets uppercase e.g. "AA:BB:CC"
	Vendor         string        `json:"vendor,omitempty"`         // Offline OUI vendor resolution
	VendorIEs      []string      `json:"vendor_ies,omitempty"`     // Hex OUI tags seen in beacon vendor IEs e.g. "FA:0B:BC"
	RemoteIDHex    string        `json:"rid_hex,omitempty"`        // Raw ASTM F3411 hex bytes (Wi-Fi FA:0B:BC or BLE 0xFFFA)
	RemoteID       *RemoteIDInfo `json:"remote_id,omitempty"`      // Decoded OpenDroneID telemetry
	ManufacturerID string        `json:"mfg_id,omitempty"`         // BLE company ID hex e.g. "0x004C"
	TrackerTag     string        `json:"tracker_tag,omitempty"`    // Verified BLE tracker tag: "airtag_separated", "tile", "smarttag", "chipolo"
	ServiceUUIDs   []string      `json:"service_uuids,omitempty"`  // BLE GATT service UUIDs
	CellMCC        int           `json:"cell_mcc,omitempty"`
	CellMNC        int           `json:"cell_mnc,omitempty"`
	CellTAC        int           `json:"cell_tac,omitempty"`
	CellCID        int           `json:"cell_cid,omitempty"`
	CellPCI        int           `json:"cell_pci,omitempty"`
	NeighborCount  int           `json:"neighbor_count,omitempty"`
	FirstSeen      time.Time     `json:"first_seen"`
	LastSeen       time.Time     `json:"last_seen"`
	AgeMS          int64         `json:"age_ms,omitempty"` // Sighting delay in ms for GPS back-dating on relay nodes
	RawHex         string        `json:"raw_hex,omitempty"`
	SeenCount      int           `json:"seen_count"`
	BestRSSI       int           `json:"best_rssi"`
	GPS            *GPSFix       `json:"gps,omitempty"`
	Source         string        `json:"source"` // "orbic_wifi", "orbic_cell", "xiao_ble", "xiao_probe", "xiao_lora"
}

// TrackerSummary powers the dedicated BLE Tracker Proximity panel.
type TrackerSummary struct {
	ID         string    `json:"id"`
	Kind       string    `json:"kind"` // AirTag, Tile, SmartTag, Chipolo
	Name       string    `json:"name,omitempty"`
	Vendor     string    `json:"vendor,omitempty"`
	RSSI       int       `json:"rssi"`
	PrevRSSI   int       `json:"prev_rssi"`
	BestRSSI   int       `json:"best_rssi"`
	Trend      string    `json:"trend"` // "closer", "away", "steady"
	FirstSeen  time.Time `json:"first_seen"`
	LastSeen   time.Time `json:"last_seen"`
	DurationS  int64     `json:"duration_s"`
	SeenCount  int       `json:"seen_count"`
	CellCount  int       `json:"cell_count"`
	GPS        *GPSFix   `json:"gps,omitempty"`
}

// ProbeProfile aggregates Wi-Fi Probe Requests by client MAC address.
type ProbeProfile struct {
	ClientMAC   string    `json:"client_mac"`
	Vendor      string    `json:"vendor,omitempty"`
	ProbedSSIDs []string  `json:"probed_ssids"`
	LastRSSI    int       `json:"last_rssi"`
	SeenCount   int       `json:"seen_count"`
	FirstSeen   time.Time `json:"first_seen"`
	LastSeen    time.Time `json:"last_seen"`
}

// DriveTelemetry reports live wardriving distance and discovery velocity.
type DriveTelemetry struct {
	DistanceMeters  float64 `json:"distance_m"`
	DistanceMiles   float64 `json:"distance_mi"`
	DurationSeconds int64   `json:"duration_s"`
	NetworksPerMin  float64 `json:"networks_per_min"`
	TotalSightings  int64   `json:"total_sightings"`
	UniqueDevices   int     `json:"unique_devices"`
}

// RSSISample stores one timestamped signal reading for Geiger Foxhunt mode.
type RSSISample struct {
	Timestamp time.Time `json:"ts"`
	RSSI      int       `json:"rssi"`
}

// DeviceHuntInfo returns full live telemetry + rolling RSSI sparkline for a locked target.
type DeviceHuntInfo struct {
	Observation Observation  `json:"observation"`
	History     []RSSISample `json:"history"`
	Trend       string       `json:"trend"` // "closer", "away", "steady"
	AgeSec      int64        `json:"age_s"`
}

// ChannelStat counts Wi-Fi networks operating on a specific channel.
type ChannelStat struct {
	Channel int    `json:"channel"`
	Band    string `json:"band"` // "2.4GHz" or "5GHz"
	Count   int    `json:"count"`
}

// PineappleSuspect flags a single BSSID broadcasting many distinct SSIDs (Karma / Wi-Fi Pineapple heuristic).
type PineappleSuspect struct {
	BSSID     string    `json:"bssid"`
	Vendor    string    `json:"vendor,omitempty"`
	SSIDs     []string  `json:"ssids"`
	RSSI      int       `json:"rssi"`
	LastSeen  time.Time `json:"last_seen"`
}

// AnalyticsSnapshot powers the Channel Congestion, Security Posture & Pineapple Analyzer panel.
type AnalyticsSnapshot struct {
	Channels          []ChannelStat      `json:"channels"`
	Security          map[string]int     `json:"security"` // WPA3, WPA2, WPA, WEP, OPEN, HIDDEN
	PineappleSuspects []PineappleSuspect `json:"pineapple_suspects"`
}

// SessionReplay bundles a saved session's GPS path, observations, and alerts for Map replay & heatmaps.
type SessionReplay struct {
	SessionID    string        `json:"session_id"`
	Track        []GPSFix      `json:"track"`
	Observations []Observation `json:"observations"`
	Alerts       []Alert       `json:"alerts"`
}

// Severity classifies detection alert priority.
type Severity string

const (
	SeverityInfo Severity = "info"
	SeverityWarn Severity = "warn"
	SeverityHigh Severity = "high"
)

// Alert represents a real-time detection event.
type Alert struct {
	ID          string    `json:"id"`
	Timestamp   time.Time `json:"timestamp"`
	Severity    Severity  `json:"severity"`
	Category    string    `json:"category"` // co_moving, cell_anomaly, signature, alpr, remote_id, deauth, rayhunter, tracker, evil_twin, pineapple, mesh_lora, mesh_peer, watchlist, low_battery
	Title       string    `json:"title"`
	Detail      string    `json:"detail"`
	DeviceID    string    `json:"device_id,omitempty"`
	Sound       string    `json:"sound,omitempty"` // Optional Pushover sound override
	GPS         *GPSFix   `json:"gps,omitempty"`
	Acked       bool      `json:"acked"`
	RelayedLoRa bool      `json:"relayed_lora"`
}

// SessionInfo summarizes a persisted wardriving session on disk.
type SessionInfo struct {
	ID        string    `json:"id"`
	StartedAt time.Time `json:"started_at"`
	UpdatedAt time.Time `json:"updated_at"`
	SizeBytes int64     `json:"size_bytes"`
	Active    bool      `json:"active"`
}

// CompanionIngestBatch is posted by one or more XIAO ESP32-S3 (+ optional Wio-SX1262) nodes.
type CompanionIngestBatch struct {
	NodeID       string        `json:"node_id"`
	Role         string        `json:"role,omitempty"` // "all", "ble_probe", "lora_gps"
	HasLoRa      bool          `json:"has_lora"`
	HasGPS       bool          `json:"has_gps"`
	HasOLED      bool          `json:"has_oled,omitempty"`
	UptimeSec    int64         `json:"uptime_sec"`
	DeauthFrames int           `json:"deauth_frames"`
	GPS          *GPSFix       `json:"gps,omitempty"`
	Observations []Observation `json:"observations"`
}

// CompanionStatus tracks the health of each connected XIAO companion node.
type CompanionStatus struct {
	Connected    bool      `json:"connected"`
	NodeID       string    `json:"node_id"`
	Role         string    `json:"role,omitempty"`
	HasLoRa      bool      `json:"has_lora"`
	HasGPS       bool      `json:"has_gps"`
	HasOLED      bool      `json:"has_oled,omitempty"`
	LastSeen     time.Time `json:"last_seen"`
	TotalBatches int64     `json:"total_batches"`
	TotalDeauths int64     `json:"total_deauths"`
	LastRemoteIP string    `json:"last_remote_ip"`
}

// CompanionIngestResponse returns pending high-priority LoRa relay messages and alert level to XIAO.
type CompanionIngestResponse struct {
	Status     string   `json:"status"`
	Accepted   int      `json:"accepted"`
	AlertLevel int      `json:"alert_level"` // 0=normal, 1=warn, 2=high (drives XIAO LED/buzzer!)
	TotalWiFi  int      `json:"total_wifi"`  // Displayed on optional XIAO OLED HUD
	TotalBLE   int      `json:"total_ble"`
	TotalCell  int      `json:"total_cell"`
	LoRaAlerts []string `json:"lora_alerts,omitempty"`
}

// RayhunterStatus summarizes health and live heuristic analysis polled from local EFF Rayhunter daemon.
type RayhunterStatus struct {
	Reachable       bool      `json:"reachable"`
	URL             string    `json:"url"`
	Version         string    `json:"version,omitempty"`
	ActiveRecording bool      `json:"active_recording"`
	CurrentCapture  string    `json:"current_capture,omitempty"`
	CaptureBytes    int64     `json:"capture_bytes,omitempty"`
	LastMessageTime string    `json:"last_message_time,omitempty"`
	AnalyzedPackets int       `json:"analyzed_packets,omitempty"`
	TotalCaptures   int       `json:"total_captures"`
	WarningCount    int       `json:"warning_count"`
	HighWarnings    int       `json:"high_warnings"`
	MediumWarnings  int       `json:"medium_warnings"`
	LowWarnings     int       `json:"low_warnings"`
	LatestWarning   string    `json:"latest_warning,omitempty"`
	BatteryLevel    int       `json:"battery_level"`
	BatteryPlugged  bool      `json:"battery_plugged"`
	DiskUsedPercent string    `json:"disk_used_percent,omitempty"`
	LastChecked     time.Time `json:"last_checked"`
	LastError       string    `json:"last_error,omitempty"`
}

// MeshPeerStatus tracks another RayScout Orbic Hub linked over IP or 915 MHz LoRa.
type MeshPeerStatus struct {
	NodeName          string    `json:"node_name"`
	Connected         bool      `json:"connected"`
	Transport         string    `json:"transport"` // "ip" or "lora"
	LastSeen          time.Time `json:"last_seen"`
	RemoteIP          string    `json:"remote_ip,omitempty"`
	RayhunterOK       bool      `json:"rayhunter_ok"`
	RayhunterWarnings int       `json:"rayhunter_warnings"`
	BatteryLevel      int       `json:"battery_level"`
	TotalObs          int       `json:"total_obs"`
	GPS               *GPSFix   `json:"gps,omitempty"`
}

// MeshIngestBatch is periodically synced from secondary Orbic Hubs to a primary Hub.
type MeshIngestBatch struct {
	NodeName     string           `json:"node_name"`
	Version      string           `json:"version,omitempty"`
	UptimeSec    int64            `json:"uptime_sec,omitempty"`
	TotalObs     int              `json:"total_obs,omitempty"`
	GPS          *GPSFix          `json:"gps,omitempty"`
	Rayhunter    *RayhunterStatus `json:"rayhunter,omitempty"`
	Observations []Observation    `json:"observations,omitempty"`
	Alerts       []Alert          `json:"alerts,omitempty"`
}
