package detect

import (
	"encoding/csv"
	"encoding/json"
	"fmt"
	"math"
	"os"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"rayscout/internal/config"
	"rayscout/internal/model"
	"rayscout/internal/notify"
	"rayscout/internal/oui"
	"rayscout/internal/store"
)

// RuleFile matches rules.json format.
type RuleFile struct {
	Version     string `json:"version"`
	Description string `json:"description"`
	Rules       []Rule `json:"rules"`
}

// Rule defines a single passive RF signature rule.
type Rule struct {
	ID                   string   `json:"id"`
	Name                 string   `json:"name"`
	Category             string   `json:"category"`
	Severity             string   `json:"severity"`
	RadioTypes           []string `json:"radio_types"`
	OUIs                 []string `json:"ouis,omitempty"`
	NameSubstrings       []string `json:"name_substrings,omitempty"`
	NameRegexes          []string `json:"name_regexes,omitempty"`
	VendorIEs            []string `json:"vendor_ies,omitempty"`
	MfgIDs               []string `json:"mfg_ids,omitempty"`
	TrackerTags          []string `json:"tracker_tags,omitempty"`
	ServiceUUIDs         []string `json:"service_uuids,omitempty"`
	RequireOpen          bool     `json:"require_open,omitempty"`
	RequireAllConditions bool     `json:"require_all_conditions,omitempty"`
	Description          string   `json:"description,omitempty"`

	compiledRegexes []*regexp.Regexp
}

type coMovingTrack struct {
	FirstSeen time.Time
	LastSeen  time.Time
	FirstGPS  *model.GPSFix
	Cells     map[string]struct{}
	MaxDistM  float64
	Alerted   bool
}

type trackerState struct {
	Kind      string
	Name      string
	Vendor    string
	RSSI      int
	PrevRSSI  int
	BestRSSI  int
	FirstSeen time.Time
	LastSeen  time.Time
	SeenCount int
	GPS       *model.GPSFix
}

type probeState struct {
	Vendor    string
	SSIDs     map[string]struct{}
	LastRSSI  int
	SeenCount int
	FirstSeen time.Time
	LastSeen  time.Time
}

// Engine holds live observations, alerts, signature rules, co-moving state,
// cell-tower baseline state, GPS track breadcrumbs, multi-XIAO registry,
// tracker proximity, probe profiles, session store, and LoRa queue.
type Engine struct {
	mu             sync.RWMutex
	cfg            *config.Config
	sessStore      *store.SessionStore
	startedAt      time.Time
	totalSightings int64
	distanceMeters float64
	observations   map[string]*model.Observation // key: TYPE|ID
	alerts         []model.Alert
	alertCooldown  map[string]time.Time
	loraQueue      []string
	lorawanTracker *LoRaWANTracker
	track          []model.GPSFix
	gpsHistory     []model.GPSFix // Timestamped ring buffer for AgeMS back-dating
	rules          RuleFile
	coMoving       map[string]*coMovingTrack
	trackers       map[string]*trackerState
	probes         map[string]*probeState
	rssiHistory    map[string][]model.RSSISample
	bssidSSIDs     map[string]map[string]struct{}
	currentCellID  string
	prevCellType   model.RadioType
	prevNeighbors  int
	baselineCells  map[string]bool // loaded from cell_baseline.csv if present
	companions     map[string]*model.CompanionStatus
	meshPeers      map[string]*model.MeshPeerStatus
	dispatcher     *notify.Dispatcher
	onNewObs       func(model.Observation)
}

func NewEngine(cfg *config.Config, onNewObs func(model.Observation)) *Engine {
	e := &Engine{
		cfg:           cfg,
		startedAt:     time.Now().UTC(),
		observations:  make(map[string]*model.Observation),
		alerts:        make([]model.Alert, 0, 128),
		alertCooldown: make(map[string]time.Time),
		loraQueue:      make([]string, 0, 32),
		lorawanTracker: NewLoRaWANTracker(),
		track:          make([]model.GPSFix, 0, 256),
		gpsHistory:     make([]model.GPSFix, 0, 256),
		coMoving:      make(map[string]*coMovingTrack),
		trackers:      make(map[string]*trackerState),
		probes:        make(map[string]*probeState),
		rssiHistory:   make(map[string][]model.RSSISample),
		bssidSSIDs:    make(map[string]map[string]struct{}),
		baselineCells: make(map[string]bool),
		companions:    make(map[string]*model.CompanionStatus),
		meshPeers:     make(map[string]*model.MeshPeerStatus),
		dispatcher:    notify.NewDispatcher(),
		onNewObs:      onNewObs,
	}
	_ = e.LoadRules(cfg.Snapshot().RulesPath)
	_ = e.LoadCellBaseline(cfg.Snapshot().CellBaselinePath)
	return e
}

// AttachStore connects crash-safe disk persistence and restores any active session.
func (e *Engine) AttachStore(s *store.SessionStore) int {
	if s == nil {
		return 0
	}
	e.mu.Lock()
	e.sessStore = s
	e.mu.Unlock()

	obsList, alertList, err := s.Load(s.CurrentID())
	if err != nil {
		return 0
	}
	e.mu.Lock()
	for i := range obsList {
		o := obsList[i]
		if o.Vendor == "" {
			o.Vendor = oui.Lookup(o.ID)
		}
		e.observations[string(o.Type)+"|"+o.ID] = &o
	}
	if len(alertList) > 250 {
		alertList = alertList[:250]
	}
	e.alerts = alertList
	e.mu.Unlock()
	return len(obsList)
}

// StartNewSession clears in-memory session data and rolls a fresh disk journal.
func (e *Engine) StartNewSession() (string, error) {
	var newID string
	var err error
	e.mu.Lock()
	st := e.sessStore
	e.observations = make(map[string]*model.Observation)
	e.alerts = make([]model.Alert, 0, 128)
	e.alertCooldown = make(map[string]time.Time)
	e.coMoving = make(map[string]*coMovingTrack)
	e.trackers = make(map[string]*trackerState)
	e.probes = make(map[string]*probeState)
	e.track = make([]model.GPSFix, 0, 256)
	e.startedAt = time.Now().UTC()
	e.totalSightings = 0
	e.distanceMeters = 0
	e.mu.Unlock()
	if st != nil {
		newID, err = st.StartNew()
	}
	return newID, err
}

// RecordTrackPoint appends a GPS fix to the breadcrumb route if moved >= 15m.
func (e *Engine) RecordTrackPoint(fix *model.GPSFix) {
	if fix == nil || !fix.Valid {
		return
	}
	e.mu.Lock()
	defer e.mu.Unlock()
	if len(e.track) > 0 {
		last := e.track[len(e.track)-1]
		d := haversineMeters(last.Latitude, last.Longitude, fix.Latitude, fix.Longitude)
		if d < 15 {
			return
		}
		if d < 50000 { // guard against sudden GPS cold-start jump
			e.distanceMeters += d
		}
	}
	e.track = append(e.track, *fix)
	if len(e.track) > 500 {
		e.track = e.track[len(e.track)-500:]
	}
}

// TrackPoints returns the GPS breadcrumb trail for the Live Map tab.
func (e *Engine) TrackPoints() []model.GPSFix {
	e.mu.RLock()
	defer e.mu.RUnlock()
	cp := make([]model.GPSFix, len(e.track))
	copy(cp, e.track)
	return cp
}

// LoadRules loads signature rules from a JSON file.
func (e *Engine) LoadRules(path string) error {
	if path == "" {
		return nil
	}
	data, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	var rf RuleFile
	if err := json.Unmarshal(data, &rf); err != nil {
		return err
	}
	compileRuleRegexes(&rf)
	e.mu.Lock()
	e.rules = rf
	e.mu.Unlock()
	return nil
}

// SaveAndReloadRules validates, persists, and hot-reloads rules.json.
func (e *Engine) SaveAndReloadRules(path string, raw []byte) error {
	var rf RuleFile
	if err := json.Unmarshal(raw, &rf); err != nil {
		return err
	}
	compileRuleRegexes(&rf)
	if path != "" {
		if err := os.WriteFile(path, raw, 0o644); err != nil {
			return err
		}
	}
	e.mu.Lock()
	e.rules = rf
	e.mu.Unlock()
	return nil
}

func compileRuleRegexes(rf *RuleFile) {
	for i := range rf.Rules {
		rf.Rules[i].compiledRegexes = nil
		for _, pat := range rf.Rules[i].NameRegexes {
			if pat == "" {
				continue
			}
			if re, err := regexp.Compile(pat); err == nil {
				rf.Rules[i].compiledRegexes = append(rf.Rules[i].compiledRegexes, re)
			}
		}
	}
}

// Rules returns a copy of the active rule set.
func (e *Engine) Rules() RuleFile {
	e.mu.RLock()
	defer e.mu.RUnlock()
	return e.rules
}

// LoadCellBaseline loads an optional regional CSV of known cell towers (MCC,MNC,TAC,CID,...).
func (e *Engine) LoadCellBaseline(path string) error {
	if path == "" {
		return nil
	}
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()

	r := csv.NewReader(f)
	r.FieldsPerRecord = -1
	rows, err := r.ReadAll()
	if err != nil {
		return err
	}
	loaded := make(map[string]bool, len(rows))
	for i, row := range rows {
		if i == 0 && len(row) > 0 && strings.EqualFold(strings.TrimSpace(row[0]), "mcc") {
			continue
		}
		if len(row) >= 4 {
			key := fmt.Sprintf("%s%s_%s_%s",
				strings.TrimSpace(row[0]),
				strings.TrimSpace(row[1]),
				strings.TrimSpace(row[2]),
				strings.TrimSpace(row[3]),
			)
			loaded[key] = true
		}
	}
	e.mu.Lock()
	e.baselineCells = loaded
	e.mu.Unlock()
	return nil
}

// Ingest processes a single normalized observation through all detection pipelines.
func (e *Engine) Ingest(obs model.Observation, gps *model.GPSFix) {
	now := time.Now().UTC()
	if obs.FirstSeen.IsZero() {
		obs.FirstSeen = now
	}
	if obs.LastSeen.IsZero() {
		obs.LastSeen = now
	}
	obs.ID = strings.ToUpper(strings.TrimSpace(obs.ID))
	if obs.ID == "" {
		return
	}
	if obs.OUI == "" && len(obs.ID) >= 8 && strings.Contains(obs.ID, ":") {
		obs.OUI = obs.ID[:8]
	}
	if obs.Vendor == "" && obs.OUI != "" {
		obs.Vendor = oui.Lookup(obs.ID)
	}
	if obs.RemoteIDHex != "" && obs.RemoteID == nil {
		obs.RemoteID = DecodeOpenDroneID(obs.RemoteIDHex)
	}
	if gps != nil && gps.Valid {
		e.recordGPSHistory(*gps)
	}
	if obs.GPS == nil && gps != nil && gps.Valid {
		if obs.AgeMS > 0 {
			targetTime := obs.LastSeen.Add(-time.Duration(obs.AgeMS) * time.Millisecond)
			if backdated := e.resolveHistoricalGPS(targetTime, gps); backdated != nil {
				obs.GPS = backdated
			}
		}
		if obs.GPS == nil {
			cp := *gps
			obs.GPS = &cp
		}
	}
	if obs.GPS != nil && obs.GPS.Valid {
		e.RecordTrackPoint(obs.GPS)
	}

	key := string(obs.Type) + "|" + obs.ID

	e.mu.Lock()
	e.totalSightings++
	// Cap memory footprint on the Orbic (512 MB RAM).
	if len(e.observations) > 15000 {
		e.evictOldestLocked(2000)
	}

	if existing, ok := e.observations[key]; ok {
		existing.LastSeen = obs.LastSeen
		existing.SeenCount++
		existing.RSSI = obs.RSSI
		if obs.RSSI > existing.BestRSSI || existing.BestRSSI == 0 {
			existing.BestRSSI = obs.RSSI
			if obs.GPS != nil && obs.GPS.Valid {
				cp := *obs.GPS
				existing.GPS = &cp
			}
		} else if existing.GPS == nil && obs.GPS != nil && obs.GPS.Valid {
			cp := *obs.GPS
			existing.GPS = &cp
		}
		if obs.Name != "" && existing.Name == "" {
			existing.Name = obs.Name
		}
		if len(obs.VendorIEs) > 0 {
			existing.VendorIEs = mergeUnique(existing.VendorIEs, obs.VendorIEs)
		}
		if len(obs.ServiceUUIDs) > 0 {
			existing.ServiceUUIDs = mergeUnique(existing.ServiceUUIDs, obs.ServiceUUIDs)
		}
		if obs.ManufacturerID != "" && existing.ManufacturerID == "" {
			existing.ManufacturerID = obs.ManufacturerID
		}
		if obs.TrackerTag != "" {
			existing.TrackerTag = obs.TrackerTag
		}
		if obs.Vendor != "" && existing.Vendor == "" {
			existing.Vendor = obs.Vendor
		}
		if obs.RemoteID != nil {
			existing.RemoteID = mergeRemoteID(existing.RemoteID, obs.RemoteID)
		}
	} else {
		cp := obs
		if cp.SeenCount == 0 {
			cp.SeenCount = 1
		}
		if cp.BestRSSI == 0 {
			cp.BestRSSI = cp.RSSI
		}
		e.observations[key] = &cp
	}

	// Record rolling RSSI history (last 30 readings) for Geiger Foxhunt mode.
	if obs.RSSI != 0 {
		hist := append(e.rssiHistory[obs.ID], model.RSSISample{Timestamp: obs.LastSeen, RSSI: obs.RSSI})
		if len(hist) > 30 {
			hist = hist[len(hist)-30:]
		}
		e.rssiHistory[obs.ID] = hist
	}

	// Pipeline 1: Cellular anomaly & baseline diffing.
	if isCellular(obs.Type) {
		e.evaluateCellularLocked(obs)
	}

	// Pipeline 2: Co-moving / persistent device tracking for Wi-Fi / BLE / Probes.
	if obs.Type == model.RadioWiFi || obs.Type == model.RadioBLE || obs.Type == model.RadioWiFiProbe {
		if !e.cfg.IsWhitelisted(obs.ID) {
			e.evaluateCoMovingLocked(obs)
		}
	}

	// Pipeline 3: Evil-Twin watchdog, Pineapple/Karma multi-SSID detector, Probe Profiler & Tracker Proximity.
	if obs.Type == model.RadioWiFi {
		e.evaluateEvilTwinLocked(obs)
		e.evaluatePineappleLocked(obs)
	}
	if obs.Type == model.RadioWiFiProbe {
		e.recordProbeLocked(obs)
	}
	if obs.Type == model.RadioBLE {
		e.recordTrackerLocked(obs)
	}

	// Pipeline 4: Modular signature matching (rules.json) + custom user Watchlist + decoded Remote ID enrichment + LoRa Mesh / LoRaWAN RX.
	if obs.Type == model.RadioLoRa && (obs.AuthMode == "[RAYSCOUT-MESH]" || strings.HasPrefix(obs.Name, "RS|")) {
		e.ingestLoRaMeshLocked(obs)
	} else if obs.Type == model.RadioLoRa && obs.RawHex != "" {
		e.evaluateLoRaWANLocked(&obs)
	}
	e.evaluateSignaturesLocked(obs)
	e.evaluateWatchlistLocked(obs)
	sendDroneCoT := false
	if obs.RemoteID != nil && (obs.RemoteID.BasicID != "" || obs.RemoteID.HasLocation || obs.RemoteID.HasOperator) {
		e.emitDecodedRemoteIDLocked(obs)
		sendDroneCoT = true
	}
	st := e.sessStore
	cfgSnap := e.cfg.Snapshot()
	e.mu.Unlock()

	if sendDroneCoT && cfgSnap.ATAKHost != "" {
		go e.dispatcher.SendDroneCoT(cfgSnap, obs)
	}

	if st != nil {
		st.AppendObs(obs)
	}
	if e.onNewObs != nil {
		e.onNewObs(obs)
	}
}

// IngestCompanionBatch handles batched telemetry from one or more XIAO ESP32-S3 (+ optional Wio-SX1262) nodes.
func (e *Engine) IngestCompanionBatch(batch model.CompanionIngestBatch, remoteIP string, gps *model.GPSFix) model.CompanionIngestResponse {
	now := time.Now().UTC()
	nodeID := strings.TrimSpace(batch.NodeID)
	if nodeID == "" {
		nodeID = "xiao-s3"
	}

	e.mu.Lock()
	comp, ok := e.companions[nodeID]
	if !ok {
		comp = &model.CompanionStatus{NodeID: nodeID}
		e.companions[nodeID] = comp
	}
	comp.Connected = true
	comp.Role = batch.Role
	comp.HasLoRa = batch.HasLoRa
	comp.HasGPS = batch.HasGPS
	comp.HasOLED = batch.HasOLED
	comp.LastSeen = now
	comp.TotalBatches++
	comp.TotalDeauths += int64(batch.DeauthFrames)
	comp.LastRemoteIP = remoteIP

	thresh := e.cfg.Snapshot().DeauthAlertThreshold
	if thresh <= 0 {
		thresh = 15
	}
	if batch.DeauthFrames >= thresh {
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("deauth-%d", now.UnixNano()),
			Timestamp: now,
			Severity:  model.SeverityHigh,
			Category:  "deauth",
			Title:     "Wi-Fi Deauth/Disassoc Flood Detected",
			Detail:    fmt.Sprintf("XIAO sensor '%s' observed %d deauth/disassoc frames in one scan window.", nodeID, batch.DeauthFrames),
			GPS:       gps,
		}, "deauth-flood", 45*time.Second)
	}
	e.mu.Unlock()

	for _, obs := range batch.Observations {
		e.Ingest(obs, gps)
	}

	// Piggyback pending LoRa relay alerts, current alert level, and live counts for XIAO LED/buzzer/OLED.
	var loraOut []string
	alertLevel := 0
	wifiCnt, bleCnt, cellCnt := 0, 0, 0
	e.mu.Lock()
	for _, o := range e.observations {
		switch o.Type {
		case model.RadioWiFi:
			wifiCnt++
		case model.RadioBLE:
			bleCnt++
		default:
			if isCellular(o.Type) {
				cellCnt++
			}
		}
	}
	for _, a := range e.alerts {
		if !a.Acked && time.Since(a.Timestamp) < 2*time.Minute {
			if a.Severity == model.SeverityHigh {
				alertLevel = 2
				break
			}
			if a.Severity == model.SeverityWarn && alertLevel < 1 {
				alertLevel = 1
			}
		}
	}
	if batch.HasLoRa && len(e.loraQueue) > 0 {
		maxSend := len(e.loraQueue)
		if maxSend > 3 {
			maxSend = 3
		}
		loraOut = append(loraOut, e.loraQueue[:maxSend]...)
		e.loraQueue = e.loraQueue[maxSend:]
	}
	e.mu.Unlock()

	return model.CompanionIngestResponse{
		Status:     "ok",
		Accepted:   len(batch.Observations),
		AlertLevel: alertLevel,
		TotalWiFi:  wifiCnt,
		TotalBLE:   bleCnt,
		TotalCell:  cellCnt,
		LoRaAlerts: loraOut,
	}
}

// PushExternalAlert accepts alerts from external monitors like RayhunterBridge.
func (e *Engine) PushExternalAlert(a model.Alert) {
	e.mu.Lock()
	e.addAlertLocked(a, a.Category+"|"+a.Title, 30*time.Second)
	e.mu.Unlock()
}

func (e *Engine) evaluateCellularLocked(obs model.Observation) {
	now := obs.LastSeen

	// Passive ESP32-S3 NoModem LTE SDR sweeps discover multi-carrier towers without attaching
	// to the Orbic's modem, so evaluate SDR-specific anomalies without disturbing modem handover state.
	if obs.Source == "nomodem_sdr" {
		// 1) Rogue / Test PLMN (MCC 001 or 999, classic lab/IMSI-catcher signature).
		if obs.CellMCC == 1 || obs.CellMCC == 999 {
			e.addAlertLocked(model.Alert{
				ID:        fmt.Sprintf("sdr-rogue-%d", now.UnixNano()),
				Timestamp: now,
				Severity:  model.SeverityHigh,
				Category:  "cell_anomaly",
				Title:     "Rogue / Test LTE PLMN Detected (SDR)",
				Detail:    fmt.Sprintf("NoModem LTE SDR heard test/rogue PLMN %03d-%02d TAC %d CID %d PCI %d at %d MHz (%s).", obs.CellMCC, obs.CellMNC, obs.CellTAC, obs.CellCID, obs.CellPCI, obs.Frequency, obs.AuthMode),
				DeviceID:  obs.ID,
				GPS:       obs.GPS,
			}, "sdr-rogue|"+obs.ID, 3*time.Minute)
		}
		// 2) Barred SIB1 LTE cell.
		if strings.Contains(obs.AuthMode, "[BARRED]") {
			e.addAlertLocked(model.Alert{
				ID:        fmt.Sprintf("sdr-barred-%d", now.UnixNano()),
				Timestamp: now,
				Severity:  model.SeverityWarn,
				Category:  "cell_anomaly",
				Title:     "Barred LTE Cell Detected (SDR)",
				Detail:    fmt.Sprintf("NoModem LTE SDR decoded barred SIB1 cell %s (%s, PCI %d at %d MHz).", obs.ID, obs.Name, obs.CellPCI, obs.Frequency),
				DeviceID:  obs.ID,
				GPS:       obs.GPS,
			}, "sdr-barred|"+obs.ID, 5*time.Minute)
		}
		// 3) Offline regional baseline diff (when user supplies cell_baseline.csv).
		if len(e.baselineCells) > 0 && obs.CellCID > 0 && !e.baselineCells[obs.ID] && obs.RSSI > -85 {
			e.addAlertLocked(model.Alert{
				ID:        fmt.Sprintf("sdr-base-%d", now.UnixNano()),
				Timestamp: now,
				Severity:  model.SeverityWarn,
				Category:  "cell_anomaly",
				Title:     "Unmapped LTE Tower (SDR)",
				Detail:    fmt.Sprintf("SDR cell %s (%s, PCI %d at %d MHz) is not in local regional baseline.", obs.ID, obs.Name, obs.CellPCI, obs.Frequency),
				DeviceID:  obs.ID,
				GPS:       obs.GPS,
			}, "sdr-base|"+obs.ID, 10*time.Minute)
		}
		return
	}

	prevCell := e.currentCellID
	e.currentCellID = obs.ID

	// 1) Unexpected 2G/GSM downgrade from LTE/NR.
	if obs.Type == model.RadioGSM && (e.prevCellType == model.RadioLTE || e.prevCellType == model.RadioNR) {
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("cell-2g-%d", now.UnixNano()),
			Timestamp: now,
			Severity:  model.SeverityHigh,
			Category:  "cell_anomaly",
			Title:     "Cellular Downgrade to 2G/GSM",
			Detail:    fmt.Sprintf("Modem dropped from %s to GSM cell %s (%s, RSSI %d dBm).", e.prevCellType, obs.ID, obs.Name, obs.RSSI),
			DeviceID:  obs.ID,
			GPS:       obs.GPS,
		}, "cell-2g|"+obs.ID, 2*time.Minute)
	}

	// 2) Sudden collapse of neighbor cells (common around portable/temporary cells).
	if prevCell != "" && obs.ID != prevCell && e.prevNeighbors >= 3 && obs.NeighborCount == 0 && obs.RSSI > -75 {
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("cell-nbr-%d", now.UnixNano()),
			Timestamp: now,
			Severity:  model.SeverityWarn,
			Category:  "cell_anomaly",
			Title:     "Strong Cell With Neighbor Drop",
			Detail:    fmt.Sprintf("Switched to %s (%d dBm) with 0 reported neighbors (down from %d).", obs.ID, obs.RSSI, e.prevNeighbors),
			DeviceID:  obs.ID,
			GPS:       obs.GPS,
		}, "cell-nbr|"+obs.ID, 5*time.Minute)
	}

	// 3) Offline regional baseline diff (when user supplies cell_baseline.csv).
	if len(e.baselineCells) > 0 && !e.baselineCells[obs.ID] && obs.RSSI > -75 {
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("cell-base-%d", now.UnixNano()),
			Timestamp: now,
			Severity:  model.SeverityWarn,
			Category:  "cell_anomaly",
			Title:     "Unmapped Strong Cell Tower",
			Detail:    fmt.Sprintf("Cell %s (%s, RSSI %d dBm) is not in local regional baseline.", obs.ID, obs.Name, obs.RSSI),
			DeviceID:  obs.ID,
			GPS:       obs.GPS,
		}, "cell-base|"+obs.ID, 10*time.Minute)
	}

	e.prevCellType = obs.Type
	e.prevNeighbors = obs.NeighborCount
}

func (e *Engine) evaluateCoMovingLocked(obs model.Observation) {
	snap := e.cfg.Snapshot()
	minCells := snap.CoMovingMinCells
	if minCells <= 0 {
		minCells = 3
	}
	minDist := snap.CoMovingMinDistM
	if minDist <= 0 {
		minDist = 800
	}
	minDur := time.Duration(snap.CoMovingMinDurationS) * time.Second
	if minDur <= 0 {
		minDur = 5 * time.Minute
	}

	tr, ok := e.coMoving[obs.ID]
	if !ok {
		tr = &coMovingTrack{
			FirstSeen: obs.FirstSeen,
			LastSeen:  obs.LastSeen,
			Cells:     make(map[string]struct{}),
		}
		if obs.GPS != nil && obs.GPS.Valid {
			cp := *obs.GPS
			tr.FirstGPS = &cp
		}
		e.coMoving[obs.ID] = tr
	}
	tr.LastSeen = obs.LastSeen
	if e.currentCellID != "" {
		tr.Cells[e.currentCellID] = struct{}{}
	}
	if tr.FirstGPS != nil && obs.GPS != nil && obs.GPS.Valid {
		dist := haversineMeters(tr.FirstGPS.Latitude, tr.FirstGPS.Longitude, obs.GPS.Latitude, obs.GPS.Longitude)
		if dist > tr.MaxDistM {
			tr.MaxDistM = dist
		}
	} else if tr.FirstGPS == nil && obs.GPS != nil && obs.GPS.Valid {
		cp := *obs.GPS
		tr.FirstGPS = &cp
	}

	if tr.Alerted {
		return
	}

	byCells := len(tr.Cells) >= minCells
	byGPS := tr.MaxDistM >= minDist && tr.LastSeen.Sub(tr.FirstSeen) >= minDur

	if byCells || byGPS {
		tr.Alerted = true
		reason := fmt.Sprintf("seen across %d distinct cell towers", len(tr.Cells))
		if byGPS {
			reason = fmt.Sprintf("tracked over %.0fm across %s (%d cells)", tr.MaxDistM, tr.LastSeen.Sub(tr.FirstSeen).Round(time.Second), len(tr.Cells))
		}
		label := obs.ID
		if obs.Name != "" {
			label = fmt.Sprintf("%s (%s)", obs.Name, obs.ID)
		}
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("comove-%d", obs.LastSeen.UnixNano()),
			Timestamp: obs.LastSeen,
			Severity:  model.SeverityWarn,
			Category:  "co_moving",
			Title:     "Persistent Co-Moving Device",
			Detail:    fmt.Sprintf("%s device %s %s. Whitelist if it belongs to you.", obs.Type, label, reason),
			DeviceID:  obs.ID,
			GPS:       obs.GPS,
		}, "comove|"+obs.ID, 15*time.Minute)
	}
}

func (e *Engine) evaluateSignaturesLocked(obs model.Observation) {
	for _, rule := range e.rules.Rules {
		if !matchesRule(rule, obs) {
			continue
		}
		sev := model.SeverityInfo
		switch strings.ToLower(rule.Severity) {
		case "warn", "warning":
			sev = model.SeverityWarn
		case "high", "critical":
			sev = model.SeverityHigh
		}
		cat := rule.Category
		if cat == "" {
			cat = "signature"
		}
		label := obs.ID
		if obs.Name != "" {
			label = fmt.Sprintf("%s (%s)", obs.Name, obs.ID)
		}
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("sig-%s-%d", rule.ID, obs.LastSeen.UnixNano()),
			Timestamp: obs.LastSeen,
			Severity:  sev,
			Category:  cat,
			Title:     rule.Name,
			Detail:    fmt.Sprintf("%s matched %s [RSSI %d dBm]. %s", obs.Type, label, obs.RSSI, rule.Description),
			DeviceID:  obs.ID,
			GPS:       obs.GPS,
		}, "sig|"+rule.ID+"|"+obs.ID, 5*time.Minute)
	}
}

func matchesRule(rule Rule, obs model.Observation) bool {
	if len(rule.RadioTypes) > 0 && !containsFold(rule.RadioTypes, string(obs.Type)) {
		return false
	}
	if rule.RequireOpen && !strings.Contains(strings.ToUpper(obs.AuthMode), "OPEN") {
		return false
	}

	condTotal := 0
	condMatched := 0

	if len(rule.VendorIEs) > 0 {
		condTotal++
		for _, want := range rule.VendorIEs {
			if containsFold(obs.VendorIEs, want) {
				condMatched++
				break
			}
		}
	}
	if len(rule.ServiceUUIDs) > 0 {
		condTotal++
		for _, want := range rule.ServiceUUIDs {
			found := false
			for _, got := range obs.ServiceUUIDs {
				if strings.Contains(strings.ToUpper(got), strings.ToUpper(want)) {
					found = true
					break
				}
			}
			if found {
				condMatched++
				break
			}
		}
	}
	if len(rule.OUIs) > 0 {
		condTotal++
		// Guard against matching randomized/locally administered MACs against global IEEE OUIs,
		// unless the rule explicitly targets that locally administered OUI.
		if obs.OUI != "" && containsFold(rule.OUIs, obs.OUI) {
			if !isLocallyAdministeredMAC(obs.OUI) || containsExactLAA(rule.OUIs, obs.OUI) {
				condMatched++
			}
		}
	}
	if len(rule.MfgIDs) > 0 {
		condTotal++
		if obs.ManufacturerID != "" && containsFold(rule.MfgIDs, obs.ManufacturerID) {
			condMatched++
		}
	}
	if len(rule.TrackerTags) > 0 {
		condTotal++
		if obs.TrackerTag != "" && containsFold(rule.TrackerTags, obs.TrackerTag) {
			condMatched++
		}
	}
	if len(rule.NameSubstrings) > 0 || len(rule.NameRegexes) > 0 {
		condTotal++
		nameMatched := false
		lowerName := strings.ToLower(obs.Name)
		for _, sub := range rule.NameSubstrings {
			if sub != "" && strings.Contains(lowerName, strings.ToLower(sub)) {
				nameMatched = true
				break
			}
		}
		if !nameMatched && obs.Name != "" {
			for _, re := range rule.compiledRegexes {
				if re.MatchString(obs.Name) {
					nameMatched = true
					break
				}
			}
		}
		if nameMatched {
			condMatched++
		}
	}

	if condTotal == 0 {
		return false
	}
	if rule.RequireAllConditions {
		return condMatched == condTotal
	}
	return condMatched > 0
}

func isLocallyAdministeredMAC(macOrOUI string) bool {
	s := strings.ToUpper(strings.TrimSpace(macOrOUI))
	if len(s) < 2 {
		return false
	}
	switch s[1] {
	case '2', '3', '6', '7', 'A', 'B', 'E', 'F':
		return true
	default:
		return false
	}
}

func containsExactLAA(list []string, ouiStr string) bool {
	return isLocallyAdministeredMAC(ouiStr) && containsFold(list, ouiStr)
}

func (e *Engine) recordGPSHistory(fix model.GPSFix) {
	if !fix.Valid {
		return
	}
	if fix.Timestamp.IsZero() {
		fix.Timestamp = time.Now().UTC()
	}
	e.mu.Lock()
	defer e.mu.Unlock()
	if n := len(e.gpsHistory); n > 0 && fix.Timestamp.Sub(e.gpsHistory[n-1].Timestamp) < 250*time.Millisecond {
		e.gpsHistory[n-1] = fix
		return
	}
	e.gpsHistory = append(e.gpsHistory, fix)
	if len(e.gpsHistory) > 300 {
		e.gpsHistory = e.gpsHistory[len(e.gpsHistory)-300:]
	}
}

func (e *Engine) resolveHistoricalGPS(target time.Time, fallback *model.GPSFix) *model.GPSFix {
	e.mu.RLock()
	defer e.mu.RUnlock()
	if len(e.gpsHistory) == 0 {
		return nil
	}
	bestIdx := -1
	bestDiff := time.Duration(1<<62 - 1)
	for i := range e.gpsHistory {
		diff := e.gpsHistory[i].Timestamp.Sub(target)
		if diff < 0 {
			diff = -diff
		}
		if diff < bestDiff {
			bestDiff = diff
			bestIdx = i
		}
	}
	if bestIdx < 0 || bestDiff > 30*time.Second {
		if fallback == nil {
			return nil
		}
		cp := *fallback
		return &cp
	}
	cp := e.gpsHistory[bestIdx]
	// Widen reported horizontal accuracy by estimated travel distance during dt.
	if bestDiff > 0 {
		speed := cp.Speed
		if speed <= 0 {
			speed = 12.0 // conservative urban drive fallback (~43 km/h)
		}
		cp.Accuracy += speed * bestDiff.Seconds()
	}
	return &cp
}

func (e *Engine) evaluateLoRaWANLocked(obs *model.Observation) {
	op, ok := ParseLoRaWANFrame(obs.RawHex)
	if !ok {
		return
	}
	if e.lorawanTracker == nil {
		e.lorawanTracker = NewLoRaWANTracker()
	}
	if !e.lorawanTracker.Note(op, obs.LastSeen) {
		return
	}
	if obs.Name == "" {
		obs.Name = "LoRaWAN: " + op.Operator
	}
	obs.Vendor = op.Operator
	e.addAlertLocked(model.Alert{
		ID:        fmt.Sprintf("lorawan-%06x-%d", op.NetID, obs.LastSeen.UnixNano()),
		Timestamp: obs.LastSeen,
		Severity:  model.SeverityInfo,
		Category:  "lorawan",
		Title:     fmt.Sprintf("LoRaWAN Operator: %s", op.Operator),
		Detail:    fmt.Sprintf("NetID 0x%06X (DevAddr 0x%08X, RSSI %d dBm). Passive metadata only; payload remains encrypted.", op.NetID, op.DevAddr, obs.RSSI),
		DeviceID:  op.SyntheticMAC(),
		GPS:       obs.GPS,
	}, fmt.Sprintf("lorawan|%06x", op.NetID), 30*time.Minute)
}

func (e *Engine) addAlertLocked(a model.Alert, dedupKey string, cooldown time.Duration) {
	now := time.Now().UTC()
	if prev, ok := e.alertCooldown[dedupKey]; ok && now.Sub(prev) < cooldown {
		return
	}
	e.alertCooldown[dedupKey] = now

	// Queue local high/warn alerts for Wio-SX1262 915 MHz LoRa Mesh relay (never re-relay incoming mesh alerts!).
	if (a.Severity == model.SeverityHigh || a.Severity == model.SeverityWarn) &&
		a.Category != "mesh_lora" && a.Category != "mesh_peer" {
		origin := strings.ReplaceAll(e.cfg.Snapshot().DeviceName, "|", "-")
		if origin == "" {
			origin = "Orbic"
		}
		cleanTitle := strings.ReplaceAll(a.Title, "|", "-")
		cleanDev := strings.ReplaceAll(a.DeviceID, "|", "-")
		gpsPart := ""
		if a.GPS != nil && a.GPS.Valid {
			gpsPart = fmt.Sprintf("%.5f,%.5f", a.GPS.Latitude, a.GPS.Longitude)
		}
		msg := fmt.Sprintf("RS|%s|%s|%s|%s|%s", origin, strings.ToUpper(string(a.Severity)), cleanTitle, cleanDev, gpsPart)
		if len(msg) > 170 {
			msg = msg[:170]
		}
		if len(e.loraQueue) < 32 {
			e.loraQueue = append(e.loraQueue, msg)
			for _, c := range e.companions {
				if c.HasLoRa && time.Since(c.LastSeen) < 60*time.Second {
					a.RelayedLoRa = true
					break
				}
			}
		}
	}

	e.alerts = append([]model.Alert{a}, e.alerts...)
	if len(e.alerts) > 250 {
		e.alerts = e.alerts[:250]
	}
	if e.sessStore != nil {
		go e.sessStore.AppendAlert(a)
	}

	cfgSnap := e.cfg.Snapshot()
	if cfgSnap.NtfyURL != "" ||
		(cfgSnap.PushoverAppToken != "" && cfgSnap.PushoverUserKey != "") ||
		cfgSnap.ATAKHost != "" ||
		cfgSnap.DiscordWebhook != "" ||
		(cfgSnap.TelegramBotToken != "" && cfgSnap.TelegramChatID != "") {
		go e.dispatcher.SendAlert(cfgSnap, a)
	}
}

// evaluateWatchlistLocked checks an observation against user-defined custom watchlist triggers
// (any MAC, OUI, SSID, BLE name, vendor, or keyword configured in Settings).
func (e *Engine) evaluateWatchlistLocked(obs model.Observation) {
	rules := e.cfg.Snapshot().Watchlist
	if len(rules) == 0 {
		return
	}
	haystack := strings.ToLower(strings.Join([]string{
		obs.ID,
		obs.OUI,
		obs.Name,
		obs.Vendor,
		obs.TrackerTag,
		obs.AuthMode,
	}, " | "))

	now := time.Now().UTC()
	for _, r := range rules {
		pat := strings.ToLower(strings.TrimSpace(r.Pattern))
		if pat == "" || !strings.Contains(haystack, pat) {
			continue
		}
		sev := r.Severity
		if sev != model.SeverityHigh && sev != model.SeverityWarn && sev != model.SeverityInfo {
			sev = model.SeverityWarn
		}
		label := strings.TrimSpace(r.Label)
		if label == "" {
			label = r.Pattern
		}
		detail := fmt.Sprintf("Custom watchlist match '%s' (%s %s", r.Pattern, obs.Type, obs.ID)
		if obs.Name != "" {
			detail += fmt.Sprintf(" / %q", obs.Name)
		}
		if obs.RSSI != 0 {
			detail += fmt.Sprintf(", %d dBm", obs.RSSI)
		}
		detail += ")."
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("wl-%s-%d", r.ID, now.UnixNano()),
			Timestamp: now,
			Severity:  sev,
			Category:  "watchlist",
			Title:     "Watchlist: " + label,
			Detail:    detail,
			DeviceID:  obs.ID,
			Sound:     r.Sound,
			GPS:       obs.GPS,
		}, "watchlist|"+r.ID+"|"+obs.ID, 2*time.Minute)
	}
}

// Observations returns a sorted slice of observations (most recently seen first).
func (e *Engine) Observations(filterType string, limit int) []model.Observation {
	e.mu.RLock()
	out := make([]model.Observation, 0, len(e.observations))
	for _, o := range e.observations {
		if filterType != "" && !strings.EqualFold(string(o.Type), filterType) {
			continue
		}
		out = append(out, *o)
	}
	e.mu.RUnlock()

	sort.Slice(out, func(i, j int) bool {
		return out[i].LastSeen.After(out[j].LastSeen)
	})
	if limit > 0 && len(out) > limit {
		out = out[:limit]
	}
	return out
}

// Alerts returns recent alerts (newest first).
func (e *Engine) Alerts() []model.Alert {
	e.mu.RLock()
	defer e.mu.RUnlock()
	cp := make([]model.Alert, len(e.alerts))
	copy(cp, e.alerts)
	return cp
}

// AckAlert marks an alert as acknowledged and persists the ack to the session journal.
func (e *Engine) AckAlert(id string) bool {
	e.mu.Lock()
	var sess *store.SessionStore
	found := false
	for i := range e.alerts {
		if e.alerts[i].ID == id {
			e.alerts[i].Acked = true
			found = true
			sess = e.sessStore
			break
		}
	}
	e.mu.Unlock()
	if found && sess != nil {
		sess.AppendAck(id)
	}
	return found
}

// AckAllAlerts acknowledges all currently open alerts and persists the batch ack to disk.
func (e *Engine) AckAllAlerts() int {
	e.mu.Lock()
	count := 0
	for i := range e.alerts {
		if !e.alerts[i].Acked {
			e.alerts[i].Acked = true
			count++
		}
	}
	sess := e.sessStore
	e.mu.Unlock()
	if count > 0 && sess != nil {
		sess.AppendAckAll()
	}
	return count
}

// CompanionStatus returns the most recently active XIAO node (for backward compatibility).
func (e *Engine) CompanionStatus() model.CompanionStatus {
	list := e.Companions()
	if len(list) == 0 {
		return model.CompanionStatus{}
	}
	return list[0]
}

// Companions returns all registered XIAO ESP32-S3 / Wio-SX1262 companion nodes.
func (e *Engine) Companions() []model.CompanionStatus {
	e.mu.RLock()
	defer e.mu.RUnlock()
	out := make([]model.CompanionStatus, 0, len(e.companions))
	for _, c := range e.companions {
		st := *c
		if st.Connected && time.Since(st.LastSeen) > 45*time.Second {
			st.Connected = false
		}
		out = append(out, st)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].LastSeen.After(out[j].LastSeen) })
	return out
}

// ingestLoRaMeshLocked decodes incoming 915 MHz LoRa RayScout peer mesh alerts:
//   RS|<origin_node>|<HIGH|WARN>|<title>|<device_id>|<lat,lon>
// or legacy format RS|[RAYSCOUT HIGH] Title: DevID.
func (e *Engine) ingestLoRaMeshLocked(obs model.Observation) {
	raw := strings.TrimSpace(obs.Name)
	if !strings.HasPrefix(raw, "RS|") {
		return
	}
	parts := strings.Split(raw, "|")
	origin := "LoRa-Peer"
	sev := model.SeverityWarn
	title := raw[3:]
	devID := obs.ID
	gps := obs.GPS

	if len(parts) >= 4 {
		if p := strings.TrimSpace(parts[1]); p != "" {
			origin = p
		}
		if strings.EqualFold(strings.TrimSpace(parts[2]), "HIGH") {
			sev = model.SeverityHigh
		}
		if p := strings.TrimSpace(parts[3]); p != "" {
			title = p
		}
		if len(parts) >= 5 && strings.TrimSpace(parts[4]) != "" {
			devID = strings.TrimSpace(parts[4])
		}
		if len(parts) >= 6 && strings.Contains(parts[5], ",") {
			ll := strings.SplitN(strings.TrimSpace(parts[5]), ",", 2)
			lat, err1 := strconv.ParseFloat(strings.TrimSpace(ll[0]), 64)
			lon, err2 := strconv.ParseFloat(strings.TrimSpace(ll[1]), 64)
			if err1 == nil && err2 == nil && (lat != 0 || lon != 0) {
				gps = &model.GPSFix{
					Latitude:  lat,
					Longitude: lon,
					Source:    "lora_mesh:" + origin,
					Timestamp: time.Now().UTC(),
					Valid:     true,
				}
			}
		}
	} else if strings.Contains(strings.ToUpper(raw), "HIGH") {
		sev = model.SeverityHigh
	}

	// Never echo our own broadcasts back into ourselves.
	localName := strings.TrimSpace(e.cfg.Snapshot().DeviceName)
	if localName != "" && strings.EqualFold(origin, localName) {
		return
	}

	now := time.Now().UTC()
	peer, ok := e.meshPeers[origin]
	if !ok {
		peer = &model.MeshPeerStatus{NodeName: origin, BatteryLevel: -1}
		e.meshPeers[origin] = peer
	}
	peer.Connected = true
	peer.Transport = "lora"
	peer.LastSeen = now
	if gps != nil && gps.Valid {
		cp := *gps
		peer.GPS = &cp
	}

	e.addAlertLocked(model.Alert{
		ID:        fmt.Sprintf("mlora-%d", now.UnixNano()),
		Timestamp: now,
		Severity:  sev,
		Category:  "mesh_lora",
		Title:     fmt.Sprintf("[MESH:%s] %s", origin, title),
		Detail:    fmt.Sprintf("Remote 915 MHz LoRa alert from %s (RSSI %d dBm, target %s)", origin, obs.RSSI, devID),
		DeviceID:  devID,
		GPS:       gps,
	}, "mlora|"+origin+"|"+title+"|"+devID, 45*time.Second)
}

// IngestMeshPeer merges observations, alerts, and Rayhunter status from a peer Orbic Hub over IP.
func (e *Engine) IngestMeshPeer(batch model.MeshIngestBatch, remoteIP string) int {
	node := strings.TrimSpace(batch.NodeName)
	if node == "" {
		node = "peer-" + remoteIP
	}
	if strings.EqualFold(node, strings.TrimSpace(e.cfg.Snapshot().DeviceName)) {
		return 0 // Prevent self-sync loop
	}

	now := time.Now().UTC()
	e.mu.Lock()
	peer, ok := e.meshPeers[node]
	if !ok {
		peer = &model.MeshPeerStatus{NodeName: node, BatteryLevel: -1}
		e.meshPeers[node] = peer
	}
	peer.Connected = true
	peer.Transport = "ip"
	peer.LastSeen = now
	peer.RemoteIP = remoteIP
	peer.TotalObs = batch.TotalObs
	if batch.GPS != nil && batch.GPS.Valid {
		cp := *batch.GPS
		peer.GPS = &cp
	}
	if batch.Rayhunter != nil {
		peer.RayhunterOK = batch.Rayhunter.Reachable
		peer.RayhunterWarnings = batch.Rayhunter.WarningCount
		peer.BatteryLevel = batch.Rayhunter.BatteryLevel
		if batch.Rayhunter.HighWarnings > 0 {
			e.addAlertLocked(model.Alert{
				ID:        fmt.Sprintf("mrh-%d", now.UnixNano()),
				Timestamp: now,
				Severity:  model.SeverityHigh,
				Category:  "mesh_peer",
				Title:     fmt.Sprintf("[MESH:%s] EFF Rayhunter HIGH Warning", node),
				Detail:    fmt.Sprintf("Remote Orbic %s reported %d high Rayhunter warning(s): %s", node, batch.Rayhunter.HighWarnings, batch.Rayhunter.LatestWarning),
				GPS:       batch.GPS,
			}, "mrh|"+node+"|"+batch.Rayhunter.LatestWarning, 2*time.Minute)
		}
	}

	for _, a := range batch.Alerts {
		if a.Category == "mesh_peer" || a.Category == "mesh_lora" {
			continue // Anti-echo loop guard
		}
		if a.Severity != model.SeverityHigh && a.Severity != model.SeverityWarn {
			continue
		}
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("mp-%s-%s", node, a.ID),
			Timestamp: now,
			Severity:  a.Severity,
			Category:  "mesh_peer",
			Title:     fmt.Sprintf("[MESH:%s] %s", node, a.Title),
			Detail:    fmt.Sprintf("Via peer %s (%s): %s", node, remoteIP, a.Detail),
			DeviceID:  a.DeviceID,
			GPS:       a.GPS,
		}, "mp|"+node+"|"+a.ID, 5*time.Minute)
	}
	e.mu.Unlock()

	accepted := 0
	for i := range batch.Observations {
		if accepted >= 60 {
			break
		}
		obs := batch.Observations[i]
		if strings.HasPrefix(obs.Source, "mesh:") {
			continue // Anti-echo loop guard
		}
		obs.Source = "mesh:" + node
		e.Ingest(obs, batch.GPS)
		accepted++
	}
	return accepted
}

// MeshPeers returns all peer Orbic Hubs seen over IP or 915 MHz LoRa.
func (e *Engine) MeshPeers() []model.MeshPeerStatus {
	e.mu.RLock()
	defer e.mu.RUnlock()
	out := make([]model.MeshPeerStatus, 0, len(e.meshPeers))
	for _, p := range e.meshPeers {
		cp := *p
		maxAge := 90 * time.Second
		if cp.Transport == "lora" {
			maxAge = 15 * time.Minute
		}
		cp.Connected = time.Since(cp.LastSeen) < maxAge
		out = append(out, cp)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].LastSeen.After(out[j].LastSeen) })
	return out
}

// RecentLocalForMesh returns recent locally-captured observations and alerts (excluding remote mesh items).
func (e *Engine) RecentLocalForMesh(since time.Time) ([]model.Observation, []model.Alert) {
	e.mu.RLock()
	defer e.mu.RUnlock()
	obsOut := make([]model.Observation, 0, 40)
	for _, o := range e.observations {
		if strings.HasPrefix(o.Source, "mesh:") {
			continue
		}
		if o.LastSeen.After(since) {
			obsOut = append(obsOut, *o)
		}
	}
	sort.Slice(obsOut, func(i, j int) bool { return obsOut[i].LastSeen.After(obsOut[j].LastSeen) })
	if len(obsOut) > 40 {
		obsOut = obsOut[:40]
	}

	alertOut := make([]model.Alert, 0, 12)
	for _, a := range e.alerts {
		if a.Category == "mesh_peer" || a.Category == "mesh_lora" {
			continue
		}
		if (a.Severity == model.SeverityHigh || a.Severity == model.SeverityWarn) && a.Timestamp.After(since) {
			alertOut = append(alertOut, a)
			if len(alertOut) >= 12 {
				break
			}
		}
	}
	return obsOut, alertOut
}

// Trackers returns detected BLE trackers (AirTag/Tile/SmartTag/Chipolo) with proximity trends.
func (e *Engine) Trackers() []model.TrackerSummary {
	e.mu.RLock()
	defer e.mu.RUnlock()
	out := make([]model.TrackerSummary, 0, len(e.trackers))
	for id, t := range e.trackers {
		trend := "steady"
		if t.PrevRSSI != 0 {
			delta := t.RSSI - t.PrevRSSI
			if delta >= 4 {
				trend = "closer"
			} else if delta <= -4 {
				trend = "away"
			}
		}
		cells := 0
		if cm, ok := e.coMoving[id]; ok {
			cells = len(cm.Cells)
		}
		out = append(out, model.TrackerSummary{
			ID:        id,
			Kind:      t.Kind,
			Name:      t.Name,
			Vendor:    t.Vendor,
			RSSI:      t.RSSI,
			PrevRSSI:  t.PrevRSSI,
			BestRSSI:  t.BestRSSI,
			Trend:     trend,
			FirstSeen: t.FirstSeen,
			LastSeen:  t.LastSeen,
			DurationS: int64(t.LastSeen.Sub(t.FirstSeen).Seconds()),
			SeenCount: t.SeenCount,
			CellCount: cells,
			GPS:       t.GPS,
		})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].LastSeen.After(out[j].LastSeen) })
	return out
}

// ProbeProfiles returns Wi-Fi Probe Requests grouped by client MAC address.
func (e *Engine) ProbeProfiles() []model.ProbeProfile {
	e.mu.RLock()
	defer e.mu.RUnlock()
	out := make([]model.ProbeProfile, 0, len(e.probes))
	for mac, p := range e.probes {
		ssids := make([]string, 0, len(p.SSIDs))
		for s := range p.SSIDs {
			ssids = append(ssids, s)
		}
		sort.Strings(ssids)
		out = append(out, model.ProbeProfile{
			ClientMAC:   mac,
			Vendor:      p.Vendor,
			ProbedSSIDs: ssids,
			LastRSSI:    p.LastRSSI,
			SeenCount:   p.SeenCount,
			FirstSeen:   p.FirstSeen,
			LastSeen:    p.LastSeen,
		})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].LastSeen.After(out[j].LastSeen) })
	return out
}

// DriveTelemetry returns live wardriving distance, elapsed time, and discovery rate.
func (e *Engine) DriveTelemetry() model.DriveTelemetry {
	e.mu.RLock()
	defer e.mu.RUnlock()
	durS := int64(time.Since(e.startedAt).Seconds())
	if durS < 1 {
		durS = 1
	}
	rate := float64(len(e.observations)) / (float64(durS) / 60.0)
	return model.DriveTelemetry{
		DistanceMeters:  math.Round(e.distanceMeters*10) / 10,
		DistanceMiles:   math.Round((e.distanceMeters/1609.344)*100) / 100,
		DurationSeconds: durS,
		NetworksPerMin:  math.Round(rate*10) / 10,
		TotalSightings:  e.totalSightings,
		UniqueDevices:   len(e.observations),
	}
}

func (e *Engine) evaluateEvilTwinLocked(obs model.Observation) {
	if obs.Name == "" {
		return
	}
	trusted := e.cfg.Snapshot().TrustedNetworks
	for _, tn := range trusted {
		if tn.SSID == "" || !strings.EqualFold(tn.SSID, obs.Name) {
			continue
		}
		authorized := len(tn.AllowedBSSIDs) == 0
		for _, allowed := range tn.AllowedBSSIDs {
			if strings.EqualFold(strings.TrimSpace(allowed), obs.ID) {
				authorized = true
				break
			}
		}
		upAuth := strings.ToUpper(obs.AuthMode)
		isOpen := strings.Contains(upAuth, "OPEN") || (!strings.Contains(upAuth, "WPA") && !strings.Contains(upAuth, "WEP") && !strings.Contains(upAuth, "RSN") && !strings.Contains(upAuth, "OWE"))
		if !authorized {
			e.addAlertLocked(model.Alert{
				ID:        fmt.Sprintf("evil-%d", obs.LastSeen.UnixNano()),
				Timestamp: obs.LastSeen,
				Severity:  model.SeverityHigh,
				Category:  "evil_twin",
				Title:     "Possible Evil-Twin AP Detected",
				Detail:    fmt.Sprintf("Trusted SSID '%s' broadcast by unauthorized BSSID %s (%s, %d dBm, %s).", obs.Name, obs.ID, obs.Vendor, obs.RSSI, obs.AuthMode),
				DeviceID:  obs.ID,
				GPS:       obs.GPS,
			}, "evil|"+obs.Name+"|"+obs.ID, 5*time.Minute)
		} else if tn.RequireEncrypted && isOpen {
			e.addAlertLocked(model.Alert{
				ID:        fmt.Sprintf("evil-open-%d", obs.LastSeen.UnixNano()),
				Timestamp: obs.LastSeen,
				Severity:  model.SeverityHigh,
				Category:  "evil_twin",
				Title:     "Trusted Network Encryption Downgrade",
				Detail:    fmt.Sprintf("Trusted SSID '%s' (%s) appeared OPEN (%s) instead of encrypted.", obs.Name, obs.ID, obs.AuthMode),
				DeviceID:  obs.ID,
				GPS:       obs.GPS,
			}, "evil-open|"+obs.Name+"|"+obs.ID, 5*time.Minute)
		}
	}
}

func (e *Engine) recordProbeLocked(obs model.Observation) {
	p, ok := e.probes[obs.ID]
	if !ok {
		p = &probeState{
			Vendor:    obs.Vendor,
			SSIDs:     make(map[string]struct{}),
			FirstSeen: obs.FirstSeen,
		}
		e.probes[obs.ID] = p
	}
	p.LastSeen = obs.LastSeen
	p.LastRSSI = obs.RSSI
	p.SeenCount++
	if obs.Vendor != "" && p.Vendor == "" {
		p.Vendor = obs.Vendor
	}
	if obs.Name != "" {
		p.SSIDs[obs.Name] = struct{}{}
	}
}

func (e *Engine) recordTrackerLocked(obs model.Observation) {
	kind := classifyTracker(obs)
	if kind == "" {
		return
	}
	tr, ok := e.trackers[obs.ID]
	if !ok {
		tr = &trackerState{
			Kind:      kind,
			Name:      obs.Name,
			Vendor:    obs.Vendor,
			RSSI:      obs.RSSI,
			BestRSSI:  obs.RSSI,
			FirstSeen: obs.FirstSeen,
			LastSeen:  obs.LastSeen,
			SeenCount: 1,
			GPS:       obs.GPS,
		}
		e.trackers[obs.ID] = tr
		return
	}
	tr.PrevRSSI = tr.RSSI
	tr.RSSI = obs.RSSI
	if obs.RSSI > tr.BestRSSI {
		tr.BestRSSI = obs.RSSI
	}
	tr.LastSeen = obs.LastSeen
	tr.SeenCount++
	if obs.Name != "" && tr.Name == "" {
		tr.Name = obs.Name
	}
	if obs.GPS != nil && obs.GPS.Valid {
		tr.GPS = obs.GPS
	}
}

func classifyTracker(obs model.Observation) string {
	switch strings.ToLower(obs.TrackerTag) {
	case "airtag_separated":
		return "AirTag / FindMy"
	case "tile":
		return "Tile"
	case "smarttag":
		return "Samsung SmartTag"
	case "chipolo":
		return "Chipolo"
	}
	for _, u := range obs.ServiceUUIDs {
		up := strings.ToUpper(u)
		if strings.Contains(up, "FEED") || strings.Contains(up, "FEEC") {
			return "Tile"
		}
		if strings.Contains(up, "FD5A") {
			return "Samsung SmartTag"
		}
		if strings.Contains(up, "FE33") {
			return "Chipolo"
		}
	}
	return ""
}

// Stats returns counts grouped by radio type and alert severity.
func (e *Engine) Stats() map[string]int {
	e.mu.RLock()
	defer e.mu.RUnlock()
	stats := map[string]int{
		"total_obs":    len(e.observations),
		"wifi":         0,
		"ble":          0,
		"cell":         0,
		"probe":        0,
		"lora":         0,
		"gps_tagged":   0,
		"alerts_total": len(e.alerts),
		"alerts_open":  0,
	}
	for _, o := range e.observations {
		switch o.Type {
		case model.RadioWiFi:
			stats["wifi"]++
		case model.RadioBLE:
			stats["ble"]++
		case model.RadioWiFiProbe:
			stats["probe"]++
		case model.RadioLoRa:
			stats["lora"]++
		default:
			if isCellular(o.Type) {
				stats["cell"]++
			}
		}
		if o.GPS != nil && o.GPS.Valid {
			stats["gps_tagged"]++
		}
	}
	for _, a := range e.alerts {
		if !a.Acked {
			stats["alerts_open"]++
		}
	}
	return stats
}

func (e *Engine) evictOldestLocked(n int) {
	type kv struct {
		k string
		t time.Time
	}
	items := make([]kv, 0, len(e.observations))
	for k, v := range e.observations {
		items = append(items, kv{k: k, t: v.LastSeen})
	}
	sort.Slice(items, func(i, j int) bool { return items[i].t.Before(items[j].t) })
	for i := 0; i < n && i < len(items); i++ {
		delete(e.observations, items[i].k)
	}
}

func isCellular(rt model.RadioType) bool {
	return rt == model.RadioLTE || rt == model.RadioGSM || rt == model.RadioWCDMA || rt == model.RadioNR
}

func containsFold(list []string, target string) bool {
	for _, item := range list {
		if strings.EqualFold(item, target) {
			return true
		}
	}
	return false
}

func mergeUnique(dst, src []string) []string {
	seen := make(map[string]bool, len(dst))
	for _, d := range dst {
		seen[strings.ToUpper(d)] = true
	}
	for _, s := range src {
		u := strings.ToUpper(s)
		if !seen[u] {
			seen[u] = true
			dst = append(dst, s)
		}
	}
	return dst
}

func (e *Engine) emitDecodedRemoteIDLocked(obs model.Observation) {
	r := obs.RemoteID
	var parts []string
	if r.BasicID != "" {
		parts = append(parts, fmt.Sprintf("UAS ID: %s (%s)", r.BasicID, r.IDType))
	}
	if r.HasLocation {
		parts = append(parts, fmt.Sprintf("Drone: %.5f, %.5f (Alt %.0fm, %.1f m/s)", r.DroneLat, r.DroneLon, r.DroneAltM, r.SpeedMS))
	}
	if r.HasOperator {
		parts = append(parts, fmt.Sprintf("Operator: %.5f, %.5f", r.OperatorLat, r.OperatorLon))
	}
	if len(parts) == 0 {
		return
	}
	e.addAlertLocked(model.Alert{
		ID:        fmt.Sprintf("odid-%d", obs.LastSeen.UnixNano()),
		Timestamp: obs.LastSeen,
		Severity:  model.SeverityWarn,
		Category:  "remote_id",
		Title:     "Decoded Drone Remote ID Telemetry",
		Detail:    strings.Join(parts, " | "),
		DeviceID:  obs.ID,
		GPS:       obs.GPS,
	}, "odid|"+obs.ID, 2*time.Minute)
}

func mergeRemoteID(dst, src *model.RemoteIDInfo) *model.RemoteIDInfo {
	if dst == nil {
		cp := *src
		return &cp
	}
	if src.BasicID != "" {
		dst.BasicID = src.BasicID
		dst.IDType = src.IDType
	}
	if src.HasLocation {
		dst.DroneLat = src.DroneLat
		dst.DroneLon = src.DroneLon
		dst.DroneAltM = src.DroneAltM
		dst.SpeedMS = src.SpeedMS
		dst.HeadingDeg = src.HeadingDeg
		dst.HasLocation = true
	}
	if src.HasOperator {
		dst.OperatorLat = src.OperatorLat
		dst.OperatorLon = src.OperatorLon
		dst.HasOperator = true
	}
	return dst
}

func haversineMeters(lat1, lon1, lat2, lon2 float64) float64 {
	const earthR = 6371000.0
	dLat := (lat2 - lat1) * math.Pi / 180.0
	dLon := (lon2 - lon1) * math.Pi / 180.0
	a := math.Sin(dLat/2)*math.Sin(dLat/2) +
		math.Cos(lat1*math.Pi/180.0)*math.Cos(lat2*math.Pi/180.0)*
			math.Sin(dLon/2)*math.Sin(dLon/2)
	return earthR * 2 * math.Atan2(math.Sqrt(a), math.Sqrt(1-a))
}

// evaluatePineappleLocked flags a single BSSID broadcasting >= 5 distinct SSIDs (Karma / Wi-Fi Pineapple heuristic).
func (e *Engine) evaluatePineappleLocked(obs model.Observation) {
	ssid := strings.TrimSpace(obs.Name)
	if ssid == "" || strings.EqualFold(ssid, "<hidden>") {
		return
	}
	m, ok := e.bssidSSIDs[obs.ID]
	if !ok {
		m = make(map[string]struct{})
		e.bssidSSIDs[obs.ID] = m
	}
	m[ssid] = struct{}{}
	if len(m) >= 5 {
		ssids := make([]string, 0, len(m))
		for s := range m {
			ssids = append(ssids, s)
		}
		sort.Strings(ssids)
		preview := strings.Join(ssids, ", ")
		if len(preview) > 120 {
			preview = preview[:117] + "..."
		}
		e.addAlertLocked(model.Alert{
			ID:        fmt.Sprintf("pineapple-%d", obs.LastSeen.UnixNano()),
			Timestamp: obs.LastSeen,
			Severity:  model.SeverityHigh,
			Category:  "pineapple",
			Title:     "Possible Wi-Fi Pineapple / Karma AP",
			Detail:    fmt.Sprintf("BSSID %s (%s) broadcast %d distinct SSIDs: %s", obs.ID, obs.Vendor, len(m), preview),
			DeviceID:  obs.ID,
			GPS:       obs.GPS,
		}, "pineapple|"+obs.ID, 5*time.Minute)
	}
}

// DeviceHunt returns live telemetry and rolling RSSI samples for Geiger Foxhunt mode.
func (e *Engine) DeviceHunt(id string) (*model.DeviceHuntInfo, bool) {
	target := strings.ToUpper(strings.TrimSpace(id))
	if target == "" {
		return nil, false
	}
	e.mu.RLock()
	defer e.mu.RUnlock()

	var found *model.Observation
	for _, o := range e.observations {
		if strings.EqualFold(o.ID, target) {
			cp := *o
			found = &cp
			break
		}
	}
	if found == nil {
		return nil, false
	}
	hist := append([]model.RSSISample(nil), e.rssiHistory[found.ID]...)
	trend := "steady"
	if len(hist) >= 2 {
		diff := hist[len(hist)-1].RSSI - hist[len(hist)-2].RSSI
		if diff >= 3 {
			trend = "closer"
		} else if diff <= -3 {
			trend = "away"
		}
	}
	age := int64(time.Since(found.LastSeen).Seconds())
	if age < 0 {
		age = 0
	}
	return &model.DeviceHuntInfo{
		Observation: *found,
		History:     hist,
		Trend:       trend,
		AgeSec:      age,
	}, true
}

// Analytics returns 2.4/5 GHz Wi-Fi channel occupancy, security posture breakdown, and Pineapple/Karma suspects.
func (e *Engine) Analytics() model.AnalyticsSnapshot {
	e.mu.RLock()
	defer e.mu.RUnlock()

	chMap := make(map[int]int)
	sec := map[string]int{
		"WPA3":   0,
		"WPA2":   0,
		"WPA":    0,
		"WEP":    0,
		"OPEN":   0,
		"HIDDEN": 0,
	}

	for _, o := range e.observations {
		if o.Type != model.RadioWiFi {
			continue
		}
		if o.Channel > 0 {
			chMap[o.Channel]++
		}
		if strings.TrimSpace(o.Name) == "" || strings.EqualFold(o.Name, "<hidden>") {
			sec["HIDDEN"]++
		}
		up := strings.ToUpper(o.AuthMode)
		switch {
		case strings.Contains(up, "WPA3") || strings.Contains(up, "SAE") || strings.Contains(up, "OWE"):
			sec["WPA3"]++
		case strings.Contains(up, "WPA2") || strings.Contains(up, "RSN"):
			sec["WPA2"]++
		case strings.Contains(up, "WPA"):
			sec["WPA"]++
		case strings.Contains(up, "WEP"):
			sec["WEP"]++
		default:
			sec["OPEN"]++
		}
	}

	channels := make([]model.ChannelStat, 0, len(chMap))
	for ch, cnt := range chMap {
		band := "2.4GHz"
		if ch > 14 {
			band = "5GHz"
		}
		channels = append(channels, model.ChannelStat{Channel: ch, Band: band, Count: cnt})
	}
	sort.Slice(channels, func(i, j int) bool { return channels[i].Channel < channels[j].Channel })

	var suspects []model.PineappleSuspect
	for bssid, ssidSet := range e.bssidSSIDs {
		if len(ssidSet) < 3 {
			continue
		}
		ssids := make([]string, 0, len(ssidSet))
		for s := range ssidSet {
			ssids = append(ssids, s)
		}
		sort.Strings(ssids)
		var rssi int
		var last time.Time
		vendor := oui.Lookup(bssid)
		if obs, ok := e.observations[string(model.RadioWiFi)+"|"+bssid]; ok {
			rssi = obs.RSSI
			last = obs.LastSeen
			if obs.Vendor != "" {
				vendor = obs.Vendor
			}
		}
		suspects = append(suspects, model.PineappleSuspect{
			BSSID:    bssid,
			Vendor:   vendor,
			SSIDs:    ssids,
			RSSI:     rssi,
			LastSeen: last,
		})
	}
	sort.Slice(suspects, func(i, j int) bool { return len(suspects[i].SSIDs) > len(suspects[j].SSIDs) })

	return model.AnalyticsSnapshot{
		Channels:          channels,
		Security:          sec,
		PineappleSuspects: suspects,
	}
}
