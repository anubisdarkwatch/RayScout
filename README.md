<p align="center">
  <img src="assets/rayscout-logo.jpg" alt="RayScout Logo" width="260" />
</p>

<h1 align="center">RayScout</h1>

<p align="center">
  <a href="https://anubisdarkwatch.github.io/RayScout/"><strong>⚡ Open One-Click XIAO ESP32-S3 Web Flasher</strong></a> &nbsp;•&nbsp;
  <a href="https://github.com/anubisdarkwatch/RayScout/releases/latest"><strong>📦 Download Orbic One-Click Installer</strong></a>
</p>

**Turn your EFF Rayhunter Orbic RC400L hotspot into a pocketable RF situational awareness, counter-surveillance, and multi-band wardriving rig — with zero Linux commands required to install.**

RayScout runs cleanly side-by-side with [**EFF Rayhunter**](https://github.com/EFForg/rayhunter) (and optionally [**DagShell**](https://github.com/dagnazty/DagShell)) on the Orbic RC400L. It works **100% standalone** out of the box for dual-band Wi-Fi, cellular monitoring, and wardriving, and automatically expands to **BLE 5.0, 2.4 GHz Wi-Fi probe/deauth sniffing, and 915 MHz LoRa** the moment you power on an optional **Seeed Studio XIAO ESP32-S3** or **Wio-SX1262** companion board.

---

## Hardware Capabilities

| Mode | Hardware | What It Monitors & Does |
| :--- | :--- | :--- |
| **Standalone Core** | **Orbic RC400L** (with EFF Rayhunter) | Dual-band **2.4 GHz & 5 GHz Wi-Fi AP scanning** (with offline OUI vendor lookup & full **ASTM F3411 / OpenDroneID** drone + pilot coordinate decoding), **multi-port SIM-less LTE/GSM/WCDMA/NR cell-tower scanner**, live **EFF Rayhunter sentinel banner** (warnings, QMDL size, battery %, 5-bar cellular signal), **Flock Safety ALPR & Raven Acoustic Sensor passive detection** (Wi-Fi/BLE/OUI/UUID rules, diamond map pins, Google Earth KML folder & ATAK `a-s-G-E-S` CoT), **Evil-Twin / Known-Network Watchdog**, **Co-Moving Tracker**, **Search/Sort/Click-to-Inspect Spectrum**, **Hands-Free Car Audio/Voice Alerts**, **Live Drive Telemetry**, **Live Dark Street Map & RF Radar**, and **WiGLE v1.6 / GeoJSON / Google Earth 3D KML** export + **One-Click Upload All** (WiGLE + WDGWars + Wardrift). |
| **+ BLE & Probe Companion** | **Seeed XIAO ESP32-S3** *(Multi-XIAO supported)* | Adds **BLE 5.0 scanning** (zero-noise **Apple AirTag/FindMy Continuity `0x12/0x19`** filtering + **Tracker Proximity Trend Panel**, BLE `0xFFFA` OpenDroneID capture, GATT UUIDs), **2.4 GHz Wi-Fi Probe Request Profiler** + **deauth flood detection**, **no-code `RayScout-Setup` captive portal** (Wi-Fi + Multi-XIAO role selector), **auto-detect 0.96" I2C SSD1306 OLED Pocket HUD** (`GPIO5/6`), **LED + piezo buzzer**, and optional **UART GPS** (`GPIO43/44`). |
| **+ Sub-GHz LoRa Relay** | **Seeed Wio-SX1262 + XIAO ESP32-S3** | Everything above **plus** **915 MHz LoRa off-grid alert relaying**, passive **Meshtastic header decoding**, **Wi-Fi OTA firmware updates**, and an optional standalone **Pocket LoRa Alert Pager** role (second Wio-SX1262 + OLED buzzes in your pocket when your car Orbic detects a threat!). |
| **+ Pocket Cyberdeck + LoRa + GPS** | **LilyGO T-Deck / T-Deck Plus** | **All-in-one handheld sensor + color HUD** (`tdeck-cyberdeck/`, 1-click Web Flasher!): feeds **BLE 5.0 + AirTags + 915 MHz SX1262 LoRa + auto-baud built-in GPS** into the Orbic, renders a live 2.8" IPS **EFF Rayhunter Sentinel / Radar / Trackers / Geiger** HUD with **QWERTY keyboard + trackball**, and toggles to an **Off-Grid 915 MHz LoRa Pager** (`P`)! |
| **+ 5" Tactical Touchscreen HUD** | **M5Stack Tab5 (1280×720)** *(or CoreS3 / Tablet)* | Dedicated `M5Unified` 720p touchscreen HUD (`tab5-hud/`) with live **EFF Rayhunter Sentinel bar**, concentric **RF Radar**, **Tracker list**, and **1W Speaker Geiger Counter Foxhunt** mode! Any tablet/Pi can also use **`http://192.168.1.1:8090/?hud=1`**. |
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

## Quick Start: Installing on Your Orbic RC400L (No Linux Skills Needed)

### Prerequisites
* An **Orbic RC400L** hotspot already running [**EFF Rayhunter**](https://github.com/EFForg/rayhunter) (with USB ADB / root access enabled).
* A Windows PC with **ADB** installed (`scoop install adb` or `winget install Google.PlatformTools`).
* A **data-capable USB-C cable** (some charging-only cables will not detect ADB).

### Step 1 — Get or Build `RayScout-Installer.exe`
* **Easiest:** Download `RayScout-Installer.exe` from the **Releases** page (if published), **or**
* **Build from source** (requires Go 1.22+ via `scoop install go` or `winget install GoLang.Go`):
  ```powershell
  git clone https://github.com/anubisdarkwatch/RayScout.git
  cd RayScout
  .\scripts\build-orbic.ps1 -IncludeWindows
  ```
  This cross-compiles the static ARMv7 Orbic binary and bundles everything (binary, `rules.json`, default config, and boot script) into a single **`dist\RayScout-Installer.exe`**.

### Step 2 — One-Click Flash Over USB
1. Power on your Orbic RC400L and plug it into your PC via USB-C.
2. Double-click **`dist\RayScout-Installer.exe`**.
3. Confirm it shows **`Orbic RC400L detected via USB`** and your root method (`direct`, `rootshell`, or `nc24`).
4. Choose:
   * **`[1] Install / Update RayScout on Orbic`** — installs to `/data/rayscout`, opens firewall ports `8090` & `10110`, sets up auto-start on boot, and leaves EFF Rayhunter completely untouched.
   * **`[2] Temporary Test Run`** — runs until your next reboot without modifying boot scripts.
5. The installer automatically forwards USB ports and opens **`http://localhost:8090`** in your browser!

> **Updating later:** Running option `[1]` again safely upgrades the binary while keeping your existing `/data/rayscout/config.json` (saved WiGLE, WDGWars, and Wardrift credentials).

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

### 1. Zero-Code Wi-Fi Setup (Captive Portal — Recommended)
Pre-built XIAO `.bin` firmwares from **GitHub Releases** need **zero coding**:
1. Power on your freshly flashed XIAO ESP32-S3 (or hold the `B` BOOT button during power-on).
2. Connect your phone to the **`RayScout-Setup`** Wi-Fi network and open **`http://192.168.4.1`**.
3. Enter your Orbic's 2.4 GHz Wi-Fi SSID & password and tap **Save & Reboot** (stored permanently in ESP32 NVS flash).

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
