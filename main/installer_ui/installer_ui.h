/**
 * @file installer_ui.h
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
 * @brief Embedded HTTP server providing the installer wizard web UI.
 *
 * REST endpoints
 * ─────────────
 *  GET  /           → serves index.html (installer wizard SPA)
 *  GET  /app.js     → wizard JS application
 *  GET  /style.css  → styles
 *
 *  GET  /api/status         → device status JSON
 *  GET  /api/config/device  → device config JSON
 *  POST /api/config/device  → save device config
 *  GET  /api/config/pulse   → pulse config JSON
 *  POST /api/config/pulse   → save pulse config
 *  POST /api/pulse/test     → fire a test pulse
 *  GET  /api/logs           → ring buffer log as JSON
 *  POST /api/logs/clear     → clear log
 *  GET  /api/profile/:slot  → load profile (0/1/2)
 *  POST /api/profile/:slot  → save profile
 *  POST /api/ota/start      → trigger OTA (body: {"url":"https://..."})
 *  POST /api/reboot         → reboot device
 */
#pragma once

#include "esp_err.h"

/** @brief Start the HTTP server.  Wi-Fi must be in AP or APSTA mode already. */
esp_err_t installer_ui_start(void);

/** @brief Stop the HTTP server. */
void installer_ui_stop(void);
