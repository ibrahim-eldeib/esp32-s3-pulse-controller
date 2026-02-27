/**
 * @file log_manager.h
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
 * @brief Ring-buffer event log (128 entries, stored in LittleFS).
 *        Entries include: cmd_id, timestamp, pulses, output, result.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#define LOG_MAX_CMD_ID      64
#define LOG_MAX_REASON      64

typedef struct {
    char     cmd_id[LOG_MAX_CMD_ID];
    int64_t  timestamp_us;     /* NTP epoch µs if available, else monotonic */
    uint8_t  output_type;
    uint32_t pulses_requested;
    uint32_t pulses_executed;
    bool     success;
    char     reason[LOG_MAX_REASON];
} log_entry_t;

/* ── API ──────────────────────────────────────────────────────────────────── */

/** @brief Mount LittleFS and load existing ring buffer. */
esp_err_t log_mgr_init(void);

/** @brief Append an entry to the ring buffer (oldest dropped if full). */
esp_err_t log_mgr_append(const log_entry_t *entry);

/**
 * @brief Iterate over all stored log entries (newest first).
 * @param cb   Callback returning false to stop iteration.
 * @param user User data passed to callback.
 */
void log_mgr_foreach(bool (*cb)(const log_entry_t *entry, void *user), void *user);

/**
 * @brief Serialise the entire log to a JSON array string.
 *        Caller must free() the returned buffer.
 */
char *log_mgr_to_json(void);

/** @brief Count stored entries. */
uint32_t log_mgr_count(void);

/** @brief Clear all entries. */
esp_err_t log_mgr_clear(void);
