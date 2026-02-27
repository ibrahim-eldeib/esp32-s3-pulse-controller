/**
 * @file watchdog_manager.c
 * @author Ibrahim Muhammed <ibrahim.muhammed@ejust.edu.eg>
 *
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 Ibrahim Muhammed <ibrahim.muhammed@ejust.edu.eg>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include <string.h>
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_system.h"
#include "soc/rtc_cntl_reg.h"
#include "watchdog_manager.h"

static const char *TAG = "wdt_mgr";

static brownout_cb_t     s_brownout_cb = NULL;
static esp_reset_reason_t s_reset_reason;

/* ── Init ─────────────────────────────────────────────────────────────────── */
esp_err_t wdt_mgr_init(brownout_cb_t brownout_cb)
{
    s_brownout_cb   = brownout_cb;
    s_reset_reason  = esp_reset_reason();

    ESP_LOGI(TAG, "Reset reason: %s", wdt_mgr_reset_reason_str());

    /* The hardware task WDT is already configured via sdkconfig defaults.
     * Subscribe the current task so the WDT monitors it. */
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms     = 30000,
        .idle_core_mask = 0,
        .trigger_panic  = true,
    };
    esp_err_t err = esp_task_wdt_reconfigure(&wdt_cfg);
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "WDT reconfigure: %s", esp_err_to_name(err));
    }

    err = esp_task_wdt_add(NULL);   /* NULL = current task */
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "WDT add: %s", esp_err_to_name(err));
    }

    /* Brownout detection is enabled via sdkconfig; nothing more to install here
     * beyond logging – the SDK handles the actual brown-out reset.
     * Advanced users may install a custom panic handler if needed. */

    ESP_LOGI(TAG, "WDT manager initialised");
    return ESP_OK;
}

void wdt_mgr_feed(void)
{
    esp_task_wdt_reset();
}

/* ── Reset reason ─────────────────────────────────────────────────────────── */
const char *wdt_mgr_reset_reason_str(void)
{
    switch (s_reset_reason) {
        case ESP_RST_POWERON:   return "power-on";
        case ESP_RST_EXT:       return "external-reset";
        case ESP_RST_SW:        return "software-reset";
        case ESP_RST_PANIC:     return "panic";
        case ESP_RST_INT_WDT:   return "interrupt-watchdog";
        case ESP_RST_TASK_WDT:  return "task-watchdog";
        case ESP_RST_WDT:       return "other-watchdog";
        case ESP_RST_DEEPSLEEP: return "deep-sleep-wakeup";
        case ESP_RST_BROWNOUT:  return "brownout";
        case ESP_RST_SDIO:      return "sdio";
        default:                return "unknown";
    }
}

bool wdt_mgr_was_watchdog_reset(void)
{
    return s_reset_reason == ESP_RST_TASK_WDT  ||
           s_reset_reason == ESP_RST_INT_WDT   ||
           s_reset_reason == ESP_RST_WDT;
}

bool wdt_mgr_was_brownout_reset(void)
{
    return s_reset_reason == ESP_RST_BROWNOUT;
}
