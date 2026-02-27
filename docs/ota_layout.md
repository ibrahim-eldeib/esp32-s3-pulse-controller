# OTA Partition Layout & Rollback Strategy

## Partition Map

```
Offset      Size    Label     Type / SubType   Purpose
──────────────────────────────────────────────────────────────────────
0x9000      24 KB   nvs       data/nvs         Configuration + idempotency
0xf000       8 KB   otadata   data/ota         Active partition pointer
0x11000      4 KB   phy_init  data/phy         RF calibration
0x20000   1536 KB   factory   app/factory      Recovery / initial flash
0x1a0000  1536 KB   ota_0     app/ota_0        OTA slot A
0x320000  1536 KB   ota_1     app/ota_1        OTA slot B
0x4a0000   320 KB   littlefs  data/spiffs      Logs + LittleFS FS
0x4f0000    64 KB   coredump  data/coredump    Core dump on panic
```

Total flash required: 4 MB.

---

## Dual-Partition OTA Flow

```
Running ota_0  ──────────────────────────────────────────────────────
                                                                      │
  Backend publishes OTA URL                                           │
         │                                                            │
         ▼                                                            │
  ota_mgr_start_update(url)                                           │
         │                                                            │
         ▼                                                            │
  HTTPS download → validate magic_word → write to ota_1              │
         │                                                            │
         ▼                                                            │
  esp_ota_set_boot_partition(ota_1)                                   │
  Mark ota_1 as ESP_OTA_IMG_PENDING_VERIFY                            │
         │                                                            │
         ▼                                                            │
  esp_restart()                                                       │
                                                                      │
Running ota_1 (new firmware)  ───────────────────────────────────────
         │
         ▼
  Boot: sm_init(), Wi-Fi connect, MQTT connect
         │
         ▼ (within ~3s of MQTT connect)
  ota_mgr_confirm()
  → esp_ota_mark_app_valid_cancel_rollback()
  → ota_1 marked VALID
         │
         ▼
  Normal operation on ota_1
```

---

## Rollback Trigger

If `ota_mgr_confirm()` is **NOT** called before the Task WDT triggers (30 s
timeout in sdkconfig) or before a panic, the bootloader detects
`ESP_OTA_IMG_PENDING_VERIFY` and automatically boots back to the previous
working partition (`ota_0`).

Configured via:
```
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
```

---

## Factory Partition

The `factory` partition (offset 0x20000) is flashed during initial
programming with the first firmware image.  It is never overwritten by OTA.
It provides a known-good fallback if both OTA slots are corrupted (e.g.
via `idf.py flash` with `--erase-otadata`).

---

## Version Verification

Before writing the new image, `ota_manager.c` verifies:
1. Image magic word matches the ESP-IDF app format.
2. The full download was received (`esp_https_ota_is_complete_data_received`).
3. CRC / SHA256 is verified internally by `esp_https_ota_finish`.

For production: add your CA certificate as `cert_pem` in
`esp_http_client_config_t` to enforce HTTPS TLS verification.

---

## OTA Triggering via MQTT (optional integration)

Subscribe to `device/<id>/ota/start` on the broker:
```json
{ "url": "https://update.example.com/firmware/v1.1.0.bin" }
```
The installer wizard also exposes `POST /api/ota/start` for manual updates.

---

## Anti-Rollback (optional)

Anti-rollback via `CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK` is **disabled** by
default to allow downgrade for field recovery.  Enable it in production by
setting `CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK=y` and incrementing
`CONFIG_BOOTLOADER_APP_SEC_VER` with each release.
