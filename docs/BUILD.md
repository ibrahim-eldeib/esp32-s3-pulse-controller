# ESP32 Pulse Controller – Build & Flash Instructions

## Prerequisites

| Tool          | Version      | Install                                  |
|---------------|--------------|------------------------------------------|
| ESP-IDF       | ≥ 5.1        | https://docs.espressif.com/projects/esp-idf/en/stable/esp32/get-started/ |
| Python        | ≥ 3.8        | Bundled with ESP-IDF installer            |
| CMake         | ≥ 3.16       | Bundled with ESP-IDF installer            |
| esptool.py    | ≥ 4.6        | Bundled with ESP-IDF                     |
| esp-littlefs  | component    | See below                                |

---

## 1. Clone / Open Project

```bash
cd "ESP-Project"
```

---

## 2. Set Up ESP-IDF Environment

### Linux / macOS
```bash
source $HOME/esp/esp-idf/export.sh
```

### Windows (PowerShell)
```powershell
. $env:USERPROFILE\esp\esp-idf\export.ps1
```

---

## 3. Install LittleFS Component

```bash
idf.py add-dependency "joltwallet/littlefs^1.14.8"
```

Or add to `idf_component.yml` (auto-managed):
```yaml
dependencies:
  joltwallet/littlefs:
    version: "^1.14.8"
```

---

## 4. Set Target

```bash
idf.py set-target esp32
```

---

## 5. Configure (Optional)

```bash
idf.py menuconfig
```

Key settings review:
- **Partition Table** → `Custom partition table CSV` → `partitions.csv` ✓
- **Bootloader** → `Enable app rollback support` ✓
- **FreeRTOS** → Tick rate Hz → `1000` ✓

All defaults are set in `sdkconfig.defaults` and applied automatically.

---

## 6. Build

```bash
idf.py build
```

Expected output:
```
Project build complete.
To flash, run:
  idf.py -p PORT flash
```

Binary size target: < 1.2 MB (fits comfortably in 1.5 MB ota partition).

---

## 7. Flash (Initial)

### Auto-detect port
```bash
idf.py -p COM3 flash        # Windows
idf.py -p /dev/ttyUSB0 flash  # Linux
idf.py -p /dev/cu.SLAB_USBtoUART flash  # macOS
```

### Flash + monitor
```bash
idf.py -p PORT flash monitor
```

### Erase and full re-flash (clean slate)
```bash
idf.py -p PORT erase-flash flash
```

---

## 8. Monitor / Debug

```bash
idf.py -p PORT monitor
```

Exit: `Ctrl+]`

Set log level at runtime:
```
esp_log_level_set("pulse_engine", ESP_LOG_DEBUG);
```

---

## 9. Installer Wizard – First-Time Setup

1. Hold **GPIO0 (BOOT button)** for 3 seconds at power-on → device enters AP mode.
2. Connect your laptop/phone to Wi-Fi: **`PulseCtrl-XXXX`** (password: `installer123`).
3. Open browser: **http://192.168.4.1**
4. Navigate to **Device** tab → configure:
   - Device ID, location, box number
   - Wi-Fi SSID + password (for cloud connection)
   - MQTT broker URI
5. Navigate to **Pulse** tab → configure:
   - Output type (PhotoMOS / Relay / OC)
   - Pulse width, gap, rate
   - Pulses-per-CHF mapping
6. Navigate to **Test** tab → click **1 Pulse** to verify output wiring.
7. Save. Device will reconnect to configured Wi-Fi + MQTT on next reboot.

---

## 10. OTA Update (Field)

### Via Installer Wizard
1. Open wizard → **OTA** tab.
2. Enter firmware URL (HTTPS): `https://your-server.com/fw/v1.1.0.bin`
3. Click **Start OTA Update**.
4. Device downloads, verifies, and reboots. Reconnect within 60 s.

### Via MQTT
Publish to `device/<device_id>/ota/start`:
```json
{ "url": "https://your-server.com/fw/v1.1.0.bin" }
```

### Via idf.py (development)
```bash
idf.py -p PORT app-flash
```

---

## 11. Partition Table Reference

```
nvs        0x9000   24 KB   Config + idempotency NVS
otadata    0xf000    8 KB   OTA boot pointer
phy_init   0x11000   4 KB   RF calibration
factory    0x20000  1536 KB  Factory / recovery firmware
ota_0      0x1a0000 1536 KB  OTA slot A
ota_1      0x320000 1536 KB  OTA slot B
littlefs   0x4a0000  320 KB  Event logs (LittleFS)
coredump   0x4f0000   64 KB  Panic core dump
```

---

## 12. Acceptance Test Procedures

### T1 – Pulse Endurance (10,000 pulses)
```python
# backend script
for i in range(2000):
    mqtt.publish(f"device/{ID}/cmd",
                 json.dumps({"cmd_id": str(uuid4()), "pulses": 5}))
    time.sleep(2)  # allow execution + rate limiting
# Verify: 10,000 acks received, all success=true
```

### T2 – Wi-Fi / MQTT Drop Test
1. Disconnect router while device is idle.
2. Publish command to broker (broker queues it).
3. Reconnect router.
4. Verify: exactly **one** ack received, `success=true`, no duplicate execution.

### T3 – Power-Loss Mid-Command
1. Start a large command (e.g. 50 pulses, 100 ms spacing).
2. Cut power approximately 3 s after execution begins.
3. Restore power.
4. Monitor logs: device should ack as `success=false` with `partial` reason.
5. Re-publish the **same** `cmd_id` → verify broker receives **cached** ack (no re-execution).

### T4 – Wizard Verification
1. Change Wi-Fi credentials via wizard → verify reconnect.
2. Change output mode → verify via test pulse.
3. Set custom pulse width/gap → fire test → verify timing with oscilloscope.
4. Save Profile A → load Profile A on a fresh page → verify values match.

### T5 – Heartbeat / last_seen
1. Monitor `device/<id>/heartbeat` on broker.
2. Pull power → observe LWT fires (`online: false`).
3. Restore power → observe heartbeat resumes, `last_cmd_id` correct.

### T6 – OTA Validation
1. Build v1.1.0 with `FW_VERSION "1.1.0"`.
2. Serve via HTTPS.
3. Trigger OTA via wizard.
4. Observe device reboot, reconnect, heartbeat shows `fw_version: "1.1.0"`.
5. Test rollback: flash a deliberately broken image, verify rollback to v1.0.0.

---

## GPIO Reference

| GPIO | Function              | Notes                               |
|------|-----------------------|-------------------------------------|
| 25   | Output #1 – PhotoMOS  | Active HIGH → NO closes             |
| 26   | Output #2 – Relay     | Active HIGH energises coil          |
| 27   | Output #3 – OC        | Active HIGH → sinks to GND          |
| 0    | Installer button      | Hold 3 s at boot for AP/setup mode  |

---

## Troubleshooting

| Symptom                     | Likely Cause                | Fix                              |
|-----------------------------|-----------------------------|----------------------------------|
| No pulses on output #1      | Wrong output_type selected  | Set output_type=0 in wizard      |
| MQTT not connecting         | Wrong URI / credentials     | Check mqtt_uri in Device config  |
| `SM_ERR_BUSY` in logs       | Previous command still runs | Increase pulse gap or rate limit |
| OTA rollback immediately    | New firmware panics on boot | Flash factory image + re-OTA     |
| Installer UI not reachable  | STA mode selected only      | Hold BOOT button 3 s, reconnect  |
