package main

import (
	"context"
	"flag"
	"fmt"
	"log"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"syscall"
	"time"

	"rayscout/internal/collectors"
	"rayscout/internal/config"
	"rayscout/internal/detect"
	"rayscout/internal/lcd"
	"rayscout/internal/mesh"
	"rayscout/internal/model"
	"rayscout/internal/oui"
	"rayscout/internal/server"
	"rayscout/internal/store"
)

const version = "1.3.6"

func main() {
	cfgPath := flag.String("config", "/data/rayscout/config.json", "Path to config.json")
	rulesOverride := flag.String("rules", "", "Optional override path to rules.json")
	listenOverride := flag.String("listen", "", "Optional override HTTP listen address (e.g. :8090)")
	demoMode := flag.Bool("demo", false, "Run with simulated Wi-Fi/LTE/BLE/GPS data for desktop testing")
	showVer := flag.Bool("version", false, "Print version and exit")
	flag.Parse()

	if *showVer {
		fmt.Printf("rayscout %s\n", version)
		return
	}

	ensureAndroidNetGroups()

	cfg, err := config.Load(*cfgPath)
	if err != nil {
		log.Fatalf("failed to load config %s: %v", *cfgPath, err)
	}
	if *rulesOverride != "" {
		cfg.Update(func(c *config.Config) { c.RulesPath = *rulesOverride })
	}
	if *listenOverride != "" {
		cfg.Update(func(c *config.Config) { c.ListenAddr = *listenOverride })
	}
	if *demoMode {
		cfg.Update(func(c *config.Config) {
			if c.DataDir == "/data/rayscout/data" {
				c.DataDir = "./demo-data"
			}
		})
	}

	snap := cfg.Snapshot()
	// Load optional external IEEE OUI override table if present alongside config.
	if *cfgPath != "" {
		_ = oui.LoadOverride(filepath.Join(filepath.Dir(*cfgPath), "oui.csv"))
	}

	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer cancel()

	gpsMgr := collectors.NewGPSManager(snap.RayhunterURL, snap.RayhunterForwardGPS)
	engine := detect.NewEngine(cfg, nil)

	sessStore, err := store.Open(snap.DataDir)
	if err != nil {
		log.Printf("warning: session persistence unavailable (%v); continuing in-memory", err)
	} else if sessStore != nil {
		defer sessStore.Close()
		restored := engine.AttachStore(sessStore)
		log.Printf("session journal active: %s (restored %d observations)", sessStore.CurrentID(), restored)
	}

	rhBridge := collectors.NewRayhunterBridge(snap.RayhunterURL, func(a model.Alert) {
		a.GPS = gpsMgr.Current()
		engine.PushExternalAlert(a)
	})
	rhBridge.SetLowBatteryThreshold(func() int {
		return cfg.Snapshot().LowBatteryPct
	})

	// Start NMEA TCP/UDP GPS listener (works with ShareGPS / GPS2IP / gpsd).
	gpsMgr.RunNMEAListener(ctx, snap.NMEAListenAddr)

	if *demoMode {
		log.Printf("rayscout %s starting in DEMO mode on %s", version, snap.ListenAddr)
		demo := &collectors.DemoCollector{
			GPS: gpsMgr,
			OnObs: func(obs model.Observation) {
				engine.Ingest(obs, gpsMgr.Current())
			},
		}
		go demo.Run(ctx)
	} else {
		log.Printf("rayscout %s starting on %s (iface=%s, rayhunter=%s)", version, snap.ListenAddr, snap.WiFiInterface, snap.RayhunterURL)
		wifiCol := &collectors.WiFiCollector{
			Interface: snap.WiFiInterface,
			Interval:  time.Duration(snap.WiFiScanIntervalS) * time.Second,
			OnObs: func(obs model.Observation) {
				engine.Ingest(obs, gpsMgr.Current())
			},
		}
		cellCol := &collectors.CellCollector{
			Port:     snap.CellATPort,
			Interval: time.Duration(snap.CellPollIntervalS) * time.Second,
			OnObs: func(obs model.Observation) {
				engine.Ingest(obs, gpsMgr.Current())
			},
		}
		go wifiCol.Run(ctx)
		go cellCol.Run(ctx)
		go rhBridge.Run(ctx)
	}

	// Start Multi-Orbic Peer Mesh syncer (active whenever config.peer_hub_url is set).
	peerSync := &mesh.PeerSyncer{
		Cfg:       cfg,
		Engine:    engine,
		GPS:       gpsMgr,
		Rayhunter: rhBridge,
		Version:   version,
		StartedAt: time.Now().UTC(),
		Interval:  10 * time.Second,
	}
	go peerSync.Run(ctx)

	srv := server.New(cfg, *cfgPath, engine, gpsMgr, rhBridge, sessStore, *demoMode)

	// Start native Orbic RC400L 128x128 RGB565 LCD HUD (/dev/fb0 + physical Menu button).
	// On desktop/demo hosts without /dev/fb0, this still renders live frames for the Web UI preview.
	lcdHUD := lcd.NewHUD(snap.LCDHudEnabled, snap.LCDCoexistRayhunter, snap.LCDHidePassword, snap.LCDAutoCycleS, snap.LCDIdleSleepS, func() lcd.Snapshot {
		curCfg := cfg.Snapshot()
		stats := engine.Stats()
		alerts := engine.Alerts()
		rh := rhBridge.Status()
		gpsFix := gpsMgr.Current()

		var maxSev model.Severity
		for _, a := range alerts {
			if a.Acked {
				continue
			}
			if a.Severity == model.SeverityHigh {
				maxSev = model.SeverityHigh
				break
			}
			if a.Severity == model.SeverityWarn && maxSev != model.SeverityHigh {
				maxSev = model.SeverityWarn
			}
			if maxSev == "" {
				maxSev = a.Severity
			}
		}

		var carrier, tech string
		var latestCell *model.Observation
		for _, rt := range []string{"LTE", "NR", "WCDMA", "GSM"} {
			if list := engine.Observations(rt, 1); len(list) > 0 {
				if latestCell == nil || list[0].LastSeen.After(latestCell.LastSeen) {
					cp := list[0]
					latestCell = &cp
				}
			}
		}
		if latestCell != nil {
			carrier = latestCell.Name
			switch latestCell.Type {
			case model.RadioNR:
				tech = "5G"
			case model.RadioWCDMA:
				tech = "3G"
			case model.RadioGSM:
				tech = "GSM"
			default:
				tech = "LTE"
			}
		}

		meshCount := 0
		for _, p := range engine.MeshPeers() {
			if p.Connected {
				meshCount++
			}
		}
		for _, c := range engine.Companions() {
			if c.Connected {
				meshCount++
			}
		}

		return lcd.Snapshot{
			NodeName:          curCfg.DeviceName,
			WiFi:              stats["wifi"],
			BLE:               stats["ble"],
			Cell:              stats["cell"],
			AlertsOpen:        stats["alerts_open"],
			MaxSeverity:       maxSev,
			Alerts:            alerts,
			BatteryPct:        rh.BatteryLevel,
			BatteryPlugged:    rh.BatteryPlugged,
			Carrier:           carrier,
			CellTech:          tech,
			MeshPeers:         meshCount,
			GPSValid:          gpsFix != nil && gpsFix.Valid,
			RayhunterOK:       rh.Reachable,
			RayhunterWarnings: rh.WarningCount,
			RayhunterHigh:     rh.HighWarnings,
			QMDLBytes:         rh.CaptureBytes,
		}
	})
	lcdHUD.SetInvertColors(snap.LCDInvertColors)
	lcdHUD.SetAckHandler(engine.AckAlert)
	lcdHUD.SetAckAllHandler(engine.AckAllAlerts)
	lcdHUD.SetPrivacyToggleHandler(func(hide bool) {
		cfg.Update(func(c *config.Config) { c.LCDHidePassword = hide })
		if *cfgPath != "" {
			_ = cfg.Save(*cfgPath)
		}
	})
	srv.SetLCD(lcdHUD)
	go lcdHUD.Run(ctx)
	httpSrv := &http.Server{
		Addr:              snap.ListenAddr,
		Handler:           srv.Handler(),
		ReadHeaderTimeout: 10 * time.Second,
	}

	go func() {
		<-ctx.Done()
		shutCtx, shutCancel := context.WithTimeout(context.Background(), 5*time.Second)
		defer shutCancel()
		_ = httpSrv.Shutdown(shutCtx)
	}()

	displayPort := snap.ListenAddr
	if idx := len(displayPort) - 1; idx >= 0 {
		for i := len(displayPort) - 1; i >= 0; i-- {
			if displayPort[i] == ':' {
				displayPort = displayPort[i:]
				break
			}
		}
	}
	log.Printf("Web dashboard ready at http://localhost%s (Orbic AP: http://192.168.1.1%s)", displayPort, displayPort)
	if err := httpSrv.ListenAndServe(); err != nil && err != http.ErrServerClosed {
		log.Fatalf("http server error: %v", err)
	}
}
