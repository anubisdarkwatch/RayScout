package export

import (
	"bytes"
	"encoding/xml"
	"fmt"
	"strings"

	"rayscout/internal/model"
)

// BuildKML exports the session route, GPS-tagged Wi-Fi/BLE/Cell/LoRa sightings, alerts,
// and 3D altitude OpenDroneID drone & operator pins as Google Earth KML 2.2.
func BuildKML(sessionName string, track []model.GPSFix, obs []model.Observation, alerts []model.Alert) []byte {
	if sessionName == "" {
		sessionName = "RayScout Session"
	}
	var b bytes.Buffer
	b.WriteString(`<?xml version="1.0" encoding="UTF-8"?>` + "\n")
	b.WriteString(`<kml xmlns="http://www.opengis.net/kml/2.2">` + "\n<Document>\n")
	fmt.Fprintf(&b, "  <name>%s</name>\n", xmlEsc(sessionName))
	b.WriteString("  <description>Exported by RayScout Orbic RC400L RF &amp; Wardriving Hub</description>\n")

	// Color-coded KML styles (KML colors are aabbggrr)
	b.WriteString(`  <Style id="routeLine"><LineStyle><color>fff8bd38</color><width>3</width></LineStyle></Style>
  <Style id="wifiPin"><IconStyle><color>fffcd37d</color><scale>0.7</scale></IconStyle></Style>
  <Style id="blePin"><IconStyle><color>fffc84c0</color><scale>0.7</scale></IconStyle></Style>
  <Style id="cellPin"><IconStyle><color>ff5ec522</color><scale>1.0</scale></IconStyle></Style>
  <Style id="dronePin"><IconStyle><color>ff3c92fb</color><scale>1.1</scale></IconStyle><LineStyle><color>ff3c92fb</color><width>2</width></LineStyle></Style>
  <Style id="alprPin"><IconStyle><color>ff5e3ff4</color><scale>1.25</scale></IconStyle></Style>
  <Style id="alertPin"><IconStyle><color>ff4444ef</color><scale>1.1</scale></IconStyle></Style>
`)

	// Folder 1: GPS Route Trail
	if len(track) > 1 {
		b.WriteString("  <Folder><name>GPS Route</name>\n    <Placemark><name>Drive Path</name><styleUrl>#routeLine</styleUrl><LineString><tessellate>1</tessellate><coordinates>")
		for _, p := range track {
			fmt.Fprintf(&b, "%.7f,%.7f,%.1f ", p.Longitude, p.Latitude, p.Altitude)
		}
		b.WriteString("</coordinates></LineString></Placemark>\n  </Folder>\n")
	}

	// Folder 2: 3D OpenDroneID Drones & Operators
	var droneBuf bytes.Buffer
	for _, o := range obs {
		if o.RemoteID == nil {
			continue
		}
		ri := o.RemoteID
		if ri.HasLocation {
			alt := ri.DroneAltM
			if alt < 5 {
				alt = 40
			}
			label := "Drone " + ri.BasicID
			if ri.BasicID == "" {
				label = "Drone " + o.ID
			}
			fmt.Fprintf(&droneBuf,
				"    <Placemark><name>%s</name><description>ID: %s (%s) | Speed: %.1f m/s | Alt: %.1fm</description><styleUrl>#dronePin</styleUrl><Point><extrude>1</extrude><altitudeMode>absolute</altitudeMode><coordinates>%.7f,%.7f,%.1f</coordinates></Point></Placemark>\n",
				xmlEsc(label), xmlEsc(o.ID), xmlEsc(ri.IDType), ri.SpeedMS, alt, ri.DroneLon, ri.DroneLat, alt)
		}
		if ri.HasOperator {
			fmt.Fprintf(&droneBuf,
				"    <Placemark><name>Pilot (%s)</name><description>OpenDroneID Operator Location for %s</description><styleUrl>#dronePin</styleUrl><Point><coordinates>%.7f,%.7f,0</coordinates></Point></Placemark>\n",
				xmlEsc(o.ID), xmlEsc(ri.BasicID), ri.OperatorLon, ri.OperatorLat)
		}
	}
	if droneBuf.Len() > 0 {
		b.WriteString("  <Folder><name>OpenDroneID (3D)</name>\n")
		b.Write(droneBuf.Bytes())
		b.WriteString("  </Folder>\n")
	}

	// Folder 3: ALPR / Surveillance Cameras & Alerts
	var alprBuf, alertBuf bytes.Buffer
	for _, a := range alerts {
		if a.GPS == nil || !a.GPS.Valid {
			continue
		}
		if a.Category == "alpr" {
			fmt.Fprintf(&alprBuf,
				"    <Placemark><name>[ALPR %s] %s</name><description>%s</description><styleUrl>#alprPin</styleUrl><Point><coordinates>%.7f,%.7f,%.1f</coordinates></Point></Placemark>\n",
				xmlEsc(strings.ToUpper(string(a.Severity))), xmlEsc(a.Title), xmlEsc(a.Detail), a.GPS.Longitude, a.GPS.Latitude, a.GPS.Altitude)
			continue
		}
		fmt.Fprintf(&alertBuf,
			"    <Placemark><name>[%s] %s</name><description>%s</description><styleUrl>#alertPin</styleUrl><Point><coordinates>%.7f,%.7f,%.1f</coordinates></Point></Placemark>\n",
			xmlEsc(strings.ToUpper(string(a.Severity))), xmlEsc(a.Title), xmlEsc(a.Detail), a.GPS.Longitude, a.GPS.Latitude, a.GPS.Altitude)
	}
	if alprBuf.Len() > 0 {
		b.WriteString("  <Folder><name>ALPR / Surveillance Cameras</name>\n")
		b.Write(alprBuf.Bytes())
		b.WriteString("  </Folder>\n")
	}
	if alertBuf.Len() > 0 {
		b.WriteString("  <Folder><name>Alerts</name>\n")
		b.Write(alertBuf.Bytes())
		b.WriteString("  </Folder>\n")
	}

	// Folder 4: RF Sightings (Wi-Fi, BLE, Cell, LoRa)
	b.WriteString("  <Folder><name>RF Observations</name>\n")
	for _, o := range obs {
		if o.GPS == nil || !o.GPS.Valid {
			continue
		}
		style := "#wifiPin"
		switch o.Type {
		case model.RadioBLE:
			style = "#blePin"
		case model.RadioLTE, model.RadioGSM, model.RadioWCDMA, model.RadioNR:
			style = "#cellPin"
		}
		name := o.Name
		if name == "" {
			name = o.ID
		}
		desc := fmt.Sprintf("Type: %s | ID: %s | Vendor: %s | Auth: %s | RSSI: %d dBm | Seen: %dx",
			o.Type, o.ID, o.Vendor, o.AuthMode, o.BestRSSI, o.SeenCount)
		fmt.Fprintf(&b,
			"    <Placemark><name>%s</name><description>%s</description><styleUrl>%s</styleUrl><Point><coordinates>%.7f,%.7f,%.1f</coordinates></Point></Placemark>\n",
			xmlEsc(name), xmlEsc(desc), style, o.GPS.Longitude, o.GPS.Latitude, o.GPS.Altitude)
	}
	b.WriteString("  </Folder>\n</Document>\n</kml>\n")
	return b.Bytes()
}

func xmlEsc(s string) string {
	var buf bytes.Buffer
	_ = xml.EscapeText(&buf, []byte(s))
	return buf.String()
}
