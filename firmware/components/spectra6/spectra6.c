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
#include <string.h>
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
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

/* Internal helper prototypes */
static esp_err_t
spectra6_spi_tx_byte(spectra6_t *spectra, uint8_t byte, bool keep_cs);

static esp_err_t
spectra6_spi_tx_buf(spectra6_t *spectra, const uint8_t *data, size_t len,
                    bool keep_cs);

static esp_err_t
spectra6_send_cmd(spectra6_t *spectra, uint8_t cmd);

static esp_err_t
spectra6_send_cmd_data(spectra6_t *spectra, uint8_t cmd,
                       const uint8_t *data, size_t len);

static esp_err_t
spectra6_wait_busy(spectra6_t *spectra, uint32_t timeout_ms);

static esp_err_t
spectra6_reset(spectra6_t *spectra);

static esp_err_t
spectra6_panel_init(spectra6_t *spectra);

static esp_err_t
spectra6_spi_tx_byte (spectra6_t *spectra, uint8_t byte, bool keep_cs)
{
    esp_err_t rc = ESP_OK;
    spi_transaction_t t = {0};

    t.length     = 8; /* 1 byte = 8 bits */
    t.flags      = SPI_TRANS_USE_TXDATA |
                   (keep_cs ? SPI_TRANS_CS_KEEP_ACTIVE : 0);
    t.tx_data[0] = byte;

    rc = spi_device_polling_transmit(spectra->spi, &t);
    return rc;
}

static esp_err_t
spectra6_spi_tx_buf (spectra6_t *spectra, const uint8_t *data, size_t len,
                     bool keep_cs)
{
    esp_err_t rc = ESP_OK;
    spi_transaction_t t = {0};

    if (len == 0) {
        return ESP_OK;
    }

    t.length    = len * 8; /* bits, not bytes */
    t.flags     = keep_cs ? SPI_TRANS_CS_KEEP_ACTIVE : 0;
    t.tx_buffer = data;

    rc = spi_device_polling_transmit(spectra->spi, &t);
    return rc;
}

static esp_err_t
spectra6_send_cmd (spectra6_t *spectra, uint8_t cmd)
{
    return spectra6_send_cmd_data(spectra, cmd, NULL, 0);
}

static esp_err_t
spectra6_send_cmd_data (spectra6_t *spectra, uint8_t cmd,
                        const uint8_t *data, size_t len)
{
    esp_err_t rc = ESP_OK;

    if (spectra == NULL || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (len == 0) {
        gpio_set_level(spectra->dc_gpio, 0);
        rc = spectra6_spi_tx_byte(spectra, cmd, false);
        if (rc != ESP_OK) {
            ESP_LOGD(TAG, "send_cmd(0x%02X) failed: %s",
                     cmd, esp_err_to_name(rc));
        }
        return rc;
    }

    /* Hold bus so hardware CS stays active across command byte + data payload */
    rc = spi_device_acquire_bus(spectra->spi, portMAX_DELAY);
    if (rc != ESP_OK) {
        return rc;
    }

    gpio_set_level(spectra->dc_gpio, 0);
    rc = spectra6_spi_tx_byte(spectra, cmd, true);
    if (rc == ESP_OK) {
        gpio_set_level(spectra->dc_gpio, 1);
        rc = spectra6_spi_tx_buf(spectra, data, len, false);
    }

    gpio_set_level(spectra->dc_gpio, 0);
    spi_device_release_bus(spectra->spi);

    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "send_cmd_data(0x%02X, %u bytes) failed: %s",
                 cmd, (unsigned)len, esp_err_to_name(rc));
    }

    return rc;
}

static esp_err_t
spectra6_wait_busy (spectra6_t *spectra, uint32_t timeout_ms)
{
    int64_t start_us = 0;
    int64_t elapsed_ms = 0;
    int64_t grace_ms = 0;
    int prev_level = 1;
    int level = 1;
    bool saw_busy = false;
    uint32_t next_log_ms = 5000;

    if (spectra == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (spectra->wait_busy_cb != NULL) {
        return spectra->wait_busy_cb(spectra->busy_gpio, timeout_ms,
                                     spectra->user_ctx);
    }

    /*
     * BUSY is active-low (0 = busy, 1 = ready). After issuing a command, allow
     * a short grace window (up to 200 ms) for the panel to pull BUSY low; once
     * BUSY is observed low, return immediately as soon as it returns high.
     */
    start_us   = esp_timer_get_time();
    grace_ms   = (timeout_ms < 200U) ? (int64_t)timeout_ms : 200;
    prev_level = gpio_get_level(spectra->busy_gpio);
    saw_busy   = (prev_level == 0);

    for (;;) {
        level = gpio_get_level(spectra->busy_gpio);
        elapsed_ms = (esp_timer_get_time() - start_us) / 1000;

        if (level != prev_level) {
            ESP_LOGI(TAG, "BUSY %d -> %d at %lld ms",
                     prev_level, level, (long long)elapsed_ms);
            prev_level = level;
            if (level == 0) {
                saw_busy = true;
            }
        }

        if (saw_busy && level == 1) {
            return ESP_OK;
        }

        if (!saw_busy && elapsed_ms >= grace_ms) {
            return ESP_OK;
        }

        if (elapsed_ms >= (int64_t)timeout_ms) {
            if (level == 0) {
                ESP_LOGW(TAG, "wait_busy timed out after %lu ms (BUSY still low), continuing",
                         (unsigned long)timeout_ms);
            }
            return ESP_OK;
        }

        if (timeout_ms >= 5000U && elapsed_ms >= (int64_t)next_log_ms) {
            ESP_LOGI(TAG, "wait_busy %lld/%lu ms (BUSY=%d)",
                     (long long)elapsed_ms, (unsigned long)timeout_ms, level);
            next_log_ms += 5000U;
        }

        vTaskDelay(pdMS_TO_TICKS(saw_busy ? 10 : 5));
    }
}

static esp_err_t
spectra6_reset (spectra6_t *spectra)
{
    if (spectra == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Hardware reset pulse (also wakes EL673 from DSLP): RST low 30 ms, high 30 ms */
    gpio_set_level(spectra->rst_gpio, 0);
    vTaskDelay(pdMS_TO_TICKS(30));

    gpio_set_level(spectra->rst_gpio, 1);
    vTaskDelay(pdMS_TO_TICKS(30));

    return spectra6_wait_busy(spectra, 300);
}

static esp_err_t
spectra6_panel_init (spectra6_t *spectra)
{
    esp_err_t rc = ESP_OK;
    uint8_t cdi_val = 0;
    static const uint8_t cmdh[]  = { 0x49, 0x55, 0x20, 0x08, 0x09, 0x18 };
    static const uint8_t pwr[]   = { 0x3F };
    static const uint8_t psr[]   = { 0x5F, 0x69 };
    static const uint8_t btst1[] = { 0x40, 0x1F, 0x1F, 0x2C };
    static const uint8_t btst3[] = { 0x6F, 0x1F, 0x1F, 0x22 };
    static const uint8_t btst2[] = { 0x6F, 0x1F, 0x17, 0x17 };
    static const uint8_t pofs[]  = { 0x00, 0x54, 0x00, 0x44 };
    static const uint8_t tcon[]  = { 0x02, 0x00 };
    static const uint8_t pll[]   = { EL673_PLL_NORMAL };
    static const uint8_t tres[]  = { 0x03, 0x20, 0x01, 0xE0 }; /* 800 x 480 */
    static const uint8_t pws[]   = { 0x2F };
    static const uint8_t vdcs[]  = { 0x01 };

    if (spectra == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    cdi_val = (uint8_t)((spectra->border_colour << 5) | 0x1F);

    /* 1. Hardware reset the EL673 controller and wait until BUSY goes high */
    rc = spectra6_reset(spectra);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "Panel reset failed: %s", esp_err_to_name(rc));
        return rc;
    }

    /* 2. CMDH (0xAA): Unlock vendor-specific EL673 configuration registers */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_CMDH, cmdh, sizeof(cmdh));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 3. PWR (0x01): Enable internal DC/DC power rails (VGH, VGL, VDH, VDL) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_PWR, pwr, sizeof(pwr));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 4. PSR (0x00): Panel setting (scan direction, OTP LUT, booster on) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_PSR, psr, sizeof(psr));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 5. BTST1 (0x05): Booster soft-start phase 1 drive strength & timing */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_BTST1, btst1, sizeof(btst1));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 6. BTST3 (0x08): Booster soft-start phase 3 drive strength & timing */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_BTST3, btst3, sizeof(btst3));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 7. BTST2 (0x06): Initial booster soft-start phase 2 (updated again after PON) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_BTST2, btst2, sizeof(btst2));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 8. POFS (0x03): Power-off sequence timing for clean rail discharge */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_POFS, pofs, sizeof(pofs));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 9. TCON (0x60): Source-to-gate non-overlap timing control */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_TCON, tcon, sizeof(tcon));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 10. PLL (0x30): Set frame rate (dynamic rate for best color saturation) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_PLL, pll, sizeof(pll));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 11. CDI (0x50): VCOM and data interval / border colour setting */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_CDI, &cdi_val, sizeof(cdi_val));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 12. TRES (0x61): Configure active display resolution (800 x 480) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_TRES, tres, sizeof(tres));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 13. PWS (0xE3): Power-saving mode timing for VCOM and source drivers */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_PWS, pws, sizeof(pws));
    if (rc != ESP_OK) {
        return rc;
    }

    /* 14. VDCS (0x82): VCOM DC setting */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_VDCS, vdcs, sizeof(vdcs));

    return rc;
}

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

    /* initialize gpio output (DC, RST; CS is managed by the SPI peripheral) */
    out_cfg.pin_bit_mask = (1ULL << config->dc_gpio) |
                           (1ULL << config->rst_gpio);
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
    in_cfg.pull_up_en    = GPIO_PULLUP_ENABLE;
    in_cfg.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    in_cfg.intr_type     = GPIO_INTR_DISABLE;

    rc = gpio_config(&in_cfg);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "Input GPIO config failed: %s", esp_err_to_name(rc));
        return rc;
    }

    /* initialize spi bus */
    bus_config.mosi_io_num     = config->mosi_gpio;
    bus_config.miso_io_num     = config->miso_gpio;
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

    /* initialize spi device (hardware CS held active via SPI_TRANS_CS_KEEP_ACTIVE) */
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
    spectra->mosi_gpio       = config->mosi_gpio;
    spectra->sclk_gpio       = config->sclk_gpio;
    spectra->cs_gpio         = config->cs_gpio;
    spectra->dc_gpio         = config->dc_gpio;
    spectra->rst_gpio        = config->rst_gpio;
    spectra->busy_gpio       = config->busy_gpio;
    spectra->width           = SPECTRA6_WIDTH;
    spectra->height          = SPECTRA6_HEIGHT;
    spectra->busy_timeout_ms = config->busy_timeout_ms
                                   ? config->busy_timeout_ms
                                   : SPECTRA6_DEFAULT_TIMEOUT_MS;
    spectra->border_colour   = config->border_colour;
    spectra->wait_busy_cb    = config->wait_busy_cb;
    spectra->user_ctx        = config->user_ctx;
    spectra->deep_sleeping   = false;

    /* reset and configure EL673 panel registers */
    rc = spectra6_panel_init(spectra);
    if (rc != ESP_OK) {
        ESP_LOGD(TAG, "spectra6_panel_init failed: %s", esp_err_to_name(rc));
        spi_bus_remove_device(spectra->spi);
        spi_bus_free(config->spi_host);
        spectra->spi = NULL;
        return rc;
    }

    spectra->initialized = true;

    ESP_LOGI(TAG, "Spectra 6 initialized (%ux%u, %d Hz, timeout=%lu ms)",
             spectra->width, spectra->height, config->clock_speed_hz,
             (unsigned long)spectra->busy_timeout_ms);

    return rc;
}

esp_err_t
spectra6_refresh (spectra6_t *spectra)
{
    esp_err_t rc = ESP_OK;
    static const uint8_t btst2_refresh[] = { 0x6F, 0x1F, 0x17, 0x49 };
    static const uint8_t psr_post[]      = { 0x4F, 0x6E };
    uint8_t drf_mode = EL673_DRF_FULL;
    uint8_t pof_data = 0x00;

    if (spectra == NULL || !spectra->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Power On, then wait up to 300 ms (Pimoroni: _busy_wait(0.3)) */
    rc = spectra6_send_cmd(spectra, EL673_REG_PON);
    if (rc != ESP_OK) {
        return rc;
    }
    rc = spectra6_wait_busy(spectra, 300);
    if (rc != ESP_OK) {
        return rc;
    }
    ESP_LOGI(TAG, "PON done (BUSY=%d)", gpio_get_level(spectra->busy_gpio));

    /* Second setting of BTST2 after PON (required by EL673 before DRF) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_BTST2,
                                btst2_refresh, sizeof(btst2_refresh));
    if (rc != ESP_OK) {
        return rc;
    }

    /* Display Refresh, then wait out the full refresh (Pimoroni: 40 s) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_DRF,
                                &drf_mode, sizeof(drf_mode));
    if (rc != ESP_OK) {
        return rc;
    }
    ESP_LOGI(TAG, "DRF sent (BUSY=%d), waiting up to %lu ms",
             gpio_get_level(spectra->busy_gpio),
             (unsigned long)spectra->busy_timeout_ms);
    rc = spectra6_wait_busy(spectra, spectra->busy_timeout_ms);
    if (rc != ESP_OK) {
        return rc;
    }
    ESP_LOGI(TAG, "DRF done (BUSY=%d)", gpio_get_level(spectra->busy_gpio));

    /* Power Off, then wait up to 300 ms (Pimoroni: _busy_wait(0.3)) */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_POF,
                                &pof_data, sizeof(pof_data));
    if (rc != ESP_OK) {
        return rc;
    }
    rc = spectra6_wait_busy(spectra, 300);
    if (rc != ESP_OK) {
        return rc;
    }
    ESP_LOGI(TAG, "POF done (BUSY=%d)", gpio_get_level(spectra->busy_gpio));

    /* Post-refresh PSR setting, then wait up to 300 ms */
    rc = spectra6_send_cmd_data(spectra, EL673_REG_PSR,
                                psr_post, sizeof(psr_post));
    if (rc != ESP_OK) {
        return rc;
    }
    rc = spectra6_wait_busy(spectra, 300);

    return rc;
}

/*
 * Chunk providers used by spectra6_stream_chunks(). Either fill `dma_dst`
 * with `chunk_len` bytes and return `dma_dst`, or return a direct DMA-capable
 * pointer for zero-copy transmit.
 */
typedef const uint8_t *(*spectra6_chunk_cb_t)(uint8_t *dma_dst,
                                              size_t offset,
                                              size_t chunk_len,
                                              void *ctx);

static esp_err_t
spectra6_stream_chunks (spectra6_t *spectra, size_t total_len,
                        spectra6_chunk_cb_t chunk_cb, void *ctx)
{
    esp_err_t rc = ESP_OK;
    size_t offset = 0;
    size_t remaining = 0;
    size_t chunk_len = 0;
    bool keep_cs = false;
    const uint8_t *tx_ptr = NULL;
    int64_t start_us = 0;
    static DMA_ATTR uint8_t dma_chunk[SPECTRA6_DMA_CHUNK_BYTES];

    if (spectra == NULL || chunk_cb == NULL || total_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGI(TAG, "Streaming frame (DTM1, %u bytes)", (unsigned)total_len);

    /*
     * Hold the bus for the whole DTM1 burst so hardware CS stays continuously
     * low (via SPI_TRANS_CS_KEEP_ACTIVE) and no shared-bus microSD transaction
     * interleaves while the panel is selected.
     */
    rc = spi_device_acquire_bus(spectra->spi, portMAX_DELAY);
    if (rc != ESP_OK) {
        return rc;
    }

    start_us = esp_timer_get_time();
    gpio_set_level(spectra->dc_gpio, 0);

    rc = spectra6_spi_tx_byte(spectra, EL673_REG_DTM1, true);
    if (rc == ESP_OK) {
        gpio_set_level(spectra->dc_gpio, 1);

        while (offset < total_len) {
            remaining = total_len - offset;
            chunk_len = (remaining > SPECTRA6_DMA_CHUNK_BYTES)
                        ? SPECTRA6_DMA_CHUNK_BYTES
                        : remaining;
            keep_cs   = (offset + chunk_len) < total_len;

            tx_ptr = chunk_cb(dma_chunk, offset, chunk_len, ctx);

            rc = spectra6_spi_tx_buf(spectra, tx_ptr, chunk_len, keep_cs);
            if (rc != ESP_OK) {
                break;
            }

            offset += chunk_len;
        }
    }

    gpio_set_level(spectra->dc_gpio, 0);
    spi_device_release_bus(spectra->spi);

    if (rc != ESP_OK) {
        return rc;
    }

    ESP_LOGI(TAG, "DTM1 burst done in %lld ms",
             (long long)((esp_timer_get_time() - start_us) / 1000));

    return spectra6_refresh(spectra);
}

static const uint8_t *
spectra6_buf_chunk (uint8_t *dma_dst, size_t offset, size_t chunk_len,
                    void *ctx)
{
    const uint8_t *src = ((const uint8_t *)ctx) + offset;

    if (esp_ptr_dma_capable(src) && (((uintptr_t)src & 3U) == 0U)) {
        return src;
    }

    memcpy(dma_dst, src, chunk_len);
    return dma_dst;
}

static const uint8_t *
spectra6_tile_row_chunk (uint8_t *dma_dst, size_t offset, size_t chunk_len,
                         void *ctx)
{
    const uint8_t *row = (const uint8_t *)ctx;
    size_t row_bytes = SPECTRA6_WIDTH / 2;
    size_t pos = 0;
    size_t copy_len = 0;

    (void)offset;

    while (pos < chunk_len) {
        copy_len = ((chunk_len - pos) > row_bytes)
                   ? row_bytes
                   : (chunk_len - pos);
        memcpy(dma_dst + pos, row, copy_len);
        pos += copy_len;
    }

    return dma_dst;
}

typedef struct {
    int32_t left;
    int32_t right;
    int32_t top;
    int32_t bottom;
} spectra6_rect_cal_ctx_t;

static spectra6_colour_t
spectra6_rect_cal_pixel (int32_t x, int32_t y,
                         const spectra6_rect_cal_ctx_t *cal)
{
    bool in_box = false;

    in_box = (x >= cal->left && x <= cal->right &&
              y >= cal->top  && y <= cal->bottom);

    return in_box ? SPECTRA6_BLACK : SPECTRA6_WHITE;
}

static const uint8_t *
spectra6_rect_cal_chunk (uint8_t *dma_dst, size_t offset, size_t chunk_len,
                         void *ctx)
{
    const spectra6_rect_cal_ctx_t *cal = (const spectra6_rect_cal_ctx_t *)ctx;
    const size_t row_bytes = SPECTRA6_WIDTH / 2;
    size_t i = 0;
    size_t byte_idx = 0;
    int32_t x = 0;
    int32_t y = 0;
    spectra6_colour_t c0 = SPECTRA6_WHITE;
    spectra6_colour_t c1 = SPECTRA6_WHITE;

    for (i = 0; i < chunk_len; i++) {
        byte_idx = offset + i;
        y = (int32_t)(byte_idx / row_bytes);
        x = (int32_t)((byte_idx % row_bytes) * 2U);

        c0 = spectra6_rect_cal_pixel(x, y, cal);
        c1 = spectra6_rect_cal_pixel(x + 1, y, cal);
        dma_dst[i] = (uint8_t)((c0 << 4) | (c1 & 0x0F));
    }

    return dma_dst;
}

static const uint8_t *
spectra6_solid_chunk (uint8_t *dma_dst, size_t offset, size_t chunk_len,
                      void *ctx)
{
    uint8_t byte = *(const uint8_t *)ctx;

    (void)offset;

    memset(dma_dst, byte, chunk_len);
    return dma_dst;
}

esp_err_t
spectra6_draw_frame (spectra6_t *spectra, const uint8_t *buf, size_t len)
{
    if (spectra == NULL || !spectra->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (buf == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (len != SPECTRA6_FRAME_BYTES) {
        ESP_LOGW(TAG, "draw_frame length %u != %u bytes",
                 (unsigned)len, (unsigned)SPECTRA6_FRAME_BYTES);
    }

    return spectra6_stream_chunks(spectra, len, spectra6_buf_chunk,
                                  (void *)buf);
}

esp_err_t
spectra6_callibrate (spectra6_t *spectra)
{
    esp_err_t rc = ESP_OK;
    uint32_t x = 0;
    spectra6_colour_t c0 = SPECTRA6_BLACK;
    spectra6_colour_t c1 = SPECTRA6_BLACK;
    uint8_t row[SPECTRA6_WIDTH / 2] = {0};
    spectra6_colour_t colour_array[] = {
        SPECTRA6_BLACK,
        SPECTRA6_WHITE,
        SPECTRA6_YELLOW,
        SPECTRA6_RED,
        SPECTRA6_BLUE,
        SPECTRA6_GREEN
    };

    if (spectra == NULL || !spectra->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Clear the panel to white first, then re-init registers after POF */
    rc = spectra6_fill(spectra, SPECTRA6_WHITE);
    if (rc != ESP_OK) {
        return rc;
    }

    rc = spectra6_panel_init(spectra);
    if (rc != ESP_OK) {
        return rc;
    }

    /* Build one 400-byte scanline of 6 vertical colour bands */
    for (x = 0; x < SPECTRA6_WIDTH; x += 2) {
        c0 = colour_array[x * SPECTRA6_MAX_COLOUR / SPECTRA6_WIDTH];
        c1 = colour_array[(x + 1) * SPECTRA6_MAX_COLOUR / SPECTRA6_WIDTH];

        /* 1 pixel is represented by a nybble, 1 byte is 2 pixels */
        row[x / 2] = (uint8_t)((c0 << 4) | (c1 & 0x0F));
    }

    /* Expected: 00 11 22 33 55 66 (black, white, yellow, red, blue, green) */
    ESP_LOGI(TAG, "Scanline samples: %02X %02X %02X %02X %02X %02X",
             row[0], row[67], row[134], row[200], row[267], row[334]);

    return spectra6_stream_chunks(spectra, SPECTRA6_FRAME_BYTES,
                                  spectra6_tile_row_chunk, row);
}

esp_err_t
spectra6_draw_rect_calibrate (spectra6_t *spectra,
                              uint16_t rect_w,
                              uint16_t rect_h,
                              int16_t offset_x,
                              int16_t offset_y)
{
    spectra6_rect_cal_ctx_t cal = {0};
    int32_t clamped_w = 0;
    int32_t clamped_h = 0;

    if (spectra == NULL || !spectra->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    clamped_w = (rect_w == 0U) ? 1 : ((rect_w > SPECTRA6_WIDTH) ? SPECTRA6_WIDTH : (int32_t)rect_w);
    clamped_h = (rect_h == 0U) ? 1 : ((rect_h > SPECTRA6_HEIGHT) ? SPECTRA6_HEIGHT : (int32_t)rect_h);

    cal.left   = ((SPECTRA6_WIDTH - clamped_w) / 2) + (int32_t)offset_x;
    cal.top    = ((SPECTRA6_HEIGHT - clamped_h) / 2) + (int32_t)offset_y;
    cal.right  = cal.left + clamped_w - 1;
    cal.bottom = cal.top + clamped_h - 1;

    ESP_LOGI(TAG, "Drawing frame alignment rect %ldx%ld (L=%ld R=%ld T=%ld B=%ld, dx=%d dy=%d)",
             (long)clamped_w, (long)clamped_h,
             (long)cal.left, (long)cal.right,
             (long)cal.top, (long)cal.bottom,
             (int)offset_x, (int)offset_y);

    return spectra6_stream_chunks(spectra, SPECTRA6_FRAME_BYTES,
                                  spectra6_rect_cal_chunk, &cal);
}

esp_err_t
spectra6_fill (spectra6_t *spectra, spectra6_colour_t colour)
{
    uint8_t byte = (uint8_t)((colour << 4) | (colour & 0x0F));

    if (spectra == NULL || !spectra->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Filling frame with colour 0x%X", (unsigned)colour);

    return spectra6_stream_chunks(spectra, SPECTRA6_FRAME_BYTES,
                                  spectra6_solid_chunk, &byte);
}

esp_err_t
spectra6_set_deepsleep (spectra6_t *spectra)
{
    esp_err_t rc = ESP_OK;
    uint8_t check_code = EL673_DSLP_CHECK_CODE;

    if (spectra == NULL || !spectra->initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (spectra->deep_sleeping) {
        return ESP_OK;
    }

    rc = spectra6_send_cmd_data(spectra, EL673_REG_DSLP,
                                &check_code, sizeof(check_code));
    if (rc == ESP_OK) {
        spectra->deep_sleeping = true;
        ESP_LOGI(TAG, "Panel entered deep sleep (DSLP)");
    }

    return rc;
}


