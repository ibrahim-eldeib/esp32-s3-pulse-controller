/**
 * @file watchdog_manager.h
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
 * @brief Hardware watchdog + brownout detection wrappers.
 *
 * The hardware watchdog is always active (configured via sdkconfig).
 * This module provides:
 *  – Application-level WDT feed on the main task
 *  – Brownout detection callback to abort pulses gracefully
 *  – Reset reason reporting
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>

/** @brief Callback invoked when a brownout is detected. */
typedef void (*brownout_cb_t)(void);

/**
 * @brief Initialise watchdog supervision and register brownout callback.
 *        Call early in app_main before subsystems start.
 */
esp_err_t wdt_mgr_init(brownout_cb_t brownout_cb);

/**
 * @brief Feed (reset) the task watchdog.  Call periodically from monitored tasks.
 */
void wdt_mgr_feed(void);

/**
 * @brief Return the reset reason string for logging / heartbeat.
 */
const char *wdt_mgr_reset_reason_str(void);

/**
 * @brief Returns true if the last reset was caused by the watchdog.
 */
bool wdt_mgr_was_watchdog_reset(void);

/**
 * @brief Returns true if the last reset was caused by a brownout.
 */
bool wdt_mgr_was_brownout_reset(void);
