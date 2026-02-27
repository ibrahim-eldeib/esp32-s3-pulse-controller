/**
 * @file nvs_manager.h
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
 * @brief NVS-backed persistent configuration + idempotency state.
 *
 * NVS namespace layout
 * ────────────────────
 *  "cfg"   – device identity & connectivity (ssid, password, mqtt_uri, …)
 *  "pulse" – pulse engine parameters
 *  "cmd"   – last cmd_id + execution state (atomic idempotency record)
 *  "prfl"  – profile A/B/C presets (serialised JSON blobs)
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "app_config.h"

/* ── Device config (namespace "cfg") ─────────────────────────────────────── */
typedef struct {
    char device_id[32];
    char location_name[64];
    char box_number[8];
    char wifi_ssid[64];
    char wifi_password[64];
    char mqtt_uri[128];         /* e.g. mqtt://192.168.1.10:1883 */
    char mqtt_username[64];
    char mqtt_password[64];
    uint32_t heartbeat_interval_sec;
    bool     installer_mode;    /* set true to keep AP alive on next boot */
} device_config_t;

/* ── Pulse config (namespace "pulse") ────────────────────────────────────── */
typedef struct {
    output_type_t output_type;
    uint32_t pulse_width_ms;
    uint32_t pulse_gap_ms;
    uint32_t max_pulses_per_sec;
    uint32_t pulses_per_chf;    /* mapping: how many pulses = 1 CHF */
    uint32_t cents_per_pulse;   /* alternative mapping (0 = use pulses_per_chf) */
} pulse_config_t;

/* ── Command idempotency record (namespace "cmd") ─────────────────────────── */
typedef struct {
    char     cmd_id[64];        /* last received command ID */
    uint8_t  cmd_state;         /* device_state_t cast to uint8_t */
    uint32_t pulses_requested;
    uint32_t pulses_executed;
    char     fail_reason[64];   /* empty on success */
} cmd_record_t;

/* ── Health counters (namespace "hlth") ───────────────────────────────────── */
typedef struct {
    uint32_t total_reboots;          /* every power-on / sw reset */
    uint32_t total_brownouts;        /* brownout-triggered resets */
    uint32_t total_watchdog_resets;  /* task/int WDT resets */
    uint32_t total_mqtt_reconnects;  /* DISCONNECTED→CONNECTED transitions */
    uint32_t total_cmd_executed;     /* commands completed successfully */
    uint32_t total_cmd_failed;       /* commands completed with failure */
    uint32_t total_wifi_hard_resets; /* Tier-2 Wi-Fi driver hard resets */
} health_counters_t;

/* ── API ──────────────────────────────────────────────────────────────────── */

/**
 * @brief Initialise NVS flash; must be called once at startup before any other
 *        nvs_mgr_* function.
 */
esp_err_t nvs_mgr_init(void);

/* Device config */
esp_err_t nvs_mgr_load_device_config(device_config_t *cfg);
esp_err_t nvs_mgr_save_device_config(const device_config_t *cfg);

/* Pulse config */
esp_err_t nvs_mgr_load_pulse_config(pulse_config_t *cfg);
esp_err_t nvs_mgr_save_pulse_config(const pulse_config_t *cfg);

/* Idempotency record – written atomically before pulse execution begins */
esp_err_t nvs_mgr_load_cmd_record(cmd_record_t *rec);
esp_err_t nvs_mgr_save_cmd_record(const cmd_record_t *rec);
esp_err_t nvs_mgr_clear_cmd_record(void);

/* Profile presets (A=0, B=1, C=2) */
esp_err_t nvs_mgr_save_profile(uint8_t slot, const pulse_config_t *cfg);
esp_err_t nvs_mgr_load_profile(uint8_t slot, pulse_config_t *cfg);

/* Health counters – increment on every relevant event, save immediately */
esp_err_t nvs_mgr_load_health_counters(health_counters_t *h);
esp_err_t nvs_mgr_save_health_counters(const health_counters_t *h);

/* Helpers */
void nvs_mgr_defaults_device(device_config_t *cfg);
void nvs_mgr_defaults_pulse(pulse_config_t *cfg);
void nvs_mgr_defaults_health(health_counters_t *h);
