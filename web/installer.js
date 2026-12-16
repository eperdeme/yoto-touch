const byId = (id) => document.getElementById(id);
const enc = new TextEncoder();
const dec = new TextDecoder();

const SERIAL_OPTIONS = { baudRate: 115200, bufferSize: 8192 };

let port = null;
let reader = null;
let writer = null;
let reading = false;
let lineWaiter = null;

function appendLog(msg) {
  const box = byId('serial-log');
  if (!box) return;
  const stamp = new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', second: '2-digit' });
  box.textContent += `${box.textContent ? '\n' : ''}[${stamp}] ${msg}`;
  box.scrollTop = box.scrollHeight;
}

function setCfgStatus(kind, msg) {
  const el = byId('cfg-status');
  if (!el) return;
  el.hidden = false;
  el.className = `status-box ${kind}`;
  el.textContent = msg;
}

function toBase64Utf8(str) {
  const bytes = enc.encode(str);
  let bin = '';
  for (let i = 0; i < bytes.length; i++) {
    bin += String.fromCharCode(bytes[i]);
  }
  return btoa(bin);
}

function setControlsEnabled(enabled) {
  byId('save-btn').disabled = !enabled;
  byId('reboot-btn').disabled = !enabled;
  byId('clear-btn').disabled = !enabled;
  byId('connect-btn').hidden = enabled;
  byId('disconnect-btn').hidden = !enabled;
  const pill = byId('conn-state');
  pill.textContent = enabled ? 'Connected' : 'Not connected';
  pill.className = enabled ? 'conn-pill connected' : 'conn-pill';
}

async function initManifestInfo() {
  const verEl = byId('fw-version');
  const infoEl = byId('manifest-info');
  try {
    const manifestAttr = byId('flash-button').getAttribute('manifest') || 'manifest.json';
    const resp = await fetch(manifestAttr, { cache: 'no-cache' });
    if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
    const manifest = await resp.json();
    const version = manifest.version || 'dev';
    const parts = manifest.builds?.[0]?.parts?.length || 0;
    const chip = manifest.builds?.[0]?.chipFamily || 'ESP32-P4';
    verEl.textContent = `Firmware v${version}`;
    infoEl.textContent = `${chip} · ${parts} flash segments (NVS preserved)`;
  } catch (err) {
    verEl.textContent = 'Firmware: build pending';
    infoEl.textContent = `Could not load manifest (${err.message})`;
  }
}

function checkWebSerialSupport() {
  const supported = 'serial' in navigator;
  const pill = byId('serial-support-pill');
  const banner = byId('unsupported-banner');
  if (supported) {
    pill.textContent = 'Web Serial ready';
    pill.className = 'pill pill-green';
    banner.hidden = true;
  } else {
    pill.textContent = 'Web Serial unavailable';
    pill.className = 'pill pill-warn';
    banner.hidden = false;
    byId('connect-btn').disabled = true;
  }
}

async function disconnectSerial(quiet = false) {
  reading = false;
  if (lineWaiter) {
    const reject = lineWaiter.reject;
    lineWaiter = null;
    reject(new Error('Serial port disconnected'));
  }
  try {
    if (reader) {
      await reader.cancel().catch(() => {});
      reader.releaseLock();
    }
  } catch (_) {}
  try {
    if (writer) writer.releaseLock();
  } catch (_) {}
  try {
    if (port) await port.close().catch(() => {});
  } catch (_) {}
  reader = null;
  writer = null;
  port = null;
  setControlsEnabled(false);
  if (!quiet) {
    byId('board-summary').textContent = 'Disconnected.';
    appendLog('Disconnected from board.');
  }
}

async function readLoop() {
  let carry = '';
  try {
    while (reading && reader) {
      const { value, done } = await reader.read();
      if (done) break;
      if (!value) continue;
      carry += dec.decode(value, { stream: true });
      const lines = carry.split(/\r?\n/);
      carry = lines.pop() ?? '';
      for (const raw of lines) {
        const line = raw.trim();
        if (!line) continue;
        appendLog(line);
        if (lineWaiter && (line.startsWith('YOTO OK') || line.startsWith('YOTO ERR'))) {
          const resolve = lineWaiter.resolve;
          lineWaiter = null;
          resolve(line);
        }
      }
    }
  } catch (err) {
    if (reading) appendLog(`Serial read error: ${err.message}`);
  } finally {
    if (reading) {
      await disconnectSerial(true);
    }
  }
}

async function sendCommand(cmd, timeoutMs = 4000) {
  if (!writer || !reading) throw new Error('Board is not connected');
  if (lineWaiter) throw new Error('Another command is already in flight');

  const replyPromise = new Promise((resolve, reject) => {
    const timer = setTimeout(() => {
      if (lineWaiter) {
        lineWaiter = null;
        reject(new Error(`Timed out waiting for reply to ${cmd.split(' ')[1] || cmd}`));
      }
    }, timeoutMs);
    lineWaiter = {
      resolve: (line) => { clearTimeout(timer); resolve(line); },
      reject:  (err)  => { clearTimeout(timer); reject(err); },
    };
  });

  await writer.write(enc.encode(`${cmd}\n`));
  const reply = await replyPromise;
  if (reply.startsWith('YOTO ERR')) {
    throw new Error(reply.replace(/^YOTO ERR\s*/, '') || 'device rejected command');
  }
  return reply;
}

function parseKv(reply) {
  const out = {};
  for (const tok of reply.split(/\s+/)) {
    const eq = tok.indexOf('=');
    if (eq > 0) out[tok.slice(0, eq)] = tok.slice(eq + 1);
  }
  return out;
}

async function pingBoard() {
  const reply = await sendCommand('YOTO PING', 3500);
  const kv = parseKv(reply);
  const summary = `v${kv.fw || '?'} · Wi-Fi: ${kv.wifi === '1' ? `connected (${kv.ip || '-'})` : (kv.has_wifi === '1' ? 'configured' : 'not set')} · Client ID: ${kv.has_client === '1' ? 'configured' : 'not set'}`;
  byId('board-summary').textContent = summary;
  const pill = byId('conn-state');
  pill.textContent = `Connected · v${kv.fw || '?'}`;
  if (kv.ssid && kv.ssid !== '-' && !byId('wifi-ssid').value) {
    byId('wifi-ssid').value = kv.ssid;
  }
  return kv;
}

async function connectBoard() {
  await disconnectSerial(true);
  try {
    port = await navigator.serial.requestPort();
    await port.open(SERIAL_OPTIONS);
    reader = port.readable.getReader();
    writer = port.writable.getWriter();
    reading = true;
    readLoop();
    setControlsEnabled(true);
    byId('board-summary').textContent = 'Connected — probing firmware...';
    appendLog('Serial port opened at 115200 baud.');

    try {
      await pingBoard();
      setCfgStatus('ok', 'Board connected and ready for configuration.');
    } catch (err) {
      byId('board-summary').textContent = 'Connected, but no YOTO PING reply yet (make sure board is booted, not in download mode).';
      setCfgStatus('err', `Connected to port, but firmware probe failed: ${err.message}`);
    }
  } catch (err) {
    await disconnectSerial(true);
    if (err.name !== 'NotFoundError') {
      setCfgStatus('err', `Could not open serial port: ${err.message}`);
      appendLog(`Open failed: ${err.message}`);
    }
  }
}

async function handleSave(e) {
  e.preventDefault();
  const ssid = byId('wifi-ssid').value.trim();
  const pass = byId('wifi-pass').value;
  const clientId = byId('client-id').value.trim();

  if (!ssid) {
    setCfgStatus('err', 'Please enter a Wi-Fi SSID.');
    return;
  }
  if (!clientId) {
    setCfgStatus('err', 'Please enter your Yoto Client ID.');
    return;
  }

  byId('save-btn').disabled = true;
  try {
    const ssidB64 = toBase64Utf8(ssid);
    const passB64 = pass.length > 0 ? toBase64Utf8(pass) : '-';
    await sendCommand(`YOTO SET WIFI ${ssidB64} ${passB64}`);
    await sendCommand(`YOTO SET CLIENT ${clientId}`);
    setCfgStatus('ok', 'Saved Wi-Fi & Client ID to NVS! Rebooting board...');
    await sendCommand('YOTO REBOOT', 2000).catch(() => {});
    setTimeout(() => { disconnectSerial(true); }, 300);
  } catch (err) {
    setCfgStatus('err', `Failed to save config: ${err.message}`);
    byId('save-btn').disabled = false;
  }
}

async function handleReboot() {
  try {
    setCfgStatus('ok', 'Rebooting board...');
    await sendCommand('YOTO REBOOT', 2000).catch(() => {});
    setTimeout(() => { disconnectSerial(true); }, 300);
  } catch (err) {
    setCfgStatus('err', `Reboot failed: ${err.message}`);
  }
}

async function handleClearConfig() {
  try {
    await sendCommand('YOTO CLEAR CONFIG');
    setCfgStatus('ok', 'Cleared saved Wi-Fi & Client ID from NVS.');
    await pingBoard().catch(() => {});
  } catch (err) {
    setCfgStatus('err', `Clear failed: ${err.message}`);
  }
}

byId('connect-btn').addEventListener('click', connectBoard);
byId('disconnect-btn').addEventListener('click', () => disconnectSerial(false));
byId('cfg-form').addEventListener('submit', handleSave);
byId('reboot-btn').addEventListener('click', handleReboot);
byId('clear-btn').addEventListener('click', handleClearConfig);
byId('toggle-pw').addEventListener('click', () => {
  const input = byId('wifi-pass');
  const btn = byId('toggle-pw');
  const show = input.type === 'password';
  input.type = show ? 'text' : 'password';
  btn.textContent = show ? 'Hide' : 'Show';
});
byId('clear-log-btn').addEventListener('click', (e) => {
  e.preventDefault();
  byId('serial-log').textContent = '';
});

if ('serial' in navigator) {
  navigator.serial.addEventListener('disconnect', (evt) => {
    if (port && evt.target === port) {
      disconnectSerial(false);
    }
  });
}

setControlsEnabled(false);
checkWebSerialSupport();
initManifestInfo();
