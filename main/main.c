/**
 * @file main.c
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
 * @brief ESP32 Industrial Pulse Controller – application entry point.
 *
 * Boot sequence
 * ─────────────
 * 1. NVS init + config load
 * 2. Watchdog / brownout init
 * 3. Log manager init (LittleFS)
 * 4. State machine init (resolve mid-command reboot)
 * 5. Pulse engine init
 * 6. Wi-Fi init
 *    a. If installer button held at boot → AP-only mode + installer wizard
 *    b. Otherwise → STA mode; also start wizard in dual mode for convenience
 * 7. MQTT init + start
 * 8. OTA confirm (if post-OTA boot)
 * 9. Heartbeat task start
 * 10. Main loop (WDT feed + reboot recovery)
 */
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_sntp.h"
#include "driver/gpio.h"

#include "app_config.h"
#include "nvs_manager.h"
#include "state_machine.h"
#include "pulse_engine.h"
#include "wifi_manager.h"
#include "mqtt_handler.h"
#include "heartbeat.h"
#include "log_manager.h"
#include "watchdog_manager.h"
#include "ota_manager.h"
#include "installer_ui.h"

static const char *TAG = "main";

/* ── Step 0: Output GPIO safety init (Rev 1.2) ──────────────────────────── */
/*
 * Must be called as the ABSOLUTE FIRST action in app_main(), before NVS, before
 * any other peripheral init.  Drives GPIO 25/26/27 LOW immediately to close the
 * floating-output window between hardware reset and GPIO init code.
 * See Architecture Doc Rev 1.2, Section "Output GPIO Safety During Boot".
 */
static void hal_outputs_safe_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << GPIO_OUTPUT_PHOTOMOS) |
                        (1ULL << GPIO_OUTPUT_RELAY)    |
                        (1ULL << GPIO_OUTPUT_OC),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(GPIO_OUTPUT_PHOTOMOS, 0);
    gpio_set_level(GPIO_OUTPUT_RELAY,    0);
    gpio_set_level(GPIO_OUTPUT_OC,       0);
}

/* ── Global config objects ───────────────────────────────────────── */
static device_config_t   s_dev_cfg;
static pulse_config_t    s_pulse_cfg;
static health_counters_t s_health;   /* live cumulative counters, persisted to NVS */

/* ── Forward declarations ─────────────────────────────────────────── */
static void on_mqtt_command(const cmd_descriptor_t *cmd);
static void on_pulse_done(uint32_t pulses_done, bool success);
static void on_brownout(void);
static bool is_installer_button_held(void);
static void ntp_sync(void);

/* ── Pulse done callback (called from timer ISR → use notification) ─ */
static TaskHandle_t s_main_task = NULL;
#define NOTIFY_PULSE_DONE   BIT0
#define NOTIFY_PENDING_REACK BIT1

static bool      s_pulse_success;
static uint32_t  s_pulse_done_count;

static void on_pulse_done(uint32_t pulses_done, bool success)
{
    s_pulse_done_count = pulses_done;
    s_pulse_success    = success;
    BaseType_t hp = pdFALSE;
    xTaskNotifyFromISR(s_main_task, NOTIFY_PULSE_DONE, eSetBits, &hp);
    portYIELD_FROM_ISR(hp);
}

/* ── Brownout handler ─────────────────────────────────────────────── */
static void on_brownout(void)
{
    /* Abort any running pulses immediately */
    pulse_engine_abort();
    /* NVS state already persisted; brownout-reboot recovery handled in sm_init */
}

/* ── MQTT command handler ─────────────────────────────────────────── */
static void on_mqtt_command(const cmd_descriptor_t *cmd_in)
{
    /* Copy to local for safe use outside MQTT task */
    cmd_descriptor_t cmd;
    memcpy(&cmd, cmd_in, sizeof(cmd));

    /* Resolve pulse count: direct pulses or cents mapping */
    if (cmd.pulses == 0 && cmd.amount_cents > 0) {
        if (s_pulse_cfg.cents_per_pulse > 0) {
            cmd.pulses = cmd.amount_cents / s_pulse_cfg.cents_per_pulse;
        } else if (s_pulse_cfg.pulses_per_chf > 0) {
            /* amount_cents / 100 = CHF, multiply by pulses_per_chf */
            cmd.pulses = (cmd.amount_cents / 100) * s_pulse_cfg.pulses_per_chf;
        }
    }

    sm_result_t res = sm_accept_command(&cmd);

    if (res == SM_ERR_DUPLICATE) {
        /* Re-send cached ack */
        cmd_record_t rec;
        sm_get_current_record(&rec);
        mqtt_handler_publish_ack(rec.cmd_id,
                                 rec.fail_reason[0] == '\0',
                                 rec.pulses_executed,
                                 rec.fail_reason[0] ? rec.fail_reason : NULL);
        ESP_LOGW(TAG, "Duplicate cmd_id '%s' – re-acked", cmd.cmd_id);
        return;
    }

    if (res == SM_ERR_BUSY) {
        mqtt_handler_publish_ack(cmd.cmd_id, false, 0, "device_busy");
        return;
    }

    if (res != SM_OK) {
        mqtt_handler_publish_ack(cmd.cmd_id, false, 0, "invalid_command");
        return;
    }

    /* Notify main task to execute */
    xTaskNotify(s_main_task, NOTIFY_PULSE_DONE, eSetValueWithoutOverwrite);
    /* Actually signal via a separate bit */
    xTaskNotify(s_main_task, 0, eSetBits);  /* wake main loop */
}

/* ── Installer button check ───────────────────────────────────────── */
static bool is_installer_button_held(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << GPIO_INSTALLER_BUTTON),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);

    /* Check if button is held for INSTALLER_HOLD_MS */
    uint32_t start = xTaskGetTickCount();
    while (gpio_get_level(GPIO_INSTALLER_BUTTON) == 0) {
        if ((xTaskGetTickCount() - start) * portTICK_PERIOD_MS >= GPIO_INSTALLER_HOLD_MS) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}

/* ── NTP sync ─────────────────────────────────────────────────────── */
static void ntp_sync(void)
{
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, NTP_SERVER);
    esp_sntp_init();
    ESP_LOGI(TAG, "NTP sync started");
}

/* ── Main entry point ─────────────────────────────────────────────── */
void app_main(void)
{
    s_main_task = xTaskGetCurrentTaskHandle();

    /* Step 0 – Safety: drive output GPIOs LOW before any other init.
     * Closes the floating-output window between HW reset and GPIO init.
     * MUST be first call in app_main(). See Architecture Rev 1.2. */
    hal_outputs_safe_init();

    ESP_LOGI(TAG, "═══════════════════════════════════════");
    ESP_LOGI(TAG, " ESP32 Pulse Controller  FW %s", FW_VERSION);
    ESP_LOGI(TAG, "═══════════════════════════════════════");

    /* 1. NVS */
    ESP_ERROR_CHECK(nvs_mgr_init());
    nvs_mgr_load_device_config(&s_dev_cfg);
    nvs_mgr_load_pulse_config(&s_pulse_cfg);
    ESP_LOGI(TAG, "Config loaded: device_id='%s'", s_dev_cfg.device_id);

    /* 2. Watchdog + brownout */
    ESP_ERROR_CHECK(wdt_mgr_init(on_brownout));
    ESP_LOGI(TAG, "Reset reason: %s", wdt_mgr_reset_reason_str());

    /* 2b. Health counters – load from NVS, increment reboot/brownout/wdt counts */
    nvs_mgr_load_health_counters(&s_health);
    s_health.total_reboots++;
    if (wdt_mgr_was_brownout_reset())  s_health.total_brownouts++;
    if (wdt_mgr_was_watchdog_reset())  s_health.total_watchdog_resets++;
    nvs_mgr_save_health_counters(&s_health);
    ESP_LOGI(TAG, "Health: reboots=%lu brownouts=%lu wdt=%lu cmd_ok=%lu cmd_fail=%lu",
             (unsigned long)s_health.total_reboots,
             (unsigned long)s_health.total_brownouts,
             (unsigned long)s_health.total_watchdog_resets,
             (unsigned long)s_health.total_cmd_executed,
             (unsigned long)s_health.total_cmd_failed);

    /* 3. Log manager */
    ESP_ERROR_CHECK(log_mgr_init());

    /* 4. State machine */
    bool pending_reack = false;
    ESP_ERROR_CHECK(sm_init(&pending_reack));

    /* 5. Pulse engine */
    ESP_ERROR_CHECK(pulse_engine_init(&s_pulse_cfg));

    /* 6. Wi-Fi */
    ESP_ERROR_CHECK(wifi_mgr_init());

    bool installer_mode = is_installer_button_held() || s_dev_cfg.installer_mode;
    char ap_ssid[32];
    uint8_t mac[6];
    esp_wifi_get_mac(WIFI_IF_STA, mac);
    snprintf(ap_ssid, sizeof(ap_ssid), "%s%02X%02X", AP_SSID_PREFIX, mac[4], mac[5]);

    if (installer_mode) {
        ESP_LOGI(TAG, "Installer mode – starting AP only");
        ESP_ERROR_CHECK(wifi_mgr_start_ap(ap_ssid, AP_PASSWORD));
        ESP_ERROR_CHECK(installer_ui_start());
        ESP_LOGI(TAG, "Installer UI available at http://192.168.4.1");
        /* Stay in AP mode – no MQTT, no heartbeat */
        while (true) {
            wdt_mgr_feed();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        return;
    }

    /* Normal mode: STA + dual AP for installer access */
    if (s_dev_cfg.wifi_ssid[0] != '\0') {
        ESP_ERROR_CHECK(wifi_mgr_start_dual(s_dev_cfg.wifi_ssid, s_dev_cfg.wifi_password,
                                            ap_ssid, AP_PASSWORD));
    } else {
        ESP_LOGW(TAG, "No STA credentials – starting AP only for initial setup");
        ESP_ERROR_CHECK(wifi_mgr_start_ap(ap_ssid, AP_PASSWORD));
    }

    /* Start installer UI (accessible via AP regardless of STA state) */
    ESP_ERROR_CHECK(installer_ui_start());

    /* 7. Wait for Wi-Fi STA connection before starting MQTT */
    ESP_LOGI(TAG, "Waiting for Wi-Fi STA...");
    uint32_t wifi_wait = 0;
    while (!wifi_mgr_is_connected() && wifi_wait < 30000) {
        vTaskDelay(pdMS_TO_TICKS(500));
        wifi_wait += 500;
        wdt_mgr_feed();
    }

    if (wifi_mgr_is_connected()) {
        ntp_sync();

        ESP_ERROR_CHECK(mqtt_handler_init(&s_dev_cfg, on_mqtt_command));
        ESP_ERROR_CHECK(mqtt_handler_start());
        ESP_LOGI(TAG, "MQTT started");

        /* 8. OTA confirm */
        ota_mgr_init();
        /* Wait a bit for MQTT to confirm connected then confirm OTA */
        vTaskDelay(pdMS_TO_TICKS(3000));
        ota_mgr_confirm();

        /* 9. Heartbeat */
        heartbeat_update_counters(&s_health);
        heartbeat_start(s_dev_cfg.device_id, FW_VERSION,
                        s_dev_cfg.heartbeat_interval_sec);

        /* Handle pending re-ack from brownout recovery */
        if (pending_reack) {
            cmd_record_t rec;
            sm_get_current_record(&rec);
            ESP_LOGW(TAG, "Sending pending re-ack for cmd_id='%s'", rec.cmd_id);
            // Poll for MQTT connection
            for (int i = 0; i < 10 && !mqtt_handler_is_connected(); i++) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                wdt_mgr_feed();
            }
            mqtt_handler_publish_ack(rec.cmd_id, false,
                                     rec.pulses_executed, rec.fail_reason);
        }
    } else {
        ESP_LOGW(TAG, "Wi-Fi STA not connected – running in AP-only mode");
    }

    /* ── 10. Main loop ──────────────────────────────────────────────── */
    ESP_LOGI(TAG, "Main loop running");

    while (true) {
        wdt_mgr_feed();

        /* Wait for a notification or timeout */
        uint32_t bits = 0;
        xTaskNotifyWait(0, ULONG_MAX, &bits, pdMS_TO_TICKS(5000));

        /* Check if state machine is PREPARED (command accepted in MQTT callback) */
        if (sm_get_state() == DEV_STATE_PREPARED) {
            cmd_record_t rec;
            sm_get_current_record(&rec);

            sm_begin_execution();

            esp_err_t err = pulse_engine_fire(rec.pulses_requested, on_pulse_done);
            if (err != ESP_OK) {
                sm_finish_execution(false, "pulse_engine_start_failed");
                mqtt_handler_publish_ack(rec.cmd_id, false, 0, "pulse_engine_start_failed");
                s_health.total_cmd_failed++;
                nvs_mgr_save_health_counters(&s_health);
                heartbeat_update_counters(&s_health);
                sm_reset_to_idle();
                continue;
            }

            /* Wait for pulse completion notification */
            xTaskNotifyWait(0, NOTIFY_PULSE_DONE, &bits, pdMS_TO_TICKS(60000));

            if (bits & NOTIFY_PULSE_DONE) {
                bool ok = s_pulse_success;
                uint32_t done = s_pulse_done_count;

                sm_finish_execution(ok, ok ? NULL : "pulse_aborted");

                /* Log entry */
                log_entry_t le = {0};
                strncpy(le.cmd_id, rec.cmd_id, sizeof(le.cmd_id) - 1);
                le.timestamp_us     = esp_timer_get_time();
                le.output_type      = s_pulse_cfg.output_type;
                le.pulses_requested = rec.pulses_requested;
                le.pulses_executed  = done;
                le.success          = ok;
                if (!ok) strncpy(le.reason, "aborted", sizeof(le.reason) - 1);
                log_mgr_append(&le);

                /* Publish ack */
                for (int retry = 0; retry < 3; retry++) {
                    if (mqtt_handler_publish_ack(rec.cmd_id, ok, done,
                                                  ok ? NULL : "pulse_aborted") == ESP_OK) {
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(1000));
                }

                /* Update health counters */
                if (ok) { s_health.total_cmd_executed++; }
                else    { s_health.total_cmd_failed++;   }
                nvs_mgr_save_health_counters(&s_health);
                heartbeat_update_counters(&s_health);

                sm_reset_to_idle();
                ESP_LOGI(TAG, "Command '%s' complete: %lu/%lu pulses (ok=%d)",
                         rec.cmd_id, (unsigned long)done,
                         (unsigned long)rec.pulses_requested, ok);
            } else {
                /* Timeout – abort */
                pulse_engine_abort();
                uint32_t done = pulse_engine_get_count();
                sm_finish_execution(false, "timeout");
                cmd_record_t r2; sm_get_current_record(&r2);
                mqtt_handler_publish_ack(r2.cmd_id, false, done, "execution_timeout");
                s_health.total_cmd_failed++;
                nvs_mgr_save_health_counters(&s_health);
                heartbeat_update_counters(&s_health);
                sm_reset_to_idle();
                ESP_LOGE(TAG, "Command execution timed out");
            }
        }

        /* Reconnect MQTT if Wi-Fi is connected but MQTT dropped */
        if (wifi_mgr_is_connected() && !mqtt_handler_is_connected()) {
            ESP_LOGW(TAG, "MQTT disconnected – client handles reconnect automatically");
        }

        /* Sync per-session MQTT reconnect count to persisted health counter */
        {
            static uint32_t s_session_reconnects_last = 0;
            uint32_t cur = mqtt_handler_get_reconnect_count();
            if (cur != s_session_reconnects_last) {
                s_health.total_mqtt_reconnects += (cur - s_session_reconnects_last);
                s_session_reconnects_last = cur;
                nvs_mgr_save_health_counters(&s_health);
                heartbeat_update_counters(&s_health);
                ESP_LOGI(TAG, "MQTT reconnect count updated: total=%lu",
                         (unsigned long)s_health.total_mqtt_reconnects);
            }
        }

        /* Sync Wi-Fi hard-reset count to persisted health counter */
        {
            static uint32_t s_hw_resets_last = 0;
            uint32_t cur = wifi_mgr_get_hard_reset_count();
            if (cur != s_hw_resets_last) {
                s_health.total_wifi_hard_resets += (cur - s_hw_resets_last);
                s_hw_resets_last = cur;
                nvs_mgr_save_health_counters(&s_health);
                heartbeat_update_counters(&s_health);
                ESP_LOGW(TAG, "Wi-Fi hard reset count updated: total=%lu",
                         (unsigned long)s_health.total_wifi_hard_resets);
            }
        }
    }
}
