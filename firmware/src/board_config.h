/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2026 Evan Pelletier
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef __BOARD_CONFIG_H__
#define __BOARD_CONFIG_H__

#include "driver/gpio.h"
#include "driver/spi_master.h"

/*
 * High-side peripheral power switch (BC327 PNP on 3V3 -> Inky Pin 1 / SD).
 * Active-low: drive LOW to power Inky + SD ON; isolate (external 100 kOhm
 * base-emitter pull-up to 3V3) to cut peripheral power in deep sleep.
 * Set INKFRAME_USE_PERIPH_PWR_SW to 0 if peripherals are wired straight to 3V3.
 */
#define INKFRAME_USE_PERIPH_PWR_SW  1
#define PIN_PERIPH_PWR_EN           GPIO_NUM_1

/* Buttons (RTC GPIOs, active-low to GND, internal RTC pull-up) */
#define PIN_BTN_NEXT                GPIO_NUM_2
#define PIN_BTN_ORIENT              GPIO_NUM_4
#define PIN_BTN_PREV                GPIO_NUM_5 /* optional, unused */

/*
 * E-Ink Display — Spectra 6 (SPI2, all on one side: GPIO8-13)
 *
 * These are NOT the ESP32-S3 SPI2 IOMUX pins (9-14). ESP-IDF detects the
 * mismatch and routes SPI2 through the GPIO matrix, which is fine at 2 MHz
 * and keeps all six display signals together. The manual CS/DC/RST pins are
 * plain GPIOs and do not conflict with the peripheral's default IOMUX pins.
 */
#define EPD_SPI_HOST                SPI2_HOST
#define EPD_SPI_CLOCK_HZ            (2 * 1000 * 1000)
#define PIN_EPD_BUSY                GPIO_NUM_8
#define PIN_EPD_RST                 GPIO_NUM_9
#define PIN_EPD_DC                  GPIO_NUM_10
#define PIN_EPD_CS                  GPIO_NUM_11
#define PIN_EPD_MOSI                GPIO_NUM_12
#define PIN_EPD_SCLK                GPIO_NUM_13

/*
 * microSD Card — shares SPI2 with the EPD (13-pin board has no room for a
 * second bus). MOSI/SCLK are the EPD's; only CS and MISO are extra.
 *
 * The SD driver must attach to the already-initialized SPI2 bus with
 * spi_bus_add_device(); do not call spi_bus_initialize() for SPI2 again.
 */
#define SD_SPI_HOST                 EPD_SPI_HOST
#define SD_SPI_CLOCK_KHZ            10000
#define SD_MOUNT_POINT              "/sdcard"
#define PIN_SD_CS                   GPIO_NUM_7
#define PIN_SD_MOSI                 PIN_EPD_MOSI
#define PIN_SD_SCLK                 PIN_EPD_SCLK
#define PIN_SD_MISO                 GPIO_NUM_6

/* Runtime defaults */
#define DEFAULT_REFRESH_INTERVAL_MIN (24 * 60) /* Once per day (1440 min) */
#define INKFRAME_RUN_CALIBRATION     0 /* Set to 1 to draw the 6-band colour calibration pattern */
#define INKFRAME_RUN_FRAME_CALIB     1 /* Set to 1 to draw the frame-offset alignment rectangle */
#define INKFRAME_FRAME_RECT_W        699 /* 5 3/8" (683 px) + 1/8" (16 px) bleed @ 127 PPI */
#define INKFRAME_FRAME_RECT_H        445 /* 3 3/8" (429 px) + 1/8" (16 px) bleed @ 127 PPI */
#define INKFRAME_FRAME_OFFSET_X      15  /* Shifted right 3 mm (+15 px @ 5 px/mm); L=65, R=763 */
#define INKFRAME_FRAME_OFFSET_Y      16  /* Shifted down 1/8" (+16 px); bottom lands at y=477/479 */
#define INKFRAME_DEBUG_NO_SLEEP      0 /* Set to 1 to disable light/deep sleep (keeps USB alive) */

/* endif __BOARD_CONFIG_H__ */
#endif
