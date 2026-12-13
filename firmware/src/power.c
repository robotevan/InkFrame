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

#include "power.h"

#include <stdbool.h>
#include <stdio.h>

#include "board_config.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define POWER_BUSY_ASSERT_GRACE_MS  200U
#define POWER_LIGHT_SLEEP_MIN_MS    500U
#define POWER_BTN_RELEASE_WAIT_MS   2000U

static const char *TAG = "power";

const char *
power_wake_reason_str (power_wake_reason_t reason)
{
    switch (reason) {
    case POWER_WAKE_COLD_BOOT:  return "cold boot";
    case POWER_WAKE_TIMER:      return "timer";
    case POWER_WAKE_BTN_NEXT:   return "button (next)";
    case POWER_WAKE_BTN_ORIENT: return "button (orientation)";
    default:                    return "unknown";
    }
}

power_wake_reason_t
power_init (void)
{
    esp_sleep_wakeup_cause_t cause = ESP_SLEEP_WAKEUP_UNDEFINED;
    uint64_t ext1_status = 0ULL;
    power_wake_reason_t reason = POWER_WAKE_COLD_BOOT;

    cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_EXT1) {
        ext1_status = esp_sleep_get_ext1_wakeup_status();
        if ((ext1_status & (1ULL << PIN_BTN_ORIENT)) != 0ULL) {
            reason = POWER_WAKE_BTN_ORIENT;
        } else {
            reason = POWER_WAKE_BTN_NEXT;
        }
    } else if (cause == ESP_SLEEP_WAKEUP_TIMER) {
        reason = POWER_WAKE_TIMER;
    } else {
        reason = POWER_WAKE_COLD_BOOT;
    }

    /* Release deep-sleep pad holds and RTC GPIO ownership from previous cycle */
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis(PIN_EPD_CS);
    gpio_hold_dis(PIN_SD_CS);
    gpio_hold_dis(PIN_EPD_RST);
    rtc_gpio_deinit(PIN_BTN_NEXT);
    rtc_gpio_deinit(PIN_BTN_ORIENT);

    ESP_LOGI(TAG, "Wakeup cause: %s", power_wake_reason_str(reason));
    return reason;
}

esp_err_t
power_wait_busy_light_sleep (gpio_num_t busy_gpio,
                             uint32_t timeout_ms,
                             void *user_ctx)
{
    int64_t start_us = 0;
    int64_t elapsed_ms = 0;
    int64_t grace_ms = 0;
    int64_t remaining_ms = 0;
    int level = 1;
    bool saw_busy = false;
    esp_err_t rc = ESP_OK;

    (void)user_ctx;

    /*
     * BUSY is active-low (0 = busy, 1 = ready). Allow a brief grace window for
     * the panel to pull BUSY low after a command; if it never drops, return
     * without blocking for the full safety timeout.
     */
    start_us = esp_timer_get_time();
    grace_ms = (timeout_ms < POWER_BUSY_ASSERT_GRACE_MS)
               ? (int64_t)timeout_ms
               : (int64_t)POWER_BUSY_ASSERT_GRACE_MS;

    while (!saw_busy) {
        level = gpio_get_level(busy_gpio);
        if (level == 0) {
            saw_busy = true;
            break;
        }

        elapsed_ms = (esp_timer_get_time() - start_us) / 1000;
        if (elapsed_ms >= grace_ms) {
            return ESP_OK;
        }

        vTaskDelay(pdMS_TO_TICKS(5));
    }

    /* Short waits (PON, POF, PSR) or debug mode: poll without light sleep */
#if INKFRAME_DEBUG_NO_SLEEP
    if (true) {
#else
    if (timeout_ms <= POWER_LIGHT_SLEEP_MIN_MS) {
#endif
        for (;;) {
            if (gpio_get_level(busy_gpio) == 1) {
                elapsed_ms = (esp_timer_get_time() - start_us) / 1000;
                if (timeout_ms > POWER_LIGHT_SLEEP_MIN_MS) {
                    ESP_LOGI(TAG, "BUSY released after %lld ms (poll, no-sleep debug)",
                             (long long)elapsed_ms);
                }
                return ESP_OK;
            }

            elapsed_ms = (esp_timer_get_time() - start_us) / 1000;
            if (elapsed_ms >= (int64_t)timeout_ms) {
                ESP_LOGW(TAG, "BUSY still low after %lu ms, continuing",
                         (unsigned long)timeout_ms);
                return ESP_OK;
            }

            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }

    /* Long waits (DRF): light-sleep until BUSY goes high or safety timeout */
    while (gpio_get_level(busy_gpio) == 0) {
        elapsed_ms = (esp_timer_get_time() - start_us) / 1000;
        if (elapsed_ms >= (int64_t)timeout_ms) {
            ESP_LOGW(TAG, "Light-sleep BUSY wait timed out after %lu ms",
                     (unsigned long)timeout_ms);
            return ESP_OK;
        }

        remaining_ms = (int64_t)timeout_ms - elapsed_ms;

        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(5));

        rc = gpio_wakeup_enable(busy_gpio, GPIO_INTR_HIGH_LEVEL);
        if (rc != ESP_OK) {
            ESP_LOGW(TAG, "gpio_wakeup_enable failed (%s), falling back to poll",
                     esp_err_to_name(rc));
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        esp_sleep_enable_gpio_wakeup();
        esp_sleep_enable_timer_wakeup((uint64_t)remaining_ms * 1000ULL);

        esp_light_sleep_start();

        gpio_wakeup_disable(busy_gpio);
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    }

    elapsed_ms = (esp_timer_get_time() - start_us) / 1000;
    ESP_LOGI(TAG, "BUSY released after %lld ms (light sleep)",
             (long long)elapsed_ms);
    return ESP_OK;
}

#if !INKFRAME_DEBUG_NO_SLEEP
static void
power_configure_rtc_button (gpio_num_t pin)
{
    rtc_gpio_init(pin);
    rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(pin);
    rtc_gpio_pulldown_dis(pin);
}
#endif

void
power_enter_deep_sleep (uint32_t interval_min)
{
#if INKFRAME_DEBUG_NO_SLEEP
    ESP_LOGI(TAG, "INKFRAME_DEBUG_NO_SLEEP=1: skipping deep sleep (%lu min); USB stays active",
             (unsigned long)interval_min);
    fflush(stdout);

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#else
    gpio_config_t hold_cfg = {0};
    uint64_t ext1_mask = 0ULL;
    int64_t wait_start_us = 0;

    /*
     * Drive EPD_CS, SD_CS, and EPD_RST HIGH as plain GPIOs and hold them
     * across deep sleep: keeps both SPI devices deselected and keeps EL673
     * in DSLP (pulling RST low would wake the display).
     */
    hold_cfg.pin_bit_mask = (1ULL << PIN_EPD_CS) |
                            (1ULL << PIN_SD_CS) |
                            (1ULL << PIN_EPD_RST);
    hold_cfg.mode         = GPIO_MODE_OUTPUT;
    hold_cfg.pull_up_en   = GPIO_PULLUP_DISABLE;
    hold_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    hold_cfg.intr_type    = GPIO_INTR_DISABLE;

    gpio_config(&hold_cfg);
    gpio_set_level(PIN_EPD_CS, 1);
    gpio_set_level(PIN_SD_CS, 1);
    gpio_set_level(PIN_EPD_RST, 1);

    gpio_hold_en(PIN_EPD_CS);
    gpio_hold_en(PIN_SD_CS);
    gpio_hold_en(PIN_EPD_RST);
    gpio_deep_sleep_hold_en();

    /* Configure EXT1 active-low wake buttons with internal RTC pull-ups */
    power_configure_rtc_button(PIN_BTN_NEXT);
    power_configure_rtc_button(PIN_BTN_ORIENT);

    /* Wait briefly for any held button to release to avoid immediate re-wake */
    wait_start_us = esp_timer_get_time();
    while ((rtc_gpio_get_level(PIN_BTN_NEXT) == 0 ||
            rtc_gpio_get_level(PIN_BTN_ORIENT) == 0) &&
           ((esp_timer_get_time() - wait_start_us) <
            ((int64_t)POWER_BTN_RELEASE_WAIT_MS * 1000))) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    ext1_mask = (1ULL << PIN_BTN_NEXT) | (1ULL << PIN_BTN_ORIENT);
    esp_sleep_enable_ext1_wakeup_io(ext1_mask, ESP_EXT1_WAKEUP_ANY_LOW);

    if (interval_min > 0U) {
        esp_sleep_enable_timer_wakeup((uint64_t)interval_min * 60ULL * 1000000ULL);
    }

    ESP_LOGI(TAG, "Entering deep sleep (%lu min timer + EXT1 buttons)",
             (unsigned long)interval_min);
    fflush(stdout);

    esp_deep_sleep_start();
#endif
}
