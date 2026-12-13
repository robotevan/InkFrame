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

#include "storage.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "spectra6.h"

#define INKFRAME_RTC_MAGIC  0x494E4B36u /* "INK6" */
#define STORAGE_DIR_MAX     64
#define STORAGE_PATH_MAX    320

typedef struct {
    uint32_t magic;
    uint32_t shuffle_seed;
    uint32_t shuffle_pos;
    uint32_t last_count;
    uint8_t  orientation;
    uint8_t  active_folder_id;
} inkframe_rtc_state_t;

static const char *TAG = "storage";

static RTC_DATA_ATTR inkframe_rtc_state_t g_rtc;

/* Case-insensitive check for a non-hidden *.ink filename */
static bool
storage_is_ink_filename (const char *name)
{
    size_t len = 0;

    if (name == NULL || name[0] == '.' || name[0] == '\0') {
        return false;
    }

    len = strlen(name);
    if (len < 5U) {
        return false;
    }

    return (name[len - 4U] == '.') &&
           (tolower((unsigned char)name[len - 3U]) == 'i') &&
           (tolower((unsigned char)name[len - 2U]) == 'n') &&
           (tolower((unsigned char)name[len - 1U]) == 'k');
}

/*
 * Cycle-walking 4-round Feistel bijection on [0, count - 1].
 * Visits every index in [0, count - 1] exactly once per seed with O(1) state.
 */
static uint32_t
storage_permute_index (uint32_t pos, uint32_t count, uint32_t seed)
{
    uint32_t half_bits = 1U;
    uint32_t mask = 0U;
    uint32_t val = pos;
    uint32_t left = 0U;
    uint32_t right = 0U;
    uint32_t next_left = 0U;
    uint32_t next_right = 0U;
    uint32_t round = 0U;
    uint32_t h = 0U;

    if (count <= 1U) {
        return 0U;
    }

    while (half_bits < 16U && ((1ULL << (2U * half_bits)) < (uint64_t)count)) {
        half_bits++;
    }

    mask = (1U << half_bits) - 1U;

    do {
        left  = (val >> half_bits) & mask;
        right = val & mask;

        for (round = 0U; round < 4U; round++) {
            h = (right ^ seed ^ (round * 0x9E3779B9U)) * 0x85EBCA6BU;
            h ^= (h >> 13);
            next_left  = right;
            next_right = left ^ (h & mask);
            left  = next_left;
            right = next_right;
        }

        val = (left << half_bits) | right;
    } while (val >= count);

    return val;
}

/* Count *.ink entries in `dir_path` using readdir() only */
static uint32_t
storage_count_ink_files (const char *dir_path)
{
    DIR *dir = NULL;
    struct dirent *entry = NULL;
    uint32_t count = 0U;

    if (dir_path == NULL) {
        return 0U;
    }

    dir = opendir(dir_path);
    if (dir == NULL) {
        if (errno != ENOENT) {
            ESP_LOGW(TAG, "opendir(%s) failed: errno=%d", dir_path, errno);
        }
        return 0U;
    }

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type == DT_DIR) {
            continue;
        }
        if (storage_is_ink_filename(entry->d_name)) {
            count++;
        }
    }

    closedir(dir);
    return count;
}

/* Retrieve the `target_idx`-th *.ink full path in `dir_path` via readdir() */
static esp_err_t
storage_get_nth_ink_path (const char *dir_path, uint32_t target_idx,
                          char *out_path, size_t out_path_sz)
{
    DIR *dir = NULL;
    struct dirent *entry = NULL;
    uint32_t idx = 0U;
    int written = 0;
    esp_err_t rc = ESP_ERR_NOT_FOUND;

    if (dir_path == NULL || out_path == NULL || out_path_sz == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    dir = opendir(dir_path);
    if (dir == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type == DT_DIR) {
            continue;
        }
        if (!storage_is_ink_filename(entry->d_name)) {
            continue;
        }

        if (idx == target_idx) {
            written = snprintf(out_path, out_path_sz, "%s/%s",
                               dir_path, entry->d_name);
            if (written > 0 && (size_t)written < out_path_sz) {
                rc = ESP_OK;
            } else {
                rc = ESP_ERR_INVALID_SIZE;
            }
            break;
        }

        idx++;
    }

    closedir(dir);
    return rc;
}

/* Validate 16-byte INK6 header and read 192,000-byte payload into `buf` */
static esp_err_t
storage_read_ink_file (const char *file_path, uint8_t *buf, size_t buf_len)
{
    FILE *fp = NULL;
    ink_header_t hdr = {0};
    size_t nread = 0U;
    uint32_t calc_crc = 0U;

    if (file_path == NULL || buf == NULL || buf_len < SPECTRA6_FRAME_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }

    fp = fopen(file_path, "rb");
    if (fp == NULL) {
        ESP_LOGW(TAG, "Failed to open %s", file_path);
        return ESP_ERR_NOT_FOUND;
    }

    nread = fread(&hdr, 1, sizeof(hdr), fp);
    if (nread != sizeof(hdr)) {
        ESP_LOGW(TAG, "Short header (%u B) in %s", (unsigned)nread, file_path);
        fclose(fp);
        return ESP_ERR_INVALID_SIZE;
    }

    if (memcmp(hdr.magic, INK_HEADER_MAGIC, sizeof(hdr.magic)) != 0 ||
        hdr.version != INK_HEADER_VERSION ||
        hdr.width != SPECTRA6_WIDTH ||
        hdr.height != SPECTRA6_HEIGHT ||
        hdr.bpp != INK_HEADER_BPP ||
        hdr.compression != INK_HEADER_COMPRESSION) {
        ESP_LOGW(TAG, "Invalid INK6 header in %s (v=%u %ux%u bpp=%u comp=%u)",
                 file_path, (unsigned)hdr.version, (unsigned)hdr.width,
                 (unsigned)hdr.height, (unsigned)hdr.bpp,
                 (unsigned)hdr.compression);
        fclose(fp);
        return ESP_ERR_INVALID_RESPONSE;
    }

    nread = fread(buf, 1, SPECTRA6_FRAME_BYTES, fp);
    fclose(fp);

    if (nread != SPECTRA6_FRAME_BYTES) {
        ESP_LOGW(TAG, "Short payload (%u/%u B) in %s",
                 (unsigned)nread, (unsigned)SPECTRA6_FRAME_BYTES, file_path);
        return ESP_ERR_INVALID_SIZE;
    }

    if (hdr.crc32 != 0U) {
        calc_crc = esp_rom_crc32_le(0U, buf, SPECTRA6_FRAME_BYTES);
        if (calc_crc != hdr.crc32) {
            ESP_LOGW(TAG, "CRC32 mismatch in %s (got 0x%08lX, expected 0x%08lX)",
                     file_path, (unsigned long)calc_crc,
                     (unsigned long)hdr.crc32);
            return ESP_ERR_INVALID_CRC;
        }
    }

    ESP_LOGI(TAG, "Loaded %s (flags=0x%02X, %u B)",
             file_path, (unsigned)hdr.flags, (unsigned)SPECTRA6_FRAME_BYTES);
    return ESP_OK;
}

/* Resolve the first non-empty image folder in priority order */
static esp_err_t
storage_select_folder (const char *mount_point,
                       char *out_dir, size_t out_dir_sz,
                       uint32_t *out_count, uint8_t *out_folder_id)
{
    const char *subpaths[3] = {NULL, NULL, NULL};
    uint8_t folder_ids[3] = {0U, 0U, 0U};
    uint32_t count = 0U;
    size_t i = 0U;
    int written = 0;

    if (mount_point == NULL || out_dir == NULL ||
        out_count == NULL || out_folder_id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (g_rtc.orientation == (uint8_t)STORAGE_ORIENT_PORTRAIT) {
        subpaths[0]   = "portrait";
        folder_ids[0] = 2U;
        subpaths[1]   = "landscape";
        folder_ids[1] = 1U;
    } else {
        subpaths[0]   = "landscape";
        folder_ids[0] = 1U;
        subpaths[1]   = "portrait";
        folder_ids[1] = 2U;
    }
    subpaths[2]   = "";
    folder_ids[2] = 3U;

    for (i = 0U; i < 3U; i++) {
        if (subpaths[i][0] == '\0') {
            written = snprintf(out_dir, out_dir_sz, "%s", mount_point);
        } else {
            written = snprintf(out_dir, out_dir_sz, "%s/%s",
                               mount_point, subpaths[i]);
        }
        if (written <= 0 || (size_t)written >= out_dir_sz) {
            continue;
        }

        count = storage_count_ink_files(out_dir);
        if (count > 0U) {
            if (i > 0U) {
                ESP_LOGI(TAG, "Active orientation folder empty; falling back to %s (%lu files)",
                         out_dir, (unsigned long)count);
            }
            *out_count     = count;
            *out_folder_id = folder_ids[i];
            return ESP_OK;
        }
    }

    return ESP_ERR_NOT_FOUND;
}

void
storage_rtc_init (void)
{
    if (g_rtc.magic != INKFRAME_RTC_MAGIC) {
        memset(&g_rtc, 0, sizeof(g_rtc));
        g_rtc.magic        = INKFRAME_RTC_MAGIC;
        g_rtc.shuffle_seed = esp_random();
        g_rtc.orientation  = (uint8_t)STORAGE_ORIENT_LANDSCAPE;
        ESP_LOGI(TAG, "Cold boot: initialized RTC state (seed=0x%08lX)",
                 (unsigned long)g_rtc.shuffle_seed);
    }
}

void
storage_toggle_orientation (void)
{
    storage_rtc_init();

    g_rtc.orientation = (g_rtc.orientation == (uint8_t)STORAGE_ORIENT_LANDSCAPE)
                        ? (uint8_t)STORAGE_ORIENT_PORTRAIT
                        : (uint8_t)STORAGE_ORIENT_LANDSCAPE;
    g_rtc.shuffle_pos = 0U;
    g_rtc.last_count  = 0U;

    ESP_LOGI(TAG, "Orientation switched to %s",
             (g_rtc.orientation == (uint8_t)STORAGE_ORIENT_PORTRAIT)
             ? "portrait" : "landscape");
}

storage_orientation_t
storage_get_orientation (void)
{
    storage_rtc_init();
    return (g_rtc.orientation == (uint8_t)STORAGE_ORIENT_PORTRAIT)
           ? STORAGE_ORIENT_PORTRAIT
           : STORAGE_ORIENT_LANDSCAPE;
}

esp_err_t
storage_load_next_frame (const char *mount_point,
                         uint8_t **out_buf,
                         size_t *out_len)
{
    esp_err_t rc = ESP_OK;
    char dir_path[STORAGE_DIR_MAX] = {0};
    char file_path[STORAGE_PATH_MAX] = {0};
    uint32_t count = 0U;
    uint8_t folder_id = 0U;
    uint32_t attempt = 0U;
    uint32_t target_idx = 0U;
    uint8_t *frame_buf = NULL;

    if (mount_point == NULL || out_buf == NULL || out_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *out_buf = NULL;
    *out_len = 0U;

    storage_rtc_init();

    rc = storage_select_folder(mount_point, dir_path, sizeof(dir_path),
                               &count, &folder_id);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "No .ink images found under %s", mount_point);
        return rc;
    }

    /* Start a fresh non-repeating shuffle cycle when folder/count wraps or changes */
    if (folder_id != g_rtc.active_folder_id ||
        count != g_rtc.last_count ||
        g_rtc.shuffle_pos >= count) {
        g_rtc.shuffle_seed     = esp_random();
        g_rtc.shuffle_pos      = 0U;
        g_rtc.last_count       = count;
        g_rtc.active_folder_id = folder_id;
        ESP_LOGI(TAG, "New shuffle cycle in %s (%lu files, seed=0x%08lX)",
                 dir_path, (unsigned long)count,
                 (unsigned long)g_rtc.shuffle_seed);
    }

    frame_buf = (uint8_t *)heap_caps_malloc(SPECTRA6_FRAME_BYTES,
                                            MALLOC_CAP_DMA);
    if (frame_buf == NULL) {
        ESP_LOGE(TAG, "Failed to allocate %u B DMA frame buffer",
                 (unsigned)SPECTRA6_FRAME_BYTES);
        return ESP_ERR_NO_MEM;
    }

    /* Try up to `count` shuffled entries so a single corrupt file is skipped */
    for (attempt = 0U; attempt < count; attempt++) {
        target_idx = storage_permute_index(g_rtc.shuffle_pos, count,
                                           g_rtc.shuffle_seed);

        rc = storage_get_nth_ink_path(dir_path, target_idx,
                                      file_path, sizeof(file_path));
        if (rc == ESP_OK) {
            rc = storage_read_ink_file(file_path, frame_buf,
                                       SPECTRA6_FRAME_BYTES);
            if (rc == ESP_OK) {
                *out_buf = frame_buf;
                *out_len = SPECTRA6_FRAME_BYTES;
                return ESP_OK;
            }
        }

        /* Skip invalid/corrupt candidate and try the next shuffled position */
        g_rtc.shuffle_pos = (g_rtc.shuffle_pos + 1U) % count;
    }

    free(frame_buf);
    ESP_LOGW(TAG, "All %lu .ink files in %s failed validation",
             (unsigned long)count, dir_path);
    return ESP_ERR_NOT_FOUND;
}

void
storage_advance (void)
{
    if (g_rtc.magic == INKFRAME_RTC_MAGIC && g_rtc.last_count > 0U) {
        g_rtc.shuffle_pos++;
        if (g_rtc.shuffle_pos >= g_rtc.last_count) {
            g_rtc.shuffle_pos  = 0U;
            g_rtc.shuffle_seed = esp_random();
        }
    }
}
