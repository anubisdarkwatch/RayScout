package main

import (
	"strings"
	"testing"
)

func TestDetectCarrierFromIMSI(t *testing.T) {
	cases := []struct {
		raw  string
		want string
	}{
		{"AT+CIMI\r\n310260123456789\r\nOK\r\n", "T-Mobile USA"},
		{"AT+CIMI\r\n311480987654321\r\nOK\r\n", "Verizon Wireless USA"},
		{"AT+CIMI\r\n310410555555555\r\nOK\r\n", "AT&T USA"},
		{"AT+CIMI\r\n240422610884976\r\nOK\r\n", "Hologram.io IoT Roaming"},
		{"ERROR\r\n", "No SIM"},
	}
	for _, tc := range cases {
		got := detectCarrierFromIMSI(tc.raw)
		if !strings.Contains(got, tc.want) {
			t.Errorf("detectCarrierFromIMSI(%q) = %q, want substring %q", tc.raw, got, tc.want)
		}
		if strings.Contains(got, "123456789") || strings.Contains(got, "610884976") {
			t.Errorf("detectCarrierFromIMSI leaked full IMSI: %q", got)
		}
	}
}

func TestSanitizeAPN(t *testing.T) {
	good := []string{"fast.t-mobile.com", "nxtgenphone", "hologram", "data00.telnyx", "vzwinternet"}
	for _, apn := range good {
		if got, err := sanitizeAPN(apn); err != nil || got != apn {
			t.Errorf("sanitizeAPN(%q) = (%q, %v), want valid", apn, got, err)
		}
	}
	bad := []string{"", "bad;rm -rf /", `apn"quote`, "space apn", "apn$var"}
	for _, apn := range bad {
		if _, err := sanitizeAPN(apn); err == nil {
			t.Errorf("sanitizeAPN(%q) unexpectedly succeeded", apn)
		}
	}
}

func TestBuildATScriptAndDataSaver(t *testing.T) {
	profs := builtinCarrierProfiles()
	holo := profs["4"]
	script := buildATScript(holo)
	for _, want := range []string{"pdp_backup.txt", "AT+CGDCONT=2", "AT+CGDCONT=6", `AT+CGDCONT=1,"IPV4V6","hologram"`, "sleep 3"} {
		if !strings.Contains(script, want) {
			t.Errorf("Hologram AT script missing %q", want)
		}
	}

	vzw := profs["3"]
	vzwScript := buildATScript(vzw)
	if !strings.Contains(vzwScript, `"VZWEMERGENCY"`) || !strings.Contains(vzwScript, `"vzwinternet"`) {
		t.Errorf("Verizon AT script missing expected contexts:\n%s", vzwScript)
	}

	dsOn := buildDataSaverScript(true)
	if !strings.Contains(dsOn, "mobile.vzw.com") || !strings.Contains(dsOn, "bridge0 -o rmnet+ -j DROP") {
		t.Errorf("Data saver enable script missing guard rules:\n%s", dsOn)
	}
	dsOff := buildDataSaverScript(false)
	if !strings.Contains(dsOff, "iptables -D FORWARD -i bridge0 -o rmnet+ -j DROP") {
		t.Errorf("Data saver disable script missing cleanup rule:\n%s", dsOff)
	}
}
