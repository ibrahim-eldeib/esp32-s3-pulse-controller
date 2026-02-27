/**
 * @file app_config.h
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
 * @brief Central compile-time defaults and version constants.
 *        All runtime values are stored in NVS and loaded at boot.
 *        Target MCU: ESP32-S3 (ESP-IDF >= 5.1)
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

/* ── Firmware identity ────────────────────────────────────────────────────── */
#define FW_VERSION              "1.0.0"
#define FW_VERSION_MAJOR        1
#define FW_VERSION_MINOR        0
#define FW_VERSION_PATCH        0

/* ── AP / installer mode ─────────────────────────────────────────────────── */
#define AP_SSID_PREFIX          "PulseCtrl-"   /* + last 4 of MAC */
#define AP_PASSWORD             "installer123"
#define AP_CHANNEL              6
#define AP_MAX_CONN             2
#define INSTALLER_HTTP_PORT     80

/* ── Wi-Fi reconnect ─────────────────────────────────────────────────────── */
#define WIFI_RECONNECT_DELAY_MS         2000
#define WIFI_RECONNECT_MAX_DELAY_MS     60000
#define WIFI_RECONNECT_BACKOFF_FACTOR   2
/* Two-tier hard-reset policy (Rev 1.2) */
#define WIFI_RECONNECT_FAST_MAX         10        /* Tier 1 attempts before Tier 2 hard reset */
#define WIFI_HARD_RESET_MAX             3         /* Tier 2 hard resets before system reboot  */
#define WIFI_HARD_RESET_WINDOW_MS       1800000   /* 30-minute window for hard-reset counting  */

/* ── MQTT defaults ───────────────────────────────────────────────────────── */
#define MQTT_TOPIC_CMD          "device/%s/cmd"
#define MQTT_TOPIC_ACK          "device/%s/ack"
#define MQTT_TOPIC_HEARTBEAT    "device/%s/heartbeat"
#define MQTT_TOPIC_LOG          "device/%s/log"
#define MQTT_QOS_CMD            1      /* at-least-once for commands  */
#define MQTT_QOS_ACK            1
#define MQTT_QOS_HEARTBEAT      0
#define MQTT_KEEPALIVE_SEC      60
#define MQTT_RECONNECT_DELAY_MS 5000

/* ── Pulse defaults ──────────────────────────────────────────────────────── */
#define PULSE_WIDTH_DEFAULT_MS  100    /* 30–300 ms range */
#define PULSE_GAP_DEFAULT_MS    100    /* 50–300 ms range */
#define PULSE_WIDTH_MIN_MS      30
#define PULSE_WIDTH_MAX_MS      300
#define PULSE_GAP_MIN_MS        50
#define PULSE_GAP_MAX_MS        300
#define PULSE_MAX_PER_SEC_DEF   5      /* rate limiter ceiling */
#define PULSE_MAX_PER_CMD       200    /* absolute safety cap  */

/* PENDING DECISION: write NVS progress every N pulses (1=every pulse).     */
/* Set to 5 for reduced NVS wear; max brownout error = N-1 pulses.          */
/* Must be confirmed by product owner before Milestone 2 implementation.    */
#define PULSE_PROGRESS_FLUSH_EVERY  1  /* TODO: change to 5 after sign-off  */

/* ── GPIO pin assignments ────────────────────────────────────────────────── */
#define GPIO_OUTPUT_PHOTOMOS    GPIO_NUM_21   /* Output #1 – PhotoMOS NO (GPIO22-25 reserved for QSPI flash on ESP32-S3) */
#ifndef IBRAHIM_TESTBOARD
/* ── Production hardware (frozen Milestone 1 architecture) ── */
#define GPIO_OUTPUT_RELAY       GPIO_NUM_26   /* Output #2 – Relay SPDT  */
#define GPIO_OUTPUT_OC          GPIO_NUM_27   /* Output #3 – Open-Collector */
#else
/* ── Ibrahim test board: ESP32-S3-N16R8 (octal flash, GPIO 26-32 reserved) ── */
/* Build with: idf.py build -DIBRAHIM_TESTBOARD=1                              */
#define GPIO_OUTPUT_RELAY       GPIO_NUM_4    /* Output #2 – Relay SPDT  (test board safe pin) */
#define GPIO_OUTPUT_OC          GPIO_NUM_5    /* Output #3 – Open-Collector (test board safe pin) */
#endif /* IBRAHIM_TESTBOARD */
#define GPIO_INSTALLER_BUTTON   GPIO_NUM_0    /* Boot/flash button for AP mode */
#define GPIO_INSTALLER_HOLD_MS  3000          /* Hold to enter installer AP   */
/* ESP32-S3: ADC1_CH6 is on GPIO7 (NOT GPIO34 as on original ESP32).         */
/* Requires external resistive divider (R1=68k, R2=10k) + 3.3V TVS clamp.   */
#define GPIO_ADC_SUPPLY_VOLTAGE GPIO_NUM_7    /* Supply voltage sense, ADC1_CH6 */
#define ADC_SUPPLY_CHANNEL      ADC_CHANNEL_6 /* ADC1_CH6 on ESP32-S3 */

/* ── State machine ───────────────────────────────────────────────────────── */
/* Mutex acquisition timeout. Never use portMAX_DELAY – see architecture    */
/* Section "Long-Term Stability > FreeRTOS Resilience".                     */
#define SM_MUTEX_TIMEOUT_MS     5000

/* ── Heartbeat ───────────────────────────────────────────────────────────── */
#define HEARTBEAT_INTERVAL_SEC_DEF  30
#define HEARTBEAT_INTERVAL_SEC_MIN  10
#define HEARTBEAT_INTERVAL_SEC_MAX  120

/* ── Log ring-buffer ─────────────────────────────────────────────────────── */
#define LOG_RING_SIZE           128    /* entries; overwrites oldest */

/* ── NTP ─────────────────────────────────────────────────────────────────── */
#define NTP_SERVER              "pool.ntp.org"
#define NTP_SYNC_TIMEOUT_MS     10000

/* ── OTA ─────────────────────────────────────────────────────────────────── */
#define OTA_RECV_TIMEOUT_MS     20000

/* ── Output type enum (matches NVS stored value) ─────────────────────────── */
typedef enum {
    OUTPUT_PHOTOMOS   = 0,
    OUTPUT_RELAY_NO   = 1,
    OUTPUT_RELAY_NC   = 2,
    OUTPUT_OC         = 3,
} output_type_t;

/* ── Device state exposed globally ──────────────────────────────────────── */
typedef enum {
    DEV_STATE_IDLE      = 0,
    DEV_STATE_PREPARED  = 1,
    DEV_STATE_EXECUTING = 2,
    DEV_STATE_EXECUTED  = 3,
    DEV_STATE_ERROR     = 4,
} device_state_t;
