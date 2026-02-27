# NVS Key Layout & Persistence Strategy

## Partition

Defined in `partitions.csv`:
```
nvs,  data, nvs, 0x9000, 0x6000
```
Size: 24 KB, 6 pages × 4 KB each.  
Wear-levelling: managed by ESP-IDF NVS library (page rotation, power-safe commits).

---

## Namespace Layout

### `"cfg"` – Device identity & connectivity

| Key       | Type | Description                          | Default                         |
|-----------|------|--------------------------------------|---------------------------------|
| `dev_cfg` | blob | `device_config_t` struct (~340 B)    | See `nvs_mgr_defaults_device()` |

Fields in `device_config_t`:

| Field                    | Max Len | Notes                              |
|--------------------------|---------|------------------------------------|
| `device_id`              | 32      | Unique device identifier           |
| `location_name`          | 64      | Human-readable site label          |
| `box_number`             | 8       | Bay / box identifier               |
| `wifi_ssid`              | 64      | Station SSID                       |
| `wifi_password`          | 64      | Station password (not exported)    |
| `mqtt_uri`               | 128     | e.g. `mqtt://host:1883`            |
| `mqtt_username`          | 64      | Optional                           |
| `mqtt_password`          | 64      | Optional (not exported via UI)     |
| `heartbeat_interval_sec` | u32     | 10–120 s, default 30 s             |
| `installer_mode`         | bool    | Forces AP mode on next boot        |

---

### `"pulse"` – Pulse engine parameters

| Key         | Type | Description              |
|-------------|------|--------------------------|
| `pulse_cfg` | blob | `pulse_config_t` (~28 B) |

Fields:

| Field                | Range      | Default | Notes                      |
|----------------------|------------|---------|----------------------------|
| `output_type`        | 0–3        | 0       | PhotoMOS / Relay NO/NC / OC|
| `pulse_width_ms`     | 30–300     | 100     | ms                         |
| `pulse_gap_ms`       | 50–300     | 100     | ms                         |
| `max_pulses_per_sec` | 1–20       | 5       | Rate limiter               |
| `pulses_per_chf`     | 1–100      | 1       | Mapping A                  |
| `cents_per_pulse`    | 0–10000    | 0       | Mapping B (0 = use A)      |

---

### `"cmd"` – Idempotency record (hot path)

| Key       | Type | Description                           |
|-----------|------|---------------------------------------|
| `cmd_rec` | blob | `cmd_record_t` (~188 B)               |

Fields:

| Field              | Description                              |
|--------------------|------------------------------------------|
| `cmd_id`           | Last received command UUID (64 chars)    |
| `cmd_state`        | `device_state_t` cast to uint8           |
| `pulses_requested` | Total pulses for this command            |
| `pulses_executed`  | Pulses actually fired (updated per-pulse)|
| `fail_reason`      | Empty on success                         |

**Write frequency**: once per state transition + once per pulse (progress).
NVS page wear is negligible at <10 commands/hour typical workload.

---

### `"prfl"` – Profile presets

| Key    | Type | Description         |
|--------|------|---------------------|
| `prfl_0` | blob | Profile A – `pulse_config_t` |
| `prfl_1` | blob | Profile B – `pulse_config_t` |
| `prfl_2` | blob | Profile C – `pulse_config_t` |

---

## LittleFS Partition

```
littlefs, data, spiffs, 0x4a0000, 0x50000
```
Size: 320 KB.  Mounted at `/lfs`.

Files:
- `/lfs/events.bin` – ring buffer log (meta 8 B + 128 × `log_entry_t`)

LittleFS provides atomic file writes and wear levelling for flash.

---

## Write Frequency Estimate

| Event                   | NVS / FS writes | Frequency         |
|-------------------------|-----------------|-------------------|
| Command start           | 2 (PREPARED, EXECUTING) | Each command |
| Per-pulse progress      | 1 per pulse     | Up to 200×/cmd    |
| Command complete        | 1 (EXECUTED)    | Each command      |
| Log append              | 1 LittleFS write| Each command      |
| Config save             | 1               | Manual only       |

At 1,000 commands/day × 5 pulses avg × 2 NVS writes/pulse = ~10,000 writes/day.
NVS page capacity: ~4,000 entries per page, 6 pages → well within ESP32 flash endurance (100,000 cycles/sector).
