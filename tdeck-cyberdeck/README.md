# RayScout Pocket Cyberdeck — LilyGO T-Deck & T-Deck Plus

Turn your **LilyGO T-Deck Plus** (`ESP32-S3 + 2.8" IPS + QWERTY Keyboard + Trackball + 915 MHz SX1262 LoRa + Built-in GPS`) into an all-in-one RayScout **Sensor + Live HUD + Geiger Counter + Off-Grid LoRa Pager**!

## One-Click Browser Flashing (Easiest)
Open the **RayScout Web Flasher** in Chrome or Edge:
**https://anubisdarkwatch.github.io/RayScout/**

Click **Flash LilyGO T-Deck / T-Deck Plus**!
*(Tip: If your T-Deck doesn't auto-enter bootloader, hold down the **Trackball Center Click** button while flipping the side power switch ON, then release and click Flash.)*

## Two Built-In Modes (Press `P` Anytime to Switch!)
1. **Cyberdeck Mode (Default — Orbic Wi-Fi):**
   * Feeds your T-Deck Plus's **built-in GPS** (auto-detects `38400` MIA-M10Q or `9600` L76K), **BLE 5.0** (zero-noise Apple AirTag Continuity, Tile, SmartTag, BLE `0xFFFA` OpenDroneID), and **915 MHz SX1262 LoRa** straight into your Orbic RC400L!
   * Live **EFF Rayhunter Sentinel** banner + **4 Color HUD Tabs** (`1:RADAR`, `2:ALERT`, `3:TRACK`, `4:HUNT` Geiger Foxhunt).
2. **Off-Grid 915 MHz LoRa Pager Mode (`P`):**
   * Zero Wi-Fi required — leave your Orbic + Wio-SX1262 in your car or backpack and receive live Rayhunter/AirTag/Drone alerts up to a mile away!

## Keyboard & Trackball Controls
| Key / Control | Action |
| :--- | :--- |
| **`1` / `2` / `3` / `4`** | Jump to **RADAR**, **ALERTS**, **TRACKERS**, or **GEIGER HUNT** |
| **Trackball Left / Right** | Cycle tabs |
| **Trackball Up / Down** *(or `W`/`S`)* | Select Tracker or Alert row |
| **Trackball Click** *(or `Enter`)* | Lock selected device in **Geiger Foxhunt Mode** |
| **`P`** | Toggle **Cyberdeck (Orbic Wi-Fi)** ↔ **Off-Grid 915 MHz LoRa Pager** |
| **`B`** | Cycle Screen + QWERTY Keyboard backlight brightness |
| **`C`** | Open **Wi-Fi Setup** (type directly on QWERTY keyboard OR use `RayScout-TDeck-Setup` phone portal) |
