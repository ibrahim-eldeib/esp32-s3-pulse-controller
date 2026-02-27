# MQTT Communication Flow

## Topic Schema

| Direction | Topic Pattern              | QoS | Retain | Description              |
|-----------|----------------------------|-----|--------|--------------------------|
| Subscribe | `device/<id>/cmd`          | 1   | –      | Incoming commands        |
| Publish   | `device/<id>/ack`          | 1   | 0      | Execution acknowledgement|
| Publish   | `device/<id>/heartbeat`    | 0   | 1      | Periodic status          |
| Publish   | `device/<id>/log`          | 0   | 0      | Log entry export         |
| Publish   | `device/<id>/ota/start`    | 1   | –      | OTA trigger (backend→dev)|

---

## Command JSON (backend → device)

```json
{
  "cmd_id": "550e8400-e29b-41d4-a716-446655440000",
  "pulses": 5
}
```

Alternative (amount-based):

```json
{
  "cmd_id": "550e8400-e29b-41d4-a716-446655440001",
  "amount_cents": 100
}
```

Fields:
- `cmd_id` – UUID, unique per command (MUST)
- `pulses` – direct pulse count (mutually exclusive with `amount_cents`)
- `amount_cents` – integer cents; firmware converts using configured mapping

---

## Acknowledgement JSON (device → backend)

```json
{
  "cmd_id": "550e8400-e29b-41d4-a716-446655440000",
  "success": true,
  "pulses_done": 5,
  "reason": ""
}
```

Failure example:

```json
{
  "cmd_id": "...",
  "success": false,
  "pulses_done": 2,
  "reason": "partial: brownout/reboot mid-execution"
}
```

---

## Heartbeat JSON (device → backend, every 30–120 s)

```json
{
  "device_id": "pulse-ctrl-0001",
  "online": true,
  "uptime": 3600,
  "rssi": -65,
  "fw_version": "1.0.0",
  "last_cmd_id": "550e8400-...",
  "last_cmd_status": "ok",
  "free_heap": 182000
}
```

`last_cmd_status` values: `"idle"`, `"ok"`, `"fail"`, `"executing"`

Last-Will Testament (set at connect time):
```json
{ "online": false }
```
Topic: `device/<id>/heartbeat`, QoS 1, retain 1.  
Backend detects offline if heartbeat stops and the LWT fires.

---

## Reconnect Logic

```
Wi-Fi disconnect
  └── wifi_manager fires WIFI_APP_EVT_STA_DISCONNECTED
        └── reconnect delay (exponential: 2s → 4s → 8s … max 60s)
              └── esp_wifi_connect() retried

MQTT disconnect
  └── esp_mqtt client auto-reconnects (MQTT_RECONNECT_DELAY_MS = 5000 ms)
        └── on MQTT_EVENT_CONNECTED: re-subscribe to cmd topic

While offline:
  • New commands from broker queued at broker (if QoS 1 session kept)
  • On reconnect: broker delivers queued messages
  • Firmware checks cmd_id against last EXECUTED → idempotent
```

---

## QoS Handling Summary

| Scenario                        | Handled By                                |
|---------------------------------|-------------------------------------------|
| Broker retransmit while offline | Firmware idempotency (cmd_id check)       |
| Device offline – broker queues  | Broker QoS 1 session persistence         |
| Ack lost (device → broker)      | Broker does NOT retry ack; broker retains |
| Double delivery on reconnect    | `SM_ERR_DUPLICATE` → re-ack cached result |
| Ack after power-loss            | `pending_reack` flag in `sm_init()`       |
