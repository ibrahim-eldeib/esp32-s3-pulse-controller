/**
 * @file state_machine.c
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
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "state_machine.h"
#include "nvs_manager.h"

static const char *TAG = "state_machine";

static device_state_t s_state  = DEV_STATE_IDLE;
static cmd_record_t   s_record = {0};
static SemaphoreHandle_t s_mutex = NULL;

/* ── Init ─────────────────────────────────────────────────────────────────── */
esp_err_t sm_init(bool *pending_reack)
{
    *pending_reack = false;
    s_mutex = xSemaphoreCreateMutex();
    configASSERT(s_mutex);

    cmd_record_t rec = {0};
    esp_err_t err = nvs_mgr_load_cmd_record(&rec);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to load cmd record from NVS: %s", esp_err_to_name(err));
        return err;
    }

    device_state_t persisted = (device_state_t)rec.cmd_state;
    ESP_LOGI(TAG, "Boot with persisted state=%d cmd_id='%s'", persisted, rec.cmd_id);

    switch (persisted) {
        case DEV_STATE_IDLE:
        case DEV_STATE_EXECUTED:
            /* No unfinished business; normal idle start */
            s_state = DEV_STATE_IDLE;
            memcpy(&s_record, &rec, sizeof(rec));
            break;

        case DEV_STATE_PREPARED:
            /*
             * Rebooted after accepting the command but before the first pulse.
             * The pulse was never sent – it is safe to accept the same cmd_id
             * again (broker will retry).  Clear record and return to IDLE.
             */
            ESP_LOGW(TAG, "Reboot in PREPARED state – reverting to IDLE (no pulse fired)");
            nvs_mgr_clear_cmd_record();
            memset(&s_record, 0, sizeof(s_record));
            s_state = DEV_STATE_IDLE;
            break;

        case DEV_STATE_EXECUTING:
            /*
             * Reboot mid-execution.  We cannot know exactly how many pulses
             * were fired by the hardware.  Mark as EXECUTED with a fail reason.
             * The caller must re-send an ack.
             */
            ESP_LOGW(TAG, "Reboot mid-EXECUTING – command '%s' partially fired (%lu/%lu pulses)",
                     rec.cmd_id, (unsigned long)rec.pulses_executed,
                     (unsigned long)rec.pulses_requested);
            snprintf(rec.fail_reason, sizeof(rec.fail_reason),
                     "partial: brownout/reboot mid-execution");
            rec.cmd_state = (uint8_t)DEV_STATE_EXECUTED;
            nvs_mgr_save_cmd_record(&rec);
            memcpy(&s_record, &rec, sizeof(rec));
            s_state = DEV_STATE_IDLE; /* caller will re-ack then we stay idle */
            *pending_reack = true;
            break;

        default:
            ESP_LOGW(TAG, "Unknown persisted state %d – resetting", persisted);
            nvs_mgr_clear_cmd_record();
            s_state = DEV_STATE_IDLE;
            break;
    }
    return ESP_OK;
}

/* ── Accessors ────────────────────────────────────────────────────────────── */
device_state_t sm_get_state(void)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in sm_get_state");
        return DEV_STATE_IDLE;
    }
    device_state_t st = s_state;
    xSemaphoreGive(s_mutex);
    return st;
}

void sm_get_current_record(cmd_record_t *rec_out)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in sm_get_current_record");
        memset(rec_out, 0, sizeof(*rec_out));
        return;
    }
    memcpy(rec_out, &s_record, sizeof(s_record));
    xSemaphoreGive(s_mutex);
}

/* ── Accept command ───────────────────────────────────────────────────────── */
sm_result_t sm_accept_command(const cmd_descriptor_t *cmd)
{
    if (!cmd || cmd->cmd_id[0] == '\0') return SM_ERR_INVALID_PARAM;

    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in sm_accept_command");
        return SM_ERR_TIMEOUT;
    }

    /* Reject if busy */
    if (s_state == DEV_STATE_EXECUTING) {
        ESP_LOGW(TAG, "Busy – rejecting cmd '%s'", cmd->cmd_id);
        xSemaphoreGive(s_mutex);
        return SM_ERR_BUSY;
    }

    /* Idempotency check – same cmd_id as last executed record */
    if (strcmp(s_record.cmd_id, cmd->cmd_id) == 0 &&
        s_record.cmd_state == (uint8_t)DEV_STATE_EXECUTED) {
        ESP_LOGW(TAG, "Duplicate cmd_id '%s' – already executed", cmd->cmd_id);
        xSemaphoreGive(s_mutex);
        return SM_ERR_DUPLICATE;
    }

    /* Compute pulse count */
    uint32_t pulses = cmd->pulses;
    /* (pulse-per-CHF mapping is applied by caller using pulse config) */
    if (pulses == 0 || pulses > PULSE_MAX_PER_CMD) {
        ESP_LOGE(TAG, "Invalid pulse count: %lu", (unsigned long)pulses);
        xSemaphoreGive(s_mutex);
        return SM_ERR_INVALID_PARAM;
    }

    /* Build & persist PREPARED record BEFORE transitioning */
    memset(&s_record, 0, sizeof(s_record));
    strncpy(s_record.cmd_id, cmd->cmd_id, sizeof(s_record.cmd_id) - 1);
    s_record.cmd_state        = (uint8_t)DEV_STATE_PREPARED;
    s_record.pulses_requested = pulses;
    s_record.pulses_executed  = 0;

    esp_err_t err = nvs_mgr_save_cmd_record(&s_record);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS write failed: %s", esp_err_to_name(err));
        xSemaphoreGive(s_mutex);
        return SM_ERR_NVS;
    }

    s_state = DEV_STATE_PREPARED;
    ESP_LOGI(TAG, "Command '%s' accepted (%lu pulses) → PREPARED",
             cmd->cmd_id, (unsigned long)pulses);

    xSemaphoreGive(s_mutex);
    return SM_OK;
}

/* ── Begin execution ──────────────────────────────────────────────────────── */
sm_result_t sm_begin_execution(void)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in sm_begin_execution");
        return SM_ERR_TIMEOUT;
    }
    if (s_state != DEV_STATE_PREPARED) {
        xSemaphoreGive(s_mutex);
        return SM_ERR_INVALID_PARAM;
    }
    s_record.cmd_state = (uint8_t)DEV_STATE_EXECUTING;
    nvs_mgr_save_cmd_record(&s_record);   /* persist EXECUTING before first pulse */
    s_state = DEV_STATE_EXECUTING;
    ESP_LOGI(TAG, "Execution begins → EXECUTING");
    xSemaphoreGive(s_mutex);
    return SM_OK;
}

/* ── Progress update ──────────────────────────────────────────────────────── */
void sm_update_progress(uint32_t pulses_done)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in sm_update_progress – progress not persisted");
        return;
    }
    s_record.pulses_executed = pulses_done;
    nvs_mgr_save_cmd_record(&s_record);
    xSemaphoreGive(s_mutex);
}

/* ── Finish execution ─────────────────────────────────────────────────────── */
sm_result_t sm_finish_execution(bool success, const char *fail_reason)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in sm_finish_execution");
        return SM_ERR_TIMEOUT;
    }
    if (s_state != DEV_STATE_EXECUTING) {
        xSemaphoreGive(s_mutex);
        return SM_ERR_INVALID_PARAM;
    }
    s_record.cmd_state = (uint8_t)DEV_STATE_EXECUTED;
    if (!success && fail_reason) {
        strncpy(s_record.fail_reason, fail_reason, sizeof(s_record.fail_reason) - 1);
    }
    nvs_mgr_save_cmd_record(&s_record);
    s_state = DEV_STATE_EXECUTED;
    ESP_LOGI(TAG, "Execution finished → EXECUTED (success=%d pulses=%lu/%lu)",
             success,
             (unsigned long)s_record.pulses_executed,
             (unsigned long)s_record.pulses_requested);
    xSemaphoreGive(s_mutex);
    return SM_OK;
}

/* ── Reset ────────────────────────────────────────────────────────────────── */
void sm_reset_to_idle(void)
{
    if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(SM_MUTEX_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "Mutex timeout in sm_reset_to_idle – state NOT reset");
        return;
    }
    s_state = DEV_STATE_IDLE;
    ESP_LOGI(TAG, "→ IDLE");
    xSemaphoreGive(s_mutex);
}
