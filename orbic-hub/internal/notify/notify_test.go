package notify

import (
	"strings"
	"testing"
	"time"

	"rayscout/internal/model"
)

func TestBuildAlertCoT(t *testing.T) {
	gps := &model.GPSFix{Latitude: 30.2672, Longitude: -97.7431, Altitude: 155, Valid: true}
	a := model.Alert{
		ID:        "rh-1",
		Timestamp: time.Now().UTC(),
		Severity:  model.SeverityHigh,
		Category:  "rayhunter",
		Title:     "IMSI Catcher <Warning>",
		Detail:    "Cipher downgrade detected",
		GPS:       gps,
	}
	xmlBytes := BuildAlertCoT(a, "RayScout-Orbic")
	xmlStr := string(xmlBytes)
	for _, want := range []string{
		`version="2.0"`,
		`type="a-h-G"`,
		`lat="30.2672000"`,
		`lon="-97.7431000"`,
		`IMSI Catcher &lt;Warning&gt;`,
	} {
		if !strings.Contains(xmlStr, want) {
			t.Fatalf("CoT XML missing %q:\n%s", want, xmlStr)
		}
	}
}
