package main

import (
	"bufio"
	"fmt"
	"strings"
	"time"
)

type pdpContext struct {
	CID     int
	PDPType string
	APN     string
}

type carrierProfile struct {
	Name        string
	PrimaryAPN  string
	Roaming     bool
	DefaultSave bool // Recommend 10MB IoT Data Saver Guard by default
	Contexts    []pdpContext
	DeleteCIDs  []int
}

func builtinCarrierProfiles() map[string]carrierProfile {
	return map[string]carrierProfile{
		"1": {
			Name:       "T-Mobile / Tello / Mint / US Mobile Lightspeed",
			PrimaryAPN: "fast.t-mobile.com",
			Roaming:    true,
			DeleteCIDs: []int{2, 3, 4, 6},
			Contexts: []pdpContext{
				{CID: 1, PDPType: "IPV4V6", APN: "fast.t-mobile.com"},
			},
		},
		"2": {
			Name:       "AT&T / AT&T Prepaid / Cricket",
			PrimaryAPN: "nxtgenphone",
			Roaming:    true,
			DeleteCIDs: []int{2, 3, 4, 6},
			Contexts: []pdpContext{
				{CID: 1, PDPType: "IPV4V6", APN: "nxtgenphone"},
			},
		},
		"3": {
			Name:       "Verizon / US Mobile Warp / Visible",
			PrimaryAPN: "vzwinternet",
			Roaming:    false,
			DeleteCIDs: []int{4},
			Contexts: []pdpContext{
				{CID: 1, PDPType: "IPV4V6", APN: "vzwinternet"},
				{CID: 2, PDPType: "IPV6", APN: "VZWAPP"},
				{CID: 3, PDPType: "IPV4V6", APN: "vzwinternet"},
				{CID: 6, PDPType: "IPV4V6", APN: "VZWEMERGENCY"},
			},
		},
		"4": {
			Name:        "Hologram.io IoT SIM (Multi-Carrier Roaming)",
			PrimaryAPN:  "hologram",
			Roaming:     true,
			DefaultSave: true,
			DeleteCIDs:  []int{2, 3, 4, 6},
			Contexts: []pdpContext{
				{CID: 1, PDPType: "IPV4V6", APN: "hologram"},
			},
		},
	}
}

// detectCarrierFromIMSI identifies the SIM carrier from the leading MCC/MNC digits
// without printing the user's full private IMSI.
func detectCarrierFromIMSI(raw string) string {
	for _, line := range strings.Split(strings.ReplaceAll(raw, "\r", ""), "\n") {
		s := strings.TrimSpace(line)
		if len(s) < 6 {
			continue
		}
		allDigits := true
		for _, r := range s {
			if r < '0' || r > '9' {
				allDigits = false
				break
			}
		}
		if !allDigits {
			continue
		}
		prefix5 := s[:5]
		prefix6 := s[:6]
		switch {
		case strings.HasPrefix(prefix5, "31026"):
			return fmt.Sprintf("T-Mobile USA (MCC/MNC %s)", prefix6)
		case strings.HasPrefix(prefix5, "31148") || strings.HasPrefix(prefix5, "31048"):
			return fmt.Sprintf("Verizon Wireless USA (MCC/MNC %s)", prefix6)
		case strings.HasPrefix(prefix5, "31041"):
			return fmt.Sprintf("AT&T USA (MCC/MNC %s)", prefix6)
		case strings.HasPrefix(prefix5, "24042"):
			return fmt.Sprintf("Hologram.io IoT Roaming (MCC/MNC %s)", prefix5)
		default:
			return fmt.Sprintf("SIM Detected (MCC/MNC %s)", prefix6)
		}
	}
	return "No SIM / unreadable IMSI"
}

// sanitizeAPN verifies an APN contains only safe DNS/APN characters so it can never inject shell syntax.
func sanitizeAPN(apn string) (string, error) {
	apn = strings.TrimSpace(apn)
	if apn == "" || len(apn) > 64 {
		return "", fmt.Errorf("APN must be 1-64 characters")
	}
	for _, r := range apn {
		ok := (r >= 'a' && r <= 'z') || (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9') || r == '.' || r == '-' || r == '_'
		if !ok {
			return "", fmt.Errorf("invalid character %q in APN (use letters, digits, '.', '-', '_')", r)
		}
	}
	return apn, nil
}

func buildATScript(prof carrierProfile) string {
	var b strings.Builder
	b.WriteString(`(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+CGDCONT?\r' > /dev/smd7; sleep 1.5; killall cat 2>/dev/null || true` + "\n")
	b.WriteString(`test -f /data/rayscout/pdp_backup.txt || cp /tmp/at1 /data/rayscout/pdp_backup.txt` + "\n")
	for _, cid := range prof.DeleteCIDs {
		fmt.Fprintf(&b, `echo "--- Clearing old CID %d ---"`+"\n", cid)
		fmt.Fprintf(&b, `(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+CGDCONT=%d\r' > /dev/smd7; sleep 1.5; killall cat 2>/dev/null || true; cat /tmp/at1`+"\n", cid)
		b.WriteString("sleep 3\n")
	}
	for i, ctx := range prof.Contexts {
		fmt.Fprintf(&b, `echo "--- Setting CID %d (%s: %s) ---"`+"\n", ctx.CID, ctx.PDPType, ctx.APN)
		fmt.Fprintf(&b, `(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+CGDCONT=%d,"%s","%s"\r' > /dev/smd7; sleep 1.5; killall cat 2>/dev/null || true; cat /tmp/at1`+"\n",
			ctx.CID, ctx.PDPType, ctx.APN)
		if i < len(prof.Contexts)-1 {
			b.WriteString("sleep 3\n")
		} else {
			b.WriteString("sleep 2\n")
		}
	}
	b.WriteString(`echo "=== Verified Modem PDP Contexts ==="` + "\n")
	b.WriteString(`(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+CGDCONT?\r' > /dev/smd7; sleep 1.5; killall cat 2>/dev/null || true; cat /tmp/at1` + "\n")
	return b.String()
}

func buildDataSaverScript(enable bool) string {
	var b strings.Builder
	b.WriteString(`DAEMON_FILE="/data/rayscout/rayscout_daemon"` + "\n")
	b.WriteString(`[ -f /etc/init.d/rayscout_daemon ] && [ ! -f "$DAEMON_FILE" ] && DAEMON_FILE="/etc/init.d/rayscout_daemon"` + "\n")
	if enable {
		b.WriteString(`if ! grep -q "mobile.vzw.com" /etc/hosts 2>/dev/null; then echo "127.0.0.1 mobile.vzw.com" >> /etc/hosts; fi` + "\n")
		b.WriteString(`iptables -C FORWARD -i bridge0 -o rmnet+ -j DROP 2>/dev/null || iptables -I FORWARD 1 -i bridge0 -o rmnet+ -j DROP 2>/dev/null || true` + "\n")
		b.WriteString(`ip6tables -C FORWARD -i bridge0 -o rmnet+ -j DROP 2>/dev/null || ip6tables -I FORWARD 1 -i bridge0 -o rmnet+ -j DROP 2>/dev/null || true` + "\n")
		b.WriteString(`if [ -f "$DAEMON_FILE" ] && ! grep -q "bridge0 -o rmnet+" "$DAEMON_FILE"; then` + "\n")
		b.WriteString(`  test -f /data/rayscout/rayscout_daemon.bak || cp "$DAEMON_FILE" /data/rayscout/rayscout_daemon.bak` + "\n")
		b.WriteString(`  sed -i 's|open_firewall() {|open_firewall() {\n  iptables -C FORWARD -i bridge0 -o rmnet+ -j DROP 2>/dev/null \|\| iptables -I FORWARD 1 -i bridge0 -o rmnet+ -j DROP 2>/dev/null \|\| true\n  ip6tables -C FORWARD -i bridge0 -o rmnet+ -j DROP 2>/dev/null \|\| ip6tables -I FORWARD 1 -i bridge0 -o rmnet+ -j DROP 2>/dev/null \|\| true|' "$DAEMON_FILE"` + "\n")
		b.WriteString(`  sh -n "$DAEMON_FILE" && echo "DATA_SAVER_ENABLED"` + "\n")
		b.WriteString(`else echo "DATA_SAVER_ENABLED"; fi` + "\n")
	} else {
		b.WriteString(`iptables -D FORWARD -i bridge0 -o rmnet+ -j DROP 2>/dev/null || true` + "\n")
		b.WriteString(`ip6tables -D FORWARD -i bridge0 -o rmnet+ -j DROP 2>/dev/null || true` + "\n")
		b.WriteString(`if [ -f "$DAEMON_FILE" ]; then` + "\n")
		b.WriteString(`  sed -i '/bridge0 -o rmnet+/d' "$DAEMON_FILE"` + "\n")
		b.WriteString(`  sh -n "$DAEMON_FILE" && echo "DATA_SAVER_DISABLED"` + "\n")
		b.WriteString(`fi` + "\n")
	}
	b.WriteString("sync\n")
	return b.String()
}

func switchCarrierMenu(reader *bufio.Reader, runRoot func(cmd string, timeout time.Duration) (string, error)) error {
	fmt.Println("\n====================================================================")
	fmt.Println("  Orbic RC400L Cellular Carrier / APN Switcher + IoT Data Saver")
	fmt.Println("====================================================================")
	fmt.Println("[*] Inspecting inserted SIM, current modem PDP contexts, and QCMAP APN...")

	inspectCmd := `mkdir -p /data/rayscout
/data/rayscout/rayscout_daemon stop 2>/dev/null || /etc/init.d/rayscout_daemon stop 2>/dev/null || killall rayscout 2>/dev/null || true
sleep 1
echo "=== IMSI ==="
(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+CIMI\r' > /dev/smd7; sleep 1.2; killall cat 2>/dev/null || true; cat /tmp/at1
echo "=== COPS ==="
(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+COPS?\r' > /dev/smd7; sleep 1.2; killall cat 2>/dev/null || true; cat /tmp/at1
echo "=== CEREG ==="
(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+CEREG?\r' > /dev/smd7; sleep 1.2; killall cat 2>/dev/null || true; cat /tmp/at1
echo "=== CGDCONT ==="
(cat /dev/smd7 > /tmp/at1 &); sleep 0.3; printf 'AT+CGDCONT?\r' > /dev/smd7; sleep 1.2; killall cat 2>/dev/null || true; cat /tmp/at1
echo "=== QCMAP ==="
grep -i apn /usrdata/data/qcmap/mobileap_cfg.xml 2>/dev/null || true
grep -i roam /usrdata/data/qcmap/mobileap_cfg.xml 2>/dev/null || true
grep -i autoconnect /usrdata/data/qcmap/mobileap_cfg.xml 2>/dev/null || true
echo "=== DATA_SAVER ==="
iptables -C FORWARD -i bridge0 -o rmnet+ -j DROP 2>/dev/null && echo "GUARD=ON" || echo "GUARD=OFF"
ip route | head -n 3`

	out, err := runRoot(inspectCmd, 35*time.Second)
	if err != nil {
		return fmt.Errorf("could not inspect Orbic modem: %v\n%s", err, cleanShellOutput(out))
	}
	cleaned := cleanShellOutput(out)

	imsiSec := extractSection(cleaned, "=== IMSI ===", "=== COPS ===")
	copsSec := extractSection(cleaned, "=== COPS ===", "=== CEREG ===")
	cgdSec := extractSection(cleaned, "=== CGDCONT ===", "=== QCMAP ===")
	qcmapSec := extractSection(cleaned, "=== QCMAP ===", "=== DATA_SAVER ===")
	dsSec := extractSection(cleaned, "=== DATA_SAVER ===", "")

	fmt.Printf("\n  Detected SIM    : %s\n", detectCarrierFromIMSI(imsiSec))
	for _, l := range strings.Split(copsSec, "\n") {
		if strings.Contains(l, "+COPS:") {
			fmt.Printf("  Active Network  : %s\n", strings.TrimSpace(l))
		}
	}
	fmt.Println("  Current Modem APNs:")
	for _, l := range strings.Split(cgdSec, "\n") {
		if strings.Contains(l, "+CGDCONT:") {
			fmt.Printf("    %s\n", strings.TrimSpace(l))
		}
	}
	fmt.Println("  QCMAP Config:")
	for _, l := range strings.Split(qcmapSec, "\n") {
		t := strings.TrimSpace(l)
		if strings.Contains(t, "<APN>") || strings.Contains(t, "<Roaming>") || strings.Contains(t, "<AutoConnect>") {
			fmt.Printf("    %s\n", t)
		}
	}
	if strings.Contains(dsSec, "GUARD=ON") {
		fmt.Println("  Data Saver Guard: ACTIVE (Wi-Fi/USB clients blocked from cellular; Orbic Pushover/ntfy allowed)")
	} else {
		fmt.Println("  Data Saver Guard: OFF (Wi-Fi clients share cellular internet)")
	}

	fmt.Println("\nSelect carrier profile (automatic backup is saved before any change):")
	fmt.Println("  [1] T-Mobile / Tello / Mint / US Mobile Lightspeed  (APN: fast.t-mobile.com)")
	fmt.Println("  [2] AT&T / AT&T Prepaid / Cricket                   (APN: nxtgenphone)")
	fmt.Println("  [3] Verizon / US Mobile Warp / Visible              (APN: vzwinternet + VZW profiles)")
	fmt.Println("  [4] Hologram.io IoT SIM                             (APN: hologram + Roaming ON)")
	fmt.Println("  [5] Custom APN (e.g. Telnyx data00.telnyx / Google Fi h2g2)")
	fmt.Println("  [6] Toggle IoT Data Saver Guard Only (keep current APN)")
	fmt.Println("  [7] Restore Original QCMAP Backup (.bak)")
	fmt.Println("  [0] Cancel & Restart RayScout")
	fmt.Print("\nCarrier Choice [0-7] > ")

	line, _ := reader.ReadString('\n')
	sel := strings.TrimSpace(line)

	restartRayScout := func() {
		_, _ = runRoot("/data/rayscout/rayscout_daemon start 2>/dev/null || /etc/init.d/rayscout_daemon start 2>/dev/null || true", 15*time.Second)
	}

	if sel == "" || sel == "0" {
		restartRayScout()
		fmt.Println("Cancelled — RayScout restarted.")
		return nil
	}

	if sel == "6" {
		fmt.Print("Enable IoT Data Saver Guard (blocks Wi-Fi/USB clients from cellular, allows Orbic Pushover/ntfy)? [Y/n]: ")
		ans, _ := reader.ReadString('\n')
		ans = strings.ToUpper(strings.TrimSpace(ans))
		enable := ans == "" || ans == "Y" || ans == "YES"
		out, err := runRoot(buildDataSaverScript(enable), 25*time.Second)
		restartRayScout()
		if err != nil {
			return fmt.Errorf("updating Data Saver Guard failed: %v\n%s", err, cleanShellOutput(out))
		}
		if enable {
			fmt.Println("\n[OK] IoT Data Saver Guard ENABLED (Wi-Fi/USB clients blocked from cellular; mobile.vzw.com blocked).")
		} else {
			fmt.Println("\n[OK] IoT Data Saver Guard DISABLED (Wi-Fi clients can share cellular internet again).")
		}
		return nil
	}

	if sel == "7" {
		restoreCmd := `restored=0
if [ -f /usrdata/data/qcmap/mobileap_cfg.xml.bak ]; then cp /usrdata/data/qcmap/mobileap_cfg.xml.bak /usrdata/data/qcmap/mobileap_cfg.xml; restored=1; fi
if [ -f /data/mobileap_cfg.xml.bak ]; then cp /data/mobileap_cfg.xml.bak /data/mobileap_cfg.xml; restored=1; fi
sync
if [ "$restored" = "1" ]; then echo "QCMAP_RESTORED"; else echo "NO_BACKUP_FOUND"; fi
echo "=== Saved original PDP backup ==="
cat /data/rayscout/pdp_backup.txt 2>/dev/null || echo "(none saved yet)"`
		out, err := runRoot(restoreCmd, 25*time.Second)
		restartRayScout()
		if err != nil {
			return fmt.Errorf("restore failed: %v\n%s", err, cleanShellOutput(out))
		}
		fmt.Println("\n" + cleanShellOutput(out))
		fmt.Println("\nNote: If you also want Verizon PDP contexts restored in the modem, pick [3] Verizon and reboot.")
		return nil
	}

	profiles := builtinCarrierProfiles()
	prof, ok := profiles[sel]
	if sel == "5" {
		fmt.Print("Enter Custom APN (e.g. data00.telnyx or h2g2): ")
		apnLine, _ := reader.ReadString('\n')
		cleanAPN, err := sanitizeAPN(apnLine)
		if err != nil {
			restartRayScout()
			return err
		}
		fmt.Print("Enable Data Roaming? [Y/n]: ")
		rLine, _ := reader.ReadString('\n')
		rAns := strings.ToUpper(strings.TrimSpace(rLine))
		prof = carrierProfile{
			Name:        "Custom APN (" + cleanAPN + ")",
			PrimaryAPN:  cleanAPN,
			Roaming:     rAns == "" || rAns == "Y" || rAns == "YES",
			DefaultSave: true,
			DeleteCIDs:  []int{2, 3, 4, 6},
			Contexts: []pdpContext{
				{CID: 1, PDPType: "IPV4V6", APN: cleanAPN},
			},
		}
		ok = true
	}
	if !ok {
		restartRayScout()
		return fmt.Errorf("invalid carrier selection %q", sel)
	}

	// Ask about 10MB IoT Data Saver Guard
	defaultPrompt := "[y/N]"
	if prof.DefaultSave {
		defaultPrompt = "[Y/n]"
	}
	fmt.Printf("\nEnable IoT Data Saver Guard (blocks Wi-Fi/USB clients from using SIM data,\n")
	fmt.Printf("while letting Orbic Pushover/ntfy alerts use cellular + blocking mobile.vzw.com)? %s: ", defaultPrompt)
	dsLine, _ := reader.ReadString('\n')
	dsAns := strings.ToUpper(strings.TrimSpace(dsLine))
	enableGuard := prof.DefaultSave
	if dsAns == "Y" || dsAns == "YES" {
		enableGuard = true
	} else if dsAns == "N" || dsAns == "NO" {
		enableGuard = false
	}

	fmt.Printf("\n[1/4] Backing up QCMAP XMLs & configuring modem PDP contexts for %s...\n", prof.Name)
	fmt.Println("      (Takes ~20 seconds — waiting 3s between AT commands to keep the modem happy)")
	backupAndAT := "test -f /usrdata/data/qcmap/mobileap_cfg.xml.bak || cp /usrdata/data/qcmap/mobileap_cfg.xml /usrdata/data/qcmap/mobileap_cfg.xml.bak\n" +
		"test -f /data/mobileap_cfg.xml.bak || cp /data/mobileap_cfg.xml /data/mobileap_cfg.xml.bak\n" +
		buildATScript(prof)
	atOut, err := runRoot(backupAndAT, 75*time.Second)
	if err != nil {
		restartRayScout()
		return fmt.Errorf("modem AT update failed: %v\n%s", err, cleanShellOutput(atOut))
	}
	fmt.Println(cleanShellOutput(atOut))

	roamVal := "0"
	if prof.Roaming {
		roamVal = "1"
	}
	fmt.Printf("\n[2/4] Updating QCMAP config files (APN=%s, Roaming=%s, AutoConnect=1)...\n", prof.PrimaryAPN, roamVal)
	qcmapCmd := fmt.Sprintf(`for f in /usrdata/data/qcmap/mobileap_cfg.xml /data/mobileap_cfg.xml; do
  [ -f "$f" ] || continue
  sed -i 's|<APN>[^<]*</APN>|<APN>%s</APN>|' "$f"
  sed -i 's|<AutoConnect>[^<]*</AutoConnect>|<AutoConnect>1</AutoConnect>|' "$f"
  sed -i 's|<Roaming>[^<]*</Roaming>|<Roaming>%s</Roaming>|' "$f"
done
grep -i apn /usrdata/data/qcmap/mobileap_cfg.xml
grep -i roam /usrdata/data/qcmap/mobileap_cfg.xml
grep -i autoconnect /usrdata/data/qcmap/mobileap_cfg.xml
sync`, prof.PrimaryAPN, roamVal)
	qOut, err := runRoot(qcmapCmd, 25*time.Second)
	if err != nil {
		restartRayScout()
		return fmt.Errorf("QCMAP XML update failed: %v\n%s", err, cleanShellOutput(qOut))
	}
	fmt.Println(cleanShellOutput(qOut))

	fmt.Println("\n[3/4] Configuring IoT Data Saver Guard & Verizon telemetry block...")
	dsOut, err := runRoot(buildDataSaverScript(enableGuard), 25*time.Second)
	if err != nil {
		fmt.Printf("      Warning: Data Saver step returned: %v\n", err)
	} else {
		fmt.Println("     ", cleanShellOutput(dsOut))
	}

	fmt.Print("\n[4/4] Reboot Orbic now to activate the new carrier profile? [Y/n]: ")
	rbLine, _ := reader.ReadString('\n')
	rbAns := strings.ToUpper(strings.TrimSpace(rbLine))
	if rbAns == "" || rbAns == "Y" || rbAns == "YES" {
		fmt.Println("      Rebooting Orbic... Wait ~30 seconds for LTE & RayScout to come back online!")
		_, _ = runRoot("sync; reboot", 10*time.Second)
	} else {
		restartRayScout()
		fmt.Println("      Skipped reboot — remember to reboot your Orbic for the new carrier APN to take effect.")
	}
	return nil
}

func extractSection(s, startMarker, endMarker string) string {
	idx := strings.Index(s, startMarker)
	if idx < 0 {
		return ""
	}
	sub := s[idx+len(startMarker):]
	if endMarker != "" {
		if endIdx := strings.Index(sub, endMarker); endIdx >= 0 {
			sub = sub[:endIdx]
		}
	}
	return strings.TrimSpace(sub)
}
