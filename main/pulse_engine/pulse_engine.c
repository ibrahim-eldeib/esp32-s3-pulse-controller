/**
 * @file pulse_engine.c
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
 * @brief Hardware-timer driven deterministic pulse generator.
 *
 * Uses ESP32 General Purpose Timer (esp_timer) at 1 µs resolution.
 * State machine within ISR/callback:
 *   IDLE → PULSE_HIGH (GPIO assert) → PULSE_LOW (GPIO deassert + gap) → repeat
 *
 * Rate limiter: tracks pulses within a 1-second rolling window.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "pulse_engine.h"
#include "app_config.h"
#include "nvs_manager.h"

static const char *TAG = "pulse_engine";

/* ── Internal state ───────────────────────────────────────────────────────── */
typedef enum {
    PE_IDLE,
    PE_PULSE_HIGH,
    PE_PULSE_LOW,
} pe_phase_t;

static pulse_config_t  s_cfg       = {0};
static volatile pe_phase_t s_phase = PE_IDLE;
static volatile uint32_t   s_total = 0;   /* pulses requested */
static volatile uint32_t   s_done  = 0;   /* pulses completed */
static volatile bool       s_abort = false;
static pulse_done_cb_t     s_cb    = NULL;

static esp_timer_handle_t  s_timer = NULL;

/* Rate limiter state */
static volatile int64_t    s_rate_window_start_us = 0;
static volatile uint32_t   s_rate_count = 0;

/* ── GPIO helper ──────────────────────────────────────────────────────────── */
static gpio_num_t output_gpio(void)
{
    switch (s_cfg.output_type) {
        case OUTPUT_RELAY_NO:
        case OUTPUT_RELAY_NC:  return GPIO_OUTPUT_RELAY;
        case OUTPUT_OC:        return GPIO_OUTPUT_OC;
        default:               return GPIO_OUTPUT_PHOTOMOS;
    }
}

static void output_assert(void)
{
    gpio_num_t pin = output_gpio();
    if (s_cfg.output_type == OUTPUT_RELAY_NC) {
        gpio_set_level(pin, 0);  /* NC: de-energise = closed circuit */
    } else {
        gpio_set_level(pin, 1);
    }
}

static void output_deassert(void)
{
    gpio_num_t pin = output_gpio();
    if (s_cfg.output_type == OUTPUT_RELAY_NC) {
        gpio_set_level(pin, 1);
    } else {
        gpio_set_level(pin, 0);
    }
}

/* ── Timer callback ───────────────────────────────────────────────────────── */
static void IRAM_ATTR pe_timer_cb(void *arg)
{
    if (s_abort) {
        output_deassert();
        s_phase = PE_IDLE;
        if (s_cb) s_cb(s_done, false);
        return;
    }

    if (s_phase == PE_PULSE_HIGH) {
        /* Pulse complete – deassert and schedule gap */
        output_deassert();
        s_done++;
        if (s_done >= s_total) {
            /* All pulses done */
            s_phase = PE_IDLE;
            if (s_cb) s_cb(s_done, true);
            return;
        }
        s_phase = PE_PULSE_LOW;
        esp_timer_start_once(s_timer, (uint64_t)s_cfg.pulse_gap_ms * 1000ULL);

    } else if (s_phase == PE_PULSE_LOW) {
        /* Gap complete – check rate limiter then fire next pulse */
        int64_t now = esp_timer_get_time();
        if (now - s_rate_window_start_us >= 1000000LL) {
            /* New second window */
            s_rate_window_start_us = now;
            s_rate_count = 0;
        }
        if (s_rate_count >= s_cfg.max_pulses_per_sec && s_cfg.max_pulses_per_sec > 0) {
            /* Rate limit hit – wait remainder of current window */
            int64_t wait_us = 1000000LL - (now - s_rate_window_start_us);
            if (wait_us < 1000) wait_us = 1000;
            esp_timer_start_once(s_timer, (uint64_t)wait_us);
            return;
        }
        s_rate_count++;
        output_assert();
        s_phase = PE_PULSE_HIGH;
        esp_timer_start_once(s_timer, (uint64_t)s_cfg.pulse_width_ms * 1000ULL);
    }
}

/* ── Init ─────────────────────────────────────────────────────────────────── */
esp_err_t pulse_engine_init(const pulse_config_t *cfg)
{
    memcpy(&s_cfg, cfg, sizeof(s_cfg));

    /* Configure all output GPIOs */
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << GPIO_OUTPUT_PHOTOMOS) |
                        (1ULL << GPIO_OUTPUT_RELAY)    |
                        (1ULL << GPIO_OUTPUT_OC),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    /* All outputs low at boot */
    gpio_set_level(GPIO_OUTPUT_PHOTOMOS, 0);
    gpio_set_level(GPIO_OUTPUT_RELAY, 0);
    gpio_set_level(GPIO_OUTPUT_OC, 0);

    /* Relay NC: energise coil to open the NC contact at boot */
    if (cfg->output_type == OUTPUT_RELAY_NC) {
        gpio_set_level(GPIO_OUTPUT_RELAY, 1);
    }

    /* Create high-resolution timer */
    const esp_timer_create_args_t timer_args = {
        .callback        = pe_timer_cb,
        .arg             = NULL,
        .name            = "pulse_timer",
        .dispatch_method = ESP_TIMER_ISR,
    };
    esp_err_t err = esp_timer_create(&timer_args, &s_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create timer: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "Pulse engine init OK (output=%d width=%lums gap=%lums rate=%lu/s)",
             cfg->output_type,
             (unsigned long)cfg->pulse_width_ms,
             (unsigned long)cfg->pulse_gap_ms,
             (unsigned long)cfg->max_pulses_per_sec);
    return err;
}

/* ── Update config ────────────────────────────────────────────────────────── */
esp_err_t pulse_engine_update_config(const pulse_config_t *cfg)
{
    if (s_phase != PE_IDLE) return ESP_ERR_INVALID_STATE;

    /* Clamp values to safe range */
    pulse_config_t safe = *cfg;
    if (safe.pulse_width_ms < PULSE_WIDTH_MIN_MS) safe.pulse_width_ms = PULSE_WIDTH_MIN_MS;
    if (safe.pulse_width_ms > PULSE_WIDTH_MAX_MS) safe.pulse_width_ms = PULSE_WIDTH_MAX_MS;
    if (safe.pulse_gap_ms < PULSE_GAP_MIN_MS)     safe.pulse_gap_ms   = PULSE_GAP_MIN_MS;
    if (safe.pulse_gap_ms > PULSE_GAP_MAX_MS)     safe.pulse_gap_ms   = PULSE_GAP_MAX_MS;

    memcpy(&s_cfg, &safe, sizeof(s_cfg));

    /* Reconfigure relay NC coil state */
    if (safe.output_type == OUTPUT_RELAY_NC) {
        gpio_set_level(GPIO_OUTPUT_RELAY, 1);
    } else {
        gpio_set_level(GPIO_OUTPUT_RELAY, 0);
    }
    return ESP_OK;
}

/* ── Fire ─────────────────────────────────────────────────────────────────── */
esp_err_t pulse_engine_fire(uint32_t count, pulse_done_cb_t cb)
{
    if (s_phase != PE_IDLE) return ESP_ERR_INVALID_STATE;
    if (count == 0 || count > PULSE_MAX_PER_CMD) return ESP_ERR_INVALID_ARG;

    s_total  = count;
    s_done   = 0;
    s_abort  = false;
    s_cb     = cb;
    s_rate_window_start_us = esp_timer_get_time();
    s_rate_count = 0;

    /* Fire first pulse immediately */
    s_rate_count++;
    output_assert();
    s_phase = PE_PULSE_HIGH;
    esp_timer_start_once(s_timer, (uint64_t)s_cfg.pulse_width_ms * 1000ULL);

    ESP_LOGI(TAG, "Firing %lu pulses (width=%lums gap=%lums)",
             (unsigned long)count,
             (unsigned long)s_cfg.pulse_width_ms,
             (unsigned long)s_cfg.pulse_gap_ms);
    return ESP_OK;
}

/* ── Abort ────────────────────────────────────────────────────────────────── */
void pulse_engine_abort(void)
{
    s_abort = true;
    ESP_LOGW(TAG, "Pulse engine abort requested");
}

/* ── Helpers ──────────────────────────────────────────────────────────────── */
bool pulse_engine_is_running(void)
{
    return s_phase != PE_IDLE;
}

uint32_t pulse_engine_get_count(void)
{
    return s_done;
}

esp_err_t pulse_engine_test_pulse(void)
{
    if (s_phase != PE_IDLE) return ESP_ERR_INVALID_STATE;
    output_assert();
    vTaskDelay(pdMS_TO_TICKS(s_cfg.pulse_width_ms));
    output_deassert();
    ESP_LOGI(TAG, "Test pulse fired (%lums)", (unsigned long)s_cfg.pulse_width_ms);
    return ESP_OK;
}
