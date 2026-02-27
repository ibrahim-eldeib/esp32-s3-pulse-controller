# Firmware Architecture – ESP32 Pulse Controller

## Overview

The firmware is structured as a set of cooperative FreeRTOS tasks and
interrupt-driven timers.  A single `app_main` loop orchestrates state
transitions; all time-critical pulse generation is handled in a
hardware-timer ISR.

---

## Task / Component Breakdown

```
┌──────────────────────────────────────────────────────────────────────────┐
│                          app_main  (Task – prio 5)                       │
│  Orchestrates boot sequence, command execution loop, WDT feed            │
└──────┬───────────────────────────────────────────────────────────────────┘
       │
       ├── nvs_manager        (library, no task)
       │     NVS flash R/W: device config, pulse config, cmd idempotency
       │
       ├── state_machine       (library + mutex)
       │     IDLE → PREPARED → EXECUTING → EXECUTED + recovery
       │
       ├── pulse_engine        (ISR-driven, esp_timer)
       │     Hardware-timer pulse generation; fires on_pulse_done callback
       │
       ├── wifi_manager        (esp_event callbacks)
       │     STA connect/reconnect with exponential backoff; AP mode
       │
       ├── mqtt_handler        (esp_mqtt task, internal)
       │     Subscribe cmd topic, publish ack/heartbeat; calls cmd callback
       │
       ├── heartbeat           (Task – prio 3)
       │     Periodic MQTT publish: RSSI, uptime, fw_version, heap, cmd state
       │
       ├── log_manager         (library + mutex + LittleFS)
       │     Ring-buffer (128 entries); persisted to LittleFS partition
       │
       ├── watchdog_manager    (library)
       │     Task WDT subscription, brownout callback, reset reason
       │
       ├── ota_manager         (Task spawned on demand – prio 5)
       │     HTTPS OTA download; dual-partition swap + rollback
       │
       └── installer_ui        (esp_httpd task, internal)
             REST API + embedded SPA (HTML/JS/CSS) for installer wizard
```

---

## Data Flow – Normal Command Execution

```
Backend (MQTT broker)
  │  publish: device/<id>/cmd  QoS 1
  │  { "cmd_id": "abc123", "pulses": 5 }
  ▼
mqtt_handler  (MQTT event task)
  │  parse JSON → cmd_descriptor_t
  │  call on_mqtt_command()
  ▼
state_machine::sm_accept_command()
  │  check duplicate cmd_id (idempotency)
  │  persist PREPARED record to NVS (atomic)
  │  set state → PREPARED
  ▼
app_main (notified)
  │  sm_begin_execution()        ← persists EXECUTING to NVS (before pulse 1)
  │  pulse_engine_fire(5, cb)
  ▼
pulse_engine  (hardware timer ISR)
  │  assert GPIO → wait pulse_width_ms → deassert → wait pulse_gap_ms → repeat
  │  sm_update_progress() every pulse
  ▼
on_pulse_done(5, true)  (ISR → task notification)
  ▼
app_main
  │  sm_finish_execution(true, NULL)  ← persists EXECUTED to NVS
  │  log_mgr_append()
  │  mqtt_handler_publish_ack(cmd_id, true, 5, NULL)
  │  sm_reset_to_idle()
  ▼
Backend (MQTT broker)
  │  receive: device/<id>/ack  QoS 1
  │  { "cmd_id": "abc123", "success": true, "pulses_done": 5 }
```

---

## Reboot / Brownout Recovery Logic

| Persisted State at Reboot | Recovery Action                                      |
|---------------------------|------------------------------------------------------|
| `IDLE`                    | Normal boot                                          |
| `PREPARED`                | Pulse never fired → clear record, return IDLE        |
| `EXECUTING`               | Pulse may have fired → mark EXECUTED (fail), re-ack  |
| `EXECUTED`                | Ack may not have delivered → re-send ack             |

---

## Memory Layout (IRAM / DRAM)

- `pulse_engine` timer callback: `IRAM_ATTR` for deterministic ISR latency  
- Log ring-buffer: DRAM (128 × ~200 B ≈ 25 KB)  
- HTTP server stack: 8 KB  
- MQTT buffer: 4 KB (sdkconfig)  
- Main task stack: 8 KB  

---

## FreeRTOS Priority Table

| Task             | Priority | Stack   |
|------------------|----------|---------|
| `app_main`       | 5        | 8 KB    |
| `ota_task`       | 5        | 8 KB    |
| `mqtt (internal)`| 5        | 6 KB    |
| `httpd (internal)`| 5       | 5 KB    |
| `heartbeat`      | 3        | 4 KB    |
| `esp_timer`      | 22 (ISR) | —       |
