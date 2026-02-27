/**
 * @file mqtt_handler.c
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
 * @brief MQTT client – command ingestion + acknowledgement + heartbeat.
 */
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "esp_log.h"
#include "cJSON.h"
#include "mqtt_handler.h"
#include "app_config.h"

static const char *TAG = "mqtt_handler";

static esp_mqtt_client_handle_t s_client    = NULL;
static mqtt_cmd_cb_t            s_cmd_cb    = NULL;
static bool                     s_connected = false;
static bool                     s_ever_connected = false;
static uint32_t                 s_reconnect_count = 0;
static char                     s_topic_cmd[128]       = {0};
static char                     s_topic_ack[128]       = {0};
static char                     s_topic_heartbeat[128] = {0};
static char                     s_topic_log[128]       = {0};
static char                     s_device_id[32]        = {0};

/* ── JSON command parser ──────────────────────────────────────────────────── */
static bool parse_command(const char *data, int data_len, cmd_descriptor_t *cmd)
{
    memset(cmd, 0, sizeof(*cmd));
    char *buf = malloc(data_len + 1);
    if (!buf) return false;
    memcpy(buf, data, data_len);
    buf[data_len] = '\0';

    bool ok = false;
    cJSON *root = cJSON_Parse(buf);
    if (root) {
        cJSON *j_id = cJSON_GetObjectItem(root, "cmd_id");
        cJSON *j_pulses = cJSON_GetObjectItem(root, "pulses");
        cJSON *j_cents  = cJSON_GetObjectItem(root, "amount_cents");

        if (cJSON_IsString(j_id) && j_id->valuestring[0] != '\0') {
            strncpy(cmd->cmd_id, j_id->valuestring, sizeof(cmd->cmd_id) - 1);
            if (cJSON_IsNumber(j_pulses)) {
                cmd->pulses = (uint32_t)j_pulses->valuedouble;
                ok = true;
            } else if (cJSON_IsNumber(j_cents)) {
                cmd->amount_cents = (uint32_t)j_cents->valuedouble;
                ok = true;
            }
        }
        cJSON_Delete(root);
    }
    free(buf);
    if (!ok) {
        ESP_LOGW(TAG, "Failed to parse command JSON");
    }
    return ok;
}

/* ── MQTT event handler ───────────────────────────────────────────────────── */
static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                                int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
        case MQTT_EVENT_CONNECTED:
            if (s_ever_connected) {
                s_reconnect_count++;
                ESP_LOGI(TAG, "MQTT reconnected (session reconnects=%lu)",
                         (unsigned long)s_reconnect_count);
            } else {
                ESP_LOGI(TAG, "MQTT connected");
                s_ever_connected = true;
            }
            s_connected = true;
            /* Subscribe to command topic with QoS 1 */
            esp_mqtt_client_subscribe(s_client, s_topic_cmd, MQTT_QOS_CMD);
            ESP_LOGI(TAG, "Subscribed to '%s'", s_topic_cmd);
            break;

        case MQTT_EVENT_DISCONNECTED:
            s_connected = false;
            ESP_LOGW(TAG, "MQTT disconnected – client will auto-reconnect");
            break;

        case MQTT_EVENT_SUBSCRIBED:
            ESP_LOGI(TAG, "MQTT subscribe confirmed (msg_id=%d)", event->msg_id);
            break;

        case MQTT_EVENT_DATA:
            /* Only process our command topic */
            if (strncmp(event->topic, s_topic_cmd, event->topic_len) == 0) {
                cmd_descriptor_t cmd;
                if (s_cmd_cb && parse_command(event->data, event->data_len, &cmd)) {
                    ESP_LOGI(TAG, "Command received: cmd_id='%s' pulses=%lu",
                             cmd.cmd_id, (unsigned long)cmd.pulses);
                    s_cmd_cb(&cmd);
                }
            }
            break;

        case MQTT_EVENT_ERROR:
            ESP_LOGE(TAG, "MQTT error type=%d",
                     event->error_handle->error_type);
            break;

        default:
            break;
    }
}

/* ── Init ─────────────────────────────────────────────────────────────────── */
esp_err_t mqtt_handler_init(const device_config_t *dev_cfg, mqtt_cmd_cb_t cmd_cb)
{
    strncpy(s_device_id, dev_cfg->device_id, sizeof(s_device_id) - 1);
    s_cmd_cb = cmd_cb;

    snprintf(s_topic_cmd,       sizeof(s_topic_cmd),       MQTT_TOPIC_CMD,       s_device_id);
    snprintf(s_topic_ack,       sizeof(s_topic_ack),       MQTT_TOPIC_ACK,       s_device_id);
    snprintf(s_topic_heartbeat, sizeof(s_topic_heartbeat), MQTT_TOPIC_HEARTBEAT, s_device_id);
    snprintf(s_topic_log,       sizeof(s_topic_log),       MQTT_TOPIC_LOG,       s_device_id);

    const esp_mqtt_client_config_t mqtt_cfg = {
        .broker = {
            .address = {
                .uri = dev_cfg->mqtt_uri,
            },
        },
        .credentials = {
            .username = dev_cfg->mqtt_username[0] ? dev_cfg->mqtt_username : NULL,
            .authentication = {
                .password = dev_cfg->mqtt_password[0] ? dev_cfg->mqtt_password : NULL,
            },
            .client_id = dev_cfg->device_id,
        },
        .session = {
            .keepalive = MQTT_KEEPALIVE_SEC,
            .last_will = {
                .topic = s_topic_heartbeat,
                .msg   = "{\"online\":false}",
                .qos   = 1,
                .retain = 1,
            },
        },
        .network = {
            .reconnect_timeout_ms = MQTT_RECONNECT_DELAY_MS,
        },
    };

    s_client = esp_mqtt_client_init(&mqtt_cfg);
    if (!s_client) return ESP_FAIL;

    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    ESP_LOGI(TAG, "MQTT client initialised (broker=%s)", dev_cfg->mqtt_uri);
    return ESP_OK;
}

esp_err_t mqtt_handler_start(void)
{
    if (!s_client) return ESP_ERR_INVALID_STATE;
    return esp_mqtt_client_start(s_client);
}

void mqtt_handler_stop(void)
{
    if (s_client) {
        esp_mqtt_client_stop(s_client);
        s_connected = false;
    }
}

bool mqtt_handler_is_connected(void) { return s_connected; }

uint32_t mqtt_handler_get_reconnect_count(void) { return s_reconnect_count; }

/* ── Publish helpers ──────────────────────────────────────────────────────── */
esp_err_t mqtt_handler_publish_ack(const char *cmd_id, bool success,
                                   uint32_t pulses_done, const char *reason)
{
    if (!s_connected) {
        ESP_LOGW(TAG, "Cannot publish ack – not connected");
        return ESP_ERR_INVALID_STATE;
    }
    char buf[256];
    snprintf(buf, sizeof(buf),
             "{\"cmd_id\":\"%s\",\"success\":%s,\"pulses_done\":%lu,\"reason\":\"%s\"}",
             cmd_id, success ? "true" : "false",
             (unsigned long)pulses_done,
             reason ? reason : "");
    int msg_id = esp_mqtt_client_publish(s_client, s_topic_ack, buf, 0, MQTT_QOS_ACK, 0);
    if (msg_id < 0) {
        ESP_LOGE(TAG, "Ack publish failed");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Ack published: %s", buf);
    return ESP_OK;
}

esp_err_t mqtt_handler_publish_heartbeat(const heartbeat_payload_t *payload)
{
    if (!s_connected || !payload) return ESP_ERR_INVALID_STATE;

    cJSON *root = cJSON_CreateObject();
    if (!root) return ESP_ERR_NO_MEM;

    cJSON_AddStringToObject(root, "device_id",       payload->device_id ? payload->device_id : "");
    cJSON_AddStringToObject(root, "fw_version",      payload->fw_version ? payload->fw_version : "");
    cJSON_AddNumberToObject(root, "uptime_seconds",  payload->uptime_seconds);
    cJSON_AddStringToObject(root, "last_cmd_id",     payload->last_cmd_id ? payload->last_cmd_id : "");
    cJSON_AddStringToObject(root, "last_cmd_status", payload->last_cmd_status ? payload->last_cmd_status : "idle");
    cJSON_AddNumberToObject(root, "rssi",            payload->rssi);
    cJSON_AddNumberToObject(root, "free_heap",       payload->free_heap);
    cJSON_AddNumberToObject(root, "total_reboots",          payload->total_reboots);
    cJSON_AddNumberToObject(root, "total_brownouts",        payload->total_brownouts);
    cJSON_AddNumberToObject(root, "total_watchdog_resets",  payload->total_watchdog_resets);
    cJSON_AddNumberToObject(root, "total_mqtt_reconnects",  payload->total_mqtt_reconnects);
    cJSON_AddNumberToObject(root, "total_cmd_executed",     payload->total_cmd_executed);
    cJSON_AddNumberToObject(root, "total_cmd_failed",       payload->total_cmd_failed);

    if (isnan(payload->internal_temperature)) {
        cJSON_AddNullToObject(root, "internal_temperature");
    } else {
        cJSON_AddNumberToObject(root, "internal_temperature", (double)payload->internal_temperature);
    }

    if (isnan(payload->supply_voltage_sample)) {
        cJSON_AddNullToObject(root, "supply_voltage_sample");
    } else {
        cJSON_AddNumberToObject(root, "supply_voltage_sample", (double)payload->supply_voltage_sample);
    }

    cJSON_AddBoolToObject(root, "online", true);

    char *json_str = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json_str) return ESP_ERR_NO_MEM;

    int msg_id = esp_mqtt_client_publish(s_client, s_topic_heartbeat, json_str, 0,
                                         MQTT_QOS_HEARTBEAT, 1 /* retain */);
    free(json_str);
    return msg_id >= 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t mqtt_handler_publish_log(const char *json_entry)
{
    if (!s_connected || !json_entry) return ESP_ERR_INVALID_STATE;
    int msg_id = esp_mqtt_client_publish(s_client, s_topic_log, json_entry, 0,
                                         MQTT_QOS_HEARTBEAT, 0);
    return msg_id >= 0 ? ESP_OK : ESP_FAIL;
}
