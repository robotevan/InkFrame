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

#include "spectra6.h"
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "hal/spi_types.h"

static const char *TAG = "spectra6";

/* EL673 (Spectra 6 / GDEP073E01) command registers */
#define EL673_REG_PSR           0x00 /* Panel Setting */
#define EL673_REG_PWR           0x01 /* Power Setting */
#define EL673_REG_POF           0x02 /* Power Off */
#define EL673_REG_POFS          0x03 /* Power Off Sequence Setting */
#define EL673_REG_PON           0x04 /* Power On */
#define EL673_REG_BTST1         0x05 /* Booster Soft Start 1 */
#define EL673_REG_BTST2         0x06 /* Booster Soft Start 2 */
#define EL673_REG_DSLP          0x07 /* Deep Sleep (send check code 0xA5) */
#define EL673_REG_BTST3         0x08 /* Booster Soft Start 3 */
#define EL673_REG_DTM1          0x10 /* Data Start Transmission 1 (4bpp pixel stream) */
#define EL673_REG_DSP           0x11 /* Data Stop */
#define EL673_REG_DRF           0x12 /* Display Refresh */
#define EL673_REG_PLL           0x30 /* PLL Control (frame rate / refresh speed) */
#define EL673_REG_CDI           0x50 /* VCOM and Data Interval Setting */
#define EL673_REG_TCON          0x60 /* TCON Setting */
#define EL673_REG_TRES          0x61 /* Resolution Setting (800x480) */
#define EL673_REG_REV           0x70 /* Revision */
#define EL673_REG_VDCS          0x82 /* VCOM DC Setting */
#define EL673_REG_PTLW          0x83 /* Partial Window */
#define EL673_REG_CMDH          0xAA /* Command H (vendor init unlock) */
#define EL673_REG_PWS           0xE3 /* Power Saving */

/* Common register values / flags */
#define EL673_DSLP_CHECK_CODE   0xA5
#define EL673_DRF_FULL          0x00
#define EL673_DRF_PARTIAL       0x01
#define EL673_PLL_NORMAL        0x08 /* Dynamic frame rate (best color saturation) */
#define EL673_PLL_MEDIUM        0x04 /* Fixed 75 Hz */
#define EL673_PLL_FAST          0x07 /* Fixed 120 Hz */
#define EL673_PTLW_DISABLE      0x00
#define EL673_PTLW_ENABLE       0x01
#define EL673_CDI_BORDER_FLOAT  0xFF

esp_err_t
spectra6_init (spectra6_t *spectra, const spectra6_config_t *config)
{
    esp_err_t rc = ESP_OK;
    gpio_config_t out_cfg = {0};
    gpio_config_t in_cfg = {0};
    spi_bus_config_t bus_config = {0};
    spi_device_interface_config_t device_config = {0};

    if (spectra == NULL || config == NULL) {
        ESP_LOGD(TAG, "spectra6_init: invalid argument (NULL pointer)");
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGD(TAG, "Initializing Spectra 6 (host=%d, clk=%d Hz, mosi=%d, sclk=%d, cs=%d, dc=%d, rst=%d, busy=%d)",
             config->spi_host, config->clock_speed_hz,
             config->mosi_gpio, config->sclk_gpio, config->cs_gpio,
             config->dc_gpio, config->rst_gpio, config->busy_gpio);

    /* initialize gpio output */
    out_cfg.pin_bit_mask = (1ULL << config->dc_gpio) | (1ULL << config->rst_gpio);
    out_cfg.mode         = GPIO_MODE_OUTPUT;
    out_cfg.pull_up_en   = GPIO_PULLUP_DISABLE;
    out_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    out_cfg.intr_type    = GPIO_INTR_DISABLE;

    rc = gpio_config(&out_cfg);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "Output GPIO config failed: %s", esp_err_to_name(rc));
        return rc;
    }

    gpio_set_level(config->dc_gpio, 0);
    gpio_set_level(config->rst_gpio, 1);

    /* initialize gpio input */
    in_cfg.pin_bit_mask  = (1ULL << config->busy_gpio);
    in_cfg.mode          = GPIO_MODE_INPUT;
    in_cfg.pull_up_en    = GPIO_PULLUP_DISABLE;
    in_cfg.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    in_cfg.intr_type     = GPIO_INTR_DISABLE;

    rc = gpio_config(&in_cfg);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "Input GPIO config failed: %s", esp_err_to_name(rc));
        return rc;
    }

    /* initialize spi bus */
    bus_config.mosi_io_num     = config->mosi_gpio;
    bus_config.miso_io_num     = GPIO_NUM_NC;
    bus_config.sclk_io_num     = config->sclk_gpio;
    bus_config.quadwp_io_num   = GPIO_NUM_NC;
    bus_config.quadhd_io_num   = GPIO_NUM_NC;
    bus_config.max_transfer_sz = 4096;

    rc = spi_bus_initialize(config->spi_host,
                            &bus_config,
                            SPI_DMA_CH_AUTO);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(rc));
        return rc;
    }

    /* initialize spi device */
    device_config.clock_speed_hz = config->clock_speed_hz;
    device_config.mode           = 0;
    device_config.spics_io_num   = config->cs_gpio;
    device_config.queue_size     = 1;

    rc = spi_bus_add_device(config->spi_host,
                            &device_config,
                            &spectra->spi);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(rc));
        spi_bus_free(config->spi_host);
        return rc;
    }

    /* set spectra device info */
    spectra->dc_gpio         = config->dc_gpio;
    spectra->rst_gpio        = config->rst_gpio;
    spectra->busy_gpio       = config->busy_gpio;
    spectra->width           = SPECTRA6_WIDTH;
    spectra->height          = SPECTRA6_HEIGHT;
    spectra->busy_timeout_ms = config->busy_timeout_ms
                                   ? config->busy_timeout_ms
                                   : SPECTRA6_DEFAULT_TIMEOUT_MS;
    spectra->border_color    = config->border_color;
    spectra->wait_busy_cb    = config->wait_busy_cb;
    spectra->user_ctx        = config->user_ctx;
    spectra->initialized     = true;
    spectra->deep_sleeping   = false;

    ESP_LOGD(TAG, "Spectra 6 initialized (%ux%u, timeout=%lu ms)",
             spectra->width, spectra->height,
             (unsigned long)spectra->busy_timeout_ms);

    return rc;
}
              

esp_err_t
spectra6_set_deepsleep (void);

esp_err_t
speectra6_wakeup_deepsleep (void);


