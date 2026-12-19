package oui

import (
	"bufio"
	"os"
	"strings"
	"sync"
)

// DB provides fast, zero-dependency offline OUI vendor lookups with optional
// external CSV/TXT override (/data/rayscout/oui.csv) for full IEEE databases.
type DB struct {
	mu    sync.RWMutex
	table map[string]string
}

var defaultDB = New("")

// Lookup returns the manufacturer name for a MAC address or 3-octet OUI, or "" if unknown.
func Lookup(macOrOUI string) string {
	return defaultDB.Lookup(macOrOUI)
}

// LoadOverride loads additional "AA:BB:CC,Vendor Name" or "AABBCC,Vendor Name" entries into the global DB.
func LoadOverride(path string) error {
	return defaultDB.LoadFile(path)
}

func New(overridePath string) *DB {
	d := &DB{
		table: make(map[string]string, len(builtinOUIs)+64),
	}
	for k, v := range builtinOUIs {
		d.table[k] = v
	}
	if overridePath != "" {
		_ = d.LoadFile(overridePath)
	}
	return d
}

func (d *DB) Lookup(macOrOUI string) string {
	norm := normalizeOUI(macOrOUI)
	if norm == "" {
		return ""
	}
	d.mu.RLock()
	v := d.table[norm]
	d.mu.RUnlock()
	if v != "" {
		return v
	}
	// Check Locally Administered Address (LAA) bit (bit 1 of first octet) -> randomized MAC!
	if isLocallyAdministered(norm) {
		return "Randomized/Private"
	}
	return ""
}

func (d *DB) LoadFile(path string) error {
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()

	added := make(map[string]string)
	sc := bufio.NewScanner(f)
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		sep := ","
		if !strings.Contains(line, ",") && strings.Contains(line, "\t") {
			sep = "\t"
		}
		parts := strings.SplitN(line, sep, 2)
		if len(parts) < 2 {
			continue
		}
		k := normalizeOUI(parts[0])
		v := strings.Trim(strings.TrimSpace(parts[1]), `"`)
		if k != "" && v != "" {
			added[k] = v
		}
	}
	d.mu.Lock()
	for k, v := range added {
		d.table[k] = v
	}
	d.mu.Unlock()
	return nil
}

func normalizeOUI(s string) string {
	s = strings.ToUpper(strings.TrimSpace(s))
	s = strings.ReplaceAll(s, "-", "")
	s = strings.ReplaceAll(s, ":", "")
	if len(s) < 6 {
		return ""
	}
	hex6 := s[:6]
	for i := 0; i < 6; i++ {
		c := hex6[i]
		if !((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')) {
			return ""
		}
	}
	return hex6[0:2] + ":" + hex6[2:4] + ":" + hex6[4:6]
}

func isLocallyAdministered(oui string) bool {
	if len(oui) < 2 {
		return false
	}
	// Second hex digit has bit 1 set for LAA: 2,3,6,7,A,B,E,F
	switch oui[1] {
	case '2', '3', '6', '7', 'A', 'B', 'E', 'F':
		return true
	}
	return false
}

// Curated offline OUI table covering common Wi-Fi APs, campus/enterprise gear,
// drones, IoT/ESP32, BLE trackers, cameras, automotive, and mobile chipsets.
var builtinOUIs = map[string]string{
	// Enterprise & Campus Wi-Fi (Cisco, Aruba, Ruckus, Ubiquiti, Meraki, Juniper/Mist)
	"48:00:20": "Aruba/HPE",
	"00:0B:86": "Aruba/HPE",
	"24:DE:C6": "Aruba/HPE",
	"9C:1C:12": "Aruba/HPE",
	"D8:C7:C8": "Aruba/HPE",
	"00:1A:1E": "Aruba/HPE",
	"70:3A:0E": "Aruba/HPE",
	"00:1B:D5": "Cisco",
	"00:26:CB": "Cisco",
	"0C:85:25": "Cisco",
	"34:DB:FD": "Cisco",
	"58:AC:78": "Cisco",
	"70:69:5A": "Cisco",
	"B0:8B:CF": "Cisco",
	"F4:CF:E2": "Cisco",
	"00:18:0A": "Cisco Meraki",
	"0C:8D:DB": "Cisco Meraki",
	"88:15:44": "Cisco Meraki",
	"E0:55:3D": "Cisco Meraki",
	"18:E8:29": "Ubiquiti",
	"24:A4:3C": "Ubiquiti",
	"44:D9:E7": "Ubiquiti",
	"68:D7:9A": "Ubiquiti",
	"74:83:C2": "Ubiquiti",
	"78:8A:20": "Ubiquiti",
	"80:2A:A8": "Ubiquiti",
	"B4:FB:E4": "Ubiquiti",
	"DC:9F:DB": "Ubiquiti",
	"E0:63:DA": "Ubiquiti",
	"F0:9F:C2": "Ubiquiti",
	"FC:EC:DA": "Ubiquiti",
	"00:24:B2": "Netgear",
	"28:C6:8E": "Netgear",
	"C0:3F:0E": "Netgear",
	"E0:91:F5": "Netgear",
	"5C:5B:35": "Mist/Juniper",
	"D4:20:B0": "Mist/Juniper",
	"00:13:92": "Ruckus",
	"58:93:96": "Ruckus",
	"C4:10:8A": "Ruckus",
	"EC:8C:A2": "Ruckus",

	// Consumer Routers & ISP Gateways
	"00:1D:0F": "TP-Link",
	"14:CC:20": "TP-Link",
	"50:C7:BF": "TP-Link",
	"60:32:B1": "TP-Link",
	"98:DA:C4": "TP-Link",
	"B0:BE:76": "TP-Link",
	"C0:25:E9": "TP-Link",
	"E8:94:F6": "TP-Link",
	"F4:F2:6D": "TP-Link",
	"00:0C:43": "Ralink/MediaTek",
	"04:D9:F5": "ASUS",
	"1C:87:2C": "ASUS",
	"2C:56:DC": "ASUS",
	"38:D5:47": "ASUS",
	"74:D0:2B": "ASUS",
	"B0:6E:BF": "ASUS",
	"00:18:F8": "Linksys",
	"20:AA:4B": "Linksys",
	"C0:56:27": "Belkin/Linksys",
	"00:1E:46": "Motorola/ARRIS",
	"00:26:36": "ARRIS",
	"14:CF:E2": "ARRIS",
	"58:19:F8": "ARRIS",
	"74:56:12": "ARRIS",
	"A4:7A:A4": "ARRIS",
	"B8:16:19": "ARRIS",
	"C4:EA:1D": "Technicolor",
	"D4:6E:0E": "TP-Link",
	"44:E1:37": "ARRIS/CommScope",
	"94:4A:0C": "Sercomm",
	"B0:39:56": "Netgear",
	"78:98:E8": "D-Link",
	"28:10:7B": "D-Link",
	"00:24:01": "D-Link",
	"30:B5:C2": "TP-Link",
	"64:70:02": "TP-Link",
	"20:0C:C8": "Netgear",
	"9C:3D:CF": "Netgear",
	"A0:04:60": "Netgear",
	"74:DA:38": "Edimax",
	"58:32:77": "Orbic/Reliance",
	"00:15:FF": "Novatel/Inseego",
	"00:A0:C6": "Qualcomm",

	// Drones & Robotics
	"60:60:1F": "DJI",
	"34:D2:62": "DJI",
	"48:1C:B9": "DJI",
	"04:A8:5A": "DJI",
	"A0:14:3D": "Parrot",
	"90:03:B7": "Parrot",
	"00:12:1C": "Parrot",
	"00:26:7E": "Parrot",
	"EC:5B:CD": "Autel Robotics",
	"38:1D:14": "Skydio",
	"98:5D:AD": "Texas Instruments",

	// IoT, Microcontrollers, Cameras & Field Gear
	"24:0A:C4": "Espressif",
	"30:AE:A4": "Espressif",
	"34:85:18": "Espressif",
	"44:B1:76": "Espressif",
	"48:27:E2": "Espressif",
	"58:BF:25": "Espressif",
	"7C:9E:BD": "Espressif",
	"84:CC:A8": "Espressif",
	"94:B5:55": "Espressif",
	"A4:CF:12": "Espressif",
	"B4:E6:2D": "Espressif",
	"C8:2B:96": "Espressif",
	"DC:DA:0C": "Espressif",
	"EC:62:60": "Espressif",
	"F4:12:FA": "Espressif",
	"B8:27:EB": "Raspberry Pi",
	"DC:A6:32": "Raspberry Pi",
	"E4:5F:01": "Raspberry Pi",
	"D8:3A:DD": "Raspberry Pi",
	"2C:CF:67": "Raspberry Pi",
	"44:19:B6": "Hikvision",
	"C0:56:E3": "Hikvision",
	"28:57:BE": "Hikvision",
	"3C:EF:8C": "Dahua",
	"E0:50:8B": "Dahua",
	"18:B4:30": "Google Nest",
	"64:16:66": "Google Nest",
	"50:14:79": "Ring/Amazon",
	"34:3E:A4": "Ring/Amazon",
	"9C:76:13": "Ring/Amazon",
	"70:EE:50": "Netatmo",
	"2C:AA:8E": "Wyze",
	"D0:3F:27": "Wyze",
	"7C:78:B2": "Wyze",
	"00:12:12": "Plus/Flock-Ref",
	"1C:3B:F3": "LiteOn",
	"60:F6:77": "Intel",
	"00:21:6A": "Intel",
	"A4:4E:31": "Intel",
	"3C:A9:F4": "Intel",
	"9C:B6:D0": "Rivet/Killer",
	"00:1E:C0": "Microchip",
	"D8:80:39": "Microchip",
	"00:04:A3": "Microchip",
	"F0:99:19": "Tile/Life360",
	"E2:73:E7": "HP Printer",
	"3C:D9:2B": "HP",
	"00:1B:78": "HP",
	"70:5A:0F": "HP",
	"B4:B5:2F": "HP",
	"00:80:77": "Brother",
	"30:05:5C": "Brother",
	"00:26:AB": "Epson",

	// Phones, Laptops, Wearables & Trackers
	"00:03:93": "Apple",
	"00:17:F2": "Apple",
	"00:1E:C2": "Apple",
	"00:25:00": "Apple",
	"18:E7:F4": "Apple",
	"28:CF:E9": "Apple",
	"3C:15:C2": "Apple",
	"5C:F9:38": "Apple",
	"6C:40:08": "Apple",
	"78:31:C1": "Apple",
	"8C:85:90": "Apple",
	"A4:5E:60": "Apple",
	"AC:BC:32": "Apple",
	"BC:52:B7": "Apple",
	"D0:03:4B": "Apple",
	"DC:2B:2A": "Apple",
	"F0:18:98": "Apple",
	"00:12:FB": "Samsung",
	"00:16:32": "Samsung",
	"24:4B:81": "Samsung",
	"34:23:BA": "Samsung",
	"50:01:BB": "Samsung",
	"78:47:1D": "Samsung",
	"8C:77:12": "Samsung",
	"A0:82:1F": "Samsung",
	"BC:20:A4": "Samsung",
	"CC:07:AB": "Samsung",
	"E4:92:FB": "Samsung",
	"F4:09:D8": "Samsung",
	"3C:5A:B4": "Google",
	"54:60:09": "Google",
	"94:EB:2C": "Google",
	"F4:F5:D8": "Google",
	"D8:6C:63": "Google",
	"00:1A:11": "Google",
	"00:09:2D": "HTC",
	"00:24:E4": "Withings",
	"00:17:E9": "Garmin",
	"10:C6:FC": "Garmin",
	"90:F1:57": "Garmin",
	"68:9E:19": "Amazon",
	"74:C2:46": "Amazon",
	"A0:02:DC": "Amazon",
	"FC:65:DE": "Amazon",
	"40:B4:CD": "Amazon",
	"B4:7C:9C": "Amazon",
	"44:65:0D": "Amazon",
	"00:0D:3A": "Microsoft",
	"28:18:78": "Microsoft",
	"60:45:BD": "Microsoft",
	"7C:1E:52": "Microsoft",
	"00:1F:3A": "Hon Hai/Foxconn",
	"00:26:5E": "Hon Hai/Foxconn",
	"00:1B:63": "Apple",

	// Vehicles & Fleet Routers (Cradlepoint, Sierra Wireless, Peplink, Tesla, GM/OnStar)
	"00:30:44": "Cradlepoint",
	"00:14:3E": "Sierra Wireless",
	"00:A0:96": "Sierra Wireless",
	"10:56:11": "Peplink",
	"00:1A:DD": "Peplink",
	"4C:FC:AA": "Tesla",
	"98:ED:5C": "Tesla",
	"04:4E:AF": "Tesla",
	"CC:88:26": "Tesla",
	"00:1E:B2": "LG Innotek",
	"00:22:5F": "LiteOn",
	"08:00:28": "Texas Instruments",
	"74:6A:89": "Ford/Visteon",
	"00:17:CA": "Qisda/Auto",
	"A0:B3:CC": "HP",
	"00:0F:E2": "H3C",
	"20:39:56": "Starlink/SpaceX",
	"74:24:9F": "Starlink/SpaceX",

	// ALPR / Fixed & Mobile Public-Safety Surveillance Infrastructure
	"B4:1E:52": "Flock Safety",
	"00:25:DF": "Axon Enterprise",
	"00:1D:96": "WatchGuard Video",
	"00:23:BD": "Digital Ally",
	"E0:A7:00": "Verkada",
	"00:BF:15": "Genetec",
	"0C:BF:15": "Genetec",
	"70:1A:D5": "Avigilon/Motorola",
	"00:04:7D": "Motorola Solutions",
	"00:18:85": "Motorola Solutions",
	"00:1C:CE": "Motorola Solutions",
	"00:1F:92": "Motorola Solutions",
	"00:23:68": "Motorola Solutions",
	"00:40:8C": "Axis Communications",
	"AC:CC:8E": "Axis Communications",
	"B8:A4:4F": "Axis Communications",
	"E8:27:25": "Axis Communications",
	// Security Cameras, Dashcams, Fleet Video & Smart Glasses
	"00:01:31": "Bosch Security",
	"00:04:63": "Bosch Security",
	"00:02:D1": "Vivotek",
	"00:03:C5": "Mobotix",
	"00:09:18": "Hanwha Vision",
	"00:13:E2": "GeoVision",
	"00:16:B2": "Lytx / DriveCam",
	"2C:42:05": "Lytx / DriveCam",
	"28:EA:5B": "Samsara Fleet",
	"00:1F:4F": "Thinkware Dashcam",
	"00:25:42": "BlackVue / Pittasoft",
	"00:1F:54": "Lorex",
	"00:65:1E": "Amcrest",
	"00:B4:63": "Ring",
	"18:7F:88": "Ring",
	"24:2B:D6": "Ring",
	"00:BC:99": "Hikvision",
	"04:03:12": "Hikvision",
	"04:EE:CD": "Hikvision",
	"08:3B:C1": "Hikvision",
	"08:54:11": "Hikvision",
	"08:A1:89": "Hikvision",
	"08:CC:81": "Hikvision",
	"0C:75:D2": "Hikvision",
	"10:12:FB": "Hikvision",
	"18:68:CB": "Hikvision",
	"18:80:25": "Hikvision",
	"24:0F:9B": "Hikvision",
	"24:32:AE": "Hikvision",
	"24:48:45": "Hikvision",
	"2C:A5:9C": "Hikvision",
	"34:09:62": "Hikvision",
	"08:ED:ED": "Dahua",
	"14:A7:8B": "Dahua",
	"20:2C:05": "Dahua",
	"24:52:6A": "Dahua",
	"30:DD:AA": "Dahua",
	"14:BA:88": "Uniview",
	"04:41:69": "GoPro",
	"04:57:47": "GoPro",
	"24:74:F7": "GoPro",
	"0C:9A:E6": "DJI",
	"28:E8:88": "Rokid Glasses",
}
