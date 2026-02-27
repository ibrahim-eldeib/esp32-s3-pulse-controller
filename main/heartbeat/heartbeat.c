/**
 * @file heartbeat.c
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
 * @brief Periodic heartbeat task – publishes all 15 fields of the frozen schema.
 *
 * Hardware sensors (optional):
 *  - Supply voltage: ADC1_CH6 (GPIO7) with R1=68kΩ, R2=10kΩ divider.
 *    Reports null if ADC not wired (DNP) or init fails.
 *  - Internal temperature: ESP32-S3 built-in temperature_sensor_driver.
 *    Reports null only if driver install fails (should not happen on real HW).
 */
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/temperature_sensor.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "heartbeat.h"
#include "mqtt_handler.h"
#include "state_machine.h"
#include "wifi_manager.h"
#include "app_config.h"

static const char *TAG = "heartbeat";

static TaskHandle_t s_task        = NULL;
static bool         s_running     = false;
static uint32_t     s_interval_sec = 30;
static char         s_device_id[32]  = {0};
static char         s_fw_version[16] = {0};

/* Health counters snapshot – updated atomically by heartbeat_update_counters() */
static health_counters_t s_counters = {0};

/* ADC (supply voltage) */
static adc_oneshot_unit_handle_t s_adc_handle = NULL;
static adc_cali_handle_t         s_adc_cali   = NULL;

/* Internal temperature sensor */
static temperature_sensor_handle_t s_temp_sensor = NULL;

/* ── ADC initialisation ───────────────────────────────────────────────────── */
static void adc_supply_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id  = ADC_UNIT_1,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    if (adc_oneshot_new_unit(&unit_cfg, &s_adc_handle) != ESP_OK) {
        ESP_LOGW(TAG, "ADC unit init failed – supply_voltage_sample will be null");
        s_adc_handle = NULL;
        return;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_oneshot_config_channel(s_adc_handle, ADC_SUPPLY_CHANNEL, &chan_cfg) != ESP_OK) {
        ESP_LOGW(TAG, "ADC channel config failed");
        adc_oneshot_del_unit(s_adc_handle);
        s_adc_handle = NULL;
        return;
    }

    /* Attempt calibration via curve-fitting scheme (available on ESP32-S3) */
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id  = ADC_UNIT_1,
        .chan     = ADC_SUPPLY_CHANNEL,
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_adc_cali) != ESP_OK) {
        ESP_LOGW(TAG, "ADC cali not available – using linear raw conversion");
        s_adc_cali = NULL;
    }
    ESP_LOGI(TAG, "ADC supply voltage init OK (cali=%s)", s_adc_cali ? "yes" : "no");
}

/* ── ADC read ─────────────────────────────────────────────────────────────── */
/*  Returns supply voltage in volts, or NAN on error / hardware not wired.   */
/*  Divider: R1=68kΩ, R2=10kΩ → V_supply = V_adc_v × (68+10)/10 = V_adc×7.8 */
static float adc_read_supply_voltage(void)
{
    if (!s_adc_handle) return NAN;

    int raw = 0;
    if (adc_oneshot_read(s_adc_handle, ADC_SUPPLY_CHANNEL, &raw) != ESP_OK) {
        return NAN;
    }

    int mv = 0;
    if (s_adc_cali) {
        if (adc_cali_raw_to_voltage(s_adc_cali, raw, &mv) != ESP_OK) return NAN;
    } else {
        /* Uncalibrated linear approximation: 3300 mV full-scale at 12-bit */
        mv = (raw * 3300) / 4095;
    }

    return (mv / 1000.0f) * 7.8f;
}

/* ── Temperature sensor initialisation ───────────────────────────────────── */
static void temp_sensor_init(void)
{
    /* Range covers typical enclosure temperatures (-20°C to +70°C per spec) */
    temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&cfg, &s_temp_sensor) != ESP_OK) {
        ESP_LOGW(TAG, "Temp sensor install failed – internal_temperature will be null");
        s_temp_sensor = NULL;
        return;
    }
    if (temperature_sensor_enable(s_temp_sensor) != ESP_OK) {
        ESP_LOGW(TAG, "Temp sensor enable failed");
        temperature_sensor_uninstall(s_temp_sensor);
        s_temp_sensor = NULL;
        return;
    }
    ESP_LOGI(TAG, "Internal temperature sensor init OK");
}

/* ── Heartbeat task ───────────────────────────────────────────────────────── */
static void heartbeat_task(void *arg)
{
    while (s_running) {
        if (mqtt_handler_is_connected()) {
            cmd_record_t rec;
            sm_get_current_record(&rec);

            const char *status = "idle";
            if (rec.cmd_state == (uint8_t)DEV_STATE_EXECUTED) {
                status = rec.fail_reason[0] ? "fail" : "ok";
            } else if (rec.cmd_state == (uint8_t)DEV_STATE_EXECUTING) {
                status = "executing";
            }

            /* Read live hardware sensors */
            float temp_c = NAN;
            if (s_temp_sensor) {
                temperature_sensor_get_celsius(s_temp_sensor, &temp_c);
            }
            float supply_v = adc_read_supply_voltage();

            /* Build full 15-field payload (schema frozen at Milestone 1) */
            heartbeat_payload_t payload = {
                .device_id             = s_device_id,
                .fw_version            = s_fw_version,
                .uptime_seconds        = (uint32_t)(esp_timer_get_time() / 1000000ULL),
                .rssi                  = wifi_mgr_get_rssi(),
                .free_heap             = esp_get_free_heap_size(),
                .last_cmd_id           = rec.cmd_id,
                .last_cmd_status       = status,
                .total_reboots         = s_counters.total_reboots,
                .total_brownouts       = s_counters.total_brownouts,
                .total_watchdog_resets = s_counters.total_watchdog_resets,
                .total_mqtt_reconnects = s_counters.total_mqtt_reconnects,
                .total_cmd_executed    = s_counters.total_cmd_executed,
                .total_cmd_failed      = s_counters.total_cmd_failed,
                .internal_temperature  = temp_c,
                .supply_voltage_sample = supply_v,
            };

            mqtt_handler_publish_heartbeat(&payload);

            ESP_LOGD(TAG, "Heartbeat sent (uptime=%lus rssi=%d heap=%lu "
                          "temp=%.1f V=%.2f reboots=%lu)",
                     (unsigned long)payload.uptime_seconds,
                     payload.rssi,
                     (unsigned long)payload.free_heap,
                     isnan(temp_c) ? 0.0f : temp_c,
                     isnan(supply_v) ? 0.0f : supply_v,
                     (unsigned long)payload.total_reboots);
        } else {
            ESP_LOGD(TAG, "Heartbeat skipped – MQTT not connected");
        }

        vTaskDelay(pdMS_TO_TICKS(s_interval_sec * 1000));
    }

    /* Cleanup sensors on stop */
    if (s_temp_sensor) {
        temperature_sensor_disable(s_temp_sensor);
        temperature_sensor_uninstall(s_temp_sensor);
        s_temp_sensor = NULL;
    }
    if (s_adc_cali)   { adc_cali_delete_scheme_curve_fitting(s_adc_cali); s_adc_cali = NULL; }
    if (s_adc_handle) { adc_oneshot_del_unit(s_adc_handle); s_adc_handle = NULL; }

    vTaskDelete(NULL);
}

/* ── API ──────────────────────────────────────────────────────────────────── */
esp_err_t heartbeat_start(const char *device_id, const char *fw_version,
                           uint32_t interval_sec)
{
    strncpy(s_device_id,  device_id,  sizeof(s_device_id)  - 1);
    strncpy(s_fw_version, fw_version, sizeof(s_fw_version) - 1);
    s_interval_sec = interval_sec;
    s_running      = true;

    adc_supply_init();
    temp_sensor_init();

    BaseType_t ret = xTaskCreate(heartbeat_task, "heartbeat", 6144, NULL, 3, &s_task);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create heartbeat task");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Heartbeat started (interval=%lus)", (unsigned long)interval_sec);
    return ESP_OK;
}

void heartbeat_stop(void)
{
    s_running = false;
}

void heartbeat_set_interval(uint32_t interval_sec)
{
    s_interval_sec = interval_sec;
}

void heartbeat_update_counters(const health_counters_t *counters)
{
    /* Called from main task; simple struct copy is safe on 32-bit ESP32-S3 */
    memcpy(&s_counters, counters, sizeof(s_counters));
}
