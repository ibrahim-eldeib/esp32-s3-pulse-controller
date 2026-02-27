/**
 * @file heartbeat.h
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
 * @brief Periodic heartbeat task – publishes device status to MQTT.
 */
#pragma once
#include "esp_err.h"
#include "nvs_manager.h"  /* health_counters_t */

/**
 * @brief Start the heartbeat task (depends on MQTT handler being initialised).
 * @param device_id  Device identifier string.
 * @param fw_version Firmware version string.
 * @param interval_sec  Publish interval in seconds.
 */
esp_err_t heartbeat_start(const char *device_id, const char *fw_version,
                           uint32_t interval_sec);

/** @brief Stop the heartbeat task. */
void heartbeat_stop(void);

/** @brief Update the interval at runtime. */
void heartbeat_set_interval(uint32_t interval_sec);

/**
 * @brief Push a fresh health-counters snapshot to the heartbeat task.
 *        Call from main task any time a counter is incremented.
 *        Thread-safe: simple memcpy of a small POD struct.
 */
void heartbeat_update_counters(const health_counters_t *counters);
