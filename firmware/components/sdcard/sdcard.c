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

#include "sdcard.h"

#include <string.h>

#include "driver/sdspi_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"

static const char *TAG = "sdcard";

esp_err_t
sdcard_init (sdcard_t *sdcard, const sdcard_config_t *config)
{
    esp_err_t rc = ESP_OK;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    esp_vfs_fat_mount_config_t mount = VFS_FAT_MOUNT_DEFAULT_CONFIG();
    size_t mount_len = 0;
    uint64_t size_mb = 0;

    if (sdcard == NULL || config == NULL || config->mount_point == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    mount_len = strlen(config->mount_point);
    if (mount_len == 0 || mount_len >= sizeof(sdcard->mount_point)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (sdcard->mounted) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(sdcard, 0, sizeof(*sdcard));

    /* populate the SDSPI host: reuse the bus already initialized by the EPD */
    host.slot         = config->spi_host;
    host.max_freq_khz = (config->max_freq_khz > 0)
                        ? config->max_freq_khz
                        : SDCARD_DEFAULT_FREQ_KHZ;

    /* populate the slot: the card gets its own CS on the shared bus */
    slot.host_id = config->spi_host;
    slot.gpio_cs = config->cs_gpio;

    /* populate the FAT mount options */
    mount.format_if_mount_failed = config->format_if_mount_failed;
    mount.max_files              = (config->max_files > 0)
                                   ? config->max_files
                                   : SDCARD_DEFAULT_MAX_FILES;
    mount.allocation_unit_size   = 0; /* let FatFS choose */

    rc = esp_vfs_fat_sdspi_mount(config->mount_point,
                                 &host,
                                 &slot,
                                 &mount,
                                 &sdcard->card);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "mount at %s failed: %s",
                 config->mount_point, esp_err_to_name(rc));
        return rc;
    }

    memcpy(sdcard->mount_point, config->mount_point, mount_len);
    sdcard->mount_point[mount_len] = '\0';
    sdcard->mounted = true;

    size_mb = ((uint64_t)sdcard->card->csd.capacity *
               (uint64_t)sdcard->card->csd.sector_size) / (1024ULL * 1024ULL);

    ESP_LOGI(TAG, "mounted %.8s at %s (%llu MB)",
             sdcard->card->cid.name, sdcard->mount_point,
             (unsigned long long)size_mb);

    return rc;
}

esp_err_t
sdcard_deinit (sdcard_t *sdcard)
{
    esp_err_t rc = ESP_OK;

    if (sdcard == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!sdcard->mounted || sdcard->card == NULL) {
        return ESP_OK;
    }

    rc = esp_vfs_fat_sdcard_unmount(sdcard->mount_point, sdcard->card);
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "unmount failed: %s", esp_err_to_name(rc));
        return rc;
    }

    sdcard->card = NULL;
    sdcard->mounted = false;
    sdcard->mount_point[0] = '\0';

    ESP_LOGI(TAG, "unmounted");

    return rc;
}

bool
sdcard_is_mounted (const sdcard_t *sdcard)
{
    return (sdcard != NULL) && sdcard->mounted;
}

const sdmmc_card_t *
sdcard_get_card (const sdcard_t *sdcard)
{
    return (sdcard != NULL) ? sdcard->card : NULL;
}
