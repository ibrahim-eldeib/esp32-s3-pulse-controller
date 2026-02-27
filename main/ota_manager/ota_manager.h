/**
 * @file ota_manager.h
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
 * @brief OTA firmware update with rollback support.
 *
 * Flow
 * ────
 *  1.  Backend publishes OTA URL to device/<id>/ota/start topic.
 *  2.  ota_manager_start_update() downloads, verifies, and writes new image.
 *  3.  On success, app_update marks new partition as pending-verify and reboots.
 *  4.  On first boot of new image, ota_manager_confirm() marks it valid.
 *      If not confirmed within OTA_CONFIRM_TIMEOUT_SEC, bootloader rolls back.
 */
#pragma once

#include "esp_err.h"
#include <stdbool.h>

/* ── Completion callback ──────────────────────────────────────────────────── */
typedef void (*ota_done_cb_t)(bool success, const char *reason);

/* ── API ──────────────────────────────────────────────────────────────────── */

/** @brief Initialise OTA subsystem; checks if we need to confirm a pending update. */
esp_err_t ota_mgr_init(void);

/**
 * @brief Confirm the running firmware after a successful post-OTA boot.
 *        Must be called once the device is operational (MQTT connected, etc.).
 */
esp_err_t ota_mgr_confirm(void);

/**
 * @brief Start an OTA update from the given HTTPS URL.
 *        Runs in a background task; calls `cb` on completion before rebooting.
 * @param url      Full HTTPS URL to the .bin firmware image.
 * @param cb       Optional completion callback.
 */
esp_err_t ota_mgr_start_update(const char *url, ota_done_cb_t cb);

/** @brief Returns true if an OTA update is currently in progress. */
bool ota_mgr_is_updating(void);

/** @brief Returns the running partition label. */
const char *ota_mgr_running_partition(void);

/** @brief Returns the next (update) partition label. */
const char *ota_mgr_next_partition(void);
