# InkFrame — Wiring & Pinout Guide

Target MCU: **ESP32-S3 dev board with 13 exposed GPIOs** (4 MB flash; PSRAM is not required and the firmware builds with it off).

The 13 available GPIOs are allocated so all six e-ink signals stay together on `GPIO8`–`GPIO13`, and the microSD card shares that SPI bus. `GPIO19`/`GPIO20` remain native USB for flashing and monitoring.

---

## 1. Power & Battery

| From | To | Notes |
| :--- | :--- | :--- |
| **3.7V LiPo (+)** | ESP32-S3 `B+` / `VBAT` | **Verify polarity with a multimeter before plugging in!** |
| **3.7V LiPo (-)** | ESP32-S3 `B-` / `GND` | Common ground |
| ESP32-S3 `3V3` | Inky 40-pin **Pin 1** (or **Pin 17**) | 3.3V rail |
| ESP32-S3 `3V3` | microSD Breakout `VCC` / `3V3` | Must be a **3.3V-native** breakout |
| ESP32-S3 `GND` | Inky **Pin 6** (or any GND) + microSD `GND` | Shared ground |

> **5 V is not used by the display.** The 7.3" 2025 schematic (PIM773) shows the
> panel FPC (pins 3, 38, 40 = `3V3`) and both on-board boost converters running
> from `3V3`. The only 5 V net is the Pi-header pass-through to the expansion
> header `JP2`. The QW/ST connectors are also 3.3 V. Do **not** connect 5 V to
> the ESP32 `3V3` pin.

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

## 3. microSD Card Breakout (shares `SPI2` with the display)

The 13-pin board does not have four spare GPIOs for a second SPI bus, so the card shares the display's `MOSI`/`SCLK`. Only `CS` and `MISO` are additional pins.

| ESP32-S3 Pin | Signal | microSD Breakout | Notes |
| :---: | :--- | :--- | :--- |
| **`GPIO7`** | `SD_CS` | `CS` | Chip select (active-low, idle high) |
| **`GPIO3`** | `SD_MISO` | `MISO` / `DO` | Shared SPI2 MISO (input; high-Z when `SD_CS` is high) |
| **`GPIO12`** | `SD_MOSI` | `MOSI` / `DI` | Shared with `EPD_MOSI` |
| **`GPIO13`** | `SD_SCLK` | `SCK` / `CLK` | Shared with `EPD_SCLK` |

> The SD driver must attach to the already-initialized `SPI2` bus with `spi_bus_add_device()`; calling `spi_bus_initialize()` again will fail. The EPD driver holds the bus during the DTM1 burst, so a card transfer issued then waits for it to finish.
>
> **Do not use the Inky HAT's `CE1` (40-pin pin 26) as `SD_CS`.** On the PIM773 schematic, `CE1` is the HAT EEPROM's write-protect, not a free chip select. Wire `SD_CS` (`GPIO7`) directly to the microSD breakout. The HAT's `MISO` (pin 21), `MOSI` (pin 19), and `SCLK` (pin 23) are safe to tap.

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
- **`GPIO19`, `GPIO20`**: Native USB-Serial/JTAG (`USB_D-` / `USB_D+`) for flashing and serial monitor.
- **`GPIO26`–`GPIO32`**: SPI flash (and PSRAM, if fitted). Never use these.

> **`GPIO3` is used for `SD_MISO`.** It is a JTAG-source strapping pin only at reset; with `SD_CS` high, the card leaves MISO high-Z during boot, so it does not change the boot mode.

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

/* microSD Card — shares SPI2 with the EPD */
#define SD_SPI_HOST         EPD_SPI_HOST
#define PIN_SD_CS           GPIO_NUM_7
#define PIN_SD_MOSI         PIN_EPD_MOSI
#define PIN_SD_SCLK         PIN_EPD_SCLK
#define PIN_SD_MISO         GPIO_NUM_3
```

---

## 8. GPIO Allocation Summary (13 pins)

| GPIO | Function | Notes |
| :---: | :--- | :--- |
| **1** | `VBAT_ADC` | 2:1 divider (470 kΩ / 470 kΩ) |
| **2** | `BTN_NEXT` | Active-low, internal pull-up |
| **3** | `SD_MISO` | Shared SPI2; input |
| **4** | `BTN_ORIENT` | Active-low, internal pull-up |
| **5** | `BTN_PREV` | Active-low, internal pull-up |
| **6** | `BTN_EXTRA` | Active-low, internal pull-up |
| **7** | `SD_CS` | Active-low, idle high |
| **8** | `EPD_BUSY` | Active-low |
| **9** | `EPD_RST` | Active-low reset |
| **10** | `EPD_DC` | Command/data |
| **11** | `EPD_CS` | Active-low |
| **12** | `EPD_MOSI` + `SD_MOSI` | Shared SPI2 |
| **13** | `EPD_SCLK` + `SD_SCLK` | Shared SPI2 |
