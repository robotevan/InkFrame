# InkFrame — Wiring & Pinout Guide

Target MCU: **ESP32-S3FH4R2** (4 MB Quad Flash, 2 MB Quad PSRAM, native USB-Serial/JTAG).

All pins are assigned cleanly so all 6 e-ink display signals sit together on one side (`GPIO8`–`GPIO13`), skipping `GPIO0`/`GPIO3` strapping pins and leaving `GPIO19`/`GPIO20` free for USB-C flashing and monitoring.

---

## 1. Power & Battery

| From | To | Notes |
| :--- | :--- | :--- |
| **3.7V LiPo (+)** | ESP32-S3 `B+` / `VBAT` | **Verify polarity with a multimeter before plugging in!** |
| **3.7V LiPo (-)** | ESP32-S3 `B-` / `GND` | Common ground |
| ESP32-S3 `3V3` | Inky 40-pin **Pin 1** (or **Pin 17**) | 3.3V rail |
| ESP32-S3 `3V3` | microSD Breakout `VCC` / `3V3` | Must be a **3.3V-native** breakout |
| ESP32-S3 `GND` | Inky **Pin 6** (or any GND) + microSD `GND` | Shared ground |

---

## 2. E-Ink Display — Pimoroni Inky Impression 7.3" (`SPI2`, `GPIO8`–`GPIO13`)

All 6 display signals sit consecutively on one side of the ESP32-S3 board.

| ESP32-S3 Pin | Signal | Inky 40-Pin Header | Notes |
| :---: | :--- | :--- | :--- |
| **`GPIO8`** | `EPD_BUSY` | **Pin 11** (RPi GPIO 17) | Active-low; RTC GPIO (supports light-sleep wakeup) |
| **`GPIO9`** | `EPD_RST` | **Pin 13** (RPi GPIO 27) | Hardware reset (also wakes panel from `DSLP`) |
| **`GPIO10`** | `EPD_DC` | **Pin 15** (RPi GPIO 22) | Data (`1`) / Command (`0`) |
| **`GPIO11`** | `EPD_CS` | **Pin 24** (RPi GPIO 8 / CE0) | Chip select (active-low) |
| **`GPIO12`** | `EPD_MOSI` | **Pin 19** (RPi GPIO 10) | SPI2 MOSI |
| **`GPIO13`** | `EPD_SCLK` | **Pin 23** (RPi GPIO 11) | SPI2 SCLK |

*(MISO is not used by the Spectra 6 panel.)*

---

## 3. microSD Card Breakout (`SPI3`)

Dedicated SPI bus so SD reads and display DMA never contend on the same bus.

| ESP32-S3 Pin | Signal | microSD Breakout | Notes |
| :---: | :--- | :--- | :--- |
| **`GPIO14`** | `SD_CS` | `CS` | Chip select (active-low) |
| **`GPIO15`** | `SD_MOSI` | `MOSI` / `DI` | SPI3 MOSI |
| **`GPIO16`** | `SD_SCLK` | `SCK` / `CLK` | SPI3 SCLK |
| **`GPIO17`** | `SD_MISO` | `MISO` / `DO` | SPI3 MISO |

---

## 4. Buttons (Deep-Sleep `EXT1` Wakeup)

All button pins are **RTC GPIOs** wired **active-low to `GND`** (using the ESP32-S3's internal RTC pull-up—no external resistors required). You can wire either external tactile buttons on the back of your frame or the Inky's onboard side buttons.

| ESP32-S3 Pin | Function | Inky 40-Pin Header *(if using onboard buttons)* |
| :---: | :--- | :--- |
| **`GPIO2`** | **Next Image** | **Pin 29** (Button A / RPi GPIO 5) |
| **`GPIO4`** | **Toggle Landscape / Portrait** | **Pin 31** (Button B / RPi GPIO 6) |
| **`GPIO5`** | **Previous Image** *(optional)* | **Pin 36** (Button C / RPi GPIO 16) |
| **`GPIO6`** | **Force Refresh / Interval** *(optional)* | **Pin 18** (Button D / RPi GPIO 24) |

---

## 5. Battery Voltage Monitor *(Optional)*

| ESP32-S3 Pin | Signal | Circuit |
| :---: | :--- | :--- |
| **`GPIO1`** | `VBAT_ADC` (`ADC1_CH0`) | `VBAT` → **470 kΩ** → `GPIO1` → **470 kΩ** → `GND` (plus **0.1 µF** cap from `GPIO1` to `GND`) |

> **Warning:** Never connect `VBAT` (up to 4.2 V) directly to `GPIO1` (3.3 V max). Always use the 2:1 divider and multiply the calibrated ADC reading by 2 in firmware.

---

## 6. Reserved Pins (Do Not Use)

- **`GPIO0`**: BOOT strapping pin (must remain HIGH at boot).
- **`GPIO3`**: JTAG strapping pin (skipped to avoid boot quirks).
- **`GPIO19`, `GPIO20`**: Native USB-Serial/JTAG (`USB_D-` / `USB_D+`) for flashing and serial monitor.
- **`GPIO26`–`GPIO32`**: Internal Quad SPI Flash & PSRAM on `ESP32-S3FH4R2`.

---

## 7. Firmware Pin Defines (`board_config.h` reference)

```c
#pragma once
#include "driver/gpio.h"
#include "driver/spi_master.h"

/* Optional VBAT ADC (ADC1_CH0) */
#define PIN_VBAT_ADC        GPIO_NUM_1

/* Buttons (RTC GPIOs, active-low to GND, internal RTC pull-up) */
#define PIN_BTN_NEXT        GPIO_NUM_2
#define PIN_BTN_ORIENT      GPIO_NUM_4
#define PIN_BTN_PREV        GPIO_NUM_5
#define PIN_BTN_EXTRA       GPIO_NUM_6

/* E-Ink Display — Spectra 6 (SPI2, all on one side: GPIO8-13) */
#define EPD_SPI_HOST        SPI2_HOST
#define PIN_EPD_BUSY        GPIO_NUM_8
#define PIN_EPD_RST         GPIO_NUM_9
#define PIN_EPD_DC          GPIO_NUM_10
#define PIN_EPD_CS          GPIO_NUM_11
#define PIN_EPD_MOSI        GPIO_NUM_12
#define PIN_EPD_SCLK        GPIO_NUM_13

/* microSD Card (SPI3) */
#define SD_SPI_HOST         SPI3_HOST
#define PIN_SD_CS           GPIO_NUM_14
#define PIN_SD_MOSI         GPIO_NUM_15
#define PIN_SD_SCLK         GPIO_NUM_16
#define PIN_SD_MISO         GPIO_NUM_17
```
