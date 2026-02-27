/**
 * @file pulse_engine.h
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
 * @brief Deterministic hardware-timer driven pulse generator.
 *
 * Pulse timing accuracy: ±1 ms (hardware timer resolution).
 * Supports three output types: PhotoMOS, Relay (NO/NC), Open-Collector.
 * Built-in rate limiter (max pulses/sec) and anti-spam protection.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "nvs_manager.h"

/* ── Completion callback ──────────────────────────────────────────────────── */
/**
 * @param pulses_done  Number of pulses successfully fired.
 * @param success      false if aborted early (e.g. brownout signal received).
 */
typedef void (*pulse_done_cb_t)(uint32_t pulses_done, bool success);

/* ── API ──────────────────────────────────────────────────────────────────── */

/**
 * @brief Initialise GPIO and hardware timer.  Must be called once at startup.
 */
esp_err_t pulse_engine_init(const pulse_config_t *cfg);

/**
 * @brief Update runtime config (applied on next command; safe to call
 *        while idle).
 */
esp_err_t pulse_engine_update_config(const pulse_config_t *cfg);

/**
 * @brief Asynchronously fire `count` pulses using the loaded config.
 *        Returns ESP_ERR_INVALID_STATE if already running.
 *        Calls `cb` from the timer ISR context when finished – keep it short.
 */
esp_err_t pulse_engine_fire(uint32_t count, pulse_done_cb_t cb);

/**
 * @brief Abort an ongoing pulse sequence.  Remaining pulses are discarded.
 *        The completion callback is invoked with success=false.
 */
void pulse_engine_abort(void);

/** @brief Returns true if a pulse sequence is currently executing. */
bool pulse_engine_is_running(void);

/** @brief Returns the number of pulses fired in the current (or last) run. */
uint32_t pulse_engine_get_count(void);

/**
 * @brief Drive a single test pulse (blocking, for installer wizard).
 *        Intended for manual test tooling only.  Returns when pulse is done.
 */
esp_err_t pulse_engine_test_pulse(void);
