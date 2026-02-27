# ESP32 Industrial Pulse Controller – V1 Firmware

> Industrial ESP32 firmware for self-service car wash and vacuum credit
> pulse delivery.  Receives commands from a cloud backend via MQTT and
> generates configurable coin/credit pulses on 3 output types.

---

## Feature Summary

| Requirement | Status | Detail |
|---|---|---|
| Deterministic pulse engine | ✅ | Hardware timer, ±1 ms, 30–300 ms configurable |
| cmd_id idempotency | ✅ | Atomic NVS persist before first pulse |
| Brownout / mid-command recovery | ✅ | `sm_init()` resolves all reboot states |
| Wi-Fi auto-reconnect + backoff | ✅ | Exponential: 2 s → 60 s max |
| MQTT redelivery-safe | ✅ | Duplicate detection via cmd_id |
| 3 output types | ✅ | PhotoMOS / Relay NO/NC / Open-Collector |
| Installer wizard (local web UI) | ✅ | Responsive SPA, AP mode, REST API |
| Wi-Fi setup via wizard | ✅ | SSID/password, recovery via button |
| Pulse timing config | ✅ | Width, gap, rate limit via wizard |
| Mapping config | ✅ | Pulses/CHF or cents/pulse |
| Test pulse tools | ✅ | 1/5/10 pulses + 1/5/10 CHF buttons |
| Profile presets A/B/C | ✅ | Save/load via wizard |
| Heartbeat (RSSI, uptime, heap) | ✅ | 30–120 s, MQTT retained |
| Reset reason reporting | ✅ | In heartbeat + logs |
| Ring-buffer log (128 entries) | ✅ | LittleFS persistent, JSON export |
| OTA with rollback | ✅ | Dual-partition, auto-rollback |
| Task watchdog | ✅ | 30 s timeout, triggers panic |
| Brownout detection | ✅ | ESP32 hardware brownout + abort |
| Rate limiting / anti-spam | ✅ | Per-second pulse cap in ISR |
| No hardcoded secrets | ✅ | All config via NVS / wizard |

---

## Project Structure

```
ESP-Project/
├── CMakeLists.txt              Top-level CMake
├── partitions.csv              Custom partition table
├── sdkconfig.defaults          Pre-configured build defaults
├── docs/
│   ├── BUILD.md                Build & flash instructions
│   ├── architecture.md         Task/component breakdown + data flow
│   ├── state_machine.md        State diagram + idempotency strategy
│   ├── nvs_layout.md           NVS key map + wear analysis
│   ├── mqtt_flow.md            Topic schema + reconnect logic
│   └── ota_layout.md           Dual-partition OTA + rollback plan
└── main/
    ├── CMakeLists.txt
    ├── main.c                  Boot sequence + main loop
    ├── app_config.h            Compile-time constants
    ├── nvs_manager/            Config + idempotency NVS
    ├── state_machine/          IDLE→PREPARED→EXECUTING→EXECUTED
    ├── pulse_engine/           Hardware-timer pulse ISR
    ├── wifi_manager/           STA/AP/dual mode + backoff reconnect
    ├── mqtt_handler/           MQTT cmd/ack/heartbeat
    ├── heartbeat/              Periodic status publisher
    ├── log_manager/            LittleFS ring-buffer log (128 entries)
    ├── watchdog_manager/       Task WDT + brownout
    ├── ota_manager/            HTTPS OTA + rollback
    └── installer_ui/
        ├── installer_ui.c      ESP-IDF HTTP server (REST API)
        └── www/
            ├── index.html      Installer wizard SPA
            ├── app.js          Wizard JavaScript
            └── style.css       Dark-theme styles
```

---

## Quick Start

See [docs/BUILD.md](docs/BUILD.md) for full instructions.

```bash
# Set up ESP-IDF environment
source $HOME/esp/esp-idf/export.sh

# Install LittleFS component
idf.py add-dependency "joltwallet/littlefs^1.14.8"

# Build
idf.py build

# Flash
idf.py -p /dev/ttyUSB0 flash monitor
```

---

## Hardware Outputs

| Output | GPIO | Type               | Default Use       |
|--------|------|--------------------|-------------------|
| #1     | 25   | PhotoMOS (NO)      | Universal mode    |
| #2     | 26   | Relay SPDT         | NC/NO selectable  |
| #3     | 27   | Open-Collector OC  | Pull-up inputs    |

---

## MQTT Topics

| Topic                      | Direction | QoS | Notes                 |
|----------------------------|-----------|-----|-----------------------|
| `device/<id>/cmd`          | Sub       | 1   | Command payload       |
| `device/<id>/ack`          | Pub       | 1   | Execution result      |
| `device/<id>/heartbeat`    | Pub       | 0   | Status (retained)     |
| `device/<id>/log`          | Pub       | 0   | Log export            |

---

## License

All source code is delivered under client ownership with no restrictions.
No binary-only components.  No licensing fees for hardware revisions.

---

## Documentation Index

- [Architecture](docs/architecture.md)
- [State Machine](docs/state_machine.md)
- [NVS Layout](docs/nvs_layout.md)
- [MQTT Flow](docs/mqtt_flow.md)
- [OTA Layout](docs/ota_layout.md)
- [Build & Flash](docs/BUILD.md)
