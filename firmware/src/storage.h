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

#ifndef __STORAGE_H__
#define __STORAGE_H__

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define INK_HEADER_MAGIC        "INK6"
#define INK_HEADER_VERSION      1
#define INK_HEADER_BPP          4
#define INK_HEADER_COMPRESSION  0

typedef enum {
    STORAGE_ORIENT_LANDSCAPE = 0,
    STORAGE_ORIENT_PORTRAIT  = 1,
} storage_orientation_t;

typedef struct __attribute__((packed)) {
    char     magic[4];    /* "INK6" */
    uint8_t  version;     /* 1 */
    uint8_t  flags;       /* bit 0: 0 = landscape, 1 = portrait (metadata) */
    uint16_t width;       /* 800 */
    uint16_t height;      /* 480 */
    uint8_t  bpp;         /* 4 (2 pixels per byte) */
    uint8_t  compression; /* 0 = raw uncompressed */
    uint32_t crc32;       /* Optional CRC32 of payload (0 = skip verification) */
} ink_header_t;

_Static_assert(sizeof(ink_header_t) == 16, "ink_header_t must be 16 bytes");

/* Initialize RTC shuffle/orientation state on cold boot */
void
storage_rtc_init(void);

/* Flip active orientation (landscape <-> portrait) and reset shuffle cycle */
void
storage_toggle_orientation(void);

storage_orientation_t
storage_get_orientation(void);

/*
 * Scan the active orientation folder under `<mount_point>/` (`landscape/` or
 * `portrait/`, with fallback to `<mount_point>/`) using readdir() only, pick
 * the next non-repeating shuffled `.ink` image, validate its 16-byte header
 * (and CRC32 if non-zero), and load the 192,000-byte payload into a newly
 * allocated MALLOC_CAP_DMA buffer returned in `*out_buf`.
 *
 * Caller owns `*out_buf` and must release it with free().
 */
esp_err_t
storage_load_next_frame(const char *mount_point,
                        uint8_t **out_buf,
                        size_t *out_len);

/* Advance shuffle position in RTC memory after a successful display refresh */
void
storage_advance(void);

/* endif __STORAGE_H__ */
#endif
