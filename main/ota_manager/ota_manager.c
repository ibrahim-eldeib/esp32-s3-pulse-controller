/**
 * @file ota_manager.c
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
 * @brief OTA update with dual-partition rollback.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_https_ota.h"
#include "esp_http_client.h"
#include "esp_app_format.h"
#include "ota_manager.h"
#include "app_config.h"

static const char *TAG = "ota_mgr";
static bool s_updating = false;

/* ── OTA task ─────────────────────────────────────────────────────────────── */
typedef struct {
    char         url[256];
    ota_done_cb_t cb;
} ota_task_args_t;

static void ota_task(void *arg)
{
    ota_task_args_t *args = (ota_task_args_t *)arg;

    ESP_LOGI(TAG, "OTA start: %s", args->url);

    esp_http_client_config_t http_cfg = {
        .url              = args->url,
        .timeout_ms       = OTA_RECV_TIMEOUT_MS,
        .keep_alive_enable = true,
        /* For production: set .cert_pem to your CA certificate */
    };

    esp_https_ota_config_t ota_cfg = {
        .http_config = &http_cfg,
    };

    esp_https_ota_handle_t ota_handle = NULL;
    esp_err_t err = esp_https_ota_begin(&ota_cfg, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_https_ota_begin failed: %s", esp_err_to_name(err));
        if (args->cb) args->cb(false, esp_err_to_name(err));
        goto cleanup;
    }

    /* Verify image header before writing */
    esp_app_desc_t new_app_info;
    if (esp_https_ota_get_img_desc(ota_handle, &new_app_info) == ESP_OK) {
        const esp_app_desc_t *running = esp_app_get_description();
        ESP_LOGI(TAG, "Current FW: %s  New FW: %s",
                 running->version, new_app_info.version);
        if (memcmp(&new_app_info.magic_word, &running->magic_word,
                   sizeof(new_app_info.magic_word)) != 0) {
            ESP_LOGE(TAG, "Magic word mismatch – aborting OTA");
            esp_https_ota_abort(ota_handle);
            if (args->cb) args->cb(false, "magic_word_mismatch");
            goto cleanup;
        }
    }

    /* Stream the image */
    while (true) {
        err = esp_https_ota_perform(ota_handle);
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) break;
        int progress = esp_https_ota_get_image_len_read(ota_handle);
        ESP_LOGD(TAG, "OTA in progress, %d bytes read", progress);
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA perform failed: %s", esp_err_to_name(err));
        esp_https_ota_abort(ota_handle);
        if (args->cb) args->cb(false, esp_err_to_name(err));
        goto cleanup;
    }

    if (!esp_https_ota_is_complete_data_received(ota_handle)) {
        ESP_LOGE(TAG, "OTA incomplete data");
        esp_https_ota_abort(ota_handle);
        if (args->cb) args->cb(false, "incomplete_download");
        goto cleanup;
    }

    err = esp_https_ota_finish(ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA finish failed: %s", esp_err_to_name(err));
        if (args->cb) args->cb(false, esp_err_to_name(err));
        goto cleanup;
    }

    ESP_LOGI(TAG, "OTA complete – rebooting in 2s");
    if (args->cb) args->cb(true, NULL);
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();

cleanup:
    s_updating = false;
    free(args);
    vTaskDelete(NULL);
}

/* ── API ──────────────────────────────────────────────────────────────────── */
esp_err_t ota_mgr_init(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK) {
        if (state == ESP_OTA_IMG_PENDING_VERIFY) {
            ESP_LOGI(TAG, "OTA pending verify – awaiting ota_mgr_confirm()");
        }
    }
    ESP_LOGI(TAG, "Running partition: %s", running->label);
    return ESP_OK;
}

esp_err_t ota_mgr_confirm(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "OTA confirmed – rollback cancelled");
        } else {
            ESP_LOGE(TAG, "OTA confirm failed: %s", esp_err_to_name(err));
        }
        return err;
    }
    return ESP_OK;  /* Nothing to confirm */
}

esp_err_t ota_mgr_start_update(const char *url, ota_done_cb_t cb)
{
    if (s_updating) return ESP_ERR_INVALID_STATE;
    if (!url || strlen(url) == 0) return ESP_ERR_INVALID_ARG;

    ota_task_args_t *args = malloc(sizeof(ota_task_args_t));
    if (!args) return ESP_ERR_NO_MEM;

    strncpy(args->url, url, sizeof(args->url) - 1);
    args->cb = cb;
    s_updating = true;

    BaseType_t ret = xTaskCreate(ota_task, "ota_task", 8192, args, 5, NULL);
    if (ret != pdPASS) {
        free(args);
        s_updating = false;
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool ota_mgr_is_updating(void) { return s_updating; }

const char *ota_mgr_running_partition(void)
{
    return esp_ota_get_running_partition()->label;
}

const char *ota_mgr_next_partition(void)
{
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    return next ? next->label : "none";
}
