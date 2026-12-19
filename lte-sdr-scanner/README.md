# RayScout Passive LTE SDR Scanner (Powered by NoModem)

**Receive-only** 4G LTE mid-band cellular tower scanner for **Seeed XIAO ESP32-S3** and **LilyGO T-Deck / T-Deck Plus** — built on top of [**Jonathan Müller's NoModem**](https://github.com/jonathanmuller/NoModem) (`apps/cell_scan`, `esp_sdr`, `lte_phy`), licensed under **AGPL-3.0-or-later** (see [`LICENSE`](LICENSE) and [`third_party/README.md`](third_party/README.md)).

## Strictly Receive-Only
* Zero cellular transmit code is linked into either binary — enforced at link time by [`no_tx.cmake`](no_tx.cmake) (checks that no `esp_sdr_tx_*` or `esp_sdr_dac_*` symbols exist in the ELF).
* Requires **no cellular modem chip** and **no SIM card** — listens only to standard LTE broadcast channels (PSS/SSS/MIB/SIB1) across **1840–2690 MHz** (US mid-band **B2/B4/B25/B30/B66** and EU/Global **B1/B3/B7**).

## Two Targets, Both Standalone & Orbic Hub Ready
1. **Seeed XIAO ESP32-S3 (`sdkconfig.xiao`):**
   * Auto-detects optional 0.96" I2C SSD1306 OLED (`SDA=GPIO5`, `SCL=GPIO6`, `0x3C`) + onboard LED (`GPIO21`) + full USB-Serial `lte>` CLI (`scan`, `lock`, `xtal`, `selftest`, `preset us|eu|all`, `mode solo|hub`, `upload`, `setup`).
   * Hold **`B` (BOOT)** at power-on to launch the hardened WPA2 Setup Portal (`RayScout-LTE-Setup`, default password `rayscout`, customizable in NVS).
2. **LilyGO T-Deck / T-Deck Plus (`sdkconfig.tdeck`):**
   * Native 320×240 ST7789 color HUD showing live sweep progress, decoded LTE tower list (Band, MHz, PCI, Carrier/PLMN, TAC, Cell ID, Signal dB, SNR, and **ROGUE / BARRED** anomaly tags), and a live **Signal Lock Meter** (`L` or Trackball Click) for antenna aiming.
   * Press **`C`** (or hold Trackball Click at power-on) to open the WPA2 Setup Portal with a fresh hardware-random 8-character passcode displayed right on screen.

## How Zero-Conflict Wi-Fi + LTE SDR Works
Because `esp_sdr` takes direct low-level control of the ESP32-S3's RF front-end, RayScout runs a clean two-phase boot using `RTC_NOINIT_ATTR`:
* **Phase 1 (Setup / Hub Upload):** Runs *before* `esp_sdr_init()` on stock ESP-IDF Wi-Fi to serve the WPA2 setup portal or `POST` scanned LTE towers to your Orbic Hub (`/api/v1/ingest`), then soft-reboots (~150 ms) into Phase 2.
* **Phase 2 (Passive LTE SDR):** Never initializes Wi-Fi; runs pure receive-only NoModem `esp_sdr` + `cell_scan` on pristine RF hardware.

## Building with ESP-IDF 6.1.1 (Docker)
```sh
# XIAO ESP32-S3
docker run --rm -v "$PWD:/work" -w /work espressif/idf:v6.1.1 bash -c \
  '. "$IDF_PATH/export.sh" && idf.py -B build-xiao -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.xiao" set-target esp32s3 && idf.py -B build-xiao build'

# LilyGO T-Deck / T-Deck Plus
docker run --rm -v "$PWD:/work" -w /work espressif/idf:v6.1.1 bash -c \
  '. "$IDF_PATH/export.sh" && idf.py -B build-tdeck -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.tdeck" set-target esp32s3 && idf.py -B build-tdeck build'
```
