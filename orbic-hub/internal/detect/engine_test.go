package detect

import (
	"encoding/binary"
	"encoding/hex"
	"testing"
	"time"

	"rayscout/internal/config"
	"rayscout/internal/model"
	"rayscout/internal/oui"
)

func TestCoMovingAndRemoteIDDetection(t *testing.T) {
	cfg := config.Default()
	cfg.RulesPath = ""
	cfg.CellBaselinePath = ""
	cfg.CoMovingMinCells = 3

	eng := NewEngine(cfg, nil)
	err := eng.SaveAndReloadRules("", []byte(`{
		"version":"1.1",
		"rules":[
			{"id":"rid","name":"Drone Remote ID","category":"remote_id","severity":"info","radio_types":["WIFI"],"vendor_ies":["FA:0B:BC"]},
			{"id":"airtag","name":"AirTag Separated","category":"tracker","severity":"warn","radio_types":["BLE"],"tracker_tags":["airtag_separated"]}
		]
	}`))
	if err != nil {
		t.Fatalf("failed loading rules: %v", err)
	}

	now := time.Now().UTC()
	for i := 1; i <= 3; i++ {
		eng.Ingest(model.Observation{
			Type:      model.RadioLTE,
			ID:        "311480_100_" + string(rune('0'+i)),
			Name:      "Carrier",
			RSSI:      -85,
			FirstSeen: now,
			LastSeen:  now,
		}, nil)
		eng.Ingest(model.Observation{
			Type:      model.RadioWiFi,
			ID:        "DE:AD:BE:EF:00:01",
			Name:      "FollowingHotspot",
			AuthMode:  "[WPA2-PSK-CCMP][ESS]",
			RSSI:      -60,
			FirstSeen: now,
			LastSeen:  now,
		}, nil)
	}

	// Build a valid ASTM F3411 OpenDroneID Message Pack (Basic ID + Location + Operator).
	pack := make([]byte, 2+3+75)
	pack[0] = 0x0D // Vendor type OpenDroneID
	pack[1] = 0x01 // Msg counter
	pack[2] = 0xF0 // Message Pack type 0xF
	pack[3] = 25   // Msg size
	pack[4] = 3    // 3 frames
	// Frame 0: Basic ID (type 0x0, idType=1 Serial)
	f0 := pack[5:30]
	f0[0] = 0x00
	f0[1] = 0x10
	copy(f0[2:], "1581F5FJD23001")
	// Frame 1: Location (type 0x1)
	f1 := pack[30:55]
	f1[0] = 0x10
	f1[3] = 40 // 10.0 m/s
	dLat := int32(30.2672 * 1e7)
	dLon := int32(-97.7431 * 1e7)
	binary.LittleEndian.PutUint32(f1[5:9], uint32(dLat))
	binary.LittleEndian.PutUint32(f1[9:13], uint32(dLon))
	binary.LittleEndian.PutUint16(f1[15:17], uint16((120.0+1000.0)*2))
	// Frame 2: System / Operator (type 0x4)
	f2 := pack[55:80]
	f2[0] = 0x40
	oLat := int32(30.2650 * 1e7)
	oLon := int32(-97.7400 * 1e7)
	binary.LittleEndian.PutUint32(f2[2:6], uint32(oLat))
	binary.LittleEndian.PutUint32(f2[6:10], uint32(oLon))

	eng.Ingest(model.Observation{
		Type:        model.RadioWiFi,
		ID:          "60:60:1F:11:22:33",
		Name:        "RID-1234",
		VendorIEs:   []string{"FA:0B:BC"},
		RemoteIDHex: hex.EncodeToString(pack),
		RSSI:        -65,
		FirstSeen:   now,
		LastSeen:    now,
	}, nil)

	// Verified AirTag separated tracker vs normal Apple iPhone (should NOT alert on normal iPhone).
	eng.Ingest(model.Observation{
		Type:           model.RadioBLE,
		ID:             "11:22:33:44:55:66",
		ManufacturerID: "0x004C",
		RSSI:           -60,
		FirstSeen:      now,
		LastSeen:       now,
	}, nil)
	eng.Ingest(model.Observation{
		Type:           model.RadioBLE,
		ID:             "77:88:99:AA:BB:CC",
		ManufacturerID: "0x004C",
		TrackerTag:     "airtag_separated",
		RSSI:           -58,
		FirstSeen:      now,
		LastSeen:       now,
	}, nil)

	if v := oui.Lookup("60:60:1F:11:22:33"); v != "DJI" {
		t.Fatalf("expected OUI vendor DJI, got %q", v)
	}

	var sawCoMoving, sawDecodedRID, sawAirTag bool
	for _, a := range eng.Alerts() {
		if a.Category == "co_moving" {
			sawCoMoving = true
		}
		if a.Title == "Decoded Drone Remote ID Telemetry" {
			sawDecodedRID = true
		}
		if a.Category == "tracker" {
			if a.DeviceID == "11:22:33:44:55:66" {
				t.Fatal("normal Apple device without tracker_tag should not trigger AirTag rule")
			}
			if a.DeviceID == "77:88:99:AA:BB:CC" {
				sawAirTag = true
			}
		}
	}
	if !sawCoMoving || !sawDecodedRID || !sawAirTag {
		t.Fatalf("missing expected alerts: coMoving=%v decodedRID=%v airTag=%v", sawCoMoving, sawDecodedRID, sawAirTag)
	}
}

func TestV04EvilTwinTrackersProbesAndMultiXIAO(t *testing.T) {
	cfg := config.Default()
	cfg.RulesPath = ""
	cfg.CellBaselinePath = ""
	cfg.TrustedNetworks = []model.TrustedNetwork{
		{SSID: "HomeNet", AllowedBSSIDs: []string{"AA:BB:CC:00:00:01"}, RequireEncrypted: true},
	}

	eng := NewEngine(cfg, nil)
	now := time.Now().UTC()

	// 1. Authorized BSSID should NOT alert.
	eng.Ingest(model.Observation{
		Type:      model.RadioWiFi,
		ID:        "AA:BB:CC:00:00:01",
		Name:      "HomeNet",
		AuthMode:  "[WPA2-PSK-CCMP][ESS]",
		RSSI:      -55,
		FirstSeen: now,
		LastSeen:  now,
	}, nil)
	// 2. Unauthorized open Evil-Twin BSSID MUST alert high.
	eng.Ingest(model.Observation{
		Type:      model.RadioWiFi,
		ID:        "DE:AD:00:11:22:33",
		Name:      "HomeNet",
		AuthMode:  "[ESS]",
		RSSI:      -48,
		FirstSeen: now,
		LastSeen:  now,
	}, nil)

	// 3. BLE Tracker getting closer (-85 -> -55 dBm).
	for _, rssi := range []int{-85, -80, -72, -55} {
		eng.Ingest(model.Observation{
			Type:       model.RadioBLE,
			ID:         "AA:11:22:33:44:55",
			Name:       "Apple AirTag",
			TrackerTag: "airtag_separated",
			RSSI:       rssi,
			FirstSeen:  now,
			LastSeen:   now,
		}, nil)
	}

	// 4. Wi-Fi Probe Request profiler grouping multiple SSIDs for one client MAC.
	eng.Ingest(model.Observation{
		Type:      model.RadioWiFiProbe,
		ID:        "60:60:1F:AA:BB:CC",
		Name:      "CoffeeShopWiFi",
		RSSI:      -66,
		FirstSeen: now,
		LastSeen:  now,
	}, nil)
	eng.Ingest(model.Observation{
		Type:      model.RadioWiFiProbe,
		ID:        "60:60:1F:AA:BB:CC",
		Name:      "AirportFree",
		RSSI:      -64,
		FirstSeen: now,
		LastSeen:  now,
	}, nil)

	// 5. Multi-XIAO node registry (two nodes simultaneously).
	resp1 := eng.IngestCompanionBatch(model.CompanionIngestBatch{NodeID: "xiao-ble-1", Role: "ble_probe", HasOLED: true}, "192.168.1.51", nil)
	eng.IngestCompanionBatch(model.CompanionIngestBatch{NodeID: "xiao-lora-1", Role: "lora_gps", HasLoRa: true, HasGPS: true}, "192.168.1.52", nil)
	if len(eng.Companions()) != 2 {
		t.Fatalf("expected 2 registered companions, got %d", len(eng.Companions()))
	}
	if resp1.TotalWiFi < 2 || resp1.TotalBLE < 1 {
		t.Fatalf("expected OLED HUD counts in ingest response, got %+v", resp1)
	}

	// Check Evil-Twin alert.
	var sawEvilTwin bool
	for _, a := range eng.Alerts() {
		if a.Category == "evil_twin" && a.DeviceID == "DE:AD:00:11:22:33" && a.Severity == model.SeverityHigh {
			sawEvilTwin = true
		}
	}
	if !sawEvilTwin {
		t.Fatalf("expected high-severity evil_twin alert, got %+v", eng.Alerts())
	}

	// Check Trackers panel output.
	trackers := eng.Trackers()
	if len(trackers) != 1 || trackers[0].Trend != "closer" {
		t.Fatalf("expected 1 tracker trending closer, got %+v", trackers)
	}

	// Check Probe Profiles.
	probes := eng.ProbeProfiles()
	if len(probes) != 1 || len(probes[0].ProbedSSIDs) != 2 || probes[0].Vendor != "DJI" {
		t.Fatalf("expected 1 probe profile with 2 SSIDs and DJI vendor, got %+v", probes)
	}
}

func TestV05PineappleAnalyticsAndGeigerHunt(t *testing.T) {
	cfg := config.Default()
	cfg.RulesPath = ""
	cfg.CellBaselinePath = ""
	eng := NewEngine(cfg, nil)
	now := time.Now().UTC()

	// Single BSSID broadcasting 5 distinct SSIDs should trigger Wi-Fi Pineapple / Karma alert.
	for i, ssid := range []string{"FreeWiFi", "Starbucks", "Airport", "HotelGuest", "CorpNet"} {
		eng.Ingest(model.Observation{
			Type:      model.RadioWiFi,
			ID:        "00:13:37:AA:BB:CC",
			Name:      ssid,
			AuthMode:  "[ESS]",
			Channel:   6,
			Frequency: 2437,
			RSSI:      -70 + i*5,
			FirstSeen: now,
			LastSeen:  now,
		}, nil)
	}

	// Check Pineapple alert & Analytics snapshot.
	var sawPineapple bool
	for _, a := range eng.Alerts() {
		if a.Category == "pineapple" && a.DeviceID == "00:13:37:AA:BB:CC" {
			sawPineapple = true
		}
	}
	if !sawPineapple {
		t.Fatalf("expected pineapple alert, got %+v", eng.Alerts())
	}

	an := eng.Analytics()
	if len(an.PineappleSuspects) != 1 || len(an.PineappleSuspects[0].SSIDs) != 5 {
		t.Fatalf("expected 1 pineapple suspect with 5 SSIDs, got %+v", an.PineappleSuspects)
	}
	if an.Security["OPEN"] < 1 || len(an.Channels) != 1 || an.Channels[0].Channel != 6 {
		t.Fatalf("unexpected analytics snapshot: %+v", an)
	}

	// Check Geiger Foxhunt history & rising trend.
	hunt, ok := eng.DeviceHunt("00:13:37:AA:BB:CC")
	if !ok || len(hunt.History) != 5 || hunt.Trend != "closer" {
		t.Fatalf("expected 5 RSSI history points trending closer, got ok=%v hunt=%+v", ok, hunt)
	}
}

func TestFlockALPRAndRavenDetection(t *testing.T) {
	cfg := config.Default()
	cfg.RulesPath = "../../../rules.json"
	cfg.CellBaselinePath = ""
	eng := NewEngine(cfg, nil)
	if len(eng.Rules().Rules) < 10 {
		t.Fatalf("expected repo rules.json loaded with Flock/Raven rules, got %d rules", len(eng.Rules().Rules))
	}
	if v := oui.Lookup("B4:1E:52:11:22:33"); v != "Flock Safety" {
		t.Fatalf("expected Flock Safety OUI vendor, got %q", v)
	}

	now := time.Now().UTC()
	// 1. High-confidence Flock Wi-Fi SoftAP
	eng.Ingest(model.Observation{
		Type: model.RadioWiFi, ID: "AA:BB:CC:11:22:01", Name: "Flock-84C21A",
		RSSI: -62, FirstSeen: now, LastSeen: now,
	}, nil)
	// 2. High-confidence Flock direct OUI on BLE + XUNTONG mfg ID
	eng.Ingest(model.Observation{
		Type: model.RadioBLE, ID: "B4:1E:52:44:55:66", Name: "FS Ext Battery",
		ManufacturerID: "0x09C8", RSSI: -58, FirstSeen: now, LastSeen: now,
	}, nil)
	// 3. Warn-level Raven acoustic sensor BLE service UUID
	eng.Ingest(model.Observation{
		Type: model.RadioBLE, ID: "12:34:56:78:9A:BC", ServiceUUIDs: []string{"0x3100"},
		RSSI: -70, FirstSeen: now, LastSeen: now,
	}, nil)
	// 4. Info-level OEM OUI hint (must NOT escalate to high/warn)
	eng.Ingest(model.Observation{
		Type: model.RadioWiFi, ID: "58:8E:81:AA:BB:CC", Name: "GenericRouter",
		RSSI: -74, FirstSeen: now, LastSeen: now,
	}, nil)
	// 5. Benign Wi-Fi containing "Penguin" (should NOT trigger false positive!)
	eng.Ingest(model.Observation{
		Type: model.RadioWiFi, ID: "AA:11:22:33:44:55", Name: "PenguinCoffeeGuest",
		RSSI: -65, FirstSeen: now, LastSeen: now,
	}, nil)
	// 6. Axon Signal BLE trigger (mfg ID 0x034D + GATT 0xFC81 + OUI 00:25:DF)
	eng.Ingest(model.Observation{
		Type: model.RadioBLE, ID: "00:25:DF:AA:11:22", ManufacturerID: "0x034D",
		ServiceUUIDs: []string{"0xFC81"}, RSSI: -55, FirstSeen: now, LastSeen: now,
	}, nil)
	// 7. WatchGuard Video & Verkada camera OUIs
	eng.Ingest(model.Observation{
		Type: model.RadioWiFi, ID: "00:1D:96:11:22:33", Name: "WG-V300-88",
		RSSI: -66, FirstSeen: now, LastSeen: now,
	}, nil)
	eng.Ingest(model.Observation{
		Type: model.RadioWiFi, ID: "E0:A7:00:55:66:77", Name: "Verkada-Cam",
		RSSI: -69, FirstSeen: now, LastSeen: now,
	}, nil)
	// 8. Axis Communications (info level)
	eng.Ingest(model.Observation{
		Type: model.RadioWiFi, ID: "B8:A4:4F:11:22:33", Name: "Axis-Pole",
		RSSI: -72, FirstSeen: now, LastSeen: now,
	}, nil)

	if v := oui.Lookup("00:25:DF:AA:11:22"); v != "Axon Enterprise" {
		t.Fatalf("expected Axon Enterprise OUI vendor, got %q", v)
	}
	if v := oui.Lookup("E0:A7:00:55:66:77"); v != "Verkada" {
		t.Fatalf("expected Verkada OUI vendor, got %q", v)
	}

	var sawFlockWiFi, sawFlockBLE, sawRaven, sawOEMInfo, sawFalsePos, sawAxon, sawWG, sawVerkada, sawAxis bool
	for _, a := range eng.Alerts() {
		switch {
		case a.DeviceID == "AA:BB:CC:11:22:01" && a.Category == "alpr" && a.Severity == model.SeverityHigh:
			sawFlockWiFi = true
		case a.DeviceID == "B4:1E:52:44:55:66" && a.Category == "alpr" && a.Severity == model.SeverityHigh:
			sawFlockBLE = true
		case a.DeviceID == "12:34:56:78:9A:BC" && a.Category == "alpr" && a.Severity == model.SeverityWarn:
			sawRaven = true
		case a.DeviceID == "58:8E:81:AA:BB:CC" && a.Category == "alpr" && a.Severity == model.SeverityInfo:
			sawOEMInfo = true
		case a.DeviceID == "00:25:DF:AA:11:22" && a.Category == "alpr" && a.Severity == model.SeverityWarn:
			sawAxon = true
		case a.DeviceID == "00:1D:96:11:22:33" && a.Category == "alpr" && a.Severity == model.SeverityWarn:
			sawWG = true
		case a.DeviceID == "E0:A7:00:55:66:77" && a.Category == "alpr" && a.Severity == model.SeverityWarn:
			sawVerkada = true
		case a.DeviceID == "B8:A4:4F:11:22:33" && a.Category == "alpr" && a.Severity == model.SeverityInfo:
			sawAxis = true
		case a.DeviceID == "AA:11:22:33:44:55":
			sawFalsePos = true
		}
	}
	if !sawFlockWiFi || !sawFlockBLE || !sawRaven || !sawOEMInfo || !sawAxon || !sawWG || !sawVerkada || !sawAxis {
		t.Fatalf("missing expected ALPR/Axon/Raven alerts: wifi=%v ble=%v raven=%v oem=%v axon=%v wg=%v verkada=%v axis=%v alerts=%+v",
			sawFlockWiFi, sawFlockBLE, sawRaven, sawOEMInfo, sawAxon, sawWG, sawVerkada, sawAxis, eng.Alerts())
	}
	if sawFalsePos {
		t.Fatalf("unexpected false-positive alert for PenguinCoffeeGuest: %+v", eng.Alerts())
	}
}

func TestMultiOrbicLoRaAndIPMesh(t *testing.T) {
	cfg := config.Default()
	cfg.DeviceName = "RayScout-Orbic-1"
	cfg.RulesPath = ""
	cfg.CellBaselinePath = ""
	eng := NewEngine(cfg, nil)
	now := time.Now().UTC()

	// 1. Incoming 915 MHz LoRa mesh alert from RayScout-Orbic-2
	eng.Ingest(model.Observation{
		Type:      model.RadioLoRa,
		ID:        "MESH-LORA-101",
		Name:      "RS|RayScout-Orbic-2|HIGH|Flock Safety ALPR|B4:1E:52:11:22:33|30.40750,-91.18020",
		AuthMode:  "[RAYSCOUT-MESH]",
		RSSI:      -82,
		FirstSeen: now,
		LastSeen:  now,
	}, nil)

	// 2. Self-echo from RayScout-Orbic-1 must be ignored
	eng.Ingest(model.Observation{
		Type:      model.RadioLoRa,
		ID:        "MESH-LORA-102",
		Name:      "RS|RayScout-Orbic-1|HIGH|Self Echo|AA:BB:CC:DD:EE:FF|",
		AuthMode:  "[RAYSCOUT-MESH]",
		RSSI:      -40,
		FirstSeen: now,
		LastSeen:  now,
	}, nil)

	// Verify anti-echo: incoming LoRa mesh alert must NOT re-queue onto outgoing LoRa TX!
	if len(eng.loraQueue) != 0 {
		t.Fatalf("anti-echo violated: incoming mesh alert re-queued for LoRa TX: %v", eng.loraQueue)
	}

	// 3. IP Peer Sync batch from RayScout-Orbic-3 (with EFF Rayhunter HIGH warning + observation)
	accepted := eng.IngestMeshPeer(model.MeshIngestBatch{
		NodeName: "RayScout-Orbic-3",
		TotalObs: 42,
		Rayhunter: &model.RayhunterStatus{
			Reachable:     true,
			HighWarnings:  1,
			WarningCount:  1,
			LatestWarning: "IMSI requested",
			BatteryLevel:  88,
		},
		Observations: []model.Observation{
			{Type: model.RadioWiFi, ID: "DE:AD:BE:EF:12:34", Name: "RemoteNet", RSSI: -64, FirstSeen: now, LastSeen: now, Source: "orbic_wifi"},
			{Type: model.RadioWiFi, ID: "11:22:33:44:55:66", Name: "LoopNet", RSSI: -64, FirstSeen: now, LastSeen: now, Source: "mesh:Orbic-9"},
		},
	}, "100.64.0.3")
	if accepted != 1 {
		t.Fatalf("expected 1 accepted remote obs (skipping mesh: loop), got %d", accepted)
	}

	// Verify MeshPeers registry has both LoRa and IP peers
	peers := eng.MeshPeers()
	if len(peers) != 2 {
		t.Fatalf("expected 2 mesh peers (Orbic-2 LoRa & Orbic-3 IP), got %+v", peers)
	}

	// Verify RecentLocalForMesh excludes remote mesh: observations and mesh alerts
	localObs, localAlerts := eng.RecentLocalForMesh(now.Add(-time.Minute))
	for _, o := range localObs {
		if o.ID == "DE:AD:BE:EF:12:34" {
			t.Fatalf("RecentLocalForMesh leaked remote mesh observation: %+v", o)
		}
	}
	for _, a := range localAlerts {
		if a.Category == "mesh_lora" || a.Category == "mesh_peer" {
			t.Fatalf("RecentLocalForMesh leaked remote mesh alert: %+v", a)
		}
	}

	var sawLoRaAlert, sawIPRhAlert bool
	for _, a := range eng.Alerts() {
		if a.Category == "mesh_lora" && a.Severity == model.SeverityHigh && a.GPS != nil && a.GPS.Valid {
			sawLoRaAlert = true
		}
		if a.Category == "mesh_peer" && a.Severity == model.SeverityHigh {
			sawIPRhAlert = true
		}
	}
	if !sawLoRaAlert || !sawIPRhAlert {
		t.Fatalf("expected both LoRa & IP Rayhunter mesh alerts: lora=%v ip=%v alerts=%+v", sawLoRaAlert, sawIPRhAlert, eng.Alerts())
	}
}

func TestCustomWatchlistAlerts(t *testing.T) {
	cfg := config.Default()
	cfg.RulesPath = ""
	cfg.CellBaselinePath = ""
	cfg.Watchlist = []model.WatchlistRule{
		{ID: "w1", Label: "Field Camera", Pattern: "DE:AD:BE", Severity: model.SeverityHigh, Sound: "siren"},
		{ID: "w2", Label: "Delivery Van", Pattern: "van-tracker", Severity: model.SeverityWarn, Sound: "cosmic"},
	}
	eng := NewEngine(cfg, nil)
	now := time.Now().UTC()

	eng.Ingest(model.Observation{
		Type: model.RadioWiFi, ID: "DE:AD:BE:11:22:33", Name: "Cam-01",
		RSSI: -58, FirstSeen: now, LastSeen: now,
	}, nil)
	eng.Ingest(model.Observation{
		Type: model.RadioBLE, ID: "11:22:33:44:55:66", Name: "My-Van-Tracker-9",
		RSSI: -64, FirstSeen: now, LastSeen: now,
	}, nil)

	var sawCam, sawVan bool
	for _, a := range eng.Alerts() {
		if a.Category == "watchlist" && a.Title == "Watchlist: Field Camera" && a.Severity == model.SeverityHigh && a.Sound == "siren" {
			sawCam = true
		}
		if a.Category == "watchlist" && a.Title == "Watchlist: Delivery Van" && a.Severity == model.SeverityWarn && a.Sound == "cosmic" {
			sawVan = true
		}
	}
	if !sawCam || !sawVan {
		t.Fatalf("expected both watchlist alerts (cam=%v van=%v), got %+v", sawCam, sawVan, eng.Alerts())
	}
}

func TestNoModemLTESDRIngestAndAnomalies(t *testing.T) {
	cfg := config.Default()
	cfg.RulesPath = ""
	cfg.CellBaselinePath = ""
	eng := NewEngine(cfg, nil)
	now := time.Now().UTC()

	// Seed a serving Orbic modem cell with 5 neighbors to verify SDR cells don't falsely trigger neighbor-drop.
	eng.Ingest(model.Observation{
		Type: model.RadioLTE, ID: "311480_100_12345", Name: "Verizon",
		RSSI: -80, NeighborCount: 5, Source: "orbic_cell", FirstSeen: now, LastSeen: now,
	}, nil)

	// Ingest a NoModem SDR batch with 1 normal tower, 1 rogue/test PLMN (001-01), and 1 barred cell.
	eng.IngestCompanionBatch(model.CompanionIngestBatch{
		NodeID: "xiao-lte-sdr",
		Role:   "lte_sdr",
		Observations: []model.Observation{
			{
				Type: model.RadioLTE, ID: "310410_2048_991122", Name: "AT&T B2",
				AuthMode: "LTE-SDR B2 SNR:11.2dB", Frequency: 1960, RSSI: -70,
				CellMCC: 310, CellMNC: 410, CellTAC: 2048, CellCID: 991122, CellPCI: 144,
				Source: "nomodem_sdr",
			},
			{
				Type: model.RadioLTE, ID: "00101_4321_26113", Name: "TEST/ROGUE B4",
				AuthMode: "LTE-SDR B4 SNR:14.0dB", Frequency: 2140, RSSI: -65,
				CellMCC: 1, CellMNC: 1, CellTAC: 4321, CellCID: 26113, CellPCI: 37,
				Source: "nomodem_sdr",
			},
			{
				Type: model.RadioLTE, ID: "310260_999_55555", Name: "T-Mobile B66",
				AuthMode: "LTE-SDR B66 SNR:8.5dB [BARRED]", Frequency: 2155, RSSI: -78,
				CellMCC: 310, CellMNC: 260, CellTAC: 999, CellCID: 55555, CellPCI: 211,
				Source: "nomodem_sdr",
			},
		},
	}, "192.168.1.42", nil)

	var sawRogue, sawBarred, sawFalseNbr bool
	for _, a := range eng.Alerts() {
		if a.Title == "Rogue / Test LTE PLMN Detected (SDR)" && a.Severity == model.SeverityHigh {
			sawRogue = true
		}
		if a.Title == "Barred LTE Cell Detected (SDR)" && a.Severity == model.SeverityWarn {
			sawBarred = true
		}
		if a.Title == "Strong Cell With Neighbor Drop" {
			sawFalseNbr = true
		}
	}
	if !sawRogue || !sawBarred || sawFalseNbr {
		t.Fatalf("unexpected SDR alerts (rogue=%v barred=%v falseNbr=%v): %+v", sawRogue, sawBarred, sawFalseNbr, eng.Alerts())
	}
}
