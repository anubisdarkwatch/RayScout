package detect

import (
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"strings"
	"time"
)

// LoRaWANOperator describes a passively identified LoRaWAN network operator
// inferred from the unencrypted DevAddr NetID prefix in a LoRaWAN data frame.
type LoRaWANOperator struct {
	NetID    uint32
	Operator string
	DevAddr  uint32
	IsUplink bool
	Exact    bool
}

var nwkIDBitWidth = [8]uint{6, 6, 9, 11, 12, 13, 15, 17}

// Public LoRa Alliance NetID allocations (published via The Things Network / LoRa Alliance).
var lorawanNetIDRegistry = map[uint32]string{
	0x000002: "Actility",
	0x000003: "Proximus",
	0x000004: "Swisscom",
	0x000006: "EchoStar Mobile",
	0x000007: "Bouygues Telecom",
	0x000008: "Orbiwise",
	0x000009: "Senet",
	0x00000A: "KPN",
	0x00000B: "Everynet",
	0x00000D: "SK Telecom",
	0x00000E: "Sagemcom",
	0x00000F: "Orange",
	0x000010: "A2A Smart City",
	0x000012: "Kerlink",
	0x000013: "The Things Network",
	0x000015: "Cisco Systems",
	0x000017: "MultiTech Systems",
	0x000018: "Loriot",
	0x000019: "NNNCo",
	0x00001F: "Axatel",
	0x000022: "Comcast / MachineQ",
	0x000023: "Ventia",
	0x000030: "SoftBank",
	0x000035: "Tencent",
	0x000036: "Netze BW",
	0x000037: "Tektelic",
	0x000038: "Charter Communications",
	0x000039: "Amazon",
	0x00003A: "Minol ZENNER",
	0x00003B: "Semtech",
	0x00003C: "Helium",
	0x00003E: "Unidata",
	0x00003F: "Birdz",
	0x600001: "Digita",
	0x600002: "Netmore",
	0x600003: "QuaeNet",
	0x600004: "eleven-x",
	0x600005: "IoT Network AS",
	0x600007: "EDF",
	0x600008: "Unidata",
	0x60000E: "Spark",
	0x600010: "Senet",
	0x600013: "Actility",
	0x600014: "Kerlink",
	0x600016: "Cisco",
	0x600017: "Schneider Electric",
	0x600018: "Minol ZENNER Connect",
	0x60001A: "NEC",
	0x60001C: "MachineQ / Comcast",
	0x60001D: "NTT",
	0x60001F: "KPN",
	0x600020: "Spectrum",
	0x600021: "Microshare",
	0x600024: "Netze BW",
	0x600025: "Tektelic",
	0x600027: "Birdz",
	0x600028: "Charter Communications",
	0x60002A: "Neptune Technology Group",
	0x60002B: "Amazon",
	0x60002C: "myDevices",
	0x60002D: "Decentralized Wireless Foundation",
	0x60002E: "Eutelsat",
	0x600030: "EchoStar Mobile",
	0x600032: "Orange",
	0xC00002: "ResIOT",
	0xC00005: "Macnica",
	0xC00012: "Netmore",
	0xC00016: "Schneider Electric",
	0xC0001D: "Boston Networks",
	0xC00020: "NEC",
	0xC00021: "Hiber",
	0xC00024: "NTT",
	0xC00028: "Lacuna Space",
	0xC0002A: "Milesight IoT",
	0xC0002E: "Spectrum",
	0xC00032: "Microshare",
	0xC0003B: "Meshed",
	0xC0003C: "Birdz",
	0xC00050: "Neptune Technology Group",
	0xC00051: "myDevices",
	0xC00053: "Decentralized Wireless Foundation",
	0xC00056: "Eutelsat",
	0xC00058: "The Things Network Foundation",
	0xC00068: "ELSYS",
	0xC00074: "Swisscom",
	0xE00020: "Techtenna",
	0xE00030: "LNX Solutions",
	0xE00040: "Cometa",
}

type lorawanPrefixKey struct {
	netType uint
	nwkID   uint32
}

type lorawanPrefixEntry struct {
	netID    uint32
	operator string
}

var lorawanPrefixIndex = func() map[lorawanPrefixKey]lorawanPrefixEntry {
	idx := make(map[lorawanPrefixKey]lorawanPrefixEntry, len(lorawanNetIDRegistry))
	for netID, op := range lorawanNetIDRegistry {
		nt := uint(netID >> 21)
		if nt >= 8 {
			continue
		}
		mask := uint32((1 << nwkIDBitWidth[nt]) - 1)
		k := lorawanPrefixKey{netType: nt, nwkID: netID & mask}
		if _, exists := idx[k]; !exists {
			idx[k] = lorawanPrefixEntry{netID: netID, operator: op}
		}
	}
	return idx
}()

// LookupLoRaWANDevAddr resolves a 32-bit LoRaWAN DevAddr to its NetID operator.
func LookupLoRaWANDevAddr(devAddr uint32) (netID uint32, operator string, exact bool, ok bool) {
	var nt uint
	for nt < 7 && (devAddr&(uint32(0x80000000)>>nt)) != 0 {
		nt++
	}
	bits := nwkIDBitWidth[nt]
	nwkID := (devAddr << (nt + 1)) >> (32 - bits)
	entry, found := lorawanPrefixIndex[lorawanPrefixKey{netType: nt, nwkID: nwkID}]
	if !found || entry.netID <= 1 {
		return 0, "", false, false
	}
	return entry.netID, entry.operator, nt < 3, true
}

// ParseLoRaWANFrame inspects a raw LoRaWAN PHYPayload (hex or raw bytes) and
// extracts the operator if it is a valid v1.x data frame (MHDR MType 2..5).
func ParseLoRaWANFrame(hexPayload string) (*LoRaWANOperator, bool) {
	clean := strings.NewReplacer(" ", "", ":", "", "-", "", "\t", "", "\n", "").Replace(strings.TrimSpace(hexPayload))
	raw, err := hex.DecodeString(clean)
	if err != nil || len(raw) < 12 {
		return nil, false
	}
	mhdr := raw[0]
	mtype := mhdr >> 5
	major := mhdr & 0x03
	if major != 0 || mtype < 2 || mtype > 5 {
		return nil, false
	}
	fOptsLen := int(raw[5] & 0x0F)
	if 8+fOptsLen > len(raw)-4 {
		return nil, false
	}
	devAddr := binary.LittleEndian.Uint32(raw[1:5])
	netID, op, exact, ok := LookupLoRaWANDevAddr(devAddr)
	if !ok {
		return nil, false
	}
	return &LoRaWANOperator{
		NetID:    netID,
		Operator: op,
		DevAddr:  devAddr,
		IsUplink: mtype == 2 || mtype == 4,
		Exact:    exact,
	}, true
}

type lorawanSeenSlot struct {
	lastSeen  time.Time
	confirmed bool
}

// LoRaWANTracker confirms operators (uplinks carry radio CRC so confirm immediately;
// downlinks require a second sighting within 1 hour to suppress noise).
type LoRaWANTracker struct {
	heard map[uint32]*lorawanSeenSlot
}

func NewLoRaWANTracker() *LoRaWANTracker {
	return &LoRaWANTracker{heard: make(map[uint32]*lorawanSeenSlot)}
}

func (t *LoRaWANTracker) Note(op *LoRaWANOperator, now time.Time) bool {
	if op == nil {
		return false
	}
	slot, exists := t.heard[op.NetID]
	if !exists {
		slot = &lorawanSeenSlot{lastSeen: now, confirmed: op.IsUplink}
		t.heard[op.NetID] = slot
	} else {
		if !slot.confirmed {
			if op.IsUplink || now.Sub(slot.lastSeen) <= time.Hour {
				slot.confirmed = true
			}
		}
		slot.lastSeen = now
	}
	return slot.confirmed
}

// SyntheticMAC returns a stable locally-administered MAC for a LoRaWAN NetID.
func (op *LoRaWANOperator) SyntheticMAC() string {
	return fmt.Sprintf("02:4C:57:%02X:%02X:%02X", (op.NetID>>16)&0xFF, (op.NetID>>8)&0xFF, op.NetID&0xFF)
}
