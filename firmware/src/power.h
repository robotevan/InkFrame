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

#ifndef __POWER_H__
#define __POWER_H__

#include <stdint.h>
#include "driver/gpio.h"
#include "esp_err.h"

typedef enum {
    POWER_WAKE_COLD_BOOT = 0,
    POWER_WAKE_TIMER,
    POWER_WAKE_BTN_NEXT,
    POWER_WAKE_BTN_ORIENT,
} power_wake_reason_t;

/* Classify wakeup cause and release any deep-sleep GPIO holds */
power_wake_reason_t
power_init(void);

/* Enable peripheral 3.3 V rail (Inky + microSD) via high-side switch and wait to settle */
esp_err_t
power_periph_enable(void);

const char *
power_wake_reason_str(power_wake_reason_t reason);

/*
 * spectra6_wait_busy_cb_t hook: polls short waits (<= 500 ms) and puts the
 * ESP32-S3 into light sleep waking on BUSY high level (GPIO8) during long
 * display refreshes (DRF). Returns immediately once BUSY goes high.
 */
esp_err_t
power_wait_busy_light_sleep(gpio_num_t busy_gpio,
                            uint32_t timeout_ms,
                            void *user_ctx);

/*
 * Hold EPD_CS, SD_CS, and EPD_RST HIGH, arm EXT1 button wakeups (BTN_NEXT,
 * BTN_ORIENT) plus timer wakeup (`interval_min` minutes), and enter deep sleep.
 * Does not return.
 */
void
power_enter_deep_sleep(uint32_t interval_min);

/* endif __POWER_H__ */
#endif
