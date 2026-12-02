package mesh

import (
	"bytes"
	"context"
	"encoding/json"
	"log"
	"net/http"
	"strings"
	"time"

	"rayscout/internal/collectors"
	"rayscout/internal/config"
	"rayscout/internal/detect"
	"rayscout/internal/model"
)

// PeerSyncer periodically pushes local observations, alerts, GPS, and EFF Rayhunter status
// to an upstream Primary RayScout Hub whenever config.PeerHubURL is configured.
type PeerSyncer struct {
	Cfg       *config.Config
	Engine    *detect.Engine
	GPS       *collectors.GPSManager
	Rayhunter *collectors.RayhunterBridge
	Version   string
	StartedAt time.Time
	Interval  time.Duration
}

func (p *PeerSyncer) Run(ctx context.Context) {
	if p.Interval <= 0 {
		p.Interval = 10 * time.Second
	}
	client := &http.Client{Timeout: 6 * time.Second}
	ticker := time.NewTicker(p.Interval)
	defer ticker.Stop()

	lastSync := time.Now().UTC().Add(-20 * time.Second)
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			snap := p.Cfg.Snapshot()
			target := strings.TrimRight(strings.TrimSpace(snap.PeerHubURL), "/")
			if target == "" {
				continue
			}
			now := time.Now().UTC()
			obs, alerts := p.Engine.RecentLocalForMesh(lastSync)
			rh := p.Rayhunter.Status()
			batch := model.MeshIngestBatch{
				NodeName:     snap.DeviceName,
				Version:      p.Version,
				UptimeSec:    int64(time.Since(p.StartedAt).Seconds()),
				TotalObs:     p.Engine.Stats()["total_obs"],
				GPS:          p.GPS.Current(),
				Rayhunter:    &rh,
				Observations: obs,
				Alerts:       alerts,
			}
			body, err := json.Marshal(batch)
			if err != nil {
				continue
			}
			endpoint := target + "/api/v1/mesh/ingest"
			req, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, bytes.NewReader(body))
			if err != nil {
				continue
			}
			req.Header.Set("Content-Type", "application/json")
			if snap.PeerSyncToken != "" {
				req.Header.Set("X-RayScout-Token", snap.PeerSyncToken)
			}
			resp, err := client.Do(req)
			if err != nil {
				log.Printf("mesh sync to %s failed: %v", endpoint, err)
				continue
			}
			resp.Body.Close()
			if resp.StatusCode >= 200 && resp.StatusCode < 300 {
				lastSync = now.Add(-2 * time.Second) // slight overlap; deduped on receiver
			}
		}
	}
}
