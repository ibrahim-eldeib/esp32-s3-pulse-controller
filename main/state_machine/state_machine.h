/**
 * @file state_machine.h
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
 * @brief Device state machine: IDLE → PREPARED → EXECUTING → EXECUTED.
 *
 * Transitions
 * ───────────
 *  IDLE ──────── cmd received (new cmd_id) ────────────► PREPARED
 *  PREPARED ───── pulse execution starts ──────────────► EXECUTING
 *  EXECUTING ──── all pulses done / ack sent ───────────► EXECUTED
 *  EXECUTED ───── next cmd_id received or cleared ──────► IDLE
 *
 *  ANY ─────────── fatal error ─────────────────────────► ERROR
 *  ERROR ────────── watchdog reboot / manual reset ─────► IDLE
 *
 * Idempotency rule (enforced here + NVS):
 *   If device reboots with state == PREPARED  → abort, move to IDLE (command
 *     was never started, publisher will retry with same cmd_id, that's fine).
 *   If device reboots with state == EXECUTING → command WAS started; mark as
 *     EXECUTED with partial count and ack fail back to broker.  Do NOT re-run.
 *   If device reboots with state == EXECUTED  → ack may not have been delivered;
 *     re-send ack, stay IDLE.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "app_config.h"
#include "nvs_manager.h"

/* ── Command descriptor (built from incoming MQTT JSON) ───────────────────── */
typedef struct {
    char     cmd_id[64];
    uint32_t pulses;        /* absolute pulse count */
    uint32_t amount_cents;  /* alternative: amount in cents (0 = use pulses) */
} cmd_descriptor_t;

/* ── Transition result ────────────────────────────────────────────────────── */
typedef enum {
    SM_OK              = 0,
    SM_ERR_DUPLICATE,        /* cmd_id already executed or executing */
    SM_ERR_BUSY,             /* EXECUTING state – another cmd rejected */
    SM_ERR_INVALID_PARAM,
    SM_ERR_NVS,
    SM_ERR_TIMEOUT,          /* mutex acquisition timed out */
} sm_result_t;

/* ── API ──────────────────────────────────────────────────────────────────── */

/**
 * @brief Initialise the state machine.  Loads NVS cmd record and resolves any
 *        mid-command reboot situation before returning.
 *
 * @param[out] pending_reack  Set to true if a reboot occurred mid-EXECUTING and
 *                            the caller must re-publish a fail/partial ack.
 */
esp_err_t sm_init(bool *pending_reack);

/** @brief Get current state. */
device_state_t sm_get_state(void);

/**
 * @brief Attempt to accept a new command.
 *        Validates cmd_id uniqueness, persists PREPARED record atomically.
 * @return SM_OK            – command accepted, ready to execute.
 *         SM_ERR_DUPLICATE – same cmd_id already executed (send cached ack).
 *         SM_ERR_BUSY      – still executing a previous command.
 */
sm_result_t sm_accept_command(const cmd_descriptor_t *cmd);

/**
 * @brief Transition PREPARED → EXECUTING.
 *        Updates NVS state before the first pulse fires.
 */
sm_result_t sm_begin_execution(void);

/**
 * @brief Call on every pulse completion to update NVS progress counter.
 *        Allows partial-execute recovery after brownout.
 */
void sm_update_progress(uint32_t pulses_done);

/**
 * @brief Transition EXECUTING → EXECUTED.
 *        Persists final state and clears EXECUTING flag atomically.
 * @param success     true = all pulses fired successfully.
 * @param fail_reason human-readable reason string (may be NULL on success).
 */
sm_result_t sm_finish_execution(bool success, const char *fail_reason);

/**
 * @brief Return to IDLE.  Called after ack has been confirmed delivered.
 */
void sm_reset_to_idle(void);

/** @brief Fill a pre-allocated cmd_record_t with the current record. */
void sm_get_current_record(cmd_record_t *rec_out);
