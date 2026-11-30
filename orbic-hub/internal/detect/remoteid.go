package detect

import (
	"encoding/binary"
	"encoding/hex"
	"strings"

	"rayscout/internal/model"
)

// DecodeOpenDroneID parses ASTM F3411 / OpenDroneID binary payloads from either
// Wi-Fi Beacon Vendor-Specific IEs (OUI FA:0B:BC) or BLE 0xFFFA Service Data.
func DecodeOpenDroneID(hexPayload string) *model.RemoteIDInfo {
	clean := strings.NewReplacer(" ", "", ":", "", "-", "", "\t", "", "\n", "").Replace(strings.TrimSpace(hexPayload))
	raw, err := hex.DecodeString(clean)
	if err != nil || len(raw) < 25 {
		return nil
	}

	// Strip leading 0x0D (OpenDroneID app/vendor type) + 1-byte message counter if present.
	data := raw
	if len(data) >= 27 && data[0] == 0x0D {
		data = data[2:]
	} else if len(data) >= 26 && data[0] == 0x0D {
		data = data[1:]
	}

	info := &model.RemoteIDInfo{}
	decodedAny := false

	// Check for Message Pack (type 0xF) containing multiple 25-byte frames.
	if len(data) >= 28 && (data[0]>>4) == 0x0F {
		msgSize := int(data[1])
		msgCount := int(data[2])
		if msgSize == 25 && msgCount > 0 {
			offset := 3
			for i := 0; i < msgCount && offset+25 <= len(data); i++ {
				if parseODIDFrame(data[offset:offset+25], info) {
					decodedAny = true
				}
				offset += 25
			}
		}
	} else if len(data) >= 25 {
		if parseODIDFrame(data[:25], info) {
			decodedAny = true
		}
	}

	if !decodedAny {
		return nil
	}
	return info
}

func parseODIDFrame(frame []byte, info *model.RemoteIDInfo) bool {
	if len(frame) < 25 {
		return false
	}
	msgType := frame[0] >> 4
	switch msgType {
	case 0x0: // Basic ID
		idType := frame[1] >> 4
		switch idType {
		case 1:
			info.IDType = "Serial"
		case 2:
			info.IDType = "CAA-Reg"
		case 3:
			info.IDType = "UTM-UUID"
		case 4:
			info.IDType = "SessionID"
		default:
			info.IDType = "Unknown"
		}
		rawID := strings.TrimRight(string(frame[2:22]), "\x00 ")
		if rawID != "" {
			info.BasicID = rawID
			return true
		}
		return false

	case 0x1: // Location / Vector
		flags := frame[1]
		ewDir := (flags & 0x02) != 0
		speedMult := (flags & 0x01) != 0

		dir := float64(frame[2])
		if ewDir {
			dir += 180.0
		}
		if dir <= 360.0 {
			info.HeadingDeg = dir
		}

		if frame[3] != 255 {
			if !speedMult {
				info.SpeedMS = float64(frame[3]) * 0.25
			} else {
				info.SpeedMS = float64(frame[3])*0.75 + 255.0*0.25
			}
		}

		latRaw := int32(binary.LittleEndian.Uint32(frame[5:9]))
		lonRaw := int32(binary.LittleEndian.Uint32(frame[9:13]))
		lat := float64(latRaw) * 1e-7
		lon := float64(lonRaw) * 1e-7

		// Geodetic altitude (bytes 15..16), fallback to pressure altitude (bytes 13..14).
		altEnc := binary.LittleEndian.Uint16(frame[15:17])
		if altEnc == 0 {
			altEnc = binary.LittleEndian.Uint16(frame[13:15])
		}
		if altEnc != 0 {
			info.DroneAltM = float64(altEnc)*0.5 - 1000.0
		}

		if (lat != 0 || lon != 0) && lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180 {
			info.DroneLat = lat
			info.DroneLon = lon
			info.HasLocation = true
			return true
		}
		return false

	case 0x4: // System (Operator / Pilot Location)
		opLatRaw := int32(binary.LittleEndian.Uint32(frame[2:6]))
		opLonRaw := int32(binary.LittleEndian.Uint32(frame[6:10]))
		opLat := float64(opLatRaw) * 1e-7
		opLon := float64(opLonRaw) * 1e-7
		if (opLat != 0 || opLon != 0) && opLat >= -90 && opLat <= 90 && opLon >= -180 && opLon <= 180 {
			info.OperatorLat = opLat
			info.OperatorLon = opLon
			info.HasOperator = true
			return true
		}
		return false
	}
	return false
}
