/**
 * @file nvs_manager.c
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
 * @brief Persistent configuration and command idempotency via NVS.
 */
#include <string.h>
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "nvs_manager.h"
#include "app_config.h"

static const char *TAG = "nvs_mgr";

#define NS_CFG   "cfg"
#define NS_PULSE "pulse"
#define NS_CMD   "cmd"
#define NS_PRFL  "prfl"
#define NS_HLTH  "hlth"

/* ── Init ─────────────────────────────────────────────────────────────────── */
esp_err_t nvs_mgr_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition truncated or version changed – erasing");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
    }
    return err;
}

/* ── Internal helpers ─────────────────────────────────────────────────────── */
static esp_err_t open_rw(const char *ns, nvs_handle_t *h)
{
    return nvs_open(ns, NVS_READWRITE, h);
}

static esp_err_t open_ro(const char *ns, nvs_handle_t *h)
{
    return nvs_open(ns, NVS_READONLY, h);
}

/* ── Device config ─────────────────────────────────────────────────────────── */
void nvs_mgr_defaults_device(device_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->device_id,          sizeof(cfg->device_id),          "pulse-ctrl-0001");
    snprintf(cfg->location_name,      sizeof(cfg->location_name),      "Unset Location");
    snprintf(cfg->box_number,         sizeof(cfg->box_number),         "01");
    snprintf(cfg->mqtt_uri,           sizeof(cfg->mqtt_uri),           "mqtt://mqtt.example.com:1883");
    cfg->heartbeat_interval_sec = HEARTBEAT_INTERVAL_SEC_DEF;
    cfg->installer_mode         = false;
}

esp_err_t nvs_mgr_load_device_config(device_config_t *cfg)
{
    nvs_mgr_defaults_device(cfg);
    nvs_handle_t h;
    if (open_ro(NS_CFG, &h) != ESP_OK) {
        ESP_LOGW(TAG, "No device config in NVS – using defaults");
        return ESP_OK;
    }
    size_t sz = sizeof(*cfg);
    esp_err_t err = nvs_get_blob(h, "dev_cfg", cfg, &sz);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        nvs_mgr_defaults_device(cfg);
        return ESP_OK;
    }
    return err;
}

esp_err_t nvs_mgr_save_device_config(const device_config_t *cfg)
{
    nvs_handle_t h;
    esp_err_t err = open_rw(NS_CFG, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, "dev_cfg", cfg, sizeof(*cfg));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "Device config saved (device_id=%s)", cfg->device_id);
    return err;
}

/* ── Pulse config ──────────────────────────────────────────────────────────── */
void nvs_mgr_defaults_pulse(pulse_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->output_type       = OUTPUT_PHOTOMOS;
    cfg->pulse_width_ms    = PULSE_WIDTH_DEFAULT_MS;
    cfg->pulse_gap_ms      = PULSE_GAP_DEFAULT_MS;
    cfg->max_pulses_per_sec = PULSE_MAX_PER_SEC_DEF;
    cfg->pulses_per_chf    = 1;
    cfg->cents_per_pulse   = 0;
}

esp_err_t nvs_mgr_load_pulse_config(pulse_config_t *cfg)
{
    nvs_mgr_defaults_pulse(cfg);
    nvs_handle_t h;
    if (open_ro(NS_PULSE, &h) != ESP_OK) {
        return ESP_OK;
    }
    size_t sz = sizeof(*cfg);
    esp_err_t err = nvs_get_blob(h, "pulse_cfg", cfg, &sz);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        nvs_mgr_defaults_pulse(cfg);
        return ESP_OK;
    }
    return err;
}

esp_err_t nvs_mgr_save_pulse_config(const pulse_config_t *cfg)
{
    nvs_handle_t h;
    esp_err_t err = open_rw(NS_PULSE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, "pulse_cfg", cfg, sizeof(*cfg));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

/* ── Command idempotency record ───────────────────────────────────────────── */
esp_err_t nvs_mgr_load_cmd_record(cmd_record_t *rec)
{
    memset(rec, 0, sizeof(*rec));
    nvs_handle_t h;
    if (open_ro(NS_CMD, &h) != ESP_OK) return ESP_OK;
    size_t sz = sizeof(*rec);
    esp_err_t err = nvs_get_blob(h, "cmd_rec", rec, &sz);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    return err;
}

esp_err_t nvs_mgr_save_cmd_record(const cmd_record_t *rec)
{
    nvs_handle_t h;
    esp_err_t err = open_rw(NS_CMD, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, "cmd_rec", rec, sizeof(*rec));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t nvs_mgr_clear_cmd_record(void)
{
    cmd_record_t blank = {0};
    return nvs_mgr_save_cmd_record(&blank);
}

/* ── Health counters ──────────────────────────────────────────────────────── */
void nvs_mgr_defaults_health(health_counters_t *h)
{
    memset(h, 0, sizeof(*h));
}

esp_err_t nvs_mgr_load_health_counters(health_counters_t *h)
{
    nvs_mgr_defaults_health(h);
    nvs_handle_t hdl;
    if (open_ro(NS_HLTH, &hdl) != ESP_OK) return ESP_OK;
    size_t sz = sizeof(*h);
    esp_err_t err = nvs_get_blob(hdl, "health", h, &sz);
    nvs_close(hdl);
    if (err == ESP_ERR_NVS_NOT_FOUND) { nvs_mgr_defaults_health(h); return ESP_OK; }
    return err;
}

esp_err_t nvs_mgr_save_health_counters(const health_counters_t *h)
{
    nvs_handle_t hdl;
    esp_err_t err = open_rw(NS_HLTH, &hdl);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(hdl, "health", h, sizeof(*h));
    if (err == ESP_OK) err = nvs_commit(hdl);
    nvs_close(hdl);
    return err;
}

/* ── Profile presets ──────────────────────────────────────────────────────── */
esp_err_t nvs_mgr_save_profile(uint8_t slot, const pulse_config_t *cfg)
{
    if (slot > 2) return ESP_ERR_INVALID_ARG;
    char key[16];
    snprintf(key, sizeof(key), "prfl_%u", slot);
    nvs_handle_t h;
    esp_err_t err = open_rw(NS_PRFL, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, key, cfg, sizeof(*cfg));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t nvs_mgr_load_profile(uint8_t slot, pulse_config_t *cfg)
{
    if (slot > 2) return ESP_ERR_INVALID_ARG;
    char key[16];
    snprintf(key, sizeof(key), "prfl_%u", slot);
    nvs_handle_t h;
    if (open_ro(NS_PRFL, &h) != ESP_OK) {
        nvs_mgr_defaults_pulse(cfg);
        return ESP_OK;
    }
    size_t sz = sizeof(*cfg);
    esp_err_t err = nvs_get_blob(h, key, cfg, &sz);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        nvs_mgr_defaults_pulse(cfg);
        return ESP_OK;
    }
    return err;
}
