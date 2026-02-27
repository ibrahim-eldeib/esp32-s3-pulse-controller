/**
 * @file log_manager.c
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
 * @brief Persistent ring-buffer log.  Entries flushed to LittleFS.
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_littlefs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "cJSON.h"
#include "log_manager.h"
#include "app_config.h"

static const char *TAG = "log_mgr";

#define LOG_FS_PATH     "/lfs"
#define LOG_FILE        LOG_FS_PATH "/events.bin"
#define RING_SIZE       LOG_RING_SIZE   /* from app_config.h = 128 */

static log_entry_t       s_ring[RING_SIZE];
static uint32_t          s_head  = 0;   /* next write slot (oldest) */
static uint32_t          s_count = 0;   /* valid entries             */
static SemaphoreHandle_t s_mutex = NULL;

/* ── LittleFS helpers ─────────────────────────────────────────────────────── */
static void flush_to_fs(void)
{
    FILE *f = fopen(LOG_FILE, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open log file for writing");
        return;
    }
    /* Write meta */
    fwrite(&s_head,  sizeof(s_head),  1, f);
    fwrite(&s_count, sizeof(s_count), 1, f);
    /* Write ring array */
    fwrite(s_ring, sizeof(log_entry_t), RING_SIZE, f);
    fclose(f);
}

static void load_from_fs(void)
{
    FILE *f = fopen(LOG_FILE, "rb");
    if (!f) {
        ESP_LOGI(TAG, "No existing log file – starting fresh");
        return;
    }
    fread(&s_head,  sizeof(s_head),  1, f);
    fread(&s_count, sizeof(s_count), 1, f);
    if (s_head >= RING_SIZE) s_head = 0;
    if (s_count > RING_SIZE) s_count = RING_SIZE;
    fread(s_ring, sizeof(log_entry_t), RING_SIZE, f);
    fclose(f);
    ESP_LOGI(TAG, "Loaded %lu log entries from LittleFS", (unsigned long)s_count);
}

/* ── Init ─────────────────────────────────────────────────────────────────── */
esp_err_t log_mgr_init(void)
{
    s_mutex = xSemaphoreCreateMutex();
    configASSERT(s_mutex);
    memset(s_ring, 0, sizeof(s_ring));

    /* Mount LittleFS */
    esp_vfs_littlefs_conf_t conf = {
        .base_path              = LOG_FS_PATH,
        .partition_label        = "lfs",
        .format_if_mount_failed = true,
        .dont_mount             = false,
    };
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LittleFS mount failed: %s", esp_err_to_name(err));
        return err;
    }

    size_t total = 0, used = 0;
    esp_littlefs_info(conf.partition_label, &total, &used);
    ESP_LOGI(TAG, "LittleFS: total=%zuKB used=%zuKB", total / 1024, used / 1024);

    load_from_fs();
    return ESP_OK;
}

/* ── Append ───────────────────────────────────────────────────────────────── */
esp_err_t log_mgr_append(const log_entry_t *entry)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in log_mgr_append");
        return ESP_ERR_TIMEOUT;
    }

    memcpy(&s_ring[s_head], entry, sizeof(log_entry_t));
    s_head = (s_head + 1) % RING_SIZE;
    if (s_count < RING_SIZE) s_count++;

    flush_to_fs();

    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

/* ── Iterate ──────────────────────────────────────────────────────────────── */
void log_mgr_foreach(bool (*cb)(const log_entry_t *entry, void *user), void *user)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in log_mgr_foreach");
        return;
    }

    /* Iterate newest → oldest */
    for (uint32_t i = 0; i < s_count; i++) {
        uint32_t idx = (s_head + RING_SIZE - 1 - i) % RING_SIZE;
        if (!cb(&s_ring[idx], user)) break;
    }

    xSemaphoreGive(s_mutex);
}

/* ── JSON export ──────────────────────────────────────────────────────────── */
char *log_mgr_to_json(void)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in log_mgr_to_json");
        return NULL;
    }

    cJSON *arr = cJSON_CreateArray();
    for (uint32_t i = 0; i < s_count; i++) {
        uint32_t idx = (s_head + RING_SIZE - 1 - i) % RING_SIZE;
        const log_entry_t *e = &s_ring[idx];

        cJSON *obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "cmd_id",            e->cmd_id);
        cJSON_AddNumberToObject(obj, "timestamp_us",      (double)e->timestamp_us);
        cJSON_AddNumberToObject(obj, "output_type",       e->output_type);
        cJSON_AddNumberToObject(obj, "pulses_requested",  e->pulses_requested);
        cJSON_AddNumberToObject(obj, "pulses_executed",   e->pulses_executed);
        cJSON_AddBoolToObject  (obj, "success",           e->success);
        cJSON_AddStringToObject(obj, "reason",            e->reason);
        cJSON_AddItemToArray(arr, obj);
    }

    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);

    xSemaphoreGive(s_mutex);
    return json;  /* caller must free() */
}

uint32_t log_mgr_count(void)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in log_mgr_count");
        return 0;
    }
    uint32_t c = s_count;
    xSemaphoreGive(s_mutex);
    return c;
}

esp_err_t log_mgr_clear(void)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in log_mgr_clear");
        return ESP_ERR_TIMEOUT;
    }
    memset(s_ring, 0, sizeof(s_ring));
    s_head  = 0;
    s_count = 0;
    flush_to_fs();
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}
