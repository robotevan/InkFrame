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

#include "board_config.h"
#include "esp_log.h"
#include "sdcard.h"
#include "spectra6.h"

static const char *TAG = "inkframe";

void app_main(void)
{
    esp_err_t rc = ESP_OK;
    spectra6_config_t epd_cfg = {0};
    spectra6_t epd = {0};
    sdcard_config_t sd_cfg = {0};
    sdcard_t sd = {0};

    ESP_LOGI(TAG, "InkFrame booted on ESP32-S3");

    /* initialize Spectra 6 display */
    epd_cfg.spi_host       = EPD_SPI_HOST;
    epd_cfg.clock_speed_hz = EPD_SPI_CLOCK_HZ;
    epd_cfg.mosi_gpio      = PIN_EPD_MOSI;
    epd_cfg.miso_gpio      = PIN_SD_MISO;   /* shared bus: microSD MISO */
    epd_cfg.sclk_gpio      = PIN_EPD_SCLK;
    epd_cfg.cs_gpio        = PIN_EPD_CS;
    epd_cfg.dc_gpio        = PIN_EPD_DC;
    epd_cfg.rst_gpio       = PIN_EPD_RST;
    epd_cfg.busy_gpio      = PIN_EPD_BUSY;
    epd_cfg.border_colour  = SPECTRA6_WHITE;

    rc = spectra6_init(&epd, &epd_cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_init failed: %s", esp_err_to_name(rc));
        return;
    }

    /* draw the 6-band calibration pattern (black, white, yellow, red, blue, green) */
    rc = spectra6_callibrate(&epd);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_callibrate failed: %s", esp_err_to_name(rc));
        return;
    }

    ESP_LOGI(TAG, "Calibration pattern drawn");

    /* mount the microSD card (shared SPI2 bus is owned by the EPD) */
    sd_cfg.spi_host    = SD_SPI_HOST;
    sd_cfg.cs_gpio     = PIN_SD_CS;
    sd_cfg.mount_point = SD_MOUNT_POINT;
    sd_cfg.max_files   = SDCARD_DEFAULT_MAX_FILES;

    rc = sdcard_init(&sd, &sd_cfg);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "microSD not available: %s", esp_err_to_name(rc));
        return;
    }
}
