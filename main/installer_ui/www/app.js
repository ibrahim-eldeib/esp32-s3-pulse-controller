/* app.js – Pulse Controller Installer Wizard */
'use strict';

const OUTPUT_LABELS = ['PhotoMOS (NO)', 'Relay (NO)', 'Relay (NC)', 'Open-Collector'];

const App = (() => {
  /* ── Tab navigation ─────────────────────────────────────────────── */
  function initTabs() {
    document.querySelectorAll('.tab-btn').forEach(btn => {
      btn.addEventListener('click', () => {
        document.querySelectorAll('.tab-btn').forEach(b => b.classList.remove('active'));
        document.querySelectorAll('.tab-panel').forEach(p => p.classList.remove('active'));
        btn.classList.add('active');
        document.getElementById('tab-' + btn.dataset.tab).classList.add('active');
      });
    });
  }

  /* ── Toast ──────────────────────────────────────────────────────── */
  let toastTimer;
  function toast(msg, type = 'info') {
    const el = document.getElementById('toast');
    el.textContent = msg;
    el.className = 'toast toast-' + type + ' visible';
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => el.classList.remove('visible'), 3000);
  }

  /* ── Generic fetch helpers ──────────────────────────────────────── */
  async function api(path, method = 'GET', body = null) {
    const opts = { method, headers: {} };
    if (body) {
      opts.headers['Content-Type'] = 'application/json';
      opts.body = JSON.stringify(body);
    }
    const res = await fetch(path, opts);
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    return res.json();
  }

  /* ── Status ─────────────────────────────────────────────────────── */
  async function loadStatus() {
    try {
      const s = await api('/api/status');
      document.getElementById('st-fw').textContent      = s.fw_version || '—';
      document.getElementById('st-state').textContent   = s.state || '—';
      document.getElementById('st-wifi').textContent    = s.wifi_connected ? '✅ Connected' : '❌ Disconnected';
      document.getElementById('st-ip').textContent      = s.ip || '—';
      document.getElementById('st-rssi').textContent    = s.rssi + ' dBm';
      document.getElementById('st-uptime').textContent  = formatUptime(s.uptime_sec);
      document.getElementById('st-heap').textContent    = formatBytes(s.free_heap);
      document.getElementById('st-lastcmd').textContent = s.last_cmd_id || '—';
      document.getElementById('st-logs').textContent    = s.log_entries;
      document.getElementById('st-part').textContent    = s.running_part || '—';
      document.getElementById('footer-fw').textContent  = 'v' + (s.fw_version || '—');

      const badge = document.getElementById('status-badge');
      badge.textContent = s.wifi_connected ? 'Online' : 'Offline';
      badge.className   = 'badge ' + (s.wifi_connected ? 'badge-online' : 'badge-offline');
    } catch (e) {
      toast('Status fetch failed: ' + e.message, 'error');
    }
  }

  /* ── Device config ──────────────────────────────────────────────── */
  async function loadDeviceConfig() {
    try {
      const c = await api('/api/config/device');
      document.getElementById('d-device_id').value          = c.device_id || '';
      document.getElementById('d-location_name').value      = c.location_name || '';
      document.getElementById('d-box_number').value         = c.box_number || '';
      document.getElementById('d-wifi_ssid').value          = c.wifi_ssid || '';
      document.getElementById('d-mqtt_uri').value           = c.mqtt_uri || '';
      document.getElementById('d-mqtt_username').value      = c.mqtt_username || '';
      document.getElementById('d-heartbeat_interval').value = c.heartbeat_interval || 30;
    } catch (e) {
      toast('Load config failed: ' + e.message, 'error');
    }
  }

  document.addEventListener('DOMContentLoaded', () => {
    document.getElementById('form-device').addEventListener('submit', async (e) => {
      e.preventDefault();
      const body = {
        device_id:          document.getElementById('d-device_id').value,
        location_name:      document.getElementById('d-location_name').value,
        box_number:         document.getElementById('d-box_number').value,
        wifi_ssid:          document.getElementById('d-wifi_ssid').value,
        mqtt_uri:           document.getElementById('d-mqtt_uri').value,
        mqtt_username:      document.getElementById('d-mqtt_username').value,
        heartbeat_interval: parseInt(document.getElementById('d-heartbeat_interval').value),
      };
      const pw = document.getElementById('d-wifi_password').value;
      if (pw) body.wifi_password = pw;
      const mpw = document.getElementById('d-mqtt_password').value;
      if (mpw) body.mqtt_password = mpw;

      try {
        await api('/api/config/device', 'POST', body);
        toast('Device config saved ✓', 'success');
      } catch (e) {
        toast('Save failed: ' + e.message, 'error');
      }
    });
  });

  /* ── Pulse config ───────────────────────────────────────────────── */
  async function loadPulseConfig() {
    try {
      const c = await api('/api/config/pulse');
      document.getElementById('p-output_type').value       = c.output_type;
      document.getElementById('p-pulse_width_ms').value    = c.pulse_width_ms;
      document.getElementById('p-pw-val').textContent      = c.pulse_width_ms;
      document.getElementById('p-pulse_gap_ms').value      = c.pulse_gap_ms;
      document.getElementById('p-pg-val').textContent      = c.pulse_gap_ms;
      document.getElementById('p-max_pulses_per_sec').value = c.max_pulses_per_sec;
      document.getElementById('p-pulses_per_chf').value    = c.pulses_per_chf;
      document.getElementById('p-cents_per_pulse').value   = c.cents_per_pulse;
    } catch (e) {
      toast('Load pulse config failed: ' + e.message, 'error');
    }
  }

  function getPulseFormValues() {
    return {
      output_type:         parseInt(document.getElementById('p-output_type').value),
      pulse_width_ms:      parseInt(document.getElementById('p-pulse_width_ms').value),
      pulse_gap_ms:        parseInt(document.getElementById('p-pulse_gap_ms').value),
      max_pulses_per_sec:  parseInt(document.getElementById('p-max_pulses_per_sec').value),
      pulses_per_chf:      parseInt(document.getElementById('p-pulses_per_chf').value),
      cents_per_pulse:     parseInt(document.getElementById('p-cents_per_pulse').value),
    };
  }

  document.addEventListener('DOMContentLoaded', () => {
    document.getElementById('form-pulse').addEventListener('submit', async (e) => {
      e.preventDefault();
      try {
        await api('/api/config/pulse', 'POST', getPulseFormValues());
        toast('Pulse config saved ✓', 'success');
      } catch (e) {
        toast('Save failed: ' + e.message, 'error');
      }
    });
  });

  /* ── Profiles ───────────────────────────────────────────────────── */
  async function refreshProfiles() {
    for (let i = 0; i < 3; i++) {
      try {
        const p = await api('/api/profile/' + i);
        document.getElementById('pd-' + i).innerHTML =
          `Output: <b>${OUTPUT_LABELS[p.output_type] || p.output_type}</b><br>
           Width: <b>${p.pulse_width_ms}ms</b> | Gap: <b>${p.pulse_gap_ms}ms</b><br>
           Rate: <b>${p.max_pulses_per_sec}/s</b> | Pulses/CHF: <b>${p.pulses_per_chf}</b>`;
      } catch (_) {
        document.getElementById('pd-' + i).textContent = 'Not saved';
      }
    }
  }

  async function loadProfile(slot) {
    try {
      const p = await api('/api/profile/' + slot);
      document.getElementById('p-output_type').value        = p.output_type;
      document.getElementById('p-pulse_width_ms').value     = p.pulse_width_ms;
      document.getElementById('p-pw-val').textContent       = p.pulse_width_ms;
      document.getElementById('p-pulse_gap_ms').value       = p.pulse_gap_ms;
      document.getElementById('p-pg-val').textContent       = p.pulse_gap_ms;
      document.getElementById('p-max_pulses_per_sec').value = p.max_pulses_per_sec;
      document.getElementById('p-pulses_per_chf').value     = p.pulses_per_chf;
      toast(`Profile ${['A','B','C'][slot]} loaded into Pulse Settings ✓`, 'success');
      // Switch to pulse tab
      document.querySelector('[data-tab="pulse"]').click();
    } catch (e) {
      toast('Load profile failed: ' + e.message, 'error');
    }
  }

  async function saveProfile(slot) {
    try {
      await api('/api/profile/' + slot, 'POST', getPulseFormValues());
      toast(`Profile ${['A','B','C'][slot]} saved ✓`, 'success');
      await refreshProfiles();
    } catch (e) {
      toast('Save profile failed: ' + e.message, 'error');
    }
  }

  /* ── Test pulses ────────────────────────────────────────────────── */
  async function testPulse(count) {
    const el = document.getElementById('test-result');
    el.textContent = `Firing ${count} pulse(s)…`;
    el.className   = 'test-result';
    try {
      const r = await api('/api/pulse/test', 'POST', { pulses: count });
      el.textContent = `✅ ${r.pulses} pulse(s) fired`;
      el.classList.add('test-ok');
    } catch (e) {
      el.textContent = '❌ ' + e.message;
      el.classList.add('test-err');
    }
  }

  async function testCHF(chf) {
    // Fetch current pulses_per_chf, then fire that many
    try {
      const cfg = await api('/api/config/pulse');
      const count = chf * (cfg.pulses_per_chf || 1);
      await testPulse(count);
    } catch (e) {
      toast('CHF test failed: ' + e.message, 'error');
    }
  }

  /* ── Logs ───────────────────────────────────────────────────────── */
  let _logsCache = [];

  async function loadLogs() {
    try {
      const logs = await api('/api/logs');
      _logsCache = logs;
      const tbody = document.getElementById('log-tbody');
      tbody.innerHTML = '';
      document.getElementById('log-count').textContent = logs.length + ' entries';
      logs.forEach(e => {
        const tr = document.createElement('tr');
        const ts = e.timestamp_us > 0
          ? new Date(e.timestamp_us / 1000).toISOString()
          : 'monotonic:' + e.timestamp_us;
        tr.innerHTML = `
          <td>${ts}</td>
          <td class="mono">${e.cmd_id || '—'}</td>
          <td>${OUTPUT_LABELS[e.output_type] || e.output_type}</td>
          <td>${e.pulses_requested}</td>
          <td>${e.pulses_executed}</td>
          <td class="${e.success ? 'ok' : 'fail'}">${e.success ? '✅' : '❌'}</td>
          <td>${e.reason || ''}</td>`;
        tbody.appendChild(tr);
      });
    } catch (e) {
      toast('Load logs failed: ' + e.message, 'error');
    }
  }

  function exportLogs() {
    const blob = new Blob([JSON.stringify(_logsCache, null, 2)], { type: 'application/json' });
    const url  = URL.createObjectURL(blob);
    const a    = document.createElement('a');
    a.href     = url;
    a.download = 'pulse_controller_logs.json';
    a.click();
    URL.revokeObjectURL(url);
  }

  async function clearLogs() {
    if (!confirm('Clear all log entries?')) return;
    try {
      await api('/api/logs/clear', 'POST');
      toast('Logs cleared ✓', 'success');
      await loadLogs();
    } catch (e) {
      toast('Clear failed: ' + e.message, 'error');
    }
  }

  /* ── OTA ────────────────────────────────────────────────────────── */
  async function startOTA() {
    const url = document.getElementById('ota-url').value.trim();
    if (!url.startsWith('https://')) {
      toast('URL must start with https://', 'error');
      return;
    }
    if (!confirm(`Start OTA update from:\n${url}\n\nDevice will reboot after download.`)) return;

    const el = document.getElementById('ota-result');
    el.textContent = 'OTA started… device will reboot.';
    el.className   = 'test-result';
    try {
      await api('/api/ota/start', 'POST', { url });
      el.textContent = '✅ OTA triggered – reconnect after reboot';
      el.classList.add('test-ok');
    } catch (e) {
      el.textContent = '❌ ' + e.message;
      el.classList.add('test-err');
    }
  }

  async function reboot() {
    if (!confirm('Reboot the device now?')) return;
    try {
      await api('/api/reboot', 'POST');
      toast('Rebooting…', 'info');
    } catch (_) {
      toast('Rebooting…', 'info');
    }
  }

  /* ── Utilities ──────────────────────────────────────────────────── */
  function formatUptime(sec) {
    const h = Math.floor(sec / 3600);
    const m = Math.floor((sec % 3600) / 60);
    const s = sec % 60;
    return `${h}h ${m}m ${s}s`;
  }

  function formatBytes(b) {
    return b > 1024 ? (b / 1024).toFixed(1) + ' KB' : b + ' B';
  }

  /* ── Init ───────────────────────────────────────────────────────── */
  document.addEventListener('DOMContentLoaded', () => {
    initTabs();
    loadStatus();
    loadDeviceConfig();
    loadPulseConfig();
    refreshProfiles();
    // Auto-refresh status every 10s
    setInterval(loadStatus, 10000);
  });

  return {
    loadStatus, loadDeviceConfig, loadPulseConfig,
    refreshProfiles, loadProfile, saveProfile,
    testPulse, testCHF,
    loadLogs, exportLogs, clearLogs,
    startOTA, reboot,
  };
})();
