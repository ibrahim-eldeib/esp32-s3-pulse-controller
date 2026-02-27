/**
 * @file wifi_manager.h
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
 * @brief Wi-Fi STA + AP dual-mode manager with two-tier reconnect policy (Rev 1.2).
 *
 * Modes
 * ─────
 *  STATION  – normal operational mode; connects to configured SSID/password.
 *  AP       – installer/service mode; creates a local hotspot for the wizard.
 *  DUAL     – both active simultaneously (AP for wizard + STA connecting).
 *
 * Two-tier reconnect strategy:
 *  Tier 1: exponential backoff reconnect (up to WIFI_RECONNECT_FAST_MAX attempts).
 *  Tier 2: full driver stop/deinit/init/start/connect after Tier 1 exhausted.
 *          Exceeding WIFI_HARD_RESET_MAX Tier-2 resets in WIFI_HARD_RESET_WINDOW_MS
 *          triggers esp_restart() as last-resort recovery.
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_event_base.h"

ESP_EVENT_DECLARE_BASE(WIFI_EVENT_BASE_APP);

/* Application-level Wi-Fi events posted to the default event loop */
typedef enum {
    WIFI_APP_EVT_STA_CONNECTED,
    WIFI_APP_EVT_STA_DISCONNECTED,
    WIFI_APP_EVT_STA_GOT_IP,
    WIFI_APP_EVT_AP_STARTED,
    WIFI_APP_EVT_AP_STOPPED,
    WIFI_APP_EVT_HARD_RESET,   /* fired before each Tier-2 hard driver restart */
} wifi_app_event_t;

/* ── API ──────────────────────────────────────────────────────────────────── */

/** @brief Initialise netif + event loop.  Must be called before any other function. */
esp_err_t wifi_mgr_init(void);

/** @brief Start STA mode and connect to configured SSID. */
esp_err_t wifi_mgr_start_sta(const char *ssid, const char *password);

/** @brief Start AP (installer) mode. */
esp_err_t wifi_mgr_start_ap(const char *ssid, const char *password);

/** @brief Start dual mode: AP + STA simultaneously. */
esp_err_t wifi_mgr_start_dual(const char *sta_ssid, const char *sta_pass,
                               const char *ap_ssid,  const char *ap_pass);

/** @brief Stop Wi-Fi radios. */
void wifi_mgr_stop(void);

/** @brief Returns true if STA is currently connected and has an IP. */
bool wifi_mgr_is_connected(void);

/** @brief Returns the current RSSI (dBm) or 0 if not connected. */
int  wifi_mgr_get_rssi(void);

/** @brief Returns the current IP address as a string (static buffer). */
const char *wifi_mgr_get_ip_str(void);

/** @brief Returns total Tier-2 hard resets performed this session. */
uint32_t wifi_mgr_get_hard_reset_count(void);
