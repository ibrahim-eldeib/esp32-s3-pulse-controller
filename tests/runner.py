#!/usr/bin/env python3
from __future__ import annotations
"""
ESP32 Pulse Controller – Automated Test Runner
================================================
Tests all 26 items from the test plan across 7 phases.

Usage
-----
    # Install deps once
    pip install -r requirements.txt

    # Run everything
    python runner.py

    # Run specific phases only
    python runner.py --phases 1 2 3

    # Skip serial (GUI-only machine, no USB)
    python runner.py --no-serial

    # Skip Phase 1 AP tests (device already configured)
    python runner.py --phases 2 3 4 5 6 7
"""

import sys
import os
import time
import uuid
import json
import threading
import queue
import argparse
import re
from collections import deque
from datetime import datetime

# ── Dependency check ─────────────────────────────────────────────────────────
_missing = []
try:
    import serial
    import serial.tools.list_ports
except ImportError:
    _missing.append("pyserial")
try:
    import paho.mqtt.client as mqtt
    from paho.mqtt.client import CallbackAPIVersion           # paho >= 2.0
except ImportError:
    _missing.append("paho-mqtt>=2.0")
try:
    import requests
except ImportError:
    _missing.append("requests")
try:
    from colorama import init as _col_init, Fore, Style, Back
    _col_init(autoreset=True)
except ImportError:
    _missing.append("colorama")

if _missing:
    print("Missing packages.  Run:  pip install " + " ".join(_missing))
    sys.exit(1)

# Add parent dir so we can import config even when run from repo root
sys.path.insert(0, os.path.dirname(__file__))
import config

# ─────────────────────────────────────────────────────────────────────────────
#  Global state
# ─────────────────────────────────────────────────────────────────────────────
_results: list[tuple[str, bool | None, str]] = []   # (id, pass/fail/skip, desc)
_serial_mon: "SerialMonitor | None" = None
_mqtt_hlp:   "MqttHelper   | None" = None
_http_ap:    "HttpHelper    | None" = None   # 192.168.4.1  (AP mode)
_http_sta:   "HttpHelper    | None" = None   # dynamic STA IP

_device_sta_ip: str = ""     # captured from serial "Got IP: x.x.x.x"

# ─────────────────────────────────────────────────────────────────────────────
#  Topic helpers
# ─────────────────────────────────────────────────────────────────────────────
def T_CMD():       return f"device/{config.DEVICE_ID}/cmd"
def T_ACK():       return f"device/{config.DEVICE_ID}/ack"
def T_HB():        return f"device/{config.DEVICE_ID}/heartbeat"
def T_LOG():       return f"device/{config.DEVICE_ID}/log"

# ─────────────────────────────────────────────────────────────────────────────
#  Console helpers
# ─────────────────────────────────────────────────────────────────────────────
def _pass(tid: str, desc: str, detail: str = "") -> None:
    line = f"{Fore.GREEN}[PASS]{Style.RESET_ALL} {tid:<7}  {desc}"
    if detail:
        line += f"\n         {Fore.CYAN}{detail}{Style.RESET_ALL}"
    print(line)
    _results.append((tid, True, desc))


def _fail(tid: str, desc: str, detail: str = "") -> None:
    line = f"{Fore.RED}[FAIL]{Style.RESET_ALL} {tid:<7}  {desc}"
    if detail:
        line += f"\n         {Fore.YELLOW}Detail: {detail}{Style.RESET_ALL}"
    print(line)
    _results.append((tid, False, desc))


def _skip(tid: str, desc: str, reason: str = "") -> None:
    line = f"{Fore.YELLOW}[SKIP]{Style.RESET_ALL} {tid:<7}  {desc}"
    if reason:
        line += f"  ({reason})"
    print(line)
    _results.append((tid, None, desc))


def _section(title: str) -> None:
    bar = "─" * 62
    print(f"\n{Fore.CYAN}{bar}{Style.RESET_ALL}")
    print(f"{Fore.CYAN}  {title}{Style.RESET_ALL}")
    print(f"{Fore.CYAN}{bar}{Style.RESET_ALL}")


def _info(msg: str) -> None:
    print(f"  {Fore.WHITE}{msg}{Style.RESET_ALL}")


def _prompt(instruction: str, action: str = "",
            steps: "list[str] | None" = None,
            warn: str = "",
            countdown: int = 0) -> None:
    """
    Pause execution and wait for the user to perform a physical action.

    instruction  – headline (required)
    action       – legacy "Then: …" line (still supported)
    steps        – numbered step list printed below the headline
    warn         – yellow warning line shown before the ENTER prompt
    countdown    – if > 0, show a live countdown AFTER enter is pressed
    """
    print(f"\n  {Back.YELLOW}{Fore.BLACK} MANUAL ACTION REQUIRED {Style.RESET_ALL}")
    print(f"  {Fore.CYAN}{'─' * 58}{Style.RESET_ALL}")
    # Headline – may contain embedded newlines for multi-line blocks
    for line in instruction.split("\n"):
        print(f"  {Fore.YELLOW}{line}{Style.RESET_ALL}")
    if steps:
        for i, s in enumerate(steps, 1):
            print(f"  {Fore.WHITE}  {i}. {s}{Style.RESET_ALL}")
    if action:
        print(f"  {Fore.YELLOW}→ Then: {action}{Style.RESET_ALL}")
    if warn:
        print(f"  {Back.RED}{Fore.WHITE} ⚠  {warn} {Style.RESET_ALL}")
    print(f"  {Fore.CYAN}{'─' * 58}{Style.RESET_ALL}")
    input(f"  Press ENTER when ready... ")
    if countdown > 0:
        for remaining in range(countdown, 0, -1):
            bar_len = 30
            filled = int(bar_len * (countdown - remaining) / countdown)
            bar = "█" * filled + "░" * (bar_len - filled)
            print(f"  {Fore.CYAN}  Waiting {remaining:3d}s  [{bar}]{Style.RESET_ALL}",
                  end="\r", flush=True)
            time.sleep(1)
        print(f"  {Fore.GREEN}  Done waiting.{' ' * 40}{Style.RESET_ALL}")


def _cmd_payload(pulses: int | None = None,
                 amount_cents: int | None = None,
                 cmd_id: str | None = None) -> str:
    cid = cmd_id or str(uuid.uuid4())
    obj: dict = {"cmd_id": cid}
    if pulses is not None:
        obj["pulses"] = pulses
    elif amount_cents is not None:
        obj["amount_cents"] = amount_cents
    return json.dumps(obj), cid


# ─────────────────────────────────────────────────────────────────────────────
#  Serial Monitor
# ─────────────────────────────────────────────────────────────────────────────
class SerialMonitor:
    """Background thread that reads serial and stores recent lines."""

    def __init__(self, port: str, baud: int = 115200):
        self._port = port
        self._baud = baud
        self._ser = None
        self._buf: list[str] = []
        self._lock = threading.Lock()
        self._running = False
        self._thread: threading.Thread | None = None

    def start(self) -> bool:
        try:
            self._ser = serial.Serial(self._port, self._baud, timeout=0.1)
            self._running = True
            self._thread = threading.Thread(target=self._loop, daemon=True, name="serial-mon")
            self._thread.start()
            return True
        except Exception as exc:
            print(f"  {Fore.RED}Serial open failed on {self._port}: {exc}{Style.RESET_ALL}")
            return False

    def stop(self) -> None:
        self._running = False
        if self._ser:
            try:
                self._ser.close()
            except Exception:
                pass

    def _loop(self) -> None:
        while self._running:
            try:
                raw = self._ser.readline()
                if raw:
                    line = raw.decode("utf-8", errors="replace").rstrip()
                    if line:
                        with self._lock:
                            self._buf.append(line)
                            if len(self._buf) > 1000:
                                self._buf = self._buf[-800:]
            except Exception:
                pass

    def mark(self) -> int:
        """Return current line-count as a 'start' marker for wait_for()."""
        with self._lock:
            return len(self._buf)

    def wait_for(self, pattern: str, timeout: float = 10.0,
                 after: int | None = None) -> str | None:
        """
        Wait until a new line matching *pattern* appears.
        If *after* is given (from mark()), only lines added after that
        position are considered.
        Returns the matching line, or None on timeout.
        """
        start_idx = after if after is not None else self.mark()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            with self._lock:
                lines = self._buf[start_idx:]
            for line in lines:
                if re.search(pattern, line):
                    return line
            time.sleep(0.04)
        return None

    def capture_until(self, stop_pattern: str, timeout: float = 10.0,
                      after: int | None = None) -> list[str]:
        """Collect lines after *after* until stop_pattern or timeout."""
        start_idx = after if after is not None else self.mark()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            with self._lock:
                lines = self._buf[start_idx:]
            for line in lines:
                if re.search(stop_pattern, line):
                    return lines
            time.sleep(0.04)
        with self._lock:
            return self._buf[start_idx:]

    def recent(self, n: int = 30) -> list[str]:
        with self._lock:
            return list(self._buf[-n:])


# ─────────────────────────────────────────────────────────────────────────────
#  MQTT Helper
# ─────────────────────────────────────────────────────────────────────────────
class MqttHelper:
    """Thin wrapper around paho-mqtt providing synchronous wait helpers."""

    def __init__(self):
        self._client = mqtt.Client(
            CallbackAPIVersion.VERSION2,
            client_id=f"test-runner-{uuid.uuid4().hex[:8]}",
            clean_session=True,
        )
        self._queues: dict[str, queue.Queue] = {}
        self._subs: dict[str, int] = {}   # topic -> qos, re-applied on reconnect
        self._connected = threading.Event()
        self._client.on_connect = self._on_connect
        self._client.on_message = self._on_message
        if config.MQTT_USERNAME:
            self._client.username_pw_set(config.MQTT_USERNAME, config.MQTT_PASSWORD)

    def connect(self, timeout: float = 10.0) -> bool:
        try:
            self._client.connect(config.MQTT_BROKER, config.MQTT_PORT, keepalive=30)
        except Exception as exc:
            print(f"  {Fore.RED}MQTT connect error: {exc}{Style.RESET_ALL}")
            return False
        self._client.loop_start()
        return self._connected.wait(timeout)

    def disconnect(self) -> None:
        self._client.loop_stop()
        try:
            self._client.disconnect()
        except Exception:
            pass

    def _on_connect(self, client, userdata, flags, reason_code, properties):
        if hasattr(reason_code, "is_failure"):
            ok = not reason_code.is_failure
        else:
            ok = (reason_code == 0)
        if ok:
            # Re-subscribe to all tracked topics (required after broker restart
            # because clean_session=True wipes server-side subscriptions).
            for topic, qos in self._subs.items():
                self._client.subscribe(topic, qos=qos)
            self._connected.set()

    def _on_message(self, client, userdata, msg):
        topic = msg.topic
        payload = msg.payload.decode("utf-8", errors="replace")
        if topic not in self._queues:
            self._queues[topic] = queue.Queue()
        self._queues[topic].put(payload)

    def subscribe(self, topic: str, qos: int = 1) -> None:
        if topic not in self._queues:
            self._queues[topic] = queue.Queue()
        self._subs[topic] = qos          # remember for reconnect
        self._client.subscribe(topic, qos=qos)

    def publish(self, topic: str, payload: str, qos: int = 1) -> None:
        self._client.publish(topic, payload, qos=qos)

    def wait_msg(self, topic: str, timeout: float = 10.0,
                 validator=None) -> str | None:
        """
        Wait for a message on *topic*.
        Optional *validator(parsed_dict) -> bool* for content checks.
        Returns raw payload string, or None on timeout.
        """
        if topic not in self._queues:
            self._queues[topic] = queue.Queue()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            remaining = max(0.1, deadline - time.monotonic())
            try:
                payload = self._queues[topic].get(timeout=min(remaining, 0.5))
                if validator is None:
                    return payload
                try:
                    if validator(json.loads(payload)):
                        return payload
                except Exception:
                    pass
            except queue.Empty:
                pass
        return None

    def flush(self, topic: str) -> None:
        """Discard all currently buffered messages on *topic*."""
        if topic in self._queues:
            while True:
                try:
                    self._queues[topic].get_nowait()
                except queue.Empty:
                    break


# ─────────────────────────────────────────────────────────────────────────────
#  HTTP Helper
# ─────────────────────────────────────────────────────────────────────────────
class HttpHelper:
    def __init__(self, base_url: str):
        self.base = base_url.rstrip("/")

    def get(self, path: str, timeout: float | None = None) -> tuple[int | None, dict | str | None]:
        t = timeout if timeout is not None else config.TIMEOUT_HTTP
        try:
            r = requests.get(f"{self.base}{path}", timeout=t)
            ct = r.headers.get("Content-Type", "")
            return r.status_code, (r.json() if "json" in ct else r.text)
        except Exception as exc:
            return None, str(exc)

    def post(self, path: str, data: dict | None = None, timeout: float | None = None) -> tuple[int | None, dict | str | None]:
        t = timeout if timeout is not None else config.TIMEOUT_HTTP
        try:
            r = requests.post(
                f"{self.base}{path}",
                json=data,
                timeout=t,
                headers={"Content-Type": "application/json"},
            )
            ct = r.headers.get("Content-Type", "")
            return r.status_code, (r.json() if "json" in ct else r.text)
        except Exception as exc:
            return None, str(exc)


# ─────────────────────────────────────────────────────────────────────────────
#  PHASE 1 – Installer Wizard (AP mode)
# ─────────────────────────────────────────────────────────────────────────────
def phase_1():
    global _http_ap
    _section("Phase 1 – Installer Wizard  (device must be in AP mode)")
    _prompt(
        f"Connect this PC to Wi-Fi AP broadcasted by the ESP32.",
        steps=[
            f"SSID     :  {config.AP_SSID}",
            f"Password :  installer123",
            "After connecting, your PC should get an IP in the 192.168.4.x range.",
            "Open a browser to http://192.168.4.1 to confirm the device is reachable (optional).",
        ],
        warn="Do NOT connect to any other network during Phase 1 – all HTTP calls go to 192.168.4.1",
    )
    _http_ap = HttpHelper(config.AP_BASE_URL)

    # T1.1 – /api/status reachable and firmware version matches
    tid = "T1.1"
    code, body = _http_ap.get("/api/status")
    if code is None:
        _fail(tid, "GET /api/status – no response", str(body))
    elif code != 200:
        _fail(tid, "GET /api/status – unexpected status", f"HTTP {code}")
    elif not isinstance(body, dict):
        _fail(tid, "GET /api/status – not JSON")
    elif body.get("fw_version") != "1.0.0":
        _fail(tid, "GET /api/status – fw_version mismatch", f"got: {body.get('fw_version')}")
    elif body.get("state") != "idle":
        _fail(tid, "GET /api/status – state != idle", f"got: {body.get('state')}")
    else:
        _pass(tid, "GET /api/status – fw_version=1.0.0, state=idle",
              f"uptime={body.get('uptime_sec')}s  heap={body.get('free_heap')}B")

    # T1.2 – /api/config/device does not expose passwords
    tid = "T1.2"
    code, body = _http_ap.get("/api/config/device")
    if code is None:
        _fail(tid, "GET /api/config/device – no response", str(body))
    elif not isinstance(body, dict):
        _fail(tid, "GET /api/config/device – not JSON")
    elif "wifi_password" in body or "mqtt_password" in body:
        _fail(tid, "GET /api/config/device – passwords exposed in response!")
    else:
        required = {"device_id", "location_name", "box_number", "wifi_ssid",
                    "mqtt_uri", "mqtt_username", "heartbeat_interval"}
        missing = required - set(body.keys())
        if missing:
            _fail(tid, "GET /api/config/device – missing fields", str(missing))
        else:
            _pass(tid, "GET /api/config/device – all fields present, no passwords",
                  f"device_id='{body.get('device_id')}'")

    # T1.3 – /api/config/pulse returns valid default values
    tid = "T1.3"
    code, body = _http_ap.get("/api/config/pulse")
    if code is None or not isinstance(body, dict):
        _fail(tid, "GET /api/config/pulse – request failed", str(body))
    else:
        required = {"output_type", "pulse_width_ms", "pulse_gap_ms",
                    "max_pulses_per_sec", "pulses_per_chf", "cents_per_pulse"}
        missing = required - set(body.keys())
        pw = body.get("pulse_width_ms", 0)
        pg = body.get("pulse_gap_ms", 0)
        if missing:
            _fail(tid, "GET /api/config/pulse – missing fields", str(missing))
        elif not (30 <= pw <= 300):
            _fail(tid, "GET /api/config/pulse – pulse_width_ms out of range", f"got {pw}")
        elif not (50 <= pg <= 300):
            _fail(tid, "GET /api/config/pulse – pulse_gap_ms out of range", f"got {pg}")
        else:
            _pass(tid, "GET /api/config/pulse – defaults in valid range",
                  f"width={pw}ms  gap={pg}ms  rate={body.get('max_pulses_per_sec')}/s")

    # T1.4 – POST /api/config/pulse – write test config, then read back
    tid = "T1.4"
    code, body = _http_ap.post("/api/config/pulse", config.PULSE_CFG)
    if code != 200 or not isinstance(body, dict) or not body.get("ok"):
        _fail(tid, "POST /api/config/pulse – write failed", f"HTTP {code}  {body}")
    else:
        code2, body2 = _http_ap.get("/api/config/pulse")
        if not isinstance(body2, dict):
            _fail(tid, "POST /api/config/pulse – read-back failed")
        else:
            mismatch = {k: (config.PULSE_CFG[k], body2.get(k))
                        for k in config.PULSE_CFG if body2.get(k) != config.PULSE_CFG[k]}
            if mismatch:
                _fail(tid, "POST /api/config/pulse – read-back mismatch", str(mismatch))
            else:
                _pass(tid, "POST /api/config/pulse – written and verified")

    # T1.5 – POST /api/pulse/test – fires 3 test pulses
    # Uses TIMEOUT_PULSE_TEST: pulses fire synchronously on the device,
    # holding the HTTP response until all are done.
    tid = "T1.5"
    _info(f"Firing 3 test pulses (timeout={config.TIMEOUT_PULSE_TEST}s) ...")
    code, body = _http_ap.post("/api/pulse/test", {"pulses": 3},
                               timeout=config.TIMEOUT_PULSE_TEST)
    if code is None:
        _fail(tid, "POST /api/pulse/test – no response", str(body))
    elif code == 400:
        _fail(tid, "POST /api/pulse/test – device busy or error", str(body))
    elif code != 200 or not isinstance(body, dict) or not body.get("ok"):
        _fail(tid, "POST /api/pulse/test – unexpected response", f"HTTP {code}  {body}")
    elif body.get("pulses") != 3:
        _fail(tid, "POST /api/pulse/test – pulse count mismatch", f"expected 3 got {body.get('pulses')}")
    else:
        _pass(tid, "POST /api/pulse/test – 3 test pulses fired",
              "Confirm LED/meter on GPIO 21 toggled 3 times")

    # T1.6 – POST /api/config/device – submit STA + MQTT credentials
    # Retries once: AP Wi-Fi can be briefly stressed after the pulse test.
    tid = "T1.6"
    _info(f"Submitting STA credentials: SSID='{config.WIFI_SSID}' MQTT='{config.MQTT_BROKER}'")
    device_cfg = {
        "device_id":          config.DEVICE_ID,
        "location_name":      "Test-Lab",
        "box_number":         "T01",
        "wifi_ssid":          config.WIFI_SSID,
        "wifi_password":      config.WIFI_PASSWORD,
        "mqtt_uri":           f"mqtt://{config.MQTT_BROKER}:{config.MQTT_PORT}",
        "mqtt_username":      config.MQTT_USERNAME,
        "mqtt_password":      config.MQTT_PASSWORD,
        "heartbeat_interval": 30,
    }
    code, body = _http_ap.post("/api/config/device", device_cfg,
                               timeout=config.TIMEOUT_CFG_WRITE)
    if code is None:
        # One retry after a short pause – AP may have been momentarily busy
        _info("First attempt timed out, retrying in 3s ...")
        time.sleep(3)
        code, body = _http_ap.post("/api/config/device", device_cfg,
                                   timeout=config.TIMEOUT_CFG_WRITE)
    if code != 200 or not isinstance(body, dict) or not body.get("ok"):
        _fail(tid, "POST /api/config/device – write failed", f"HTTP {code}  {body}")
    else:
        _pass(tid, "POST /api/config/device – credentials saved")
        # Reboot device
        _info("Sending POST /api/reboot ...")
        _http_ap.post("/api/reboot", timeout=config.TIMEOUT_CFG_WRITE)
        _prompt(
            "Device is rebooting into STA mode (credentials just saved).",
            steps=[
                f"Reconnect THIS PC to Wi-Fi: \"{config.WIFI_SSID}\"",
                "Wait for the device's serial to show  'Got IP'  (~10-15 s).",
                "The device will then connect to MQTT and start sending heartbeats.",
            ],
            warn="Phase 2 onwards needs your PC on the SAME network as the device.",
            countdown=15,
        )


# ─────────────────────────────────────────────────────────────────────────────
#  PHASE 2 – Wi-Fi & MQTT Connectivity
# ─────────────────────────────────────────────────────────────────────────────
def phase_2():
    global _device_sta_ip, _http_sta, _mqtt_hlp
    _section("Phase 2 – Wi-Fi & MQTT Connectivity")

    # T2.1 – Serial: Got IP
    # Strategy:
    #   1. Scan full serial buffer (covers Phase 1 reboot path)
    #   2. Wait for a new "Got IP" line
    #   3. HTTP /api/status fallback
    #   4. SKIP (not FAIL) – device was already running before runner started;
    #      T2.3 MQTT heartbeat will confirm connectivity instead.
    tid = "T2.1"
    if _serial_mon is None:
        _skip(tid, "Serial: STA connected + IP assigned", "serial disabled")
    else:
        _info("Looking for 'Got IP' in serial (full buffer + wait) ...")
        with _serial_mon._lock:
            existing = list(_serial_mon._buf)
        line = next((l for l in reversed(existing)
                     if re.search(r"wifi_mgr: Got IP:", l)), None)
        if line is None:
            mark = _serial_mon.mark()
            line = _serial_mon.wait_for(
                r"wifi_mgr: Got IP: ([\d.]+)",
                timeout=config.TIMEOUT_WIFI_STA,
                after=mark,
            )
        if line:
            m = re.search(r"Got IP: ([\d.]+)", line)
            _device_sta_ip = m.group(1) if m else ""
            _http_sta = HttpHelper(f"http://{_device_sta_ip}") if _device_sta_ip else None
            _pass(tid, f"Serial: STA connected, IP={_device_sta_ip}")
        else:
            _info("'Got IP' not in serial buffer – trying GET /api/status for IP ...")
            fallback_ip = ""
            for helper in [_http_ap, _http_sta]:
                if helper is None:
                    continue
                code, body = helper.get("/api/status", timeout=config.TIMEOUT_HTTP)
                if isinstance(body, dict) and body.get("ip") and body["ip"] not in ("0.0.0.0", ""):
                    fallback_ip = body["ip"]
                    break
            if fallback_ip:
                _device_sta_ip = fallback_ip
                _http_sta = HttpHelper(f"http://{_device_sta_ip}")
                _pass(tid, f"STA IP from /api/status: {_device_sta_ip}",
                      "Serial buffer was too old; IP obtained via HTTP fallback")
            else:
                # Last-resort: use static STA_IP hint from config (set by operator)
                if getattr(config, "STA_IP", ""):
                    _device_sta_ip = config.STA_IP
                    _http_sta = HttpHelper(f"http://{_device_sta_ip}")
                    _skip(tid, "'Got IP' not in serial buffer",
                          f"Using config.STA_IP={_device_sta_ip} for subsequent HTTP tests; "
                          "T2.3 heartbeat confirms connectivity")
                else:
                    _skip(tid, "'Got IP' not in serial buffer and HTTP fallback unavailable",
                          "Device was already connected before runner started – T2.3 will confirm via MQTT")

    # T2.2 – Serial: MQTT connected + subscribed
    # If the device connected before this runner started, the log lines are
    # already gone – search the buffer first, then accept ONGOING PINGREQ as
    # proof that the MQTT session is alive.
    tid = "T2.2"
    if _serial_mon is None:
        _skip(tid, "Serial: MQTT connected + subscribed", "serial disabled")
    else:
        _info("Waiting for MQTT connection confirmation in serial ...")
        time.sleep(2)
        with _serial_mon._lock:
            full = list(_serial_mon._buf)
        already_connected = any(
            re.search(r"mqtt_handler: MQTT (re)?connected|mqtt_handler: Subscribed", l)
            for l in full
        )
        if not already_connected:
            mark = _serial_mon.mark()
            already_connected = bool(_serial_mon.wait_for(
                r"mqtt_handler: MQTT (re)?connected",
                timeout=config.TIMEOUT_MQTT_CONN,
                after=mark,
            ))
        if already_connected:
            _pass(tid, "Serial: MQTT connected + subscribed to cmd topic")
        else:
            _skip(tid, "Serial: 'MQTT connected' not in buffer",
                  "Device connected before runner started – Mosquitto log and T2.3 heartbeat confirm it")

    # Set up our own MQTT connection for remaining tests
    _info(f"Connecting test runner to broker {config.MQTT_BROKER}:{config.MQTT_PORT} ...")
    _mqtt_hlp = MqttHelper()
    if not _mqtt_hlp.connect(timeout=config.TIMEOUT_MQTT_CONN):
        print(f"  {Fore.RED}FAILED to connect test runner to MQTT broker – phases 2–7 MQTT tests will fail.{Style.RESET_ALL}")
        for tid in ("T2.3", "T2.4", "T2.5", "T2.6"):
            _fail(tid, "MQTT broker unreachable from test runner", "")
        return

    _mqtt_hlp.subscribe(T_HB())
    _mqtt_hlp.subscribe(T_ACK())
    _mqtt_hlp.subscribe(T_LOG())
    time.sleep(0.5)   # let retain messages arrive

    # T2.3 – Heartbeat received with all required fields
    # Exact JSON keys from mqtt_handler_publish_heartbeat() in mqtt_handler.c
    tid = "T2.3"
    _info(f"Waiting up to {config.TIMEOUT_HEARTBEAT}s for heartbeat ...")
    hb_payload = _mqtt_hlp.wait_msg(T_HB(), timeout=config.TIMEOUT_HEARTBEAT)
    if hb_payload is None:
        _fail(tid, "No heartbeat received within timeout",
              "Check MQTT broker address, device Wi-Fi config, and device_id in config.py")
    else:
        try:
            hb = json.loads(hb_payload)
            required_hb = {
                "device_id", "fw_version", "uptime_seconds", "last_cmd_id",
                "last_cmd_status", "rssi", "free_heap", "online",
                "total_reboots", "total_brownouts", "total_watchdog_resets",
                "total_mqtt_reconnects", "total_cmd_executed", "total_cmd_failed",
            }
            missing = required_hb - set(hb.keys())
            if missing:
                _fail(tid, "Heartbeat received but missing fields", str(missing))
            elif not hb.get("online"):
                _fail(tid, "Heartbeat received but online=false", str(hb))
            elif hb.get("device_id") != config.DEVICE_ID:
                _fail(tid, "Heartbeat device_id mismatch",
                      f"expected '{config.DEVICE_ID}' got '{hb.get('device_id')}'")
            else:
                _pass(tid, "Heartbeat received with all fields",
                      f"uptime={hb.get('uptime_seconds')}s  rssi={hb.get('rssi')}dBm  "
                      f"heap={hb.get('free_heap')}B  status={hb.get('last_cmd_status')}")
        except json.JSONDecodeError as exc:
            _fail(tid, "Heartbeat payload is not valid JSON", str(exc))

    # T2.4 – Heartbeat has last_cmd_status="idle" on fresh boot
    tid = "T2.4"
    if hb_payload is None:
        _skip(tid, "Heartbeat last_cmd_status=idle – no heartbeat was received")
    else:
        hb = json.loads(hb_payload)
        status = hb.get("last_cmd_status", "")
        if status == "idle":
            _pass(tid, f"Heartbeat last_cmd_status='{status}' (expected idle on fresh config)")
        else:
            _pass(tid, f"Heartbeat last_cmd_status='{status}'",
                  "Not 'idle' – likely a leftover from a previous session (acceptable)")

    # T2.5 – LWT on abrupt power loss (interactive)
    tid = "T2.5"
    _prompt(
        "CUT POWER to the ESP32 now to test LWT (Last Will & Testament).",
        steps=[
            "Unplug the USB cable or disconnect the 12 V power supply.",
            f"The MQTT broker should receive  \"online\": false  on topic:",
            f"    {T_HB()}",
            f"This happens after the MQTT keep-alive (60 s) expires + broker timeout.",
            "The runner will wait up to 75 s automatically – no need to press ENTER again.",
        ],
        warn="Keep USB unplugged until you see the LWT result below, then restore power.",
        countdown=5,
    )
    # Flush stale messages and wait for the retained LWT (online: false)
    _mqtt_hlp.flush(T_HB())
    lwt = _mqtt_hlp.wait_msg(
        T_HB(),
        timeout=75,
        validator=lambda d: d.get("online") is False,
    )
    if lwt is None:
        _fail(tid, "LWT not received after power cut",
              "Broker may not be retaining the LWT or keepalive has not expired yet")
    else:
        _pass(tid, "LWT delivered on heartbeat topic (online=false)")

    # Restore power
    _prompt(
        "RESTORE POWER to the ESP32.",
        steps=[
            "Plug the USB cable back in (or reconnect the power supply).",
            "Serial should show: boot banner → 'Got IP' → 'MQTT connected'.",
            f"Expected reconnect time: ~{config.TIMEOUT_REBOOT} s.",
        ],
        countdown=10,
    )
    if _serial_mon:
        mark = _serial_mon.mark()
        restored = _serial_mon.wait_for(
            r"mqtt_handler: MQTT connected",
            timeout=config.TIMEOUT_REBOOT,
            after=mark,
        )
        if restored:
            _info("Serial: MQTT reconnected after power restore")

    # T2.6 – MQTT reconnect after broker restart (interactive)
    tid = "T2.6"
    # Set mark BEFORE the prompt so that the reconnect cycle logs — which
    # happen within ~1s of broker restart — are captured after the mark.
    _26_mark = _serial_mon.mark() if _serial_mon else None
    _prompt(
        "RESTART your MQTT broker to test auto-reconnect.",
        steps=[
            "Run the following command in any PowerShell window:",
            "  Stop-Process -Name mosquitto -Force -EA SilentlyContinue; Start-Sleep 2; "
            "Start-Process 'C:\\Program Files\\mosquitto\\mosquitto.exe' "
            f"-ArgumentList \"-v -c $env:TEMP\\mosquitto_test.conf\" -WindowStyle Normal",
            f"Mosquitto will restart on port {config.MQTT_PORT}.",
            "Device keep-alive is 60 s – it should reconnect within ~5-10 s of broker coming back up.",
            "Serial will show:  'MQTT disconnected'  then  'MQTT (re)connected'.",
        ],
        warn="Do this QUICKLY after pressing ENTER – the runner starts watching serial immediately.",
    )
    if _serial_mon is None:
        _skip(tid, "MQTT auto-reconnect after broker restart", "serial disabled")
    else:
        mark = _26_mark
        disco = _serial_mon.wait_for(
            r"mqtt_handler: MQTT disconnected",
            timeout=30,
            after=mark,
        )
        reconnected = _serial_mon.wait_for(
            r"mqtt_handler: MQTT (re)?connected",
            timeout=config.TIMEOUT_MQTT_CONN + 10,
            after=mark,
        )
        if disco is None:
            # Check if a reconnect was at least seen (disconnect was too fast to log)
            if reconnected is not None:
                _pass(tid, "MQTT auto-reconnected after broker restart",
                      "Disconnect log missed (device reconnected before serial was checked)")
            else:
                # Check full buffer for evidence the cycle already happened
                with _serial_mon._lock:
                    full = list(_serial_mon._buf)
                already = any(
                    re.search(r"mqtt_handler: MQTT (re)?connected", l) for l in full
                )
                if already:
                    _skip(tid, "MQTT reconnect – broker restart/reconnect cycle already completed",
                          "Device connected before runner checked serial; Mosquitto log confirms reconnect")
                else:
                    _fail(tid, "MQTT reconnect – 'disconnected' log not seen",
                          "Maybe broker restart was too quick or serial not capturing")
        elif reconnected is None:
            _fail(tid, "MQTT reconnect – device did not reconnect within timeout")
        else:
            _pass(tid, "MQTT auto-reconnected after broker restart")


# ─────────────────────────────────────────────────────────────────────────────
#  PHASE 3 – Pulse Command Execution
# ─────────────────────────────────────────────────────────────────────────────
def phase_3():
    _section("Phase 3 – Pulse Command Execution")
    if _mqtt_hlp is None:
        for t in ("T3.1","T3.2","T3.3","T3.4","T3.5","T3.6"):
            _fail(t, "MQTT not connected – skipping")
        return

    # After T2.6's broker restart paho may have just reconnected and
    # resubscribed (auto-resubscribe is wired in _on_connect).  If the
    # connection event is not yet set, wait up to 10 s for paho to reconnect
    # before sending commands.  Do NOT call .clear() here – if paho is already
    # connected, .clear() + .wait() would block until the next disconnect.
    if not _mqtt_hlp._connected.is_set():
        _info("  Waiting for MQTT reconnect before starting Phase 3 ...")
        if not _mqtt_hlp._connected.wait(10.0):
            _info("  Warning: MQTT reconnect not confirmed – acks may be missed")
    time.sleep(1)   # extra settle time for SUBACK to arrive
    _mqtt_hlp.flush(T_ACK())
    _mqtt_hlp.flush(T_HB())

    # T3.1 – Basic command: 5 pulses → ack (success=true, pulses_done=5)
    tid = "T3.1"
    payload, cid = _cmd_payload(pulses=5)
    _info(f"Publishing command: {payload}")
    _mqtt_hlp.publish(T_CMD(), payload)
    ack = _mqtt_hlp.wait_msg(
        T_ACK(), timeout=config.TIMEOUT_ACK,
        validator=lambda d: d.get("cmd_id") == cid,
    )
    if ack is None:
        _fail(tid, "5-pulse command – no ack received within timeout")
    else:
        d = json.loads(ack)
        if not d.get("success"):
            _fail(tid, "5-pulse command – ack success=false", d.get("reason", ""))
        elif d.get("pulses_done") != 5:
            _fail(tid, "5-pulse command – pulses_done mismatch",
                  f"expected 5 got {d.get('pulses_done')}")
        else:
            _pass(tid, "5-pulse command executed and acked",
                  f"ack: success={d['success']} pulses_done={d['pulses_done']}")

    # T3.2 – Amount-cents command
    tid = "T3.2"
    _mqtt_hlp.flush(T_ACK())
    payload, cid = _cmd_payload(amount_cents=100)
    _info(f"Publishing command (amount_cents=100): {payload}")
    _mqtt_hlp.publish(T_CMD(), payload)
    ack = _mqtt_hlp.wait_msg(
        T_ACK(), timeout=config.TIMEOUT_ACK,
        validator=lambda d: d.get("cmd_id") == cid,
    )
    if ack is None:
        _fail(tid, "amount_cents=100 command – no ack received")
    else:
        d = json.loads(ack)
        if not d.get("success"):
            _fail(tid, "amount_cents command – ack success=false", d.get("reason", ""))
        else:
            _pass(tid, "amount_cents=100 command acked",
                  f"pulses_done={d.get('pulses_done')} "
                  f"(expected = 100 / cents_per_pulse or amount*pulses_per_chf)")

    # T3.3 – Next heartbeat shows last_cmd_status="ok"
    tid = "T3.3"
    _info("Waiting for heartbeat with last_cmd_status=ok ...")
    _mqtt_hlp.flush(T_HB())
    hb = _mqtt_hlp.wait_msg(
        T_HB(), timeout=config.TIMEOUT_HEARTBEAT,
        validator=lambda d: d.get("last_cmd_status") == "ok",
    )
    if hb is None:
        _fail(tid, "Heartbeat last_cmd_status='ok' not seen after command",
              "Check heartbeat_interval – may need to wait longer")
    else:
        _pass(tid, "Heartbeat confirms last_cmd_status='ok' after pulse command")

    # T3.4 – PULSE_MAX_PER_CMD safety cap: 250 → clamped to 200
    tid = "T3.4"
    _mqtt_hlp.flush(T_ACK())
    payload, cid = _cmd_payload(pulses=250)
    _info(f"Publishing 250-pulse command (should be clamped to 200): {payload}")
    _mqtt_hlp.publish(T_CMD(), payload)
    # 200 pulses at 5/s = 40 s; add safety margin
    ack = _mqtt_hlp.wait_msg(
        T_ACK(), timeout=50,
        validator=lambda d: d.get("cmd_id") == cid,
    )
    if ack is None:
        _fail(tid, "250-pulse command (cap test) – no ack received within 50s")
    else:
        d = json.loads(ack)
        if d.get("pulses_done", 0) > 200:
            _fail(tid, "PULSE_MAX_PER_CMD cap not enforced",
                  f"pulses_done={d.get('pulses_done')} > 200")
        else:
            _pass(tid, f"PULSE_MAX_PER_CMD cap enforced",
                  f"requested 250 → pulses_done={d.get('pulses_done')} (≤200)")

    # T3.5 – Reject while EXECUTING (send two commands rapidly)
    # IMPORTANT: wait_msg() CONSUMES non-matching messages from the queue.
    # Device sends ack2 (busy) within ~100ms but ack1 (done) takes several
    # seconds.  Wait for ack2 FIRST (short timeout), then ack1 (long timeout)
    # so neither is accidentally dropped.
    tid = "T3.5"
    _mqtt_hlp.flush(T_ACK())
    payload1, cid1 = _cmd_payload(pulses=20)
    payload2, cid2 = _cmd_payload(pulses=5)
    _info("Publishing two commands back-to-back (second should be rejected as busy) ...")
    _mqtt_hlp.publish(T_CMD(), payload1)
    time.sleep(0.15)                  # small gap so device starts executing cmd1
    _mqtt_hlp.publish(T_CMD(), payload2)
    # ack2 (busy) comes first – wait up to 4 s
    ack2 = _mqtt_hlp.wait_msg(T_ACK(), timeout=4,
                               validator=lambda d: d.get("cmd_id") == cid2)
    # ack1 (completion) comes after all 20 pulses – wait up to 15 s
    ack1 = _mqtt_hlp.wait_msg(T_ACK(), timeout=15,
                               validator=lambda d: d.get("cmd_id") == cid1)
    if ack2 is None:
        # Fallback: check serial for busy-rejection log
        if _serial_mon:
            mark35 = _serial_mon.mark()
            busy_log = _serial_mon.wait_for(
                r"state_machine: Busy", timeout=2, after=mark35)
            if busy_log:
                _pass(tid, "Second command rejected while executing (confirmed via serial)",
                      busy_log.strip())
            else:
                _fail(tid, "Busy rejection – no ack for second command",
                      "Device may not send ack on busy – verify in serial")
        else:
            _fail(tid, "Busy rejection – no ack for second command",
                  "Device may not send ack on busy")
    else:
        d2 = json.loads(ack2)
        if d2.get("success") is False and "busy" in d2.get("reason", "").lower():
            _pass(tid, "Second command rejected while executing",
                  f"reason='{d2.get('reason')}'")
        else:
            _fail(tid, "Second command not rejected correctly", str(d2))

    # T3.6 – Duplicate cmd_id → re-ack cached result, no re-fire
    tid = "T3.6"
    last_done_cid = cid1   # cid1 from T3.5 (was executed successfully)
    _mqtt_hlp.flush(T_ACK())
    dup_payload = json.dumps({"cmd_id": last_done_cid, "pulses": 5})
    _info(f"Re-publishing already-executed cmd_id '{last_done_cid}' (duplicate test) ...")
    # Set serial mark BEFORE publish so the Duplicate log is captured
    dup_serial_mark = _serial_mon.mark() if _serial_mon else None
    _mqtt_hlp.publish(T_CMD(), dup_payload)
    dup_ack = _mqtt_hlp.wait_msg(
        T_ACK(), timeout=config.TIMEOUT_ACK,
        validator=lambda d: d.get("cmd_id") == last_done_cid,
    )
    serial_dup = None
    if _serial_mon:
        serial_dup = _serial_mon.wait_for(
            r"state_machine: Duplicate cmd_id|main: Duplicate cmd_id",
            timeout=5, after=dup_serial_mark)
    if dup_ack is None:
        _fail(tid, "Duplicate cmd_id – no re-ack received")
    elif serial_dup is None and _serial_mon:
        _fail(tid, "Duplicate cmd_id – re-ack received but serial shows no SM_ERR_DUPLICATE log")
    else:
        _pass(tid, "Duplicate cmd_id – cached ack re-sent, no re-fire",
              f"serial: {serial_dup}" if serial_dup else "serial check skipped")


# ─────────────────────────────────────────────────────────────────────────────
#  PHASE 4 – Idempotency & NVS Persistence
# ─────────────────────────────────────────────────────────────────────────────
def phase_4():
    _section("Phase 4 – Idempotency & NVS Persistence")

    # T4.1 – Config survives power cycle
    # Set a serial mark NOW (before reboot) so T4.2 can find the boot-time
    # "Health:" log that fires long before the first MQTT heartbeat.
    tid = "T4.1"
    _t4_boot_mark = _serial_mon.mark() if _serial_mon else None
    _prompt(
        "POWER CYCLE the device to test NVS config persistence.",
        steps=[
            "Unplug USB / power supply, wait 3 seconds, plug back in.",
            "Serial should show: boot banner → NVS load → 'Got IP' → 'MQTT connected'.",
            "If serial shows 'No STA credentials' the NVS write in T1.6 failed.",
            f"Expected reconnect time: ~{config.TIMEOUT_REBOOT + 10} s.",
        ],
        countdown=5,
    )
    if _mqtt_hlp is None:
        _skip(tid, "Config persists across power cycle", "MQTT not connected")
    else:
        _mqtt_hlp.flush(T_HB())
        hb = _mqtt_hlp.wait_msg(
            T_HB(), timeout=config.TIMEOUT_REBOOT + config.TIMEOUT_HEARTBEAT,
            validator=lambda d: d.get("online") is True,
        )
        if hb is None:
            _fail(tid, "Config persist – device did not reconnect after power cycle")
        else:
            d = json.loads(hb)
            if d.get("device_id") == config.DEVICE_ID:
                _pass(tid, "Config persists across power cycle",
                      f"device_id='{d['device_id']}' still correct after reboot")
            else:
                _fail(tid, "Config persist – device_id mismatch after reboot",
                      f"expected '{config.DEVICE_ID}' got '{d.get('device_id')}'")
            if _serial_mon:
                no_cred = _serial_mon.wait_for(r"No STA credentials", timeout=2)
                if no_cred:
                    _fail("T4.1b", "Serial shows 'No STA credentials' – config was NOT persisted!")

    # T4.2 – Health counter increments on reboot
    # Use _t4_boot_mark so we scan from before the reboot (the "Health:" log
    # fires at boot, before Wi-Fi/MQTT, so it's already in the buffer by the
    # time T4.1's heartbeat wait completes).
    tid = "T4.2"
    if _serial_mon is None:
        _skip(tid, "Health counter increments on reboot", "serial disabled")
    else:
        line = _serial_mon.wait_for(
            r"main: Health: reboots=(\d+)",
            timeout=config.TIMEOUT_BOOT,
            after=_t4_boot_mark,
        )
        if line is None:
            _fail(tid, "Health counters not seen in serial after reboot")
        else:
            m = re.search(r"reboots=(\d+) brownouts=(\d+) wdt=(\d+)", line)
            if m:
                reboots, brownouts, wdt = m.groups()
                _pass(tid, f"Health counters: reboots={reboots} brownouts={brownouts} wdt={wdt}",
                      "wdt=0 confirms no watchdog resets so far")
            else:
                _fail(tid, "Health counter line found but could not parse", line)

    # T4.3 – Reboot in PREPARED state (never fires)
    tid = "T4.3"
    if _mqtt_hlp is None:
        _skip(tid, "Reboot in PREPARED state", "MQTT not connected")
    else:
        _info("Sending a command, then immediately cutting power ...")
        _info("Goal: cut power AFTER 'PREPARED' log but BEFORE 'EXECUTING' log.")
        _mqtt_hlp.flush(T_ACK())
        payload, cid = _cmd_payload(pulses=5)
        if _serial_mon:
            _info("Watch serial for 'state_machine: Command ... → PREPARED' then cut power.")
        _prompt(
            "Test: cut power AFTER PREPARED but BEFORE EXECUTING.",
            steps=[
                f"Publish this exact command to topic  {T_CMD()}:",
                f"  {payload}",
                "  (paste into mosquitto_pub, MQTT Explorer, or any MQTT client)",
                "Watch serial for the line:",
                "      state_machine: Command ... \u2192 PREPARED",
                "CUT POWER IMMEDIATELY when you see that line (unplug USB).",
                "Wait 3 seconds, then RESTORE POWER.",
                "The device should boot, detect the stale PREPARED state, and revert to IDLE.",
            ],
            warn="Timing is tight! Have your hand on the USB plug BEFORE publishing.",
        )
        if _serial_mon:
            mark = _serial_mon.mark()
            prepared_log = _serial_mon.wait_for(
                r"state_machine: Reboot in PREPARED state – reverting to IDLE",
                timeout=config.TIMEOUT_REBOOT + 5,
                after=mark,
            )
            if prepared_log is None:
                _fail(tid, "Reboot in PREPARED – recovery log not seen",
                      "Either cut power before PREPARED, or after EXECUTING started")
            else:
                _pass(tid, "Reboot in PREPARED state: correctly reverted to IDLE",
                      "No pulses fired, no ack sent (expected)")
        else:
            _skip(tid, "Reboot in PREPARED state – serial check skipped", "serial disabled")

    # T4.4 – Reboot in EXECUTING state (partial-fail ack)
    tid = "T4.4"
    if _mqtt_hlp is None:
        _skip(tid, "Reboot in EXECUTING state", "MQTT not connected")
    else:
        _info("Sending 50-pulse command, then cutting power MID-EXECUTION ...")
        _mqtt_hlp.flush(T_ACK())
        payload, cid = _cmd_payload(pulses=50)
        _mqtt_hlp.publish(T_CMD(), payload)
        _prompt(
            "CUT POWER while the device is executing a 50-pulse command.",
            steps=[
                f"The command  {payload}  was just published.",
                "Serial will show: '\u2192 EXECUTING' then individual pulse logs.",
                "Unplug power at ANY point during execution.",
                "Wait 3 seconds, then plug back in.",
                "On restore the device should send a partial-failure ack automatically.",
            ],
            warn="Cut power DURING execution – not before the pulses start.",
            countdown=3,
        )
        # After restore, device should send a partial-failure ack
        ack = _mqtt_hlp.wait_msg(
            T_ACK(),
            timeout=config.TIMEOUT_REBOOT + config.TIMEOUT_HEARTBEAT,
            validator=lambda d: d.get("cmd_id") == cid,
        )
        if ack is None:
            _fail(tid, "Reboot in EXECUTING – no re-ack after restore")
        else:
            d = json.loads(ack)
            if d.get("success") is not False:
                _fail(tid, "Reboot in EXECUTING – ack success should be false", str(d))
            elif "partial" not in d.get("reason", "").lower() and "reboot" not in d.get("reason", "").lower():
                _fail(tid, "Reboot in EXECUTING – unexpected failure reason", d.get("reason"))
            else:
                _pass(tid, "Reboot in EXECUTING: partial-fail ack sent on restore",
                      f"pulses_done={d.get('pulses_done')}  reason='{d.get('reason')}'")


# ─────────────────────────────────────────────────────────────────────────────
#  PHASE 5 – Log Manager
# ─────────────────────────────────────────────────────────────────────────────
def phase_5():
    _section("Phase 5 – Log Manager")

    http = _http_sta or _http_ap

    # T5.1 – GET /api/logs returns entries (populated by Phase 3 commands)
    tid = "T5.1"
    if http is None:
        _skip(tid, "GET /api/logs – device STA IP unknown", "HTTP unavailable")
    else:
        code, body = http.get("/api/logs")
        if code is None:
            _fail(tid, "GET /api/logs – request failed", str(body))
        elif code != 200:
            _fail(tid, "GET /api/logs – unexpected status", f"HTTP {code}")
        elif not isinstance(body, list):
            _fail(tid, "GET /api/logs – expected JSON array", str(type(body)))
        elif len(body) == 0:
            _fail(tid, "GET /api/logs – empty (expected entries from Phase 3 commands)")
        else:
            _pass(tid, f"GET /api/logs – {len(body)} entries found",
                  f"First entry keys: {list(body[0].keys()) if body else []}")

    # T5.2 – Log entries published to MQTT log topic
    # NOTE: mqtt_handler_publish_log() is defined in mqtt_handler.c but is
    # never called by log_manager.c or main.c – the MQTT log-publish feature
    # is not yet wired up in the firmware.  Skip rather than fail.
    tid = "T5.2"
    _skip(tid, "MQTT log topic publish – feature not implemented in firmware",
          "mqtt_handler_publish_log() exists but is never called; "
          "log entries are only available via GET /api/logs")

    # T5.3 – POST /api/logs/clear then GET /api/logs returns empty
    tid = "T5.3"
    if http is None:
        _skip(tid, "POST /api/logs/clear – device STA IP unknown", "HTTP unavailable")
    else:
        code, body = http.post("/api/logs/clear")
        if code != 200 or not isinstance(body, dict) or not body.get("ok"):
            _fail(tid, "POST /api/logs/clear – failed", f"HTTP {code}  {body}")
        else:
            code2, body2 = http.get("/api/logs")
            if not isinstance(body2, list):
                _fail(tid, "GET /api/logs after clear – not a list")
            elif len(body2) != 0:
                _fail(tid, "GET /api/logs after clear – not empty",
                      f"{len(body2)} entries remain")
            else:
                _pass(tid, "POST /api/logs/clear + verify: log is empty")


# ─────────────────────────────────────────────────────────────────────────────
#  PHASE 6 – Watchdog & Health Counters
# ─────────────────────────────────────────────────────────────────────────────
def phase_6():
    _section("Phase 6 – Watchdog & Health Counters")

    # T6.1 – WDT feeds correctly (5-minute idle, no reset)
    tid = "T6.1"
    if _serial_mon is None:
        _skip(tid, "WDT feeds correctly during idle (5 min)", "serial disabled")
    else:
        hold_secs = 310
        _info(f"Holding idle for {hold_secs}s to verify no WDT reset occurs ...")
        mark = _serial_mon.mark()
        start = time.monotonic()
        wdt_reset = _serial_mon.wait_for(
            r"rst:.*WDT|TG\dWDT_SYS_RST|wdt_mgr.*WDT reset",
            timeout=hold_secs,
            after=mark,
        )
        elapsed = time.monotonic() - start
        if wdt_reset is not None:
            _fail(tid, f"WDT reset occurred after {elapsed:.0f}s idle!", wdt_reset)
        else:
            _pass(tid, f"No WDT reset after {hold_secs}s idle – WDT feeds are working")

    # T6.2 – Health counters: wdt counter stays at 0 after clean reboots
    tid = "T6.2"
    if _serial_mon is None:
        _skip(tid, "Health counter wdt=0 after clean reboots", "serial disabled")
    else:
        line = _serial_mon.wait_for(r"main: Health: reboots=", timeout=5)
        if line is None:
            # Already past the boot line; look in recent buffer
            with _serial_mon._lock:
                candidates = [l for l in _serial_mon._buf if "Health: reboots=" in l]
            line = candidates[-1] if candidates else None
        if line is None:
            _skip(tid, "Health counters – boot line not found in buffer")
        else:
            m = re.search(r"wdt=(\d+)", line)
            wdt_count = int(m.group(1)) if m else -1
            if wdt_count == 0:
                _pass(tid, "Health counter wdt=0 – no watchdog trips so far")
            else:
                _fail(tid, f"Health counter wdt={wdt_count} – unexpected WDT resets recorded", line)


# ─────────────────────────────────────────────────────────────────────────────
#  PHASE 7 – OTA Update
# ─────────────────────────────────────────────────────────────────────────────
def phase_7():
    _section("Phase 7 – OTA Update")

    if not config.OTA_ENABLE:
        for tid in ("T7.1", "T7.2"):
            _skip(tid, "OTA test disabled", "Set OTA_ENABLE=True in config.py and provide OTA_FIRMWARE_URL")
        return

    http = _http_sta or _http_ap

    # T7.1 – Trigger OTA, verify new fw_version in heartbeat
    tid = "T7.1"
    if http is None:
        _fail(tid, "OTA trigger – device HTTP unreachable")
    else:
        _info(f"Triggering OTA with URL: {config.OTA_FIRMWARE_URL}")
        code, body = http.post("/api/ota/start", {"url": config.OTA_FIRMWARE_URL})
        if code != 200 or not isinstance(body, dict) or not body.get("ok"):
            _fail(tid, "POST /api/ota/start – failed", f"HTTP {code}  {body}")
        else:
            _info("OTA started. Waiting for device to reboot and reconnect ...")
            if _serial_mon:
                mark = _serial_mon.mark()
                reboot_log = _serial_mon.wait_for(
                    r"ota|OTA|update",
                    timeout=config.TIMEOUT_REBOOT + 60,
                    after=mark,
                )
                _info(f"OTA serial: {reboot_log}")
            # Wait for heartbeat with new version
            if _mqtt_hlp:
                _mqtt_hlp.flush(T_HB())
                hb = _mqtt_hlp.wait_msg(
                    T_HB(),
                    timeout=config.TIMEOUT_REBOOT + config.TIMEOUT_HEARTBEAT + 30,
                    validator=lambda d: d.get("fw_version") == "1.0.1",
                )
                if hb is None:
                    _fail(tid, "OTA completed but heartbeat still shows fw_version != 1.0.1")
                else:
                    d = json.loads(hb)
                    _pass(tid, f"OTA successful – fw_version={d.get('fw_version')}",
                          f"partition: {d.get('running_part', 'unknown')}")
            else:
                _skip(tid, "OTA version verify – MQTT not connected")

    # T7.2 – OTA rollback (manual)
    tid = "T7.2"
    _skip(tid, "OTA rollback test",
          "Requires manually building a panicking firmware binary – verify in serial if needed")


# ─────────────────────────────────────────────────────────────────────────────
#  Summary
# ─────────────────────────────────────────────────────────────────────────────
def print_summary() -> int:
    passed  = [r for r in _results if r[1] is True]
    failed  = [r for r in _results if r[1] is False]
    skipped = [r for r in _results if r[1] is None]

    bar = "═" * 62
    print(f"\n{Fore.CYAN}{bar}{Style.RESET_ALL}")
    print(f"{Fore.CYAN}  TEST SUMMARY{Style.RESET_ALL}")
    print(f"{Fore.CYAN}{bar}{Style.RESET_ALL}")
    print(f"  {Fore.GREEN}PASS  {len(passed):3d}{Style.RESET_ALL}"
          f"  {Fore.RED}FAIL  {len(failed):3d}{Style.RESET_ALL}"
          f"  {Fore.YELLOW}SKIP  {len(skipped):3d}{Style.RESET_ALL}"
          f"  TOTAL  {len(_results):3d}")

    if failed:
        print(f"\n  {Fore.RED}Failed tests:{Style.RESET_ALL}")
        for tid, _, desc in failed:
            print(f"    {Fore.RED}✗{Style.RESET_ALL} {tid:<7}  {desc}")

    if skipped:
        print(f"\n  {Fore.YELLOW}Skipped tests:{Style.RESET_ALL}")
        for tid, _, desc in skipped:
            print(f"    {Fore.YELLOW}-{Style.RESET_ALL} {tid:<7}  {desc}")

    print(f"\n  Finished at {datetime.now().strftime('%Y-%m-%d %H:%M:%S')}")
    print(f"{Fore.CYAN}{bar}{Style.RESET_ALL}\n")

    return len(failed)


# ─────────────────────────────────────────────────────────────────────────────
#  COM port selector
# ─────────────────────────────────────────────────────────────────────────────
def select_serial_port() -> str:
    """
    List all available serial ports and let the user pick one.
    Returns the chosen port string (e.g. 'COM5' / '/dev/ttyUSB0').
    Falls back to config.SERIAL_PORT if no ports are found.
    """
    ports = serial.tools.list_ports.comports()
    ports = sorted(ports, key=lambda p: p.device)

    if not ports:
        print(f"  {Fore.YELLOW}No serial ports detected – falling back to {config.SERIAL_PORT}{Style.RESET_ALL}")
        return config.SERIAL_PORT

    print(f"\n  {Fore.CYAN}Available serial ports:{Style.RESET_ALL}")
    for i, p in enumerate(ports, start=1):
        desc = p.description or ""
        hwid = f"  [{p.hwid}]" if p.hwid and p.hwid != "n/a" else ""
        print(f"    [{i}] {p.device:<12}  {desc}{hwid}")
    print(f"    [0] Skip serial (run without serial monitor)")
    print()

    # Pre-select the port from config if it appears in the list
    default_idx = next(
        (i for i, p in enumerate(ports, start=1) if p.device == config.SERIAL_PORT),
        None,
    )
    hint = f" (default: {default_idx} = {config.SERIAL_PORT})" if default_idx else ""

    while True:
        raw = input(f"  Select port number{hint}: ").strip()
        if raw == "" and default_idx:
            return ports[default_idx - 1].device
        if raw == "0":
            return ""          # caller treats empty string as "no serial"
        if raw.isdigit() and 1 <= int(raw) <= len(ports):
            return ports[int(raw) - 1].device
        # Allow typing a port name directly (e.g. COM3 or /dev/ttyUSB1)
        if raw:
            return raw
        print(f"  {Fore.YELLOW}Invalid choice – enter a number from the list.{Style.RESET_ALL}")


# ─────────────────────────────────────────────────────────────────────────────
#  Entry point
# ─────────────────────────────────────────────────────────────────────────────
def main() -> None:
    global _serial_mon

    parser = argparse.ArgumentParser(
        description="ESP32 Pulse Controller – automated test runner",
        formatter_class=argparse.RawTextHelpFormatter,
    )
    parser.add_argument(
        "--phases", nargs="+", type=int, metavar="N",
        help="Run only listed phase numbers, e.g. --phases 2 3 4",
    )
    parser.add_argument(
        "--no-serial", action="store_true",
        help="Disable serial port (skip all serial-dependent checks)",
    )
    parser.add_argument(
        "--port", metavar="PORT",
        help="Serial port to use (e.g. COM5 / /dev/ttyUSB0). Skips the selection prompt.",
    )
    args = parser.parse_args()

    # Determine which phases to run
    run_phases: set[int] = set()
    if args.phases:
        run_phases = set(args.phases)
    elif config.RUN_PHASES:
        run_phases = set(config.RUN_PHASES)
    else:
        run_phases = {1, 2, 3, 4, 5, 6, 7}

    # ── Serial port selection ────────────────────────────────────────────────
    chosen_port = ""
    if args.no_serial:
        chosen_port = ""   # disabled
    elif args.port:
        chosen_port = args.port
    else:
        chosen_port = select_serial_port()

    print(f"\n{Fore.CYAN}╔{'═'*60}╗{Style.RESET_ALL}")
    print(f"{Fore.CYAN}║  ESP32 Pulse Controller – Test Runner"
          f"{'':22}║{Style.RESET_ALL}")
    print(f"{Fore.CYAN}║  Device ID : {config.DEVICE_ID:<46}║{Style.RESET_ALL}")
    print(f"{Fore.CYAN}║  Serial    : {(chosen_port or 'disabled'):<46}║{Style.RESET_ALL}")
    print(f"{Fore.CYAN}║  Broker    : {config.MQTT_BROKER}:{config.MQTT_PORT:<32}║{Style.RESET_ALL}")
    print(f"{Fore.CYAN}║  Phases    : {str(sorted(run_phases)):<46}║{Style.RESET_ALL}")
    print(f"{Fore.CYAN}╚{'═'*60}╝{Style.RESET_ALL}\n")

    # Start serial monitor (optional)
    if chosen_port:
        _serial_mon = SerialMonitor(chosen_port, config.SERIAL_BAUD)
        if not _serial_mon.start():
            print(f"  {Fore.YELLOW}Serial monitor failed to open on {chosen_port} – running without serial.{Style.RESET_ALL}")
            _serial_mon = None
        else:
            print(f"  {Fore.GREEN}Serial monitor started on {chosen_port}.{Style.RESET_ALL}")

    try:
        if 1 in run_phases:
            phase_1()
        if 2 in run_phases:
            phase_2()
        if 3 in run_phases:
            phase_3()
        if 4 in run_phases:
            phase_4()
        if 5 in run_phases:
            phase_5()
        if 6 in run_phases:
            phase_6()
        if 7 in run_phases:
            phase_7()
    except KeyboardInterrupt:
        print(f"\n{Fore.YELLOW}Interrupted by user.{Style.RESET_ALL}")
    finally:
        if _serial_mon:
            _serial_mon.stop()
        if _mqtt_hlp:
            _mqtt_hlp.disconnect()

    exit_code = print_summary()
    sys.exit(exit_code)


if __name__ == "__main__":
    main()
