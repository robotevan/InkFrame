# InkFrame — Wiring & Pinout Guide

Target MCU: **ESP32-S3 SuperMini (13 exposed GPIOs, 4 MB flash, no PSRAM)** driving a **Pimoroni Inky Impression 7.3" (2025 Spectra 6 / PIM773)** and a **3.3 V SPI microSD breakout**.

All ESP32-S3 signals connect to the **Inky's 40-pin header**, and the microSD reader connects solely to the **Inky's 10-pin side expansion header (`JP2`)** using the board's pass-through traces (`3.3V`, `GND`, `MOSI`, `CLK`, `MISO`, and `#4`). A `BC327` PNP high-side switch on `GPIO1` cuts `3.3V` to both the Inky and microSD reader during deep sleep (~0.1 mA total).

---

## 1. Power, Battery & `BC327` High-Side Switch (`GPIO1`)

| From | To | Notes |
| :--- | :--- | :--- |
| **3.7 V LiPo (+)** | ESP32-S3 `B+` / `VBAT` | **Verify polarity with a multimeter before plugging in!** (3.5–4.2 V; never apply 5 V to `B+`) |
| **3.7 V LiPo (-)** | ESP32-S3 `B-` / `GND` | Common ground |
| ESP32-S3 `GND` | Inky 40-pin **Pin 6** (or any GND) | Shared ground (passes through to 10-pin SD `GND`) |
| ESP32-S3 `3V3` | `BC327` **Emitter (`E`, right leg)** | Plus optional `33 µF` decoupling cap across `ESP32 3V3`–`GND` |
| ESP32-S3 **`GPIO1`** | `220 Ω` (or `330 Ω`) → `BC327` **Base (`B`, middle leg)** | Active-low (`PIN_PERIPH_PWR_EN`); `100 kΩ` pull-up from `Base` to `ESP32 3V3` keeps switch OFF in sleep |
| `BC327` **Collector (`C`, left leg)** | Inky 40-pin **Pin 1** (`3V3`) | Switched 3.3 V rail (feeds both Inky and 10-pin SD `3.3V`) |

```text
        ┌───────┐
        │ BC327 │   (TO-92 flat face facing you, legs down: C - B - E)
        └───┬───┘
         │  │  │
         C  B  E
         1  2  3

ESP32 3V3 ───────────────┬────────────────► BC327 Emitter (E, right leg)
                         │
                      100 kΩ   (keeps BC327 OFF during deep sleep & reset)
                         │
ESP32 GPIO1 ── 220 Ω ────┴────────────────► BC327 Base (B, middle leg)
            (or 330 Ω)
                                            BC327 Collector (C, left leg) ──► Inky 40-pin Pin 1 (3V3)
```

> **5 V is not used by the display.** On the PIM773 schematic, the panel FPC (pins 3, 38, 40 = `3V3`) and both on-board boost converters run from `3V3`. Do **not** connect 5 V to the ESP32 `3V3` pin.
>
> *If wiring directly to `3V3` without the `BC327`, connect `ESP32 3V3` straight to Inky Pin 1 and set `INKFRAME_USE_PERIPH_PWR_SW` to `0` in `firmware/src/board_config.h`.*

---

## 2. Inky Impression 7.3" — 40-Pin Header Diagram

**Orientation:** Pin 1 (`3.3V`, square pad) at the **bottom-left** (looking into the back of the Inky header with Pin 1 bottom-left).

```text
                                Inky Impression 7.3" (40-Pin Header)
                                        (Odd)          (Even)
                                       +-----+--------+-----+
                                  GND  | 39  |        | 40  |  GP21
                                 GP26  | 37  |        | 38  |  GP20
                                 GP19  | 35  |        | 36  |  BTN_C    --->  ESP32 GPIO5 (opt/unused)
                                 GP13  | 33  |        | 34  |  GND
         ESP32 GPIO4  <--- BTN_B       | 31  |        | 32  |  GP12
         ESP32 GPIO2  <--- BTN_A       | 29  |        | 30  |  GND
                                ID_SD  | 27  |        | 28  |  ID_SC
                                  GND  | 25  |        | 26  |  CE1 (DO NOT USE - EEPROM WP)
  ESP32 GPIO13 <--- SCLK (EPD+10-pin)  | 23  |        | 24  |  EPD_CS   --->  ESP32 GPIO11
  ESP32 GPIO6  <--- MISO (to 10-pin)   | 21  |        | 22  |  GP25
  ESP32 GPIO12 <--- MOSI (EPD+10-pin)  | 19  |        | 20  |  GND
                           (3V3)  3V3  | 17  |        | 18  |  GP24
         ESP32 GPIO10 <--- EPD_DC      | 15  |        | 16  |  GP23
         ESP32 GPIO9  <--- EPD_RST     | 13  |        | 14  |  GND
         ESP32 GPIO8  <--- EPD_BUSY    | 11  |        | 12  |  GP18
                                  GND  |  9  |        | 10  |  RXD
  ESP32 GPIO7  <--- #4/SD_CS (10-pin)  |  7  |        |  8  |  TXD
                                  SCL  |  5  |        |  6  |  GND      --->  ESP32 GND
                                  SDA  |  3  |        |  4  |  5V  (unused)
  BC327 Coll.  <--- 3V3  (EPD+10-pin)  | [1] |        |  2  |  5V  (unused)
                                       +-----+--------+-----+
```

---

## 3. E-Ink Display (`SPI2`, `GPIO8`–`GPIO13`)

All 6 display signals sit consecutively on one side of the ESP32-S3 board.

| ESP32-S3 Pin | Signal | Inky 40-Pin Header | Notes |
| :---: | :--- | :--- | :--- |
| **`GPIO8`** | `EPD_BUSY` | **Pin 11** (RPi GPIO 17) | Active-low; RTC GPIO (light-sleep wakeup during `DRF`) |
| **`GPIO9`** | `EPD_RST` | **Pin 13** (RPi GPIO 27) | Hardware reset (also wakes panel from `DSLP`) |
| **`GPIO10`** | `EPD_DC` | **Pin 15** (RPi GPIO 22) | Data (`1`) / Command (`0`) |
| **`GPIO11`** | `EPD_CS` | **Pin 24** (RPi GPIO 8 / CE0) | Chip select (active-low) |
| **`GPIO12`** | `EPD_MOSI` | **Pin 19** (RPi GPIO 10) | Shared SPI2 MOSI (also routed to 10-pin header) |
| **`GPIO13`** | `EPD_SCLK` | **Pin 23** (RPi GPIO 11) | Shared SPI2 SCLK (also routed to 10-pin header) |

*(MISO is not used by the Spectra 6 panel.)*

---

## 4. microSD Card Breakout (via Inky 10-Pin Side Header `JP2`)

The microSD reader connects **only** to the Inky's 10-pin side expansion header (`JP2`), using pass-through traces from the 40-pin header so no Y-splitters are needed:

```text
ESP32-S3                   Inky 40-pin           Inky 10-pin (JP2)     microSD Reader
--------                   -----------           -----------------     --------------
BC327 Collector ---------> Pin 1  (3V3)    ====> 3.3V  --------------> VCC / 3V3
GND             ---------> Pin 6  (GND)    ====> GND   --------------> GND
GPIO12          ---------> Pin 19 (MOSI)   ====> MOSI  --------------> MOSI / DI
GPIO13          ---------> Pin 23 (SCLK)   ====> CLK   --------------> SCK / CLK
GPIO6           ---------> Pin 21 (MISO)   ====> MISO  --------------> MISO / DO
GPIO7           ---------> Pin 7  (GP4/#4) ====> #4    --------------> CS
```

| ESP32-S3 Pin | Signal | Inky 40-Pin | Inky 10-Pin (`JP2`) | microSD Breakout | Notes |
| :---: | :--- | :---: | :---: | :--- | :--- |
| **`GPIO7`** | `SD_CS` | **Pin 7** (`GP4`) | **`#4`** | `CS` | Active-low; uses unused `#4` pass-through |
| **`GPIO6`** | `SD_MISO` | **Pin 21** | **`MISO`** | `MISO` / `DO` | Shared SPI2 MISO (avoids `GPIO3` strapping) |
| **`GPIO12`** | `SD_MOSI` | **Pin 19** | **`MOSI`** | `MOSI` / `DI` | Shared with `EPD_MOSI` |
| **`GPIO13`** | `SD_SCLK` | **Pin 23** | **`CLK`** | `SCK` / `CLK` | Shared with `EPD_SCLK` |

> **Do not use the Inky's `CE1` (40-pin Pin 26 / 10-pin `CE1`) as `SD_CS`.** On the PIM773 schematic, `CE1` is tied to the HAT EEPROM's write-protect (`WP`), not a free chip select. Use **`#4` (40-pin Pin 7)** instead.
>
> Use a **passive 3.3 V-only** microSD breakout (no 5 V LDO regulator or onboard LED).

---

## 5. Onboard Inky Side Buttons (Deep-Sleep `EXT1` Wakeup)

The Inky Impression's rear tactile side buttons are plain normally-open switches wired to `GND`, so they work even while the `BC327` has cut `3V3` to the Inky during deep sleep. The ESP32-S3 enables internal RTC pull-ups on these pins (no external resistors required).

| ESP32-S3 Pin | Signal | Function | Inky 40-Pin Header |
| :---: | :--- | :--- | :--- |
| **`GPIO2`** | `PIN_BTN_NEXT` | **Next Picture** (next shuffled image in current orientation) | **Pin 29** (`BTN_A` / RPi GPIO 5) |
| **`GPIO4`** | `PIN_BTN_ORIENT` | **Change Orientation** (flips `landscape ↔ portrait` and shows next image of that type) | **Pin 31** (`BTN_B` / RPi GPIO 6) |
| **`GPIO5`** | `PIN_BTN_PREV` | *(optional / unused)* | **Pin 36** (`BTN_C` / RPi GPIO 16) |

---

## 6. Reserved Pins (Do Not Use)

- **`GPIO0`**: BOOT strapping pin (must remain HIGH at boot; hold while pressing `RST` to flash from deep sleep).
- **`GPIO3`**: JTAG-source strapping pin (and tied to an onboard VBUS-detect divider on many ESP32-S3 SuperMini boards). Left unused.
- **`GPIO19`, `GPIO20`**: Native USB-Serial/JTAG (`USB_D-` / `USB_D+`) for flashing and serial monitor.
- **`GPIO26`–`GPIO32`**: SPI flash (and PSRAM, if fitted). Never use these.

---

## 7. Firmware Pin Defines (`firmware/src/board_config.h`)

```c
/* High-side peripheral power switch (BC327 PNP on 3V3 -> Inky Pin 1 / SD) */
#define INKFRAME_USE_PERIPH_PWR_SW  1
#define PIN_PERIPH_PWR_EN           GPIO_NUM_1

/* Buttons (RTC GPIOs, active-low to GND, internal RTC pull-up) */
#define PIN_BTN_NEXT                GPIO_NUM_2
#define PIN_BTN_ORIENT              GPIO_NUM_4
#define PIN_BTN_PREV                GPIO_NUM_5 /* optional, unused */

/* E-Ink Display — Spectra 6 (SPI2, all on one side: GPIO8-13) */
#define EPD_SPI_HOST                SPI2_HOST
#define PIN_EPD_BUSY                GPIO_NUM_8
#define PIN_EPD_RST                 GPIO_NUM_9
#define PIN_EPD_DC                  GPIO_NUM_10
#define PIN_EPD_CS                  GPIO_NUM_11
#define PIN_EPD_MOSI                GPIO_NUM_12
#define PIN_EPD_SCLK                GPIO_NUM_13

/* microSD Card — shares SPI2 with the EPD (via Inky 10-pin side header) */
#define SD_SPI_HOST                 EPD_SPI_HOST
#define PIN_SD_CS                   GPIO_NUM_7
#define PIN_SD_MOSI                 PIN_EPD_MOSI
#define PIN_SD_SCLK                 PIN_EPD_SCLK
#define PIN_SD_MISO                 GPIO_NUM_6
```

---

## 8. GPIO Allocation Summary (13 pins)

| GPIO | Function | Inky 40-Pin | Notes |
| :---: | :--- | :---: | :--- |
| **1** | `PERIPH_PWR_EN` | *(via `BC327` → Pin 1)* | Active-low (`220 Ω` to Base, `100 kΩ` pull-up to `3V3`) |
| **2** | `BTN_NEXT` | **Pin 29** (`BTN_A`) | Active-low to `GND`, internal RTC pull-up |
| **3** | *(unused)* | — | Reserved (JTAG strap / SuperMini VBUS divider) |
| **4** | `BTN_ORIENT` | **Pin 31** (`BTN_B`) | Active-low to `GND`, internal RTC pull-up |
| **5** | `BTN_PREV` *(optional)* | **Pin 36** (`BTN_C`) | Unused in firmware |
| **6** | `SD_MISO` | **Pin 21** (`MISO`) | Passes through to 10-pin `MISO` |
| **7** | `SD_CS` | **Pin 7** (`GP4` / `#4`) | Passes through to 10-pin `#4` |
| **8** | `EPD_BUSY` | **Pin 11** | Active-low, light-sleep wakeup during `DRF` |
| **9** | `EPD_RST` | **Pin 13** | Active-low hardware reset |
| **10** | `EPD_DC` | **Pin 15** | Command/data |
| **11** | `EPD_CS` | **Pin 24** | Active-low |
| **12** | `EPD_MOSI` + `SD_MOSI` | **Pin 19** (`MOSI`) | Shared SPI2 (passes through to 10-pin `MOSI`) |
| **13** | `EPD_SCLK` + `SD_SCLK` | **Pin 23** (`SCLK`) | Shared SPI2 (passes through to 10-pin `CLK`) |
