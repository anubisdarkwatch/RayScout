# 3D-Printable Orbic RC400L + XIAO ESP32-S3 Piggyback Mount

Snap-fit cradle that clips cleanly around the middle of an **Orbic RC400L** hotspot (leaving the screen, power button, and USB-C port clear) and holds:
* **Seeed Studio XIAO ESP32-S3** (or **Wio-SX1262 + XIAO ESP32-S3** stack) with front **USB-C cutout** and rear **LoRa antenna notch**.
* **Optional 0.96" SSD1306 I2C OLED** display right beside the XIAO with an internal wire pass-through channel to `D4/D5` (`GPIO5/6`).

## Files
* `orbic-xiao-mount.stl` — Ready to drop into **OrcaSlicer / PrusaSlicer / Bambu Studio / Cura**.
* `orbic-xiao-mount.scad` — Parametric OpenSCAD source (tweak `orbic_width`, `orbic_thick`, or `clip_lip` for your printer's tolerance).
* `generate_stl.py` — Regenerates `orbic-xiao-mount.stl` with pure Python.

## Recommended Print Settings
* **Material:** **PETG** (recommended for car-dash heat resistance & flexible snap-fit clips) or PLA+
* **Orientation:** Print on its side edge (Y-face down) so layer lines wrap continuously around the C-clip arms for maximum snap-fit strength — **zero supports needed!**
* **Layer Height:** `0.20 mm`
* **Walls:** `3` perimeters
* **Infill:** `20%` gyroid
