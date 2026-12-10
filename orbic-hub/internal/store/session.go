package store

import (
	"bufio"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"

	"rayscout/internal/model"
)

type journalRecord struct {
	Kind  string             `json:"k"` // "obs", "alert", or "ack"
	Obs   *model.Observation `json:"o,omitempty"`
	Alert *model.Alert       `json:"a,omitempty"`
	AckID string             `json:"ack_id,omitempty"`
}

// SessionStore persists observations and alerts as crash-safe append-only NDJSON
// under <dataDir>/sessions/<session_id>.ndjson so nothing is lost on reboot or battery drain.
type SessionStore struct {
	mu          sync.Mutex
	dir         string
	sessionID   string
	file        *os.File
	startedAt   time.Time
	lastObsSave map[string]time.Time // throttle disk writes for unchanged stationary APs
}

func Open(dataDir string) (*SessionStore, error) {
	if dataDir == "" {
		return nil, nil
	}
	sessDir := filepath.Join(dataDir, "sessions")
	if err := os.MkdirAll(sessDir, 0o755); err != nil {
		return nil, err
	}
	s := &SessionStore{
		dir:         sessDir,
		lastObsSave: make(map[string]time.Time),
	}
	// Auto-resume the most recent session if it was updated within the last 12 hours;
	// otherwise start a fresh session cleanly.
	existing := s.List()
	if len(existing) > 0 && time.Since(existing[0].UpdatedAt) < 12*time.Hour {
		if err := s.openExistingLocked(existing[0].ID); err == nil {
			return s, nil
		}
	}
	if _, err := s.StartNew(); err != nil {
		return nil, err
	}
	return s, nil
}

func (s *SessionStore) openExistingLocked(id string) error {
	p := s.sessionPath(id)
	info, err := os.Stat(p)
	if err != nil {
		return err
	}
	f, err := os.OpenFile(p, os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o644)
	if err != nil {
		return err
	}
	if s.file != nil {
		_ = s.file.Close()
	}
	s.sessionID = id
	s.file = f
	s.startedAt = info.ModTime().UTC()
	return nil
}

// StartNew closes the current journal and begins a brand new timestamped session.
func (s *SessionStore) StartNew() (string, error) {
	s.mu.Lock()
	defer s.mu.Unlock()

	if s.file != nil {
		_ = s.file.Close()
		s.file = nil
	}
	now := time.Now().UTC()
	id := "session_" + now.Format("20060102_150405")
	p := s.sessionPath(id)
	f, err := os.OpenFile(p, os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o644)
	if err != nil {
		return "", err
	}
	s.sessionID = id
	s.file = f
	s.startedAt = now
	s.lastObsSave = make(map[string]time.Time)
	return id, nil
}

func (s *SessionStore) CurrentID() string {
	if s == nil {
		return ""
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.sessionID
}

func (s *SessionStore) Close() {
	if s == nil {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.file != nil {
		_ = s.file.Close()
		s.file = nil
	}
}

// AppendObs appends an observation to disk (throttled per key to preserve flash endurance on Orbic).
func (s *SessionStore) AppendObs(obs model.Observation) {
	if s == nil {
		return
	}
	key := string(obs.Type) + "|" + obs.ID

	s.mu.Lock()
	defer s.mu.Unlock()
	if s.file == nil {
		return
	}
	// Always persist immediately on first sighting or if GPS-tagged after >15s; throttle repeats.
	if prev, ok := s.lastObsSave[key]; ok {
		interval := 30 * time.Second
		if obs.GPS != nil && obs.GPS.Valid {
			interval = 15 * time.Second
		}
		if time.Since(prev) < interval {
			return
		}
	}
	s.lastObsSave[key] = time.Now()
	s.writeLocked(journalRecord{Kind: "obs", Obs: &obs})
}

// AppendAlert persists every alert immediately without throttling.
func (s *SessionStore) AppendAlert(a model.Alert) {
	if s == nil {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.file == nil {
		return
	}
	s.writeLocked(journalRecord{Kind: "alert", Alert: &a})
}

// AppendAck persists an alert acknowledgment so acked alerts stay cleared across restarts/reboots.
func (s *SessionStore) AppendAck(alertID string) {
	if s == nil || alertID == "" {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.file == nil {
		return
	}
	s.writeLocked(journalRecord{Kind: "ack", AckID: alertID})
}

// AppendAckAll marks every alert persisted up to this point in the session as acknowledged.
func (s *SessionStore) AppendAckAll() {
	if s == nil {
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.file == nil {
		return
	}
	s.writeLocked(journalRecord{Kind: "ack_all"})
}

func (s *SessionStore) writeLocked(rec journalRecord) {
	b, err := json.Marshal(rec)
	if err != nil {
		return
	}
	b = append(b, '\n')
	_, _ = s.file.Write(b)
}

// Load reads all observations (deduplicated keeping best RSSI/GPS) and alerts from a session ID.
func (s *SessionStore) Load(sessionID string) ([]model.Observation, []model.Alert, error) {
	if s == nil {
		return nil, nil, nil
	}
	if !isSafeSessionID(sessionID) {
		return nil, nil, fmt.Errorf("invalid session id")
	}
	f, err := os.Open(s.sessionPath(sessionID))
	if err != nil {
		return nil, nil, err
	}
	defer f.Close()

	obsMap := make(map[string]*model.Observation)
	var alerts []model.Alert
	ackedIDs := make(map[string]bool)

	sc := bufio.NewScanner(f)
	sc.Buffer(make([]byte, 64*1024), 512*1024)
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if line == "" {
			continue
		}
		var rec journalRecord
		if err := json.Unmarshal([]byte(line), &rec); err != nil {
			continue
		}
		switch rec.Kind {
		case "obs":
			if rec.Obs == nil {
				continue
			}
			o := rec.Obs
			key := string(o.Type) + "|" + o.ID
			if ex, ok := obsMap[key]; ok {
				ex.LastSeen = o.LastSeen
				ex.SeenCount++
				ex.RSSI = o.RSSI
				if o.RSSI > ex.BestRSSI || ex.BestRSSI == 0 {
					ex.BestRSSI = o.RSSI
					if o.GPS != nil && o.GPS.Valid {
						ex.GPS = o.GPS
					}
				} else if ex.GPS == nil && o.GPS != nil && o.GPS.Valid {
					ex.GPS = o.GPS
				}
				if o.Name != "" && ex.Name == "" {
					ex.Name = o.Name
				}
				if o.RemoteID != nil {
					ex.RemoteID = o.RemoteID
				}
			} else {
				cp := *o
				if cp.SeenCount == 0 {
					cp.SeenCount = 1
				}
				obsMap[key] = &cp
			}
		case "alert":
			if rec.Alert != nil {
				alerts = append(alerts, *rec.Alert)
			}
		case "ack":
			if rec.AckID != "" {
				ackedIDs[rec.AckID] = true
			}
		case "ack_all":
			for i := range alerts {
				alerts[i].Acked = true
			}
		}
	}

	if len(ackedIDs) > 0 {
		for i := range alerts {
			if ackedIDs[alerts[i].ID] {
				alerts[i].Acked = true
			}
		}
	}

	obsList := make([]model.Observation, 0, len(obsMap))
	for _, o := range obsMap {
		obsList = append(obsList, *o)
	}
	sort.Slice(obsList, func(i, j int) bool { return obsList[i].LastSeen.After(obsList[j].LastSeen) })
	// Reverse alerts so newest is first.
	for i, j := 0, len(alerts)-1; i < j; i, j = i+1, j-1 {
		alerts[i], alerts[j] = alerts[j], alerts[i]
	}
	return obsList, alerts, nil
}

// LoadReplay reads a saved session along with a chronological GPS track for map replay & heatmap visualization.
func (s *SessionStore) LoadReplay(sessionID string) (model.SessionReplay, error) {
	rep := model.SessionReplay{SessionID: sessionID}
	if s == nil {
		return rep, nil
	}
	if !isSafeSessionID(sessionID) {
		return rep, fmt.Errorf("invalid session id")
	}
	f, err := os.Open(s.sessionPath(sessionID))
	if err != nil {
		return rep, err
	}
	defer f.Close()

	obsMap := make(map[string]*model.Observation)
	var alerts []model.Alert
	ackedIDs := make(map[string]bool)
	var track []model.GPSFix

	sc := bufio.NewScanner(f)
	sc.Buffer(make([]byte, 64*1024), 512*1024)
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if line == "" {
			continue
		}
		var rec journalRecord
		if err := json.Unmarshal([]byte(line), &rec); err != nil {
			continue
		}
		switch rec.Kind {
		case "obs":
			if rec.Obs == nil {
				continue
			}
			o := rec.Obs
			if o.GPS != nil && o.GPS.Valid {
				if len(track) == 0 || track[len(track)-1].Latitude != o.GPS.Latitude || track[len(track)-1].Longitude != o.GPS.Longitude {
					track = append(track, *o.GPS)
				}
			}
			key := string(o.Type) + "|" + o.ID
			if ex, ok := obsMap[key]; ok {
				ex.LastSeen = o.LastSeen
				ex.SeenCount++
				ex.RSSI = o.RSSI
				if o.RSSI > ex.BestRSSI || ex.BestRSSI == 0 {
					ex.BestRSSI = o.RSSI
					if o.GPS != nil && o.GPS.Valid {
						ex.GPS = o.GPS
					}
				}
				if o.Name != "" && ex.Name == "" {
					ex.Name = o.Name
				}
				if o.RemoteID != nil {
					ex.RemoteID = o.RemoteID
				}
			} else {
				cp := *o
				if cp.SeenCount == 0 {
					cp.SeenCount = 1
				}
				obsMap[key] = &cp
			}
		case "alert":
			if rec.Alert != nil {
				alerts = append(alerts, *rec.Alert)
			}
		case "ack":
			if rec.AckID != "" {
				ackedIDs[rec.AckID] = true
			}
		case "ack_all":
			for i := range alerts {
				alerts[i].Acked = true
			}
		}
	}

	if len(ackedIDs) > 0 {
		for i := range alerts {
			if ackedIDs[alerts[i].ID] {
				alerts[i].Acked = true
			}
		}
	}

	obsList := make([]model.Observation, 0, len(obsMap))
	for _, o := range obsMap {
		if o.GPS != nil && o.GPS.Valid {
			obsList = append(obsList, *o)
		}
	}
	sort.Slice(obsList, func(i, j int) bool { return obsList[i].LastSeen.After(obsList[j].LastSeen) })
	if len(obsList) > 600 {
		obsList = obsList[:600]
	}
	if len(track) > 500 {
		step := len(track) / 500
		if step < 1 {
			step = 1
		}
		sampled := make([]model.GPSFix, 0, 502)
		for i := 0; i < len(track); i += step {
			sampled = append(sampled, track[i])
		}
		if sampled[len(sampled)-1] != track[len(track)-1] {
			sampled = append(sampled, track[len(track)-1])
		}
		track = sampled
	}
	for i, j := 0, len(alerts)-1; i < j; i, j = i+1, j-1 {
		alerts[i], alerts[j] = alerts[j], alerts[i]
	}
	if len(alerts) > 100 {
		alerts = alerts[:100]
	}
	rep.Track = track
	rep.Observations = obsList
	rep.Alerts = alerts
	return rep, nil
}

// List returns all saved sessions newest-first.
func (s *SessionStore) List() []model.SessionInfo {
	if s == nil {
		return nil
	}
	entries, err := os.ReadDir(s.dir)
	if err != nil {
		return nil
	}
	cur := s.CurrentID()
	var out []model.SessionInfo
	for _, e := range entries {
		if e.IsDir() || !strings.HasSuffix(e.Name(), ".ndjson") {
			continue
		}
		info, err := e.Info()
		if err != nil {
			continue
		}
		id := strings.TrimSuffix(e.Name(), ".ndjson")
		started := parseSessionStart(id, info.ModTime().UTC())
		out = append(out, model.SessionInfo{
			ID:        id,
			StartedAt: started,
			UpdatedAt: info.ModTime().UTC(),
			SizeBytes: info.Size(),
			Active:    id == cur,
		})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].UpdatedAt.After(out[j].UpdatedAt) })
	return out
}

func (s *SessionStore) sessionPath(id string) string {
	return filepath.Join(s.dir, id+".ndjson")
}

func isSafeSessionID(id string) bool {
	if id == "" || strings.Contains(id, "/") || strings.Contains(id, "\\") || strings.Contains(id, "..") {
		return false
	}
	return true
}

func parseSessionStart(id string, fallback time.Time) time.Time {
	raw := strings.TrimPrefix(id, "session_")
	if t, err := time.Parse("20060102_150405", raw); err == nil {
		return t.UTC()
	}
	return fallback
}
