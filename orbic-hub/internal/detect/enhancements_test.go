package detect

import (
	"encoding/binary"
	"encoding/hex"
	"path/filepath"
	"testing"
	"time"

	"rayscout/internal/config"
	"rayscout/internal/model"
)

func TestDecodeOpenDroneIDNAN(t *testing.T) {
	// Build 25-byte ODID Basic ID message
	msg := make([]byte, 25)
	msg[0] = 0x00 // Basic ID
	msg[1] = 0x10 // Serial
	copy(msg[2:], "NAN-DRONE-9988")

	// NAN Service Descriptor Attribute (attrID=0x03)
	// ServiceID(6) + InstanceID(1) + RequestorID(1) + ServiceControl(1=0x10) + InfoLen(1) + MsgCounter(1) + Msg(25)
	sdaBody := make([]byte, 0, 36)
	sdaBody = append(sdaBody, 0x88, 0x69, 0x19, 0x9D, 0x92, 0x09)
	sdaBody = append(sdaBody, 0x01, 0x00, 0x10)
	sdaBody = append(sdaBody, byte(1+len(msg)))
	sdaBody = append(sdaBody, 0x05) // msg counter
	sdaBody = append(sdaBody, msg...)

	nanBody := make([]byte, 0, 6+3+len(sdaBody))
	nanBody = append(nanBody, 0x04, 0x09, 0x50, 0x6F, 0x9A, 0x13)
	nanBody = append(nanBody, 0x03, byte(len(sdaBody)&0xFF), byte(len(sdaBody)>>8))
	nanBody = append(nanBody, sdaBody...)

	info := DecodeOpenDroneID(hex.EncodeToString(nanBody))
	if info == nil || info.BasicID != "NAN-DRONE-9988" {
		t.Fatalf("expected NAN BasicID NAN-DRONE-9988, got %+v", info)
	}
}

func TestLoRaWANOperatorIdentification(t *testing.T) {
	// Construct Unconfirmed Data Up (MType=2 -> MHDR 0x40) with TTN NetID 0x000013 (Type 0, 6-bit NwkID=0x13).
	// DevAddr = (0 << 31) | (0x13 << 25) | 0x00001234 = 0x26001234
	frame := make([]byte, 16)
	frame[0] = 0x40 // Unconfirmed Data Up, Major=0
	binary.LittleEndian.PutUint32(frame[1:5], 0x26001234)
	frame[5] = 0x00 // FCtrl (FOptsLen=0)

	op, ok := ParseLoRaWANFrame(hex.EncodeToString(frame))
	if !ok {
		t.Fatalf("expected valid LoRaWAN frame")
	}
	if op.Operator != "The Things Network" || op.NetID != 0x000013 || !op.IsUplink {
		t.Fatalf("unexpected LoRaWAN operator decode: %+v", op)
	}
}

func TestRulesV14CompositesWordBoundariesAndGPSBackdating(t *testing.T) {
	cfg := config.Default()
	cfg.RulesPath = filepath.Join("..", "..", "..", "rules.json")
	cfg.CellBaselinePath = ""
	eng := NewEngine(cfg, nil)

	t0 := time.Now().UTC().Add(-10 * time.Second)
	t1 := t0.Add(5 * time.Second)
	fix0 := model.GPSFix{Latitude: 30.1000, Longitude: -97.7000, Accuracy: 4.0, Speed: 10.0, Timestamp: t0, Valid: true}
	fix1 := model.GPSFix{Latitude: 30.2000, Longitude: -97.8000, Accuracy: 4.0, Speed: 10.0, Timestamp: t1, Valid: true}
	eng.recordGPSHistory(fix0)
	eng.recordGPSHistory(fix1)

	// 1) "Saxon Speaker" must NOT trigger Axon word-boundary rule
	eng.Ingest(model.Observation{
		Type:      model.RadioBLE,
		ID:        "10:20:30:40:50:60",
		Name:      "Saxon Speaker",
		RSSI:      -62,
		FirstSeen: t1,
		LastSeen:  t1,
	}, &fix1)

	// 2) Meta glasses composite: CID alone without service UUID must NOT trigger smart-glasses-meta
	eng.Ingest(model.Observation{
		Type:           model.RadioBLE,
		ID:             "10:20:30:40:50:61",
		ManufacturerID: "0x01AB",
		RSSI:           -65,
		FirstSeen:      t1,
		LastSeen:       t1,
	}, &fix1)
	// Meta glasses composite WITH service UUID MUST trigger
	eng.Ingest(model.Observation{
		Type:           model.RadioBLE,
		ID:             "10:20:30:40:50:62",
		ManufacturerID: "0x01AB",
		ServiceUUIDs:   []string{"FEB7"},
		RSSI:           -61,
		FirstSeen:      t1,
		LastSeen:       t1,
	}, &fix1)

	// 3) Delayed relay sighting (AgeMS=5000) should back-date GPS to fix0
	eng.Ingest(model.Observation{
		Type:      model.RadioWiFi,
		ID:        "AA:BB:CC:11:22:33",
		Name:      "DelayedNodeAP",
		RSSI:      -70,
		FirstSeen: t1,
		LastSeen:  t1,
		AgeMS:     5000,
	}, &fix1)

	var sawMetaGlasses, sawSaxonFalsePos bool
	for _, a := range eng.Alerts() {
		if a.DeviceID == "10:20:30:40:50:60" {
			sawSaxonFalsePos = true
		}
		if a.DeviceID == "10:20:30:40:50:62" {
			sawMetaGlasses = true
		}
	}
	if sawSaxonFalsePos {
		t.Fatalf("Saxon Speaker falsely triggered an alert")
	}
	if !sawMetaGlasses {
		t.Fatalf("expected composite Meta Smart Glasses alert")
	}

	eng.mu.RLock()
	delayed := eng.observations["WIFI|AA:BB:CC:11:22:33"]
	eng.mu.RUnlock()
	if delayed == nil || delayed.GPS == nil || delayed.GPS.Latitude != fix0.Latitude {
		t.Fatalf("expected delayed sighting GPS back-dated to %.4f, got %+v", fix0.Latitude, delayed)
	}
}
