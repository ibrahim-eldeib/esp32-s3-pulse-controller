"""
tests/config.py  –  Test environment settings.

Fill in every value marked with  <-- EDIT  before running the suite.
"""

# ── Serial port ──────────────────────────────────────────────────────────────
SERIAL_PORT = "COM5"          # <-- EDIT  Windows COMx / Linux /dev/ttyUSBx
SERIAL_BAUD = 115200

# ── Device identity ──────────────────────────────────────────────────────────
# Must match what is stored in NVS (default is 'pulse-ctrl-0001')
DEVICE_ID = "pulse-ctrl-0001"

# ── AP / Installer Wizard ────────────────────────────────────────────────────
# Device boots in AP mode when no STA credentials are stored.
# Connect your PC to the AP before running Phase 1.
AP_BASE_URL = "http://192.168.4.1"    # always fixed by firmware
AP_SSID     = "PulseCtrl-A720"        # <-- EDIT  last 4 of MAC may differ

# ── Device STA IP hint ───────────────────────────────────────────────────────
# Set this to the device's last known local IP so HTTP tests in phases 3-6
# still work when phases 2-7 are run standalone (T2.1 is skipped).
# Leave empty to resolve automatically from serial or HTTP.
STA_IP = "10.107.36.113"   # <-- EDIT  (run Phase 1 first if unsure)

# ── Wi-Fi STA credentials (written to device during T1.5) ───────────────────
WIFI_SSID     = "Staff"
WIFI_PASSWORD = "Sta@2025"

# ── MQTT broker ──────────────────────────────────────────────────────────────
# Must be reachable from both the device (STA network) and this machine.
MQTT_BROKER   = "10.107.36.65"    # PC’s IP on the hotspot (mosquitto runs here)
MQTT_PORT     = 1883
MQTT_USERNAME = ""                    # leave empty if anonymous
MQTT_PASSWORD = ""

# ── Pulse config to write during Phase 1 ────────────────────────────────────
# These values are pushed to the device via POST /api/config/pulse.
PULSE_CFG = {
    "output_type":        0,    # 0=PhotoMOS, 1=Relay NO, 2=Relay NC, 3=OC
    "pulse_width_ms":     100,
    "pulse_gap_ms":       100,
    "max_pulses_per_sec": 5,
    "pulses_per_chf":     1,    # 1 pulse per CHF
    "cents_per_pulse":    0,    # 0 = use pulses_per_chf mapping
}

# ── Timing / timeouts (seconds) ─────────────────────────────────────────────
TIMEOUT_HTTP        = 10    # single HTTP request (general)
TIMEOUT_PULSE_TEST  = 20    # /api/pulse/test: pulses fire synchronously on device
TIMEOUT_CFG_WRITE   = 15    # /api/config/device|pulse: NVS write + possible reboot
TIMEOUT_BOOT        = 15    # serial: wait for banner after reset
TIMEOUT_WIFI_STA    = 25    # serial: wait for STA connected
TIMEOUT_MQTT_CONN   = 15    # serial: wait for MQTT connected
TIMEOUT_HEARTBEAT   = 45    # MQTT: wait for first heartbeat (+ margin)
TIMEOUT_ACK         = 12    # MQTT: wait for ack after command
TIMEOUT_REBOOT      = 25    # time for device to reboot and come back

# ── OTA phase (Phase 7) ──────────────────────────────────────────────────────
# Set OTA_ENABLE = True only when you have a running HTTPS server with a
# pre-built v1.0.1 binary.  The binary must be built from this repo with
# FW_VERSION changed to "1.0.1".
OTA_ENABLE      = False
OTA_FIRMWARE_URL = "https://your-server/firmware_v1.0.1.bin"   # <-- EDIT

# ── Test selector override ────────────────────────────────────────────────────
# Leave empty to run all phases.  Set e.g. [1, 3] to run only phases 1 and 3.
RUN_PHASES: list = []
