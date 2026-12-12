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

#ifndef __SDCARD_H__
#define __SDCARD_H__

#include <stdbool.h>
#include <stddef.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"
#include "sdmmc_cmd.h"

#define SDCARD_DEFAULT_FREQ_KHZ   10000
#define SDCARD_DEFAULT_MAX_FILES  5
#define SDCARD_MOUNT_POINT_MAX    16

typedef struct sdcard_config_st {
    /*
     * SPI bus that is already initialized. The microSD card shares the
     * display's MOSI/SCLK, so the EPD driver must call spi_bus_initialize()
     * before sdcard_init(). Only CS and MISO are card-specific.
     */
    spi_host_device_t spi_host;
    gpio_num_t        cs_gpio;
    const char       *mount_point;   /* e.g. "/sdcard" */

    int               max_freq_khz;  /* 0 = SDCARD_DEFAULT_FREQ_KHZ */
    int               max_files;     /* 0 = SDCARD_DEFAULT_MAX_FILES */
    bool              format_if_mount_failed;
} sdcard_config_t;

typedef struct sdcard_st {
    sdmmc_card_t *card;
    char          mount_point[SDCARD_MOUNT_POINT_MAX];
    bool          mounted;
} sdcard_t;

/*
 * Mount the card and register it with VFS. The SPI bus must already be up.
 * After a successful mount, use standard POSIX/stdio calls under the mount
 * point (fopen, opendir, ...).
 *
 * Both devices share MOSI/SCLK. The EPD driver holds the bus for the whole
 * DTM1 burst, so a card transaction issued during a refresh will block until
 * that burst finishes; keep card access out of the refresh path.
 */
esp_err_t
sdcard_init(sdcard_t *sdcard, const sdcard_config_t *config);

esp_err_t
sdcard_deinit(sdcard_t *sdcard);

bool
sdcard_is_mounted(const sdcard_t *sdcard);

const sdmmc_card_t *
sdcard_get_card(const sdcard_t *sdcard);

/* endif __SDCARD_H__ */
#endif
