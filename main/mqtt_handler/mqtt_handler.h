/**
 * @file mqtt_handler.h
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
 * @brief MQTT client wrapper: subscribe to commands, publish acks/heartbeats.
 *
 * Topic schema
 * ─────────────
 *  Sub: device/<device_id>/cmd        – incoming commands (QoS 1)
 *  Pub: device/<device_id>/ack        – execution acknowledgements (QoS 1)
 *  Pub: device/<device_id>/heartbeat  – periodic status (QoS 0)
 *  Pub: device/<device_id>/log        – log export (QoS 0)
 *
 * Command JSON format (received)
 * ───────────────────────────────
 *  { "cmd_id": "uuid-...", "pulses": 5 }
 *  or
 *  { "cmd_id": "uuid-...", "amount_cents": 100 }
 *
 * Ack JSON format (published)
 * ────────────────────────────
 *  { "cmd_id": "uuid-...", "success": true, "pulses_done": 5, "reason": "" }
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "nvs_manager.h"
#include "state_machine.h"

/* ── Command callback (fired from MQTT event task) ────────────────────────── */
/**
 * @param cmd  Parsed command descriptor.  Do not store the pointer – copy if needed.
 */
typedef void (*mqtt_cmd_cb_t)(const cmd_descriptor_t *cmd);

/* ── API ──────────────────────────────────────────────────────────────────── */

/** @brief Initialise MQTT client with the given broker URI. */
esp_err_t mqtt_handler_init(const device_config_t *dev_cfg, mqtt_cmd_cb_t cmd_cb);

/** @brief Start the client (call after Wi-Fi is connected). */
esp_err_t mqtt_handler_start(void);

/** @brief Stop the client gracefully. */
void mqtt_handler_stop(void);

/** @brief Returns true if currently connected to the broker. */
bool mqtt_handler_is_connected(void);

/**
 * @brief Publish a command acknowledgement.
 * @param cmd_id     Command ID being acknowledged.
 * @param success    Execution success flag.
 * @param pulses_done Pulses actually fired.
 * @param reason     Human-readable failure reason (may be NULL).
 */
esp_err_t mqtt_handler_publish_ack(const char *cmd_id, bool success,
                                   uint32_t pulses_done, const char *reason);

/**
 * @brief Full heartbeat payload (schema frozen at Milestone 1).
 *        All 15 fields must be populated.  Float fields use NAN for unavailable.
 */
typedef struct {
    const char *device_id;              /* unique device identifier */
    const char *fw_version;             /* semantic version string */
    uint32_t    uptime_seconds;         /* seconds since last reboot */
    int         rssi;                   /* Wi-Fi RSSI in dBm */
    uint32_t    free_heap;              /* free heap bytes */
    const char *last_cmd_id;            /* UUID of most recent command */
    const char *last_cmd_status;        /* idle | ok | fail | executing */
    uint32_t    total_reboots;          /* cumulative, persisted */
    uint32_t    total_brownouts;        /* cumulative, persisted */
    uint32_t    total_watchdog_resets;  /* cumulative, persisted */
    uint32_t    total_mqtt_reconnects;  /* cumulative, persisted */
    uint32_t    total_cmd_executed;     /* cumulative, persisted */
    uint32_t    total_cmd_failed;       /* cumulative, persisted */
    float       internal_temperature;   /* degrees C; NAN if unavailable */
    float       supply_voltage_sample;  /* volts; NAN if ADC not wired (DNP) */
} heartbeat_payload_t;

/**
 * @brief Publish the full heartbeat JSON payload (all 15 fields).
 *        Float fields set to NAN are serialised as JSON null.
 */
esp_err_t mqtt_handler_publish_heartbeat(const heartbeat_payload_t *payload);

/**
 * @brief Returns the number of MQTT reconnects this session
 *        (i.e. DISCONNECTED→CONNECTED transitions, first connect excluded).
 */
uint32_t mqtt_handler_get_reconnect_count(void);

/**
 * @brief Publish a single log entry JSON.
 */
esp_err_t mqtt_handler_publish_log(const char *json_entry);
