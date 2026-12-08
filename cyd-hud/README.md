# RayScout CYD HUD (`cyd-hud`)

Pocket **320×240 touchscreen HUD & passive RF companion** for **Cheap Yellow Display (CYD)** ESP32 boards — bringing the full RayScout OS (6 touch screens, RGB threat beacon LED, speaker alert chimes, Orbic Hub telemetry, and Standalone Passive Wi-Fi/BLE Radar) to ~$12 hardware.

## Supported Boards

| PlatformIO Env | Board Silkscreen | Screen | Touch | Backlight | RGB LED (R/G/B) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `cyd_32_cap` | `ESP32-2432S032` V1.2 | 3.2" `240×320` ST7789 IPS | **GT911 Capacitive** (`SDA=33, SCL=32, RST=25, INT=21`) | `GPIO27` | `4 / 16 / 17` |
| `cyd_28_e32r28t` | `2.8" ESP32-32E Resistance Touch` (`E32R28T`) | 2.8" `240×320` ILI9341 | **XPT2046 Resistive** (`CS=33, CLK=25, MOSI=32, MISO=39, IRQ=36`) | `GPIO21` | `22 / 16 / 17` |
| `cyd_28_classic` | `ESP32-2432S028R` (Classic CYD) | 2.8" `240×320` ILI9341 | **XPT2046 Resistive** (`CS=33, CLK=25, MOSI=32, MISO=39, IRQ=36`) | `GPIO21` | `4 / 16 / 17` |
| `cyd_24_phantom` | `GUITION ESP32-2432S024R` (2.4" Rabbit-Labs Phantom) | 2.4" `240×320` ILI9341 | **Auto CST820 / GT911 / Shared-HSPI XPT2046** (`CS=33`) | `GPIO27` | `4 / 16 / 17` |

## Features
- **6 Touch Screens:** Home Bento Dashboard, Alerts, Nodes & Trackers (AirTag/Tile/SmartTag/Chipolo/OpenDroneID), Spectrum + Geiger Hunt Waterfall, Polar RF Radar, and Quick Panel.
- **Dual Mode (Orbic Hub OR Standalone Solo):**
  - **Hub Mode:** Connects over Wi-Fi to your Orbic RC400L (`http://192.168.1.1:8090`), streams live EFF Rayhunter Stingray alerts & cellular telemetry, and uploads passive BLE scans back to the hub.
  - **Standalone Solo Mode:** Works with **zero Orbic required** — passively scans 2.4 GHz Wi-Fi & BLE trackers/drones locally right on the CYD.
- **RGB Threat Beacon LED:** Breathing cyan/green = all clear, amber = warning/tracker, flashing crimson = high Stingray alert (toggleable on Quick Panel).
- **Audio Alert Chimes:** Connect a small JST speaker to the `SPEAK`/`SPEAKER` port (`GPIO26`) for tactile clicks and threat sirens (mute toggle on Quick Panel).
- **1-Tap Screen & Touch Calibration:** Built-in **Flip 180°**, **Invert Colors**, and a **4-Corner Resistive Touch Calibration Wizard** (`Quick Panel → Calib`, Setup screen, or **double-tap the physical `BOOT` button** anytime — saved to NVS).
- **CYD Battery Monitoring:** Reads live LiPo battery `%` & voltage automatically on `E32R28T` (`GPIO34`), and auto-detects an optional `2×100kΩ` voltage divider on exposed `IO35` for `ESP32-2432S032` / `ESP32-2432S024R` / `ESP32-2432S028R`.
- **Captive Portal Setup (`RayScout-CYD-Setup`):** Automatically scans nearby Wi-Fi networks so you can pick your Orbic SSID from a dropdown on your phone (`http://192.168.4.1`). Hold **BOOT (`GPIO0`)** at startup or tap **Wi-Fi AP** in Quick Panel anytime to reconfigure.

## Build & Flash

```bash
# 3.2" Capacitive CYD (ESP32-2432S032 V1.2)
pio run -e cyd_32_cap -t upload

# 2.8" ESP32-32E Resistive CYD (E32R28T)
pio run -e cyd_28_e32r28t -t upload

# Classic 2.8" CYD (ESP32-2432S028R)
pio run -e cyd_28_classic -t upload

# 2.4" Rabbit-Labs Phantom (GUITION ESP32-2432S024R)
pio run -e cyd_24_phantom -t upload
```

Every build also outputs a merged single-file `firmware-factory.bin` (at offset `0x0`) ready for 1-click browser flashing with **ESP Web Tools**.
