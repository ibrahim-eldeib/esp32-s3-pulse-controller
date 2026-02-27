# State Machine – ESP32 Pulse Controller

## States

| State       | Description                                              |
|-------------|----------------------------------------------------------|
| `IDLE`      | Waiting for a new command                                |
| `PREPARED`  | Command accepted, persisted, ready to execute            |
| `EXECUTING` | Pulse train in progress                                  |
| `EXECUTED`  | All pulses done (or partial); ack pending / sent         |
| `ERROR`     | Fatal error (watchdog reset / panic) – auto-recovery     |

---

## Transition Diagram

```
                    ┌─────────────────────────────────────────┐
                    │                                         │
                    ▼                                         │ same cmd_id
  ┌─────────┐  new cmd_id  ┌──────────┐  begin_execution  ┌──────────────┐
  │  IDLE   │─────────────►│ PREPARED │──────────────────►│  EXECUTING   │
  └─────────┘              └──────────┘                    └──────┬───────┘
       ▲                        │                                 │
       │                        │ reboot in PREPARED              │  all pulses
       │                        │ (never fired)                   │  done / abort
       │                        ▼                                 ▼
       │                     (clear)               ┌─────────────────────────┐
       │                        │                  │       EXECUTED          │
       │◄───────────────────────┘                  │  (success or partial)   │
       │                                           └────────────┬────────────┘
       │◄───────────────────────────────────────────────────────┘
       │   ack delivered (or re-acked after reboot)
       │
       │  ◄── ANY STATE: watchdog/panic/brownout → reboot → sm_init resolves
```

---

## Idempotency Guard

Every command carries a unique `cmd_id`.  The state machine enforces:

1. **Duplicate detection**: If `cmd_id` matches the last EXECUTED record →
   re-send cached ack without re-firing.

2. **Atomic PREPARING**: NVS record is written with state `PREPARED` *before*
   any GPIO activity.

3. **EXECUTING persistence**: NVS is updated to `EXECUTING` *before* the
   first pulse fires.  If the device reboots mid-pulse, `sm_init` detects
   `EXECUTING` and marks the command as failed (partial).

4. **Progress tracking**: `pulses_executed` is persisted after every pulse
   via `sm_update_progress()`, giving accurate partial counts post-reboot.

---

## NVS Atomic Write Strategy

All state transitions write a single `cmd_record_t` blob (≤ 188 bytes) to
NVS namespace `"cmd"`, key `"cmd_rec"` using `nvs_set_blob` + `nvs_commit`.
ESP-IDF NVS uses power-failure-safe page management internally.

---

## Acceptance Config

- `PULSE_MAX_PER_CMD = 200` – absolute safety cap per command
- Rate limiter enforced in pulse ISR (`max_pulses_per_sec`)
- Anti-spam: `SM_ERR_BUSY` returned while `EXECUTING`
