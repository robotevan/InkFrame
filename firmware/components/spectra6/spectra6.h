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

#ifndef __SPECTRA6_H__
#define __SPECTRA6_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"

#define SPECTRA6_WIDTH              800
#define SPECTRA6_HEIGHT             480
#define SPECTRA6_FRAME_BYTES        ((SPECTRA6_WIDTH / 2) * SPECTRA6_HEIGHT)
#define SPECTRA6_DMA_CHUNK_BYTES    4000 /* 10 scanlines; <= 4092 B single GDMA desc */
#define SPECTRA6_MAX_COLOUR         6
#define SPECTRA6_DEFAULT_TIMEOUT_MS 40000

/* Native 4-bit Spectra 6 pixel nibbles (0x4 is unused) */
typedef enum {
    SPECTRA6_BLACK  = 0x0,
    SPECTRA6_WHITE  = 0x1,
    SPECTRA6_YELLOW = 0x2,
    SPECTRA6_RED    = 0x3,
    SPECTRA6_BLUE   = 0x5,
    SPECTRA6_GREEN  = 0x6,
} spectra6_colour_t;

/* Optional hook to wait for BUSY pin (e.g., light sleep in battery apps) */
typedef esp_err_t (*spectra6_wait_busy_cb_t)(gpio_num_t busy_gpio,
                                             uint32_t timeout_ms,
                                             void *user_ctx);

typedef struct spectra6_config_st {
    spi_host_device_t       spi_host;        /* SPI host (e.g. SPI2_HOST) */
    int                     clock_speed_hz;  /* SPI clock in Hz */

    gpio_num_t              mosi_gpio;
    gpio_num_t              miso_gpio;       /* shared-bus MISO; GPIO_NUM_NC if unused */
    gpio_num_t              sclk_gpio;
    gpio_num_t              cs_gpio;
    gpio_num_t              dc_gpio;
    gpio_num_t              rst_gpio;
    gpio_num_t              busy_gpio;

    uint32_t                busy_timeout_ms; /* 0 = SPECTRA6_DEFAULT_TIMEOUT_MS */
    spectra6_colour_t       border_colour;

    spectra6_wait_busy_cb_t wait_busy_cb;    /* Optional; NULL = default wait */
    void                   *user_ctx;
} spectra6_config_t;

typedef struct spectra6_st {
    spi_device_handle_t     spi;             /* SPI device attached to the panel */

    gpio_num_t              mosi_gpio;
    gpio_num_t              sclk_gpio;
    gpio_num_t              cs_gpio;
    gpio_num_t              dc_gpio;
    gpio_num_t              rst_gpio;
    gpio_num_t              busy_gpio;

    uint16_t                width;
    uint16_t                height;
    uint32_t                busy_timeout_ms;
    spectra6_colour_t       border_colour;

    spectra6_wait_busy_cb_t wait_busy_cb;
    void                   *user_ctx;

    bool                    initialized;
    bool                    deep_sleeping;
} spectra6_t;

esp_err_t
spectra6_init(spectra6_t *spectra, const spectra6_config_t *config);

esp_err_t
spectra6_refresh(spectra6_t *spectra);

esp_err_t
spectra6_draw_frame(spectra6_t *spectra, const uint8_t *buf, size_t len);

esp_err_t
spectra6_callibrate(spectra6_t *spectra);

/*
 * Draw a solid black calibration rectangle (`rect_w` x `rect_h` pixels,
 * centered and shifted by `offset_x` / `offset_y`) on a white screen.
 */
esp_err_t
spectra6_draw_rect_calibrate(spectra6_t *spectra,
                             uint16_t rect_w,
                             uint16_t rect_h,
                             int16_t offset_x,
                             int16_t offset_y);

esp_err_t
spectra6_fill(spectra6_t *spectra, spectra6_colour_t colour);

esp_err_t
spectra6_set_deepsleep(spectra6_t *spectra);

/* endif __SPECTRA6_H__ */
#endif
