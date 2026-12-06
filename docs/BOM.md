# InkFrame — Bill of Materials (BOM)

## 1. Core Components (Required)

| Component | Qty | Notes | Status |
| :--- | :---: | :--- | :---: |
| **Pimoroni Inky Impression 7.3" (2025 Edition)** | 1 | 800×480 E Ink Spectra 6 (`E673`), 40-pin RPi HAT header + 4 side buttons | Owned |
| **ESP32-S3 Dev Board (with LiPo management)** | 1 | Built-in LiPo charger + 3.3V LDO; verify flash/PSRAM & `VBAT` pin via `esptool` | Owned |
| **3.7V LiPo Battery** | 1 | 2000–5000 mAh recommended (JST-PH 2-pin; **verify polarity** against your ESP32-S3 board before plugging in) | Owned |
| **3.3V SPI microSD Card Breakout** | 1 | Use a **3.3V-native** breakout (no 5V-only regulator) so it runs cleanly off the ESP32-S3 3.3V rail | Owned |
| **microSD Card** | 1 | 4–32 GB, formatted FAT32 (holds thousands of 192 KB `.ink` images) | Needed |

## 2. Wiring & Interconnects (Required)

| Component | Qty | Notes |
| :--- | :---: | :--- |
| **Jumper Wires (M-F / F-F, 20 cm)** | 1 set | ~12–16 wires to connect ESP32-S3 ↔ Inky 40-pin header & SD breakout |
| **2×20 (40-pin) Male Header** *(optional)* | 1 | Handy if you want to plug cleanly into the Inky's female HAT header |
| **USB-C Data Cable** | 1 | Must support data (not charge-only) for `idf.py flash monitor` |

## 3. Helpful Tools

- **Multimeter**: Essential for checking LiPo JST polarity and measuring deep-sleep current (µA/mA).
- **Soldering iron & solder**: For final compact wiring.
