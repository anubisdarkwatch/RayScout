package main

import (
	"archive/zip"
	"bufio"
	"bytes"
	"embed"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

//go:embed payload/*
var payloadFS embed.FS

const (
	installerVersion = "v1.3.6"
	defaultOrbicIP   = "192.168.1.1"
	effLatestAPI     = "https://api.github.com/repos/EFForg/rayhunter/releases/latest"
)

type orbicNetState struct {
	AdminReachable bool
	RHReachable    bool
	RHVersion      string
	DiskUsedPct    string
	DiskAvailMB    float64
	RSReachable    bool
	RSDeviceName   string
}

var (
	sessionAdminPass string
	sessionOrbicIP   = defaultOrbicIP
)

func main() {
	reader := bufio.NewReader(os.Stdin)
	printBanner()

	adbPath, _ := findADB()
	if adbPath != "" {
		fmt.Printf("[OK] Optional ADB detected: %s\n", adbPath)
	} else {
		fmt.Println("[OK] Zero-ADB Mode active (uses direct Orbic USB/Wi-Fi RNDIS at 192.168.1.1)")
	}

	for {
		fmt.Println()
		netSt := probeOrbicNet(sessionOrbicIP)
		adbSerial, adbOK := "", false
		if adbPath != "" {
			adbSerial, adbOK = detectOrbicADB(adbPath)
		}

		if netSt.AdminReachable || netSt.RHReachable || netSt.RSReachable {
			fmt.Printf("[OK] Orbic RC400L detected on network (%s — Zero ADB needed!)\n", sessionOrbicIP)
			if netSt.RHReachable {
				fmt.Printf("     EFF Rayhunter : RUNNING (v%s | /data %s used, %.1f MB free)\n",
					netSt.RHVersion, netSt.DiskUsedPct, netSt.DiskAvailMB)
			} else {
				fmt.Println("     EFF Rayhunter : Not detected on :8080 (use [2] to install!)")
			}
			if netSt.RSReachable {
				fmt.Printf("     RayScout Hub  : RUNNING (%s -> http://%s:8090)\n", netSt.RSDeviceName, sessionOrbicIP)
			} else {
				fmt.Println("     RayScout Hub  : Not installed / stopped")
			}
		} else if adbOK {
			fmt.Printf("[OK] Orbic RC400L detected via USB ADB (%s)\n", adbSerial)
			fmt.Printf("     EFF Rayhunter : %s\n", statusLabel(checkRemoteRunning(adbPath, "rayhunter")))
			fmt.Printf("     RayScout Hub  : %s\n", statusLabel(checkRemoteRunning(adbPath, "rayscout")))
			fmt.Printf("     Root Access   : %s\n", detectRootMode(adbPath))
		} else {
			fmt.Printf("[..] No Orbic RC400L detected yet on %s or USB ADB.\n", sessionOrbicIP)
			fmt.Println("     -> Power on your Orbic and plug it into USB-C (or join its Wi-Fi),")
			fmt.Println("        wait ~10 seconds for the USB network adapter, then press [R].")
		}

		fmt.Println()
		fmt.Println("Choose an action:")
		fmt.Println("  [1] Install / Update RayScout on Orbic (Auto-starts on boot - Recommended)")
		fmt.Println("  [2] Install / Upgrade EFF Rayhunter on Stock Orbic (Zero Linux!)")
		fmt.Println("  [3] Open Dashboards in Browser (RayScout :8090 & Rayhunter :8080)")
		fmt.Println("  [4] Switch Cellular Carrier / APN (+ IoT Data Saver Guard)")
		fmt.Println("  [5] View Live RayScout Logs (Troubleshooting)")
		fmt.Println("  [6] Uninstall RayScout (Leaves EFF Rayhunter untouched)")
		fmt.Println("  [7] Flash ESP32 Companions (XIAO / T-Deck Plus / Tab5 Web Flasher)")
		if adbOK {
			fmt.Println("  [8] Temporary Test Run via USB ADB (No boot changes)")
		}
		fmt.Println("  [R] Rescan Connection    [Q] Quit")
		fmt.Print("\nSelection > ")

		line, _ := reader.ReadString('\n')
		choice := strings.ToUpper(strings.TrimSpace(line))

		switch choice {
		case "1":
			if netSt.AdminReachable || netSt.RHReachable || netSt.RSReachable {
				if err := installRayScoutRNDIS(reader, sessionOrbicIP, netSt); err != nil {
					fmt.Printf("\n[ERROR] Install failed: %v\n", err)
				} else {
					fmt.Printf("\n[SUCCESS] RayScout is installed, auto-starting on boot, and LIVE at http://%s:8090 !\n", sessionOrbicIP)
					openBrowser(fmt.Sprintf("http://%s:8090", sessionOrbicIP))
				}
			} else if adbOK {
				if err := installRayScoutADB(adbPath, true); err != nil {
					fmt.Printf("\n[ERROR] ADB install failed: %v\n", err)
				} else {
					fmt.Println("\n[SUCCESS] RayScout installed and running on your Orbic!")
					setupUSBForwardAndOpen(adbPath)
				}
			} else {
				fmt.Println("\n[!] Plug in your Orbic RC400L first and press [R] to detect it.")
			}

		case "2":
			if !netSt.AdminReachable && !netSt.RHReachable {
				fmt.Printf("\n[!] Orbic admin interface not reachable at http://%s yet.\n", sessionOrbicIP)
				fmt.Println("    Plug in your Orbic via USB-C (or connect to its Wi-Fi) and press [R].")
				continue
			}
			if err := installEFFRayhunterRNDIS(reader, sessionOrbicIP); err != nil {
				fmt.Printf("\n[ERROR] EFF Rayhunter install failed: %v\n", err)
			} else {
				fmt.Println("\n[SUCCESS] EFF Rayhunter installed! Wait ~30s for the Orbic to reboot,")
				fmt.Println("          then press [R] and choose [1] to install RayScout alongside it.")
			}

		case "3":
			if netSt.AdminReachable || netSt.RHReachable || netSt.RSReachable {
				fmt.Printf("\n  -> RayScout Dashboard : http://%s:8090\n", sessionOrbicIP)
				fmt.Printf("  -> EFF Rayhunter      : http://%s:8080\n", sessionOrbicIP)
				openBrowser(fmt.Sprintf("http://%s:8090", sessionOrbicIP))
			} else if adbOK {
				setupUSBForwardAndOpen(adbPath)
			} else {
				fmt.Println("\n[!] No Orbic connected yet.")
			}

		case "4":
			if netSt.AdminReachable || netSt.RHReachable {
				pw := promptAdminPassword(reader)
				effExe, err := ensureEFFInstaller()
				if err != nil {
					fmt.Printf("\n[ERROR] %v\n", err)
					continue
				}
				err = switchCarrierMenu(reader, func(cmd string, timeout time.Duration) (string, error) {
					return runOrbicShell(effExe, sessionOrbicIP, pw, cmd, timeout)
				})
				if err != nil {
					fmt.Printf("\n[ERROR] Carrier switch failed: %v\n", err)
				}
			} else if adbOK {
				rootMode := detectRootMode(adbPath)
				if rootMode == "none" {
					fmt.Println("\n[ERROR] Root shell required for carrier switching (ADB has no uid=0 or /bin/rootshell).")
					continue
				}
				err := switchCarrierMenu(reader, func(cmd string, _ time.Duration) (string, error) {
					return runRootShell(adbPath, rootMode, cmd)
				})
				if err != nil {
					fmt.Printf("\n[ERROR] Carrier switch failed: %v\n", err)
				}
			} else {
				fmt.Println("\n[!] Plug in your Orbic RC400L first and press [R] to detect it.")
			}

		case "5":
			if netSt.AdminReachable || netSt.RHReachable {
				pw := promptAdminPassword(reader)
				effExe, err := ensureEFFInstaller()
				if err != nil {
					fmt.Printf("\n[ERROR] %v\n", err)
					continue
				}
				fmt.Println("\n--- Last 40 lines of /data/rayscout/rayscout.log ---")
				out, err := runOrbicShell(effExe, sessionOrbicIP, pw, "tail -n 40 /data/rayscout/rayscout.log 2>/dev/null || echo 'No log file yet.'", 25*time.Second)
				if err != nil {
					fmt.Printf("[ERROR] %v\n%s\n", err, out)
				} else {
					fmt.Println(cleanShellOutput(out))
				}
			} else if adbOK {
				fmt.Println("\n--- Last 40 lines of /data/rayscout/rayscout.log ---")
				out, err := runADB(adbPath, "shell", "tail -n 40 /data/rayscout/rayscout.log 2>/dev/null || echo 'No log file yet.'")
				if err != nil {
					fmt.Printf("[ERROR] %v\n", err)
				} else {
					fmt.Println(out)
				}
			} else {
				fmt.Println("\n[!] No Orbic connected yet.")
			}

		case "6":
			if netSt.AdminReachable || netSt.RHReachable {
				if err := uninstallRayScoutRNDIS(reader, sessionOrbicIP); err != nil {
					fmt.Printf("\n[ERROR] Uninstall failed: %v\n", err)
				} else {
					fmt.Println("\n[SUCCESS] RayScout removed and misc-daemon restored. EFF Rayhunter untouched.")
				}
			} else if adbOK {
				if err := uninstallRayScoutADB(adbPath); err != nil {
					fmt.Printf("\n[ERROR] Uninstall failed: %v\n", err)
				} else {
					fmt.Println("\n[SUCCESS] RayScout removed. EFF Rayhunter was left untouched.")
				}
			} else {
				fmt.Println("\n[!] No Orbic connected yet.")
			}

		case "7":
			url := "https://anubisdarkwatch.github.io/RayScout/"
			fmt.Printf("\nOpening RayScout Web Flasher in your browser: %s\n", url)
			fmt.Println("(Use Chrome or Edge to flash XIAO ESP32-S3, Wio-SX1262, T-Deck Plus, or M5Stack Tab5!)")
			openBrowser(url)

		case "8":
			if !adbOK {
				fmt.Println("Invalid option.")
				continue
			}
			if err := installRayScoutADB(adbPath, false); err != nil {
				fmt.Printf("\n[ERROR] Test run failed: %v\n", err)
			} else {
				fmt.Println("\n[SUCCESS] RayScout is running in temporary mode!")
				setupUSBForwardAndOpen(adbPath)
			}

		case "R", "":
			continue

		case "Q":
			fmt.Println("Bye!")
			return

		default:
			fmt.Println("Invalid option. Type 1-7, R, or Q and press Enter.")
		}
	}
}

func printBanner() {
	fmt.Println("====================================================================")
	fmt.Printf("  RayScout %s — One-Click Orbic RC400L Installer (Zero Linux!)\n", installerVersion)
	fmt.Println("  Installs EFF Rayhunter + RayScout + Flock/Axon ALPR + Auto-Start")
	fmt.Println("  Works directly over Windows/macOS/Linux USB RNDIS or Wi-Fi!")
	fmt.Println("====================================================================")
}

func statusLabel(running bool) string {
	if running {
		return "RUNNING"
	}
	return "Not running / not installed"
}

// ============================================================================
//  Direct Orbic RNDIS / Wi-Fi Network Detection & Installation (Zero ADB!)
// ============================================================================

func probeOrbicNet(ip string) orbicNetState {
	var st orbicNetState
	cli := &http.Client{Timeout: 1800 * time.Millisecond}

	// 1. Check Orbic admin page on :80
	if resp, err := cli.Get("http://" + ip + "/"); err == nil {
		st.AdminReachable = true
		resp.Body.Close()
	}

	// 2. Check EFF Rayhunter on :8080
	if resp, err := cli.Get("http://" + ip + ":8080/api/system-stats"); err == nil {
		defer resp.Body.Close()
		if resp.StatusCode == 200 {
			var parsed struct {
				DiskStats struct {
					UsedPercent    string `json:"used_percent"`
					AvailableBytes int64  `json:"available_bytes"`
				} `json:"disk_stats"`
				RuntimeMetadata struct {
					RayhunterVersion string `json:"rayhunter_version"`
				} `json:"runtime_metadata"`
			}
			if json.NewDecoder(resp.Body).Decode(&parsed) == nil && parsed.RuntimeMetadata.RayhunterVersion != "" {
				st.RHReachable = true
				st.RHVersion = parsed.RuntimeMetadata.RayhunterVersion
				st.DiskUsedPct = parsed.DiskStats.UsedPercent
				st.DiskAvailMB = float64(parsed.DiskStats.AvailableBytes) / (1024.0 * 1024.0)
			}
		}
	}

	// 3. Check RayScout on :8090
	if resp, err := cli.Get("http://" + ip + ":8090/api/v1/status"); err == nil {
		defer resp.Body.Close()
		if resp.StatusCode == 200 {
			var parsed struct {
				DeviceName string `json:"device_name"`
			}
			if json.NewDecoder(resp.Body).Decode(&parsed) == nil {
				st.RSReachable = true
				st.RSDeviceName = parsed.DeviceName
				if st.RSDeviceName == "" {
					st.RSDeviceName = "RayScout"
				}
			}
		}
	}
	return st
}

func promptAdminPassword(reader *bufio.Reader) string {
	if sessionAdminPass != "" {
		fmt.Printf("Orbic Admin Password [Enter to reuse saved]: ")
		line, _ := reader.ReadString('\n')
		pw := strings.TrimSpace(line)
		if pw != "" {
			sessionAdminPass = pw
		}
		return sessionAdminPass
	}
	fmt.Print("Enter Orbic Admin Password (shown on Orbic screen / battery label, or 'admin'): ")
	line, _ := reader.ReadString('\n')
	sessionAdminPass = strings.TrimSpace(line)
	return sessionAdminPass
}

// ensureEFFInstaller finds or automatically downloads EFF's official native
// Rayhunter installer binary from GitHub Releases so zero Linux is needed!
func ensureEFFInstaller() (string, error) {
	exeName := "installer"
	if runtime.GOOS == "windows" {
		exeName = "installer.exe"
	}

	cacheDir, err := os.UserCacheDir()
	if err != nil {
		cacheDir = os.TempDir()
	}
	toolDir := filepath.Join(cacheDir, "RayScout", "eff-rayhunter")
	cachedBin := filepath.Join(toolDir, exeName)

	// Check local directory & cache first
	for _, cand := range []string{filepath.Join(".", exeName), cachedBin} {
		if info, err := os.Stat(cand); err == nil && !info.IsDir() {
			return cand, nil
		}
	}

	fmt.Println("\n[*] Downloading official EFF Rayhunter utility (one-time cache)...")
	cli := &http.Client{Timeout: 60 * time.Second}
	req, _ := http.NewRequest("GET", effLatestAPI, nil)
	req.Header.Set("User-Agent", "RayScout-Installer")
	resp, err := cli.Do(req)
	if err != nil {
		return "", fmt.Errorf("could not reach GitHub for EFF Rayhunter release: %w", err)
	}
	defer resp.Body.Close()

	var rel struct {
		TagName string `json:"tag_name"`
		Assets  []struct {
			Name               string `json:"name"`
			BrowserDownloadURL string `json:"browser_download_url"`
		} `json:"assets"`
	}
	if err := json.NewDecoder(resp.Body).Decode(&rel); err != nil {
		return "", fmt.Errorf("parsing EFF release metadata: %w", err)
	}

	wantSuffix := "-linux-x64.zip"
	switch runtime.GOOS {
	case "windows":
		wantSuffix = "-windows-x86_64.zip"
	case "darwin":
		if runtime.GOARCH == "arm64" {
			wantSuffix = "-macos-arm.zip"
		} else {
			wantSuffix = "-macos-intel.zip"
		}
	case "linux":
		if runtime.GOARCH == "arm64" {
			wantSuffix = "-linux-aarch64.zip"
		}
	}

	var dlURL string
	for _, a := range rel.Assets {
		if strings.HasSuffix(a.Name, wantSuffix) {
			dlURL = a.BrowserDownloadURL
			break
		}
	}
	if dlURL == "" {
		return "", fmt.Errorf("no EFF Rayhunter release asset found matching %s in %s", wantSuffix, rel.TagName)
	}

	fmt.Printf("    Fetching EFF Rayhunter %s (%s)...\n", rel.TagName, filepath.Base(dlURL))
	zResp, err := cli.Get(dlURL)
	if err != nil {
		return "", fmt.Errorf("downloading EFF Rayhunter archive: %w", err)
	}
	defer zResp.Body.Close()
	zipData, err := io.ReadAll(zResp.Body)
	if err != nil {
		return "", fmt.Errorf("reading EFF archive: %w", err)
	}

	zr, err := zip.NewReader(bytes.NewReader(zipData), int64(len(zipData)))
	if err != nil {
		return "", fmt.Errorf("opening EFF zip: %w", err)
	}

	if err := os.MkdirAll(toolDir, 0o755); err != nil {
		return "", err
	}

	// Extract all files into toolDir (EFF's `orbic` command expects sibling rayhunter-daemon/ & scripts/ folders!)
	foundExe := ""
	for _, f := range zr.File {
		if f.FileInfo().IsDir() {
			continue
		}
		// Strip top-level directory (rayhunter-vX.Y.Z-os/) so installer.exe lands right at toolDir/installer.exe
		parts := strings.SplitN(filepath.ToSlash(f.Name), "/", 2)
		relPath := f.Name
		if len(parts) == 2 {
			relPath = parts[1]
		}
		dest := filepath.Join(toolDir, filepath.FromSlash(relPath))
		if err := os.MkdirAll(filepath.Dir(dest), 0o755); err != nil {
			return "", err
		}
		rc, err := f.Open()
		if err != nil {
			return "", err
		}
		data, err := io.ReadAll(rc)
		rc.Close()
		if err != nil {
			return "", err
		}
		mode := os.FileMode(0o644)
		if filepath.Base(dest) == exeName || strings.HasSuffix(dest, "rayhunter-daemon") {
			mode = 0o755
		}
		if err := os.WriteFile(dest, data, mode); err != nil {
			return "", err
		}
		if filepath.Base(dest) == exeName {
			foundExe = dest
		}
	}
	if foundExe == "" {
		return "", fmt.Errorf("could not locate %s inside EFF release archive", exeName)
	}
	fmt.Printf("[OK] Cached EFF Rayhunter %s at %s\n", rel.TagName, foundExe)
	return foundExe, nil
}

func runOrbicShell(effExe, ip, password, shellCmd string, timeout time.Duration) (string, error) {
	args := []string{"util", "orbic-shell", "--admin-ip", ip}
	if password != "" {
		args = append(args, "--admin-password", password)
	}
	cmd := exec.Command(effExe, args...)
	cmd.Dir = filepath.Dir(effExe)
	cmd.Stdin = strings.NewReader(shellCmd + "\nexit\n")
	var outBuf bytes.Buffer
	cmd.Stdout = &outBuf
	cmd.Stderr = &outBuf

	if err := cmd.Start(); err != nil {
		return "", err
	}
	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()

	select {
	case err := <-done:
		return outBuf.String(), err
	case <-time.After(timeout):
		_ = cmd.Process.Kill()
		return outBuf.String(), fmt.Errorf("orbic-shell timed out after %v", timeout)
	}
}

func cleanShellOutput(raw string) string {
	var lines []string
	for _, l := range strings.Split(strings.ReplaceAll(raw, "\r\n", "\n"), "\n") {
		if strings.HasPrefix(l, "Logging in and starting telnet") ||
			strings.HasPrefix(l, "This terminal is fairly limited") {
			continue
		}
		lines = append(lines, l)
	}
	return strings.TrimSpace(strings.Join(lines, "\n"))
}

// pushFileOverNC streams bytes directly from this PC to a temporary `busybox nc -l -p`
// listener on the Orbic (outbound TCP -> zero Windows Firewall popups!).
func pushFileOverNC(effExe, ip, password string, data []byte, remotePath string, port int) error {
	args := []string{"util", "orbic-shell", "--admin-ip", ip}
	if password != "" {
		args = append(args, "--admin-password", password)
	}
	cmd := exec.Command(effExe, args...)
	cmd.Dir = filepath.Dir(effExe)
	ncCmd := fmt.Sprintf("iptables -C INPUT -p tcp --dport %d -j ACCEPT 2>/dev/null || iptables -I INPUT -p tcp --dport %d -j ACCEPT 2>/dev/null || true; busybox nc -l -p %d > %s; sync\nexit\n",
		port, port, port, remotePath)
	cmd.Stdin = strings.NewReader(ncCmd)
	var outBuf bytes.Buffer
	cmd.Stdout = &outBuf
	cmd.Stderr = &outBuf

	if err := cmd.Start(); err != nil {
		return err
	}

	var conn net.Conn
	var dialErr error
	addr := net.JoinHostPort(ip, fmt.Sprintf("%d", port))
	for i := 0; i < 45; i++ {
		conn, dialErr = net.DialTimeout("tcp", addr, 800*time.Millisecond)
		if dialErr == nil {
			break
		}
		time.Sleep(250 * time.Millisecond)
	}
	if dialErr != nil {
		_ = cmd.Process.Kill()
		return fmt.Errorf("could not connect to Orbic transfer port %d (%v)\nOutput: %s", port, dialErr, cleanShellOutput(outBuf.String()))
	}

	if _, err := conn.Write(data); err != nil {
		conn.Close()
		_ = cmd.Process.Kill()
		return fmt.Errorf("writing %s: %w", remotePath, err)
	}
	if tc, ok := conn.(*net.TCPConn); ok {
		_ = tc.CloseWrite()
	}
	conn.Close()

	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()
	select {
	case err := <-done:
		if err != nil {
			return fmt.Errorf("remote receive failed for %s: %v (%s)", remotePath, err, cleanShellOutput(outBuf.String()))
		}
		return nil
	case <-time.After(25 * time.Second):
		_ = cmd.Process.Kill()
		return fmt.Errorf("timeout waiting for Orbic to flush %s", remotePath)
	}
}

func installEFFRayhunterRNDIS(reader *bufio.Reader, ip string) error {
	pw := promptAdminPassword(reader)
	effExe, err := ensureEFFInstaller()
	if err != nil {
		return err
	}
	fmt.Println("\n[*] Launching official EFF Rayhunter installer over USB/Wi-Fi...")
	args := []string{"orbic", "--admin-ip", ip}
	if pw != "" {
		args = append(args, "--admin-password", pw)
	}
	cmd := exec.Command(effExe, args...)
	cmd.Dir = filepath.Dir(effExe)
	cmd.Stdout = os.Stdout
	cmd.Stderr = os.Stderr
	cmd.Stdin = os.Stdin
	return cmd.Run()
}

func installRayScoutRNDIS(reader *bufio.Reader, ip string, netSt orbicNetState) error {
	pw := promptAdminPassword(reader)
	effExe, err := ensureEFFInstaller()
	if err != nil {
		return err
	}

	fmt.Print("Device Name [Enter for 'RayScout-Orbic', or e.g. 'RayScout-Orbic-2']: ")
	nameLine, _ := reader.ReadString('\n')
	devName := strings.TrimSpace(nameLine)

	fmt.Println("\nMesh Role for this Orbic:")
	fmt.Println("  [1] Primary Hub / Standalone (Default — receives LoRa & IP peer feeds)")
	fmt.Println("  [2] Secondary Mesh Node (IP / Tailscale / Router sync -> Primary Hub)")
	fmt.Println("  [3] Off-Grid 915 MHz LoRa Peer (Auto-relays alerts via paired Wio-SX1262 / T-Deck)")
	fmt.Print("Mesh Role [1-3, Enter for 1]: ")
	roleLine, _ := reader.ReadString('\n')
	roleChoice := strings.TrimSpace(roleLine)
	peerHubURL := ""
	peerSyncToken := ""
	if roleChoice == "2" {
		fmt.Print("  Upstream Primary Hub URL (e.g. http://100.x.y.z:8090): ")
		uLine, _ := reader.ReadString('\n')
		peerHubURL = strings.TrimSpace(uLine)
		fmt.Print("  Shared Mesh Sync Token (optional, Enter to skip): ")
		tLine, _ := reader.ReadString('\n')
		peerSyncToken = strings.TrimSpace(tLine)
	} else if roleChoice == "1" {
		fmt.Print("  Optional Shared Mesh Sync Token for incoming peers (Enter to keep/skip): ")
		tLine, _ := reader.ReadString('\n')
		peerSyncToken = strings.TrimSpace(tLine)
	}

	clearQMDL := false
	if netSt.RHReachable && netSt.DiskAvailMB < 25.0 {
		fmt.Printf("\n[!] Orbic /data is nearly full (%.1f MB free, %s used by old Rayhunter captures).\n",
			netSt.DiskAvailMB, netSt.DiskUsedPct)
		fmt.Print("    Clear old .qmdl captures to free space for RayScout? [Y/n]: ")
		ans, _ := reader.ReadString('\n')
		ans = strings.ToUpper(strings.TrimSpace(ans))
		if ans == "" || ans == "Y" || ans == "YES" {
			clearQMDL = true
		}
	}

	fmt.Println("\n[1/6] Preparing /data/rayscout on Orbic...")
	prepCmd := "mkdir -p /data/rayscout/data; /data/rayscout/rayscout_daemon stop 2>/dev/null || killall rayscout 2>/dev/null || true"
	if clearQMDL {
		prepCmd += "; /etc/init.d/rayhunter_daemon stop 2>/dev/null || true; rm -rf /data/rayhunter/qmdl/* /data/rayhunter-data/qmdl/* 2>/dev/null || true"
	}
	prepCmd += "; test -f /data/rayscout/config.json && echo HAS_CFG || echo NO_CFG; df -h /data"
	prepOut, err := runOrbicShell(effExe, ip, pw, prepCmd, 30*time.Second)
	if err != nil {
		return fmt.Errorf("failed connecting to Orbic (check Admin Password!): %v\n%s", err, cleanShellOutput(prepOut))
	}
	hasExistingCfg := strings.Contains(prepOut, "HAS_CFG")

	binBytes, err := payloadFS.ReadFile("payload/rayscout-linux-armv7")
	if err != nil {
		return err
	}
	rulesBytes, err := payloadFS.ReadFile("payload/rules.json")
	if err != nil {
		return err
	}
	daemonBytes, err := payloadFS.ReadFile("payload/rayscout_daemon")
	if err != nil {
		return err
	}
	cfgBytes, err := payloadFS.ReadFile("payload/config.example.json")
	if err != nil {
		return err
	}

	// Normalize CRLF -> pure Unix LF for Linux scripts/JSON
	rulesBytes = bytes.ReplaceAll(rulesBytes, []byte("\r\n"), []byte("\n"))
	daemonBytes = bytes.ReplaceAll(daemonBytes, []byte("\r\n"), []byte("\n"))

	fmt.Printf("[2/6] Streaming RayScout ARMv7 binary (%.1f MB) over USB/Wi-Fi...\n", float64(len(binBytes))/(1024*1024))
	if err := pushFileOverNC(effExe, ip, pw, binBytes, "/data/rayscout/rayscout", 19991); err != nil {
		return err
	}

	fmt.Println("[3/6] Streaming Flock/Axon ALPR signature rules & daemon script...")
	if err := pushFileOverNC(effExe, ip, pw, rulesBytes, "/data/rayscout/rules.json", 19992); err != nil {
		return err
	}
	if err := pushFileOverNC(effExe, ip, pw, daemonBytes, "/data/rayscout/rayscout_daemon", 19993); err != nil {
		return err
	}

	if !hasExistingCfg || devName != "" || peerHubURL != "" || peerSyncToken != "" {
		var cfgMap map[string]any
		if json.Unmarshal(cfgBytes, &cfgMap) == nil {
			if hasExistingCfg {
				// Preserve existing tokens when updating device name or mesh settings
				existingRaw, _ := runOrbicShell(effExe, ip, pw, "cat /data/rayscout/config.json", 15*time.Second)
				existingClean := cleanShellOutput(existingRaw)
				if idx := strings.Index(existingClean, "{"); idx >= 0 {
					var oldMap map[string]any
					if json.Unmarshal([]byte(existingClean[idx:]), &oldMap) == nil {
						cfgMap = oldMap
					}
				}
			}
			if devName != "" {
				cfgMap["device_name"] = devName
			}
			if peerHubURL != "" {
				cfgMap["peer_hub_url"] = peerHubURL
			}
			if peerSyncToken != "" {
				cfgMap["peer_sync_token"] = peerSyncToken
			}
			if pretty, err := json.MarshalIndent(cfgMap, "", "  "); err == nil {
				cfgBytes = append(pretty, '\n')
			}
		}
		if err := pushFileOverNC(effExe, ip, pw, cfgBytes, "/data/rayscout/config.json", 19994); err != nil {
			return err
		}
	} else {
		fmt.Println("      Keeping existing /data/rayscout/config.json (tokens & settings preserved).")
	}

	fmt.Println("[4/6] Wiring persistent auto-start into /etc/init.d/misc-daemon...")
	origRaw, err := runOrbicShell(effExe, ip, pw, "cat /etc/init.d/misc-daemon", 20*time.Second)
	if err != nil {
		return fmt.Errorf("reading misc-daemon: %w", err)
	}
	idx := strings.Index(origRaw, "#!/bin/sh")
	if idx < 0 {
		return fmt.Errorf("unexpected /etc/init.d/misc-daemon contents")
	}
	miscTxt := strings.ReplaceAll(origRaw[idx:], "\r\n", "\n")
	if !strings.Contains(miscTxt, "rayscout_daemon") {
		startMarker := `        echo -n "Completed starting miscellaneous daemons"`
		stopMarker := `        echo -n "Stopping miscellaneous daemons: "`
		if !strings.Contains(miscTxt, startMarker) {
			return fmt.Errorf("could not locate start marker in /etc/init.d/misc-daemon")
		}
		miscTxt = strings.Replace(miscTxt, startMarker,
			"        if [ -x /data/rayscout/rayscout_daemon ]\n        then\n           /data/rayscout/rayscout_daemon start || true\n        fi\n\n"+startMarker, 1)
		if strings.Contains(miscTxt, stopMarker) {
			miscTxt = strings.Replace(miscTxt, stopMarker,
				stopMarker+"\n\n        if [ -x /data/rayscout/rayscout_daemon ]\n        then\n           /data/rayscout/rayscout_daemon stop || true\n        fi", 1)
		}
		if err := pushFileOverNC(effExe, ip, pw, []byte(miscTxt), "/tmp/rayscout_misc_new", 19995); err != nil {
			return err
		}
		patchCmd := "test -f /data/rayscout/misc-daemon.bak || cp -f /etc/init.d/misc-daemon /data/rayscout/misc-daemon.bak; sh -n /tmp/rayscout_misc_new && cat /tmp/rayscout_misc_new > /etc/init.d/misc-daemon && rm -f /tmp/rayscout_misc_new && sync && echo HOOK_OK"
		patchOut, err := runOrbicShell(effExe, ip, pw, patchCmd, 20*time.Second)
		if err != nil || !strings.Contains(patchOut, "HOOK_OK") {
			return fmt.Errorf("patching misc-daemon failed: %v\n%s", err, cleanShellOutput(patchOut))
		}
	} else {
		fmt.Println("      Auto-start hook already present in /etc/init.d/misc-daemon.")
	}

	fmt.Println("[5/6] Starting RayScout & verifying EFF Rayhunter...")
	startCmd := "chmod 755 /data/rayscout/rayscout /data/rayscout/rayscout_daemon; /etc/init.d/rayhunter_daemon start 2>/dev/null || true; /data/rayscout/rayscout_daemon start; sleep 2; /data/rayscout/rayscout_daemon status"
	if out, err := runOrbicShell(effExe, ip, pw, startCmd, 25*time.Second); err != nil {
		return fmt.Errorf("starting rayscout failed: %v\n%s", err, cleanShellOutput(out))
	}

	fmt.Printf("[6/6] Verifying live API at http://%s:8090/api/v1/status ...\n", ip)
	cli := &http.Client{Timeout: 3 * time.Second}
	for i := 0; i < 10; i++ {
		if resp, err := cli.Get("http://" + ip + ":8090/api/v1/status"); err == nil {
			resp.Body.Close()
			if resp.StatusCode == 200 {
				return nil
			}
		}
		time.Sleep(1 * time.Second)
	}
	return fmt.Errorf("RayScout started, but http://%s:8090 did not respond within 10s (check option [4] Logs)", ip)
}

func uninstallRayScoutRNDIS(reader *bufio.Reader, ip string) error {
	pw := promptAdminPassword(reader)
	effExe, err := ensureEFFInstaller()
	if err != nil {
		return err
	}
	cmd := "/data/rayscout/rayscout_daemon stop 2>/dev/null || killall rayscout 2>/dev/null || true; " +
		"if [ -f /data/rayscout/misc-daemon.bak ]; then cat /data/rayscout/misc-daemon.bak > /etc/init.d/misc-daemon && sync; fi; " +
		"rm -rf /data/rayscout; sync"
	out, err := runOrbicShell(effExe, ip, pw, cmd, 25*time.Second)
	if err != nil {
		return fmt.Errorf("%v (%s)", err, cleanShellOutput(out))
	}
	return nil
}

// ============================================================================
//  Legacy USB ADB Support (Optional — works automatically if ADB is present)
// ============================================================================

func findADB() (string, error) {
	if p, err := exec.LookPath("adb"); err == nil {
		return p, nil
	}
	home, _ := os.UserHomeDir()
	candidates := []string{
		filepath.Join(home, "scoop", "shims", "adb.exe"),
		filepath.Join(home, "AppData", "Local", "Android", "Sdk", "platform-tools", "adb.exe"),
		`C:\platform-tools\adb.exe`,
		`C:\Program Files\Android\platform-tools\adb.exe`,
	}
	for _, c := range candidates {
		if _, err := os.Stat(c); err == nil {
			return c, nil
		}
	}
	return "", fmt.Errorf("adb not found")
}

func runADB(adbPath string, args ...string) (string, error) {
	cmd := exec.Command(adbPath, args...)
	out, err := cmd.CombinedOutput()
	return strings.TrimSpace(string(out)), err
}

func detectOrbicADB(adbPath string) (string, bool) {
	out, err := runADB(adbPath, "devices")
	if err != nil {
		return "", false
	}
	for _, line := range strings.Split(out, "\n") {
		line = strings.TrimSpace(line)
		if line == "" || strings.HasPrefix(line, "List of") || strings.HasPrefix(line, "*") {
			continue
		}
		fields := strings.Fields(line)
		if len(fields) >= 2 && fields[1] == "device" {
			return fields[0], true
		}
	}
	return "", false
}

func checkRemoteRunning(adbPath, procName string) bool {
	out, err := runADB(adbPath, "shell", "ps")
	if err != nil {
		return false
	}
	return strings.Contains(strings.ToLower(out), strings.ToLower(procName))
}

func detectRootMode(adbPath string) string {
	if out, err := runADB(adbPath, "shell", "id -u"); err == nil && strings.TrimSpace(out) == "0" {
		return "direct"
	}
	if out, err := runADB(adbPath, "shell", "/bin/rootshell -c 'id -u' 2>/dev/null"); err == nil && strings.TrimSpace(out) == "0" {
		return "rootshell"
	}
	if out, err := runADB(adbPath, "shell", "printf 'id -u\\nexit\\n' | busybox nc 127.0.0.1 24 2>/dev/null"); err == nil && strings.TrimSpace(out) == "0" {
		return "nc24"
	}
	return "none"
}

func parseRCOutput(out string) (string, int) {
	lines := strings.Split(strings.ReplaceAll(out, "\r\n", "\n"), "\n")
	var clean []string
	rc := -1
	for _, l := range lines {
		trimmed := strings.TrimSpace(l)
		if strings.HasPrefix(trimmed, "__RC__") {
			if strings.TrimSpace(strings.TrimPrefix(trimmed, "__RC__")) == "0" {
				rc = 0
			} else {
				rc = 1
			}
			continue
		}
		clean = append(clean, l)
	}
	if rc == -1 {
		rc = 1
	}
	return strings.TrimSpace(strings.Join(clean, "\n")), rc
}

func runRootShell(adbPath, rootMode, cmd string) (string, error) {
	var rawOut string
	var err error
	switch rootMode {
	case "direct":
		rawOut, err = runADB(adbPath, "shell", fmt.Sprintf("%s; echo __RC__$?", cmd))
	case "rootshell":
		escaped := strings.ReplaceAll(cmd, `'`, `'\''`)
		rawOut, err = runADB(adbPath, "shell", fmt.Sprintf("/bin/rootshell -c '%s; echo __RC__$?'", escaped))
	case "nc24":
		escaped := strings.ReplaceAll(cmd, `'`, `'\''`)
		wrapped := fmt.Sprintf("printf '%%s\\necho __RC__$?\\nexit\\n' '%s' | busybox nc 127.0.0.1 24", escaped)
		rawOut, err = runADB(adbPath, "shell", wrapped)
	default:
		return "", fmt.Errorf("no root access method available")
	}
	if err != nil {
		return rawOut, err
	}
	cleaned, rc := parseRCOutput(rawOut)
	if rc != 0 {
		return cleaned, fmt.Errorf("remote command failed (rc=%d): %s", rc, cleaned)
	}
	return cleaned, nil
}

func pushAsRoot(adbPath, rootMode, localPath, remotePath string) error {
	if rootMode == "direct" {
		if out, err := runADB(adbPath, "push", localPath, remotePath); err != nil {
			return fmt.Errorf("%v (%s)", err, out)
		}
		return nil
	}
	tmpRemote := "/tmp/rayscout_stage_" + filepath.Base(remotePath)
	if out, err := runADB(adbPath, "push", localPath, tmpRemote); err != nil {
		return fmt.Errorf("stage push failed: %v (%s)", err, out)
	}
	if out, err := runRootShell(adbPath, rootMode, fmt.Sprintf("mv -f %s %s", tmpRemote, remotePath)); err != nil {
		return fmt.Errorf("root move failed: %v (%s)", err, out)
	}
	return nil
}

func extractPayload() (string, error) {
	tmpDir, err := os.MkdirTemp("", "rayscout-payload-*")
	if err != nil {
		return "", err
	}
	entries, err := payloadFS.ReadDir("payload")
	if err != nil {
		return "", err
	}
	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		data, err := payloadFS.ReadFile("payload/" + e.Name())
		if err != nil {
			return "", err
		}
		if e.Name() == "rayscout_daemon" || strings.HasSuffix(e.Name(), ".json") {
			data = bytes.ReplaceAll(data, []byte("\r\n"), []byte("\n"))
		}
		if err := os.WriteFile(filepath.Join(tmpDir, e.Name()), data, 0o644); err != nil {
			return "", err
		}
	}
	return tmpDir, nil
}

func installRayScoutADB(adbPath string, persistent bool) error {
	rootMode := detectRootMode(adbPath)
	if rootMode == "none" {
		return fmt.Errorf("ADB connected, but neither uid=0 nor /bin/rootshell was found")
	}
	tmpDir, err := extractPayload()
	if err != nil {
		return err
	}
	defer os.RemoveAll(tmpDir)

	fmt.Printf("\n[1/5] Preparing /data/rayscout on Orbic (root mode: %s)...\n", rootMode)
	if _, err := runRootShell(adbPath, rootMode, "mkdir -p /data/rayscout/data"); err != nil {
		return err
	}

	fmt.Println("[2/5] Stopping any previous RayScout process...")
	_, _ = runRootShell(adbPath, rootMode, "/data/rayscout/rayscout_daemon stop 2>/dev/null || killall rayscout 2>/dev/null || true")

	fmt.Println("[3/5] Uploading RayScout ARMv7 binary, runner script, and signature rules...")
	if err := pushAsRoot(adbPath, rootMode, filepath.Join(tmpDir, "rayscout-linux-armv7"), "/data/rayscout/rayscout"); err != nil {
		return err
	}
	if err := pushAsRoot(adbPath, rootMode, filepath.Join(tmpDir, "rayscout_daemon"), "/data/rayscout/rayscout_daemon"); err != nil {
		return err
	}
	if err := pushAsRoot(adbPath, rootMode, filepath.Join(tmpDir, "rules.json"), "/data/rayscout/rules.json"); err != nil {
		return err
	}

	if _, err := runRootShell(adbPath, rootMode, "test -f /data/rayscout/config.json"); err != nil {
		if err := pushAsRoot(adbPath, rootMode, filepath.Join(tmpDir, "config.example.json"), "/data/rayscout/config.json"); err != nil {
			return err
		}
	} else {
		fmt.Println("      Existing config.json detected — keeping your saved tokens & settings.")
	}

	if _, err := runRootShell(adbPath, rootMode, "chmod 755 /data/rayscout/rayscout /data/rayscout/rayscout_daemon"); err != nil {
		return err
	}

	if persistent {
		fmt.Println("[4/5] Installing auto-start boot service (preserving Rayhunter)...")
		if err := installBootHookADB(adbPath, rootMode, tmpDir); err != nil {
			return err
		}
	} else {
		fmt.Println("[4/5] Skipping persistent boot script (temporary test mode)...")
	}

	fmt.Println("[5/5] Starting RayScout service...")
	if out, err := runRootShell(adbPath, rootMode, "/data/rayscout/rayscout_daemon start"); err != nil {
		return fmt.Errorf("start failed: %v (%s)", err, out)
	}
	time.Sleep(1800 * time.Millisecond)
	if !checkRemoteRunning(adbPath, "rayscout") {
		logs, _ := runRootShell(adbPath, rootMode, "tail -n 25 /data/rayscout/rayscout.log 2>/dev/null")
		return fmt.Errorf("process did not stay running. Logs:\n%s", logs)
	}
	return nil
}

func installBootHookADB(adbPath, rootMode, tmpDir string) error {
	if _, err := runRootShell(adbPath, rootMode, "test -f /etc/init.d/misc-daemon"); err == nil {
		if _, err := runRootShell(adbPath, rootMode, "grep -q rayscout_daemon /etc/init.d/misc-daemon"); err == nil {
			fmt.Println("      Auto-start hook already present in /etc/init.d/misc-daemon.")
			return nil
		}
		orig, err := runADB(adbPath, "shell", "cat /etc/init.d/misc-daemon")
		if err != nil {
			return err
		}
		orig = strings.ReplaceAll(orig, "\r\n", "\n")
		startMarker := `        echo -n "Completed starting miscellaneous daemons"`
		stopMarker := `        echo -n "Stopping miscellaneous daemons: "`
		if strings.Contains(orig, startMarker) {
			patched := strings.Replace(orig, startMarker,
				"        if [ -x /data/rayscout/rayscout_daemon ]\n        then\n           /data/rayscout/rayscout_daemon start || true\n        fi\n\n"+startMarker, 1)
			if strings.Contains(patched, stopMarker) {
				patched = strings.Replace(patched, stopMarker,
					stopMarker+"\n\n        if [ -x /data/rayscout/rayscout_daemon ]\n        then\n           /data/rayscout/rayscout_daemon stop || true\n        fi", 1)
			}
			localPatched := filepath.Join(tmpDir, "misc-daemon-patched")
			if err := os.WriteFile(localPatched, []byte(patched), 0o644); err != nil {
				return err
			}
			if out, err := runADB(adbPath, "push", localPatched, "/tmp/rayscout_misc_new"); err != nil {
				return fmt.Errorf("stage misc-daemon failed: %v (%s)", err, out)
			}
			cmd := "test -f /data/rayscout/misc-daemon.bak || cp -f /etc/init.d/misc-daemon /data/rayscout/misc-daemon.bak; sh -n /tmp/rayscout_misc_new && cat /tmp/rayscout_misc_new > /etc/init.d/misc-daemon && sync && rm -f /tmp/rayscout_misc_new"
			if out, err := runRootShell(adbPath, rootMode, cmd); err != nil {
				return fmt.Errorf("patching misc-daemon failed: %v (%s)", err, out)
			}
			return nil
		}
	}
	return fmt.Errorf("could not patch /etc/init.d/misc-daemon")
}

func uninstallRayScoutADB(adbPath string) error {
	rootMode := detectRootMode(adbPath)
	_, _ = runRootShell(adbPath, rootMode, "/data/rayscout/rayscout_daemon stop 2>/dev/null || killall rayscout 2>/dev/null || true")
	_, _ = runRootShell(adbPath, rootMode, "if [ -f /data/rayscout/misc-daemon.bak ]; then cat /data/rayscout/misc-daemon.bak > /etc/init.d/misc-daemon && sync; fi")
	_, err := runRootShell(adbPath, rootMode, "rm -rf /data/rayscout")
	return err
}

func setupUSBForwardAndOpen(adbPath string) {
	fmt.Println("\nSetting up USB port forwarding...")
	_, _ = runADB(adbPath, "forward", "tcp:8090", "tcp:8090")
	_, _ = runADB(adbPath, "forward", "tcp:8080", "tcp:8080")
	fmt.Println("  -> RayScout Dashboard : http://localhost:8090")
	fmt.Println("  -> EFF Rayhunter      : http://localhost:8080")
	openBrowser("http://localhost:8090")
}

func openBrowser(url string) {
	switch runtime.GOOS {
	case "windows":
		_ = exec.Command("rundll32", "url.dll,FileProtocolHandler", url).Start()
	case "darwin":
		_ = exec.Command("open", url).Start()
	default:
		_ = exec.Command("xdg-open", url).Start()
	}
}
