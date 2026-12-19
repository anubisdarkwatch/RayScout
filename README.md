<p align="center">
  <img src="assets/rayscout-logo.jpg" alt="RayScout Logo" width="260" />
</p>

<h1 align="center">RayScout</h1>

<p align="center">
  <a href="https://anubisdarkwatch.github.io/RayScout/"><strong>⚡ Open One-Click ESP32 / T-Deck / CYD Web Flasher</strong></a> &nbsp;•&nbsp;
  <a href="https://github.com/anubisdarkwatch/RayScout/releases/latest"><strong>📦 Download Orbic One-Click Installer</strong></a>
</p>

**Turn your EFF Rayhunter Orbic RC400L hotspot into a pocketable RF situational awareness, counter-surveillance, and multi-band wardriving rig — with zero Linux commands required to install.**

RayScout runs cleanly side-by-side with [**EFF Rayhunter**](https://github.com/EFForg/rayhunter) (and optionally [**DagShell**](https://github.com/dagnazty/DagShell)) on the Orbic RC400L. It works **100% standalone** out of the box for dual-band Wi-Fi, cellular monitoring, and wardriving, and automatically expands to **BLE 5.0, 2.4 GHz Wi-Fi probe/deauth sniffing, and 915 MHz LoRa** the moment you power on an optional **Seeed Studio XIAO ESP32-S3** or **Wio-SX1262** companion board.

---

## Hardware Capabilities

| Mode | Hardware | What It Monitors & Does |
| :--- | :--- | :--- |
| **Standalone Core** | **Orbic RC400L** (with EFF Rayhunter) | **Native on-device `128×128` RGB565 LCD HUD** (`/dev/fb0` — RayScout Owl boot splash, live Status/Alerts/Node screens right underneath EFF Rayhunter's native green/red top bar, physical **Menu** button cycling, auto-popup on `HIGH` alerts, optional battery idle sleep & live Web UI mirror), dual-band **2.4 GHz & 5 GHz Wi-Fi AP scanning** (with offline OUI vendor lookup & full **ASTM F3411 / OpenDroneID** drone + pilot coordinate decoding), **multi-port SIM-less LTE/GSM/WCDMA/NR cell-tower scanner**, live **EFF Rayhunter sentinel banner** (warnings, QMDL size, battery %, 5-bar cellular signal), **Flock Safety ALPR & Raven Acoustic Sensor passive detection** (Wi-Fi/BLE/OUI/UUID rules, diamond map pins, Google Earth KML folder & ATAK `a-s-G-E-S` CoT), **Evil-Twin / Known-Network Watchdog**, **Co-Moving Tracker**, **Search/Sort/Click-to-Inspect Spectrum**, **Hands-Free Car Audio/Voice Alerts**, **Live Drive Telemetry**, **Live Dark Street Map & RF Radar**, and **WiGLE v1.6 / GeoJSON / Google Earth 3D KML** export + **One-Click Upload All** (WiGLE + WDGWars + Wardrift). |
| **+ BLE & Probe Companion** | **Seeed XIAO ESP32-S3** *(Multi-XIAO supported)* | Adds **BLE 5.0 scanning** (zero-noise **Apple AirTag/FindMy Continuity `0x12/0x19`** filtering + **Tracker Proximity Trend Panel**, BLE `0xFFFA` OpenDroneID capture, GATT UUIDs), **2.4 GHz Wi-Fi Probe Request Profiler** + **deauth flood detection**, **no-code `RayScout-Setup` captive portal** (Wi-Fi + Multi-XIAO role selector), **auto-detect 0.96" I2C SSD1306 OLED Pocket HUD** (`GPIO5/6`), **LED + piezo buzzer**, and optional **UART GPS** (`GPIO43/44`). |
| **+ Sub-GHz LoRa Relay** | **Seeed Wio-SX1262 + XIAO ESP32-S3** | Everything above **plus** **915 MHz LoRa off-grid alert relaying**, passive **Meshtastic header decoding**, **Wi-Fi OTA firmware updates**, and an optional standalone **Pocket LoRa Alert Pager** role (second Wio-SX1262 + OLED buzzes in your pocket when your car Orbic detects a threat!). |
| **+ Pocket Cyberdeck + LoRa + GPS + LTE SDR** | **LilyGO T-Deck / T-Deck Plus** | **All-in-one Dual-Boot handheld (`ota_0` RayScout OS + `ota_1` NoModem LTE SDR, 1-click Web Flasher!):** feeds **BLE 5.0 + AirTags + 915 MHz SX1262 LoRa + auto-baud built-in GPS** into the Orbic, renders a live 2.8" IPS **EFF Rayhunter Sentinel / Radar / Trackers / Geiger** HUD with **QWERTY keyboard + trackball**, toggles to an **Off-Grid 915 MHz LoRa Pager** (`P`), and switches in <1s into the built-in **NoModem Passive 4G LTE SDR Scanner** (tap **LTE SDR** in Quick Panel or press `X`; press `R` to return to RayScout OS)! |
| **+ 5" Tactical Touchscreen HUD** | **M5Stack Tab5 (1280×720)** *(or CoreS3 / Tablet)* | Dedicated `M5Unified` 720p touchscreen HUD (`tab5-hud/`) with official **RayScout Owl splash**, live **EFF Rayhunter Sentinel bar**, concentric **RF Radar**, **Tracker list**, and **1W Speaker Geiger Counter Foxhunt** mode! Any tablet/Pi can also use **`http://192.168.1.1:8090/?hud=1`**. |
| **+ ~$12 Budget Touch HUD** | **Cheap Yellow Display (CYD) & 2.4" Rabbit-Labs Phantom** | Full 6-screen RayScout OS touch HUD (`cyd-hud/`, 1-click Web Flasher!) for **3.2" Capacitive (`ESP32-2432S032`)**, **2.8" `E32R28T`**, **2.8" Classic (`ESP32-2432S028R`)**, and **2.4" Rabbit-Labs Phantom (`GUITION ESP32-2432S024R`)**. Works linked to your Orbic Hub **or** in **Standalone Solo Mode** (passive Wi-Fi + BLE AirTag/Tile/OpenDroneID scanning), with **RGB threat beacon LED**, **GPIO26 speaker chimes**, **CYD battery monitoring**, and **4-corner resistive touch calibration** (double-tap `BOOT`). |
| **+ SIM-Less Passive LTE SDR** | **Seeed XIAO ESP32-S3** or **LilyGO T-Deck Plus** *(Powered by NoModem)* | **Modem-less, SIM-less, receive-only 4G LTE mid-band scanner** (`lte-sdr-scanner/`, AGPL-3.0, 1-click Web Flasher!) built on [**Jonathan Müller's NoModem**](https://github.com/jonathanmuller/NoModem): sweeps **1840–2690 MHz** (US **B2/B4/B25/B30/B66** & EU **B1/B3/B7**) across all carriers simultaneously, decodes **PCI, PLMN, TAC, Cell ID, SIB1, Signal dB & SNR**, flags **Rogue/Test PLMNs (`001-01`/`999-99`)** and **Barred Cells**, renders a live **T-Deck Color HUD + Signal Lock Meter** or **XIAO OLED**, and optionally uploads discovered towers to your Orbic Hub via `/api/v1/ingest`! |
| **+ 3D-Printable Rig Mount** | **PETG / PLA+** (`hardware/3d-print/`) | Parametric snap-fit piggyback cradle (`orbic-xiao-mount.stl` & `.scad`) that clips a XIAO ESP32-S3 / Wio-SX1262 + optional 0.96" OLED cleanly onto your Orbic RC400L with zero supports. |

```text
┌────────────────────────────────────────────────────────────────────┐
│                    ORBIC RC400L (Standalone Hub)                   │
│  • EFF Rayhunter Bridge (:8080) — live warnings, battery & GPS     │
│  • Dual-Band Wi-Fi Scanner (2.4 & 5 GHz + Beacon Remote ID IEs)    │
│  • Non-Exclusive Modem AT Cell Poller (never touches /dev/diag)    │
│  • Co-Moving Device Tracker + Cell Anomaly Differ + rules.json     │
│  • WiGLE v1.6 CSV / GeoJSON + WiGLE, WDGWars & Wardrift Uploaders  │
│  • Offline Web Dashboard (:8090) + Phone NMEA GPS Listener (:10110)│
└─────────────────────────────────▲──────────────────────────────────┘
                                  │ Wi-Fi HTTP POST (/api/v1/ingest)
                                  │ (Returns pending LoRa alert queue)
┌─────────────────────────────────┴──────────────────────────────────┐
│         OPTIONAL: Seeed XIAO ESP32-S3 (+ Wio-SX1262 Kit)           │
│  • Time-sliced BLE 5.0 Scanner + 2.4 GHz Wi-Fi Probe/Deauth Sniffer│
│  • Optional Wio-SX1262 (915 MHz LoRa alert TX & passive RX)        │
│  • Optional UART GPS module on free XIAO pins (RX=44, TX=43)       │
└────────────────────────────────────────────────────────────────────┘
```

---

## Quick Start: Installing on Your Orbic RC400L (Zero Linux • Zero ADB Drivers)

### Prerequisites
* An **Orbic RC400L** (stock Verizon/Kajeet or already running [**EFF Rayhunter**](https://github.com/EFForg/rayhunter)).
* A **Windows, macOS, or Linux** PC (no Linux VM, no WSL, no ADB drivers required — connects directly over USB RNDIS or Orbic Wi-Fi at `192.168.1.1`, with automatic ADB fallback if enabled).
* A **data-capable USB-C cable** and the Orbic's 8-character Admin Password (shown on the Orbic screen or under the battery).

### Step 1 — Download `RayScout-Installer`
* **Easiest:** Open [**anubisdarkwatch.github.io/RayScout**](https://anubisdarkwatch.github.io/RayScout/) (auto-detects your OS) or grab the latest binary from [**GitHub Releases**](https://github.com/anubisdarkwatch/RayScout/releases/latest) (`RayScout-Installer-windows-amd64.exe`, `darwin-arm64`, or `linux-amd64`).
* **Build from source** (Go 1.22+):
  ```powershell
  git clone https://github.com/anubisdarkwatch/RayScout.git
  cd RayScout
  .\scripts\build-orbic.ps1 -IncludeWindows
  ```

### Step 2 — One-Click Setup Menu
1. Power on your Orbic RC400L, plug it in via USB-C (wait ~15s for `192.168.1.1`), and run **`RayScout-Installer`**.
2. Choose what you need:
   * **`[2] Install / Upgrade EFF Rayhunter on Stock Orbic`** — automatically fetches & runs EFF's official native installer right from Windows/macOS/Linux.
   * **`[1] Install / Update RayScout on Orbic`** — installs `/data/rayscout`, lets you name each Orbic (`RayScout-Orbic-2`, etc.), sets your **Multi-Orbic Mesh role**, checks `/data` free space, preserves your existing `config.json`, and wires persistent boot auto-start alongside EFF Rayhunter.
   * **`[4] Switch Cellular Carrier / APN (+ IoT Data Saver Guard)`** — unlock non-Verizon SIMs (**T-Mobile / Tello**, **AT&T**, **Hologram.io**, or any custom APN) with automatic backups!
3. Open **`http://192.168.1.1:8090`** in your browser!

---

## Native Orbic RC400L 128×128 On-Device LCD HUD (Coexists With EFF Rayhunter)

RayScout renders a pure-Go, zero-dependency **5-screen Tactical Cyber-HUD** straight onto the Orbic RC400L's built-in `128×128` RGB565 LCD (`/dev/fb0`) — stopping only the stock hotspot menu while **leaving EFF Rayhunter untouched** (with its live green/red indicator strip preserved cleanly across the top edge!):

1. **Owl Splash** — Metallic RayScout Owl Logo framed by cyan tactical corner brackets on boot.
2. **Main Status** — Color-coded threat banner (`ALL CLEAR` green / `WARN ALERT` amber / `HIGH ALERT` red), 3 live metric tiles (**Wi-Fi / BLE / Cell**), open alert count, and a live smooth **millivolt battery gauge** (with USB charging bolt).
3. **Active Alerts** — Auto-pops on any new `HIGH` or EFF Rayhunter cellular warning with category header, 2-line wrapped alert title, timestamp, and `HOLD:ACK` cue. Acknowledged alerts persist across restarts and reboots.
4. **Node Info** — Node name, 4-bar cellular signal icon + live carrier (`LTE: ...`), active Mesh peer count, GPS fix status, live battery gauge, and EFF Rayhunter QMDL capture size.
5. **Wi-Fi & Access** — Reads your Orbic's live hotspot SSID & Wi-Fi/Admin password (`/tmp/hostapd_wlan0.conf`) plus `192.168.1.1:8090`, with a **Hide Pass (Video Privacy Mode)** toggle for filming!

### On-Device 2-Button Controls & Web UI Mirror

| Orbic Button | Press | Action |
| :--- | :--- | :--- |
| **Menu** (top/side) | Short press | **Next screen** (`Status → Alerts → Node → Wi-Fi → Owl`) / step forward through alerts |
| **Power** (front) | Short press | **Previous screen** / step backward through alerts (or wake LCD if asleep) |
| **Menu** (top/side) | **Hold (~0.8s)** | **Status or Alerts (with open alerts):** **Ack ALL open alerts** (`ALL ACKED`)<br>**Wi-Fi & Access:** Toggle Hide / Show Password (Video Privacy Mode)<br>**Status (clear) / Node / Owl:** Instant backlight-only stealth LCD sleep |

Click the **`Orbic LCD`** button in the Web UI (`http://192.168.1.1:8090`) anytime for a live `128×128` screen mirror, remote screen controls, **Keep Rayhunter Top Bar** toggle, optional auto-cycle & battery idle-sleep timers, or to toggle the HUD **OFF** and restore the stock Orbic menu in 1 click.

---

## Custom Notification Center (Pushover & `ntfy` + Watchlist)

Under **Integrations & Settings → Custom Notification Center**, RayScout supports **Pushover (`pushover.net`)** and **`ntfy` (`ntfy.sh` or self-hosted)** side-by-side alongside Discord, Telegram, and ATAK CoT:
* **Pushover:** Enter your User Key + App API Token (supports per-Orbic app channels!), optional **Smart Auto Sounds** per threat category (`siren` for IMSI/Rayhunter, `alien` for Flock/Axon ALPR, `bugle` for Wi-Fi attacks, `cosmic` for Watchlist, `falling` for Low Battery), and optional **Emergency Priority (`2`)** to break through Silent / Do Not Disturb on `HIGH` alerts.
* **`ntfy`:** Paste any `https://ntfy.sh/<topic>` or self-hosted URL + optional **Bearer Token** or `user:pass` Basic Auth; sends category emoji tags, severity priority, and one-tap **Google Maps** links whenever GPS is locked.
* **Custom Filters & Watchlist:** Toggle notifications across **8 alert categories** (including **Orbic Low Battery %**), set minimum severity & per-device cooldowns, add **Custom Watchlist Triggers** (any MAC, OUI, SSID, BLE name, or keyword with its own label/sound), and verify every channel in 1 click with **Send Test Alert (All Channels)**.

---

## Cellular Carrier / APN Unlock & IoT Data Saver Guard

The stock Orbic RC400L web UI ignores custom APN changes, locking the modem to Verizon/Kajeet profiles. Using option **`[4]`** in `RayScout-Installer` (inspired by [Trevor's Orbic carrier-switching guide](https://gist.github.com/trevormjaymes/45ab8e596bf3a1ba858ef92e6b27909b)):
1. **Auto-inspects** your inserted SIM (`AT+CIMI`, `AT+COPS?`, `AT+CGDCONT?`) and saves automatic `.bak` backups of `/usrdata/data/qcmap/mobileap_cfg.xml`, `/data/mobileap_cfg.xml`, and original PDP contexts (`/data/rayscout/pdp_backup.txt`).
2. **Applies verified profiles** cleanly with 3-second AT spacing:
   * **T-Mobile / Tello / Mint / US Mobile Lightspeed** (`fast.t-mobile.com`)
   * **AT&T / AT&T Prepaid / Cricket** (`nxtgenphone`)
   * **Verizon / US Mobile Warp / Visible** (`vzwinternet` + `VZWAPP` + `VZWEMERGENCY`)
   * **Hologram.io IoT SIM** (`hologram` + Roaming ON) or **Custom APN** (e.g., Telnyx `data00.telnyx`)
3. **Optional IoT Data Saver Guard (Perfect for Low-Cap / 10 MB Hologram SIMs!):** Adds a persistent `iptables`/`ip6tables` rule (`DROP bridge0 → rmnet+`) plus `127.0.0.1 mobile.vzw.com` in `/etc/hosts`. Phones, laptops, Tab5, T-Deck, and XIAOs on Orbic Wi-Fi burn **0 bytes** of your cellular SIM cap (and Verizon's 30-second balance check is silenced), while **RayScout itself** still sends ~3 KB Pushover/`ntfy` alerts live over LTE!

---

## Bonus Side Quest: Opt-In Orbic RC400L Web UI DOOM Controller 🎮

Built for fun on top of [**dc336/Orbic_RC400L_DOOM**](https://github.com/dc336/Orbic_RC400L_DOOM), RayScout includes a **100% opt-in DOOM Web Controller & Live LCD Mirror** — completely hidden unless `/data/doom/doom` and `/data/doom/doom1.wad` exist on your Orbic (zero boot scripts modified!):
* **Auto-Detects `/data/doom/`:** When installed, a red **`DOOM`** button appears in the RayScout header.
* **Automatic Flicker-Free Launch & ST7735S LCD Wake:** Tapping **Launch DOOM** cleanly stops the `start_qt_daemon` watchdog (eliminating home-screen flashing), wakes the Orbic's ST7735S LCD panel out of sleep (`sleep_mode=1`, `display_on=1`, `bl_gpio=1`), and launches DOOM straight onto the 128×128 screen.
* **Live 128×128 LCD Mirror + Phone Touch & PC Keyboard Gamepad:** Streams live RGB565 frames from `/dev/fb0` (`/api/v1/doom/frame`) right above a touch D-Pad / Fire / Use / Weapon bar (or play with `WASD`/Arrows, `Space` Fire, `E` Use, `Shift` Run, `1`–`5` Weapons) — sending low-latency key events over localhost UDP (`127.0.0.1:6666`) so you never have to poke the Reset pinhole under the battery cover!
* **1-Click Clean Exit (No Reboot Needed):** Tapping **Exit DOOM (Restore Rayhunter)** stops DOOM and restarts `start_qt_daemon` + `rayhunter_daemon` automatically.

---

## Accessing the Dashboard (PC vs. Phone)

| Device | Connection | RayScout URL | EFF Rayhunter URL |
| :--- | :--- | :--- | :--- |
| **Phone / Tablet** | Connected to Orbic Wi-Fi AP | `http://192.168.1.1:8090` | `http://192.168.1.1:8080` |
| **PC (over USB)** | USB-C cable (via Installer option `[3]`) | `http://localhost:8090` | `http://localhost:8080` |

> **Note:** On your phone, always use **`http://192.168.1.1:8090`** (not `localhost`, which points to the phone itself).

---

## Phone GPS Setup for Wardriving (WiGLE, WDGWars & Wardrift)

Because the Orbic RC400L has no built-in GPS receiver, RayScout listens for standard **NMEA-0183** GPS streams on port **`10110`** (UDP & TCP) — and automatically forwards valid GPS fixes to **EFF Rayhunter's `/api/gps`** as well.

1. Install a lightweight NMEA GPS streamer app on your phone:
   * **Android (Google Play):** *Share GPS: NMEA, gpsd & KML*
   * **Android (F-Droid / Open Source):** *gpsdRelay* or *GPSd Forwarder*
   * **iPhone (App Store):** *GPS2IP* (or *GPS2IP Lite*)
2. Connect your phone to your Orbic's Wi-Fi hotspot.
3. Add a new **NMEA** stream in the app:
   * **Protocol:** `UDP Client` (or `TCP Client`)
   * **Host / IP:** `192.168.1.1`
   * **Port:** `10110`
4. Start streaming — the **`GPS: No Fix`** badge on `http://192.168.1.1:8090` will turn **green** within seconds, and `GPS-TAGGED` observations will begin recording.

### Exporting & Uploading Wardriving Sessions
From `http://192.168.1.1:8090`, you can either **download files straight to your phone** or configure **one-click direct uploads** in the **Integrations & Settings** tab:
* **Download WiGLE v1.6 CSV** — Contains GPS-tagged `WIFI`, `BLE`, and `LTE`/`GSM`/`NR` observations in a single spec-compliant `WigleWifi-1.6` file.
* **Download GeoJSON** — Ready for QGIS, geojson.io, uMap, and community mapping tools.
* **Download Google Earth 3D KML** — Full 3D `.kml` tour with your GPS drive route, RF pins, security alerts, and altitude-extruded OpenDroneID drone + pilot placemarks.
* **One-Click Upload All** — Push your current session to every configured service in one tap: **WiGLE (`wigle.net`)**, **Watch Dogs Go Wars (`wdgwars.pl`)**, and **Wardrift (`wardrift.net`)**.

---

## Optional: Flashing the Seeed XIAO ESP32-S3 / Wio-SX1262 Companion

Adding a XIAO ESP32-S3 takes ~2 minutes and unlocks **BLE 5.0**, **2.4 GHz Wi-Fi probe requests**, **deauth flood detection**, and (on the Wio-SX1262 kit) **915 MHz LoRa**.

### 1. Zero-Code Wi-Fi Setup (WPA2 Captive Portal — Recommended)
Pre-built XIAO `.bin` firmwares from the **Web Flasher** and **GitHub Releases** need **zero coding**:
1. Power on your freshly flashed XIAO ESP32-S3 (once configured, hold the `B` BOOT button during power-on to intentionally re-enter setup — configured nodes will **not** auto-open the Setup AP if your Orbic is turned off or out of range).
2. Connect your phone to the WPA2-protected **`RayScout-Setup`** Wi-Fi network (default password: **`rayscout`**, customizable in the portal; screen-equipped companions like **T-Deck**, **CYD**, and **Tab5** generate a fresh one-time 8-character WPA2 passcode displayed directly on screen) and open **`http://192.168.4.1`**.
3. Enter your Orbic's 2.4 GHz Wi-Fi SSID & password (saved passwords are never pre-filled or disclosed by the portal — leave the password field blank when changing other settings to keep your saved password) and tap **Save & Reboot**.

*(Developers building from source can also copy `xiao-sensor/include/secrets.example.h` to gitignored `xiao-sensor/include/secrets.h` to bake in default credentials.)*

### Hardware Pinout Reference (Wio-SX1262 + XIAO ESP32-S3)
| Subsystem | Pins (ESP32-S3 GPIO) | Notes |
| :--- | :--- | :--- |
| **Wio-SX1262 SPI** | `SCK=7`, `MISO=8`, `MOSI=9` | Native B2B connector |
| **Wio-SX1262 Control** | `CS=41`, `BUSY=40`, `DIO1=39`, `RST=42` | 906.875 MHz US default, 1.8V TCXO, DIO2 RF switch |
| **Optional UART GPS** | `TX=43`, `RX=44` (9600 baud) | Free XIAO UART pins for Seeed L76K / BN-220 / ATGM336H |
| **Optional 0.96" OLED HUD** | `SDA=5` (`D4`), `SCL=6` (`D5`) | Auto-detected SSD1306 (`0x3C`) — displays live Wi-Fi/BLE/Cell/Alert HUD |
| **Status LED & Buzzer** | `LED=21` (onboard), `Buzzer=1` (`D0`) | Heartbeat blink on sync; rapid flash/chirp on Warn/High alerts |

### 2. Flash with PlatformIO
Install PlatformIO (`pip install --user platformio`), plug in your XIAO board via USB-C, and run:
```powershell
cd xiao-sensor

# For the bare Seeed Studio XIAO ESP32-S3:
python -m platformio run -e xiao_esp32s3 -t upload

# For the Seeed Studio Wio-SX1262 + XIAO ESP32-S3 kit:
python -m platformio run -e xiao_esp32s3_sx1262 -t upload
```

**Bootloader tip (if `esptool` cannot auto-reset):**
1. **Hold** the tiny **`B` (BOOT)** button on the XIAO.
2. While holding `B`, **tap `R` (RESET)** (or unplug/replug USB-C), then release `B`.
3. Run the upload command above, and **tap `R` once** after flashing completes to boot into RayScout!

---

## Customizing Detection Rules (`rules.json`)

You can edit passive signature rules live from the **Signature Rules** tab in the Web UI (no restart required). Rules support matching by:
* `radio_types`: `WIFI`, `BLE`, `WIFI_PROBE`, `LTE`, `GSM`, `LORA`
* `ouis`: 3-octet MAC prefixes (e.g., `"60:60:1F"`)
* `name_substrings`: Case-insensitive SSID or BLE name substrings
* `vendor_ies`: 802.11 Beacon Vendor-Specific IE OUIs (e.g., `"FA:0B:BC"` for ASTM F3411 Drone Remote ID)
* `mfg_ids`: BLE Company IDs (e.g., `"0x004C"`)
* `tracker_tags`: Verified BLE tracker payload tags (e.g., `"airtag_separated"` from Apple Continuity `0x12/0x19` inspection — filters out ordinary iPhones/Macs)
* `service_uuids`: BLE GATT Service UUIDs (e.g., `"FFFA"`, `"FEED"`, `"FD5A"`)

---

## Local Desktop Demo Mode

Want to preview the UI, simulated Co-Moving alerts, Remote ID hits, and WiGLE CSV export on Windows without an Orbic?
```powershell
.\scripts\build-orbic.ps1 -IncludeWindows
.\Launch-Demo.bat
```
Then open **`http://localhost:8090`**.

---

## Ethical & Passive-Only Notice

RayScout is strictly a **passive** radio-frequency awareness, security research, and wardriving logging tool. It only listens to publicly broadcast beacons, advertisements, and cellular control-plane telemetry — it does not jam, deauthenticate, intercept private traffic, or connect to unauthorized networks. Use responsibly and in compliance with local laws.
