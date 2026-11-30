# RayScout Tactical HUD — M5Stack Tab5 (1280×720) & CoreS3

Turn an **M5Stack Tab5** (5-inch 1280×720 IPS capacitive touchscreen + ESP32-P4 + ESP32-C6 Wi-Fi 6 + 1W speaker + removable NP-F550 battery) into a dedicated car-mount or handheld RF dashboard for your Orbic RC400L RayScout Hub!

## Features
* **Zero-Code Wi-Fi Setup:** On first boot (or hold touchscreen at power-on), join **`RayScout-Tab5-Setup`** on your phone and open `http://192.168.4.1` to enter your Orbic hotspot SSID & password.
* **EFF Rayhunter Sentinel Bar:** Giant color-coded banner (Green `ALL CLEAR`, Amber `WARN`, Red `HIGH ALERT`) + Orbic & Tab5 battery percentages.
* **4 Native Touch Tabs:**
  * **RADAR:** Live concentric RSSI RF radar (Wi-Fi, BLE, Cell, LoRa, OpenDroneID drones) + 6 large telemetry tiles.
  * **ALERTS:** Color-coded alerts with speaker chime on `HIGH` threats; tap any alert to launch Geiger Foxhunt.
  * **TRACKERS:** Dedicated AirTag / Tile / SmartTag / Chipolo proximity list (`CLOSER ↑` / `AWAY ↓`); tap any tracker to hunt it.
  * **GEIGER:** Full-screen RF signal hunter with rolling sparkline and live **1W speaker Geiger ticks** that speed up & pitch up as you walk closer!

## Flashing with PlatformIO
```powershell
cd tab5-hud

# For M5Stack Tab5 (5" 1280x720 ESP32-P4):
python -m platformio run -e m5stack_tab5 -t upload

# For M5Stack CoreS3 (2" 320x240 ESP32-S3):
python -m platformio run -e m5stack_cores3 -t upload
```

> **Tip:** Any Android tablet, Raspberry Pi touchscreen, or browser can also preview the exact same 1280×720 landscape dashboard by opening **`http://192.168.1.1:8090/?hud=1`** (or tapping **HUD Mode** in the Orbic web UI).
