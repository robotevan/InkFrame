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

#include <stdlib.h>

#include "board_config.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "power.h"
#include "sdcard.h"
#include "spectra6.h"
#include "storage.h"

static const char *TAG = "inkframe";

void app_main(void)
{
    esp_err_t rc = ESP_OK;
    power_wake_reason_t wake_reason = POWER_WAKE_COLD_BOOT;
    gpio_config_t sd_cs_cfg = {0};
    spectra6_config_t epd_cfg = {0};
    spectra6_t epd = {0};
    sdcard_config_t sd_cfg = {0};
    sdcard_t sd = {0};
    uint8_t *frame_buf = NULL;
    size_t frame_len = 0U;

#if INKFRAME_DEBUG_NO_SLEEP
    /* Give native USB-Serial/JTAG time to re-enumerate so early logs are visible */
    vTaskDelay(pdMS_TO_TICKS(1500));
#endif

    ESP_LOGI(TAG, "InkFrame booted on ESP32-S3");

    /* Classify wakeup cause and release deep-sleep GPIO holds */
    wake_reason = power_init();
    storage_rtc_init();

    if (wake_reason == POWER_WAKE_BTN_ORIENT) {
        storage_toggle_orientation();
    }

    /* Power on switched Inky + microSD 3.3 V rail before touching SPI pins */
    rc = power_periph_enable();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "power_periph_enable failed: %s", esp_err_to_name(rc));
        power_enter_deep_sleep(DEFAULT_REFRESH_INTERVAL_MIN);
    }

    /* Keep microSD deselected on the shared SPI2 bus during display init */
    sd_cs_cfg.pin_bit_mask = (1ULL << PIN_SD_CS);
    sd_cs_cfg.mode         = GPIO_MODE_OUTPUT;
    sd_cs_cfg.pull_up_en   = GPIO_PULLUP_DISABLE;
    sd_cs_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    sd_cs_cfg.intr_type    = GPIO_INTR_DISABLE;

    rc = gpio_config(&sd_cs_cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "SD CS gpio_config failed: %s", esp_err_to_name(rc));
        power_enter_deep_sleep(DEFAULT_REFRESH_INTERVAL_MIN);
    }
    gpio_set_level(PIN_SD_CS, 1);

    /* Initialize Spectra 6 display (owns SPI2 bus init, wakes panel from DSLP) */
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
    epd_cfg.wait_busy_cb   = power_wait_busy_light_sleep;

    rc = spectra6_init(&epd, &epd_cfg);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_init failed: %s", esp_err_to_name(rc));
        power_enter_deep_sleep(DEFAULT_REFRESH_INTERVAL_MIN);
    }

    /* Enable internal pull-up on shared SD MISO (required by SPI SD cards) */
    gpio_set_pull_mode(PIN_SD_MISO, GPIO_PULLUP_ONLY);

#if INKFRAME_RUN_CALIBRATION
    /* Draw the 6-band calibration pattern (black, white, yellow, red, blue, green) */
    rc = spectra6_callibrate(&epd);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_callibrate failed: %s", esp_err_to_name(rc));
    } else {
        ESP_LOGI(TAG, "Calibration pattern drawn");
    }
#elif INKFRAME_RUN_FRAME_CALIB
    /* Draw the physical frame-offset calibration rectangle + 10/50 px rulers */
    rc = spectra6_draw_rect_calibrate(&epd,
                                      INKFRAME_FRAME_RECT_W,
                                      INKFRAME_FRAME_RECT_H,
                                      INKFRAME_FRAME_OFFSET_X,
                                      INKFRAME_FRAME_OFFSET_Y);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "spectra6_draw_rect_calibrate failed: %s", esp_err_to_name(rc));
    } else {
        ESP_LOGI(TAG, "Frame alignment rectangle drawn (%ux%u, dx=%d, dy=%d)",
                 (unsigned)INKFRAME_FRAME_RECT_W,
                 (unsigned)INKFRAME_FRAME_RECT_H,
                 (int)INKFRAME_FRAME_OFFSET_X,
                 (int)INKFRAME_FRAME_OFFSET_Y);
    }
#else
    /* Mount microSD on shared SPI2, load 192 KB frame, and immediately unmount */
    sd_cfg.spi_host     = SD_SPI_HOST;
    sd_cfg.cs_gpio      = PIN_SD_CS;
    sd_cfg.mount_point  = SD_MOUNT_POINT;
    sd_cfg.max_freq_khz = SD_SPI_CLOCK_KHZ;
    sd_cfg.max_files    = SDCARD_DEFAULT_MAX_FILES;

    rc = sdcard_init(&sd, &sd_cfg);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "microSD mount failed (%s); keeping current display",
                 esp_err_to_name(rc));
    } else {
        rc = storage_load_next_frame(SD_MOUNT_POINT, &frame_buf, &frame_len);
        sdcard_deinit(&sd);
        gpio_set_level(PIN_SD_CS, 1);

        if (rc != ESP_OK || frame_buf == NULL) {
            ESP_LOGW(TAG, "No valid image loaded (%s); keeping current display",
                     esp_err_to_name(rc));
        } else {
            rc = spectra6_draw_frame(&epd, frame_buf, frame_len);
            free(frame_buf);
            frame_buf = NULL;

            if (rc == ESP_OK) {
                storage_advance();
                ESP_LOGI(TAG, "Frame displayed successfully");
            } else {
                ESP_LOGE(TAG, "spectra6_draw_frame failed: %s",
                         esp_err_to_name(rc));
            }
        }
    }
#endif

    /* Put panel into deep sleep (DSLP), then enter ESP32-S3 deep sleep */
    rc = spectra6_set_deepsleep(&epd);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "spectra6_set_deepsleep failed: %s", esp_err_to_name(rc));
    }

    power_enter_deep_sleep(DEFAULT_REFRESH_INTERVAL_MIN);
}
