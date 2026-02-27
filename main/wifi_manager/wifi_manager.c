/**
 * @file wifi_manager.c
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
 * @brief Wi-Fi STA/AP manager with two-tier reconnect policy (Rev 1.2).
 *
 * Tier 1 (attempts 1–WIFI_RECONNECT_FAST_MAX): exponential backoff reconnect.
 * Tier 2 (after Tier 1 exhausted): full driver stop/deinit/init/start/connect.
 * System reboot after WIFI_HARD_RESET_MAX Tier-2 resets within WIFI_HARD_RESET_WINDOW_MS.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/ip4_addr.h"
#include "wifi_manager.h"
#include "app_config.h"

static const char *TAG = "wifi_mgr";

/* Event bits */
#define WIFI_CONNECTED_BIT   BIT0
#define WIFI_FAIL_BIT        BIT1

static EventGroupHandle_t   s_wifi_eg           = NULL;
static esp_netif_t         *s_sta_netif          = NULL;
static esp_netif_t         *s_ap_netif           = NULL;
static bool                 s_connected          = false;
static char                 s_ip_str[16]         = "0.0.0.0";
static uint32_t             s_reconnect_delay_ms = WIFI_RECONNECT_DELAY_MS;
static char                 s_sta_ssid[64]       = {0};
static char                 s_sta_pass[64]       = {0};
static bool                 s_sta_active         = false;
static char                 s_ap_ssid[64]        = {0};
static char                 s_ap_pass[64]        = {0};
static bool                 s_ap_active          = false;

/* Two-tier reconnect state */
static volatile uint32_t    s_disconnect_count         = 0;
static volatile uint32_t    s_hard_reset_count_session = 0;
static int64_t              s_hard_reset_window_start  = 0;
static TaskHandle_t         s_hard_reset_task          = NULL;

ESP_EVENT_DEFINE_BASE(WIFI_EVENT_BASE_APP);

/* ── Hard-reset task (runs in its own stack, NOT in event-loop context) ──── */
static void apply_sta_config(void)
{
    if (!s_sta_netif) { s_sta_netif = esp_netif_create_default_wifi_sta(); }

    wifi_mode_t mode = s_ap_active ? WIFI_MODE_APSTA : WIFI_MODE_STA;
    esp_wifi_set_mode(mode);

    if (s_ap_active) {
        if (!s_ap_netif) { s_ap_netif = esp_netif_create_default_wifi_ap(); }
        wifi_config_t ap_cfg = {0};
        strncpy((char *)ap_cfg.ap.ssid,     s_ap_ssid, sizeof(ap_cfg.ap.ssid)     - 1);
        strncpy((char *)ap_cfg.ap.password, s_ap_pass, sizeof(ap_cfg.ap.password) - 1);
        ap_cfg.ap.ssid_len       = strlen(s_ap_ssid);
        ap_cfg.ap.channel        = AP_CHANNEL;
        ap_cfg.ap.authmode       = strlen(s_ap_pass) > 0 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        ap_cfg.ap.max_connection = AP_MAX_CONN;
        esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    }

    wifi_config_t sta_cfg = {0};
    strncpy((char *)sta_cfg.sta.ssid,     s_sta_ssid, sizeof(sta_cfg.sta.ssid)     - 1);
    strncpy((char *)sta_cfg.sta.password, s_sta_pass, sizeof(sta_cfg.sta.password) - 1);
    sta_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    sta_cfg.sta.pmf_cfg.capable    = true;
    sta_cfg.sta.pmf_cfg.required   = false;
    esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
}

static void hard_reset_task(void *arg)
{
    while (true) {
        /* Sleep until the event handler wakes us */
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        /* Check / reset the 30-minute hard-reset window */
        int64_t now_us = esp_timer_get_time();
        if ((now_us - s_hard_reset_window_start) >
            (int64_t)WIFI_HARD_RESET_WINDOW_MS * 1000LL) {
            s_hard_reset_count_session = 0;
            s_hard_reset_window_start  = now_us;
            ESP_LOGI(TAG, "Hard-reset window expired – counter reset");
        }

        s_hard_reset_count_session++;
        ESP_LOGW(TAG, "Wi-Fi Tier-2 hard reset #%lu (window budget: %d)",
                 (unsigned long)s_hard_reset_count_session, WIFI_HARD_RESET_MAX);

        if ((int32_t)s_hard_reset_count_session > WIFI_HARD_RESET_MAX) {
            ESP_LOGE(TAG, "Tier-2 hard reset limit exceeded – rebooting system");
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        }

        esp_event_post(WIFI_EVENT_BASE_APP, WIFI_APP_EVT_HARD_RESET, NULL, 0,
                       pdMS_TO_TICKS(100));

        /* Full driver teardown */
        s_connected = false;
        xEventGroupClearBits(s_wifi_eg, WIFI_CONNECTED_BIT);
        esp_wifi_stop();
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_wifi_deinit();
        vTaskDelay(pdMS_TO_TICKS(100));

        /* Full driver bring-up */
        wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&init_cfg) != ESP_OK) {
            ESP_LOGE(TAG, "esp_wifi_init failed after hard reset – rebooting");
            esp_restart();
        }

        apply_sta_config();
        esp_wifi_start();
        /* esp_wifi_start fires WIFI_EVENT_STA_START → handler calls esp_wifi_connect() */

        /* Reset Tier-1 counters for the new connection cycle */
        s_disconnect_count   = 0;
        s_reconnect_delay_ms = WIFI_RECONNECT_DELAY_MS;
        ESP_LOGI(TAG, "Tier-2 hard reset complete – reconnecting");
    }
}

/* ── Event handlers ─────────────────────────────────────────────────────── */
static void sta_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    if (base == WIFI_EVENT) {
        switch (event_id) {
            case WIFI_EVENT_STA_START:
                ESP_LOGI(TAG, "STA start – connecting to '%s'", s_sta_ssid);
                esp_wifi_connect();
                break;

            case WIFI_EVENT_STA_DISCONNECTED: {
                s_connected = false;
                xEventGroupClearBits(s_wifi_eg, WIFI_CONNECTED_BIT);
                esp_event_post(WIFI_EVENT_BASE_APP, WIFI_APP_EVT_STA_DISCONNECTED,
                               NULL, 0, portMAX_DELAY);
                s_disconnect_count++;

                if (s_disconnect_count <= WIFI_RECONNECT_FAST_MAX) {
                    /* Tier 1: exponential back-off reconnect */
                    ESP_LOGW(TAG, "Disconnected (attempt %lu/%d) – retrying in %lu ms",
                             (unsigned long)s_disconnect_count,
                             WIFI_RECONNECT_FAST_MAX,
                             (unsigned long)s_reconnect_delay_ms);
                    vTaskDelay(pdMS_TO_TICKS(s_reconnect_delay_ms));
                    s_reconnect_delay_ms = s_reconnect_delay_ms * WIFI_RECONNECT_BACKOFF_FACTOR;
                    if (s_reconnect_delay_ms > WIFI_RECONNECT_MAX_DELAY_MS) {
                        s_reconnect_delay_ms = WIFI_RECONNECT_MAX_DELAY_MS;
                    }
                    if (s_sta_active) { esp_wifi_connect(); }
                } else {
                    /* Tier 2: notify hard-reset task – must NOT call deinit here */
                    ESP_LOGW(TAG, "Tier-1 exhausted (%d attempts) – triggering hard reset",
                             WIFI_RECONNECT_FAST_MAX);
                    BaseType_t hp = pdFALSE;
                    vTaskNotifyGiveFromISR(s_hard_reset_task, &hp);
                    portYIELD_FROM_ISR(hp);
                }
                break;
            }
            default: break;
        }
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        s_connected          = true;
        s_disconnect_count   = 0;
        s_reconnect_delay_ms = WIFI_RECONNECT_DELAY_MS;
        xEventGroupSetBits(s_wifi_eg, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "Got IP: %s", s_ip_str);
        esp_event_post(WIFI_EVENT_BASE_APP, WIFI_APP_EVT_STA_GOT_IP,
                       NULL, 0, portMAX_DELAY);
    }
}

static void ap_event_handler(void *arg, esp_event_base_t base,
                              int32_t event_id, void *event_data)
{
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        ESP_LOGI(TAG, "Client connected to AP");
    }
}

/* ── Init ──────────────────────────────────────────────────────────────────────── */
esp_err_t wifi_mgr_init(void)
{
    s_wifi_eg = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               sta_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                               sta_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED,
                                               ap_event_handler, NULL));
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) return err;

    /* Create the hard-reset task at lower priority than main (priority 2) */
    s_hard_reset_window_start = esp_timer_get_time();
    BaseType_t ret = xTaskCreate(hard_reset_task, "wifi_hrst", 4096, NULL, 2,
                                 &s_hard_reset_task);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create hard-reset task");
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* ── Start STA ──────────────────────────────────────────────────────────────────── */
esp_err_t wifi_mgr_start_sta(const char *ssid, const char *password)
{
    strncpy(s_sta_ssid, ssid, sizeof(s_sta_ssid) - 1);
    strncpy(s_sta_pass, password, sizeof(s_sta_pass) - 1);
    s_sta_active         = true;
    s_disconnect_count   = 0;
    s_reconnect_delay_ms = WIFI_RECONNECT_DELAY_MS;

    if (!s_sta_netif) { s_sta_netif = esp_netif_create_default_wifi_sta(); }
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    wifi_config_t wifi_cfg = {0};
    strncpy((char *)wifi_cfg.sta.ssid,     ssid,     sizeof(wifi_cfg.sta.ssid)     - 1);
    strncpy((char *)wifi_cfg.sta.password, password, sizeof(wifi_cfg.sta.password) - 1);
    wifi_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wifi_cfg.sta.pmf_cfg.capable    = true;
    wifi_cfg.sta.pmf_cfg.required   = false;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    return esp_wifi_start();
}

/* ── Start AP ────────────────────────────────────────────────────────────────────── */
esp_err_t wifi_mgr_start_ap(const char *ssid, const char *password)
{
    strncpy(s_ap_ssid, ssid,     sizeof(s_ap_ssid) - 1);
    strncpy(s_ap_pass, password, sizeof(s_ap_pass) - 1);
    s_ap_active = true;

    if (!s_ap_netif) { s_ap_netif = esp_netif_create_default_wifi_ap(); }
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));

    wifi_config_t ap_cfg = {0};
    strncpy((char *)ap_cfg.ap.ssid,     ssid,     sizeof(ap_cfg.ap.ssid)     - 1);
    strncpy((char *)ap_cfg.ap.password, password, sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.ssid_len       = strlen(ssid);
    ap_cfg.ap.channel        = AP_CHANNEL;
    ap_cfg.ap.authmode       = strlen(password) > 0 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ap_cfg.ap.max_connection = AP_MAX_CONN;

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    esp_err_t err = esp_wifi_start();
    if (err == ESP_OK) {
        esp_event_post(WIFI_EVENT_BASE_APP, WIFI_APP_EVT_AP_STARTED, NULL, 0,
                       portMAX_DELAY);
        ESP_LOGI(TAG, "AP '%s' started", ssid);
    }
    return err;
}

/* ── Dual mode ──────────────────────────────────────────────────────────────────── */
esp_err_t wifi_mgr_start_dual(const char *sta_ssid, const char *sta_pass,
                               const char *ap_ssid,  const char *ap_pass)
{
    strncpy(s_sta_ssid, sta_ssid, sizeof(s_sta_ssid) - 1);
    strncpy(s_sta_pass, sta_pass, sizeof(s_sta_pass) - 1);
    strncpy(s_ap_ssid,  ap_ssid,  sizeof(s_ap_ssid)  - 1);
    strncpy(s_ap_pass,  ap_pass,  sizeof(s_ap_pass)  - 1);
    s_sta_active         = true;
    s_ap_active          = true;
    s_disconnect_count   = 0;
    s_reconnect_delay_ms = WIFI_RECONNECT_DELAY_MS;

    if (!s_sta_netif) s_sta_netif = esp_netif_create_default_wifi_sta();
    if (!s_ap_netif)  s_ap_netif  = esp_netif_create_default_wifi_ap();

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    wifi_config_t sta_cfg = {0};
    strncpy((char *)sta_cfg.sta.ssid,     sta_ssid, sizeof(sta_cfg.sta.ssid)     - 1);
    strncpy((char *)sta_cfg.sta.password, sta_pass, sizeof(sta_cfg.sta.password) - 1);
    sta_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));

    wifi_config_t ap_cfg = {0};
    strncpy((char *)ap_cfg.ap.ssid,     ap_ssid, sizeof(ap_cfg.ap.ssid)     - 1);
    strncpy((char *)ap_cfg.ap.password, ap_pass,  sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.ssid_len       = strlen(ap_ssid);
    ap_cfg.ap.channel        = AP_CHANNEL;
    ap_cfg.ap.authmode       = strlen(ap_pass) > 0 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ap_cfg.ap.max_connection = AP_MAX_CONN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));

    return esp_wifi_start();
}

/* ── Stop ───────────────────────────────────────────────────────────────────────── */
void wifi_mgr_stop(void)
{
    s_sta_active = false;
    esp_wifi_stop();
}

/* ── Getters ──────────────────────────────────────────────────────────────────── */
bool wifi_mgr_is_connected(void) { return s_connected; }

uint32_t wifi_mgr_get_hard_reset_count(void) { return s_hard_reset_count_session; }

int wifi_mgr_get_rssi(void)
{
    if (!s_connected) return 0;
    wifi_ap_record_t ap_info;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) { return ap_info.rssi; }
    return 0;
}

const char *wifi_mgr_get_ip_str(void) { return s_ip_str; }
