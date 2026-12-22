const byId = (id) => document.getElementById(id);
const enc = new TextEncoder();
const dec = new TextDecoder();

const SERIAL_OPTIONS = { baudRate: 115200, bufferSize: 8192 };
const DEFAULT_REPO = 'eperdeme/yoto-touch';

let port = null;
let reader = null;
let writer = null;
let reading = false;
let lineWaiter = null;

let catalogue = { repository: DEFAULT_REPO, editions: [] };
let selectedEditionId = 'stable';
const releaseBodyByTag = new Map();
let lastRawDumpJson = '';
let lastDumpMeta = { id: 'card', source: 'sd' };
let lastBoardFw = '';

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

function decodeBase64ChunksUtf8(chunks) {
  if (!chunks || !chunks.length) return '';
  const arrays = chunks.map((b64) => {
    const bin = atob(b64);
    const bytes = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
    return bytes;
  });
  const totalLen = arrays.reduce((sum, a) => sum + a.length, 0);
  const merged = new Uint8Array(totalLen);
  let off = 0;
  for (const a of arrays) {
    merged.set(a, off);
    off += a.length;
  }
  return dec.decode(merged);
}

function setDiagCardsEnabled(hasCards) {
  byId('diag-card-select').disabled = !hasCards;
  byId('diag-sd-btn').disabled = !hasCards;
  byId('diag-live-btn').disabled = !hasCards;
}

function setControlsEnabled(enabled) {
  byId('save-btn').disabled = !enabled;
  byId('reboot-btn').disabled = !enabled;
  byId('clear-btn').disabled = !enabled;
  byId('diag-load-btn').disabled = !enabled;
  byId('diag-export-btn').disabled = !enabled;
  if (!enabled) {
    setDiagCardsEnabled(false);
  } else {
    const sel = byId('diag-card-select');
    setDiagCardsEnabled(Boolean(sel && sel.value));
  }
  byId('connect-btn').hidden = enabled;
  byId('disconnect-btn').hidden = !enabled;
  const pill = byId('conn-state');
  pill.textContent = enabled ? 'Connected' : 'Not connected';
  pill.className = enabled ? 'conn-pill connected' : 'conn-pill';
}

function appendInlineFormatted(parent, text) {
  const tokenRe = /(\*\*[^*]+\*\*|`[^`]+`)/g;
  let last = 0;
  let match;
  while ((match = tokenRe.exec(text)) !== null) {
    if (match.index > last) {
      parent.append(document.createTextNode(text.slice(last, match.index)));
    }
    const tok = match[0];
    if (tok.startsWith('**')) {
      const strong = document.createElement('strong');
      strong.textContent = tok.slice(2, -2);
      parent.append(strong);
    } else {
      const code = document.createElement('code');
      code.textContent = tok.slice(1, -1);
      parent.append(code);
    }
    last = tokenRe.lastIndex;
  }
  if (last < text.length) {
    parent.append(document.createTextNode(text.slice(last)));
  }
}

function renderMarkdown(container, markdown) {
  container.textContent = '';
  const lines = String(markdown || '').replace(/\r/g, '').split('\n');
  let list = null;

  const flushList = () => {
    if (list) {
      container.append(list);
      list = null;
    }
  };

  for (const rawLine of lines) {
    const line = rawLine.trim();
    if (!line) {
      flushList();
      continue;
    }
    const headingMatch = line.match(/^(#{1,4})\s+(.*)$/);
    if (headingMatch) {
      flushList();
      const level = Math.min(4, Math.max(2, headingMatch[1].length));
      const h = document.createElement(`h${level}`);
      appendInlineFormatted(h, headingMatch[2]);
      container.append(h);
      continue;
    }
    const bulletMatch = line.match(/^(?:[-*]|•)\s+(.*)$/);
    if (bulletMatch) {
      if (!list) list = document.createElement('ul');
      const li = document.createElement('li');
      appendInlineFormatted(li, bulletMatch[1]);
      list.append(li);
      continue;
    }
    flushList();
    const p = document.createElement('p');
    appendInlineFormatted(p, line);
    container.append(p);
  }
  flushList();
}

function formatDate(iso) {
  if (!iso) return '';
  const d = new Date(iso);
  if (Number.isNaN(d.valueOf())) return '';
  return d.toLocaleDateString(undefined, { year: 'numeric', month: 'short', day: 'numeric' });
}

async function fetchJsonNoCache(url, headers = {}) {
  const resp = await fetch(url, { cache: 'no-cache', headers });
  if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
  return resp.json();
}

async function fetchTextNoCache(url) {
  const resp = await fetch(url, { cache: 'no-cache' });
  if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
  return resp.text();
}

function renderChannelCards() {
  const grid = byId('channel-grid');
  if (!grid) return;
  grid.textContent = '';

  for (const ed of catalogue.editions) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `channel-card${ed.id === selectedEditionId ? ' selected' : ''}`;
    btn.setAttribute('role', 'radio');
    btn.setAttribute('aria-checked', ed.id === selectedEditionId ? 'true' : 'false');
    btn.dataset.editionId = ed.id;

    const top = document.createElement('div');
    top.className = 'channel-top';

    const name = document.createElement('span');
    name.className = 'channel-name';
    name.textContent = ed.name;

    const badge = document.createElement('span');
    badge.className = `channel-badge ${ed.id === 'unstable' ? 'channel-badge-unstable' : 'channel-badge-stable'}`;
    badge.textContent = ed.badge || (ed.id === 'unstable' ? 'Preview' : 'Recommended');

    top.append(name, badge);

    const ver = document.createElement('div');
    ver.className = 'channel-ver';
    ver.textContent = ed.id === 'unstable'
      ? `v${ed.version}`
      : `v${ed.version}${ed.released ? ' (GitHub Release)' : ' (current main)'}`;

    const desc = document.createElement('div');
    desc.className = 'channel-desc';
    desc.textContent = ed.description || '';

    btn.append(top, ver, desc);
    btn.addEventListener('click', () => selectEdition(ed.id));
    grid.append(btn);
  }
}

async function updateSelectedChangelog(ed) {
  const box = byId('selected-changelog');
  const titleEl = byId('selected-changelog-title');
  const linkEl = byId('selected-changelog-link');
  const bodyEl = byId('selected-changelog-body');
  if (!box || !titleEl || !linkEl || !bodyEl) return;

  if (!ed) {
    box.hidden = true;
    return;
  }

  box.hidden = false;
  if (ed.id === 'unstable') {
    const ahead = Number(ed.commitsAhead || 0);
    titleEl.textContent = ahead > 0
      ? `Unstable changes since ${catalogue.editions.find((x) => x.id === 'stable')?.tag || 'Stable'} (${ahead})`
      : `Unstable (${ed.commit || 'main'}) — Latest build`;
    linkEl.textContent = ed.commit ? `Commit ${ed.commit}` : 'View commits on GitHub';
    linkEl.href = ed.commitUrl || `https://github.com/${catalogue.repository}/commits/main`;

    const lines = [];
    if (Array.isArray(ed.changes) && ed.changes.length > 0) {
      lines.push(...ed.changes.map((c) => `- ${c}`));
    } else if (ed.commitSubject) {
      lines.push(`- **${ed.commit || 'HEAD'}:** ${ed.commitSubject}`);
      lines.push('', 'Matches the latest release on `main` right now — future unreleased commits on `main` will automatically appear here for testing.');
    } else {
      lines.push('No unreleased commits queued yet.');
    }
    renderMarkdown(bodyEl, lines.join('\n'));
    return;
  }

  const tag = ed.tag || `v${ed.version}`;
  titleEl.textContent = `What's new in ${tag}`;
  linkEl.textContent = ed.released ? `GitHub Release ${tag}` : 'GitHub Releases';
  linkEl.href = ed.releaseUrl || `https://github.com/${catalogue.repository}/releases`;

  let md = releaseBodyByTag.get(tag) || '';
  if (!md && ed.notesPath) {
    try {
      md = await fetchTextNoCache(ed.notesPath);
    } catch (_) {}
  }
  if (!md) {
    md = ed.description || 'See GitHub Releases for full details.';
  }
  renderMarkdown(bodyEl, md);
}

async function selectEdition(id) {
  const ed = catalogue.editions.find((x) => x.id === id) || catalogue.editions[0];
  if (!ed) return;
  selectedEditionId = ed.id;

  const flashBtn = byId('flash-button');
  const activateBtn = byId('flash-activate');
  const infoEl = byId('manifest-info');
  const fwEl = byId('fw-version');

  if (flashBtn) flashBtn.setAttribute('manifest', ed.manifest);
  if (activateBtn) {
    activateBtn.textContent = ed.id === 'unstable'
      ? `Install Unstable (${ed.commit || ed.version})`
      : `Install Stable v${ed.version}`;
  }
  if (fwEl) {
    const stable = catalogue.editions.find((x) => x.id === 'stable') || ed;
    fwEl.textContent = `Stable v${stable.version}`;
  }

  try {
    const m = await fetchJsonNoCache(ed.manifest);
    const parts = m.builds?.[0]?.parts?.length || 0;
    const chip = m.builds?.[0]?.chipFamily || 'ESP32-P4';
    const pub = formatDate(ed.publishedAt || ed.commitDate);
    infoEl.textContent = `${chip} · ${parts} flash segments (NVS preserved)${pub ? ` · ${pub}` : ''}`;
  } catch (err) {
    infoEl.textContent = `ESP32-P4 · 4 flash segments (NVS preserved)`;
  }

  renderChannelCards();
  await updateSelectedChangelog(ed);
}

function renderReleaseHistory(items, sourceNote = '') {
  const host = byId('release-list');
  if (!host) return;
  host.textContent = '';

  if (sourceNote) {
    const note = document.createElement('p');
    note.className = 'hint';
    note.textContent = sourceNote;
    host.append(note);
  }

  if (!items.length) {
    const empty = document.createElement('p');
    empty.className = 'muted';
    empty.textContent = 'No releases published yet.';
    host.append(empty);
    return;
  }

  for (let i = 0; i < items.length; i++) {
    const rel = items[i];
    const card = document.createElement('article');
    card.className = 'release-item';

    const head = document.createElement('div');
    head.className = 'release-head';

    const titleWrap = document.createElement('div');
    titleWrap.className = 'release-title-wrap';

    const title = document.createElement('span');
    title.className = 'release-title';
    title.textContent = rel.title || rel.tag;
    titleWrap.append(title);

    if (i === 0 && !rel.prerelease) {
      const b = document.createElement('span');
      b.className = 'channel-badge channel-badge-stable';
      b.textContent = 'Latest Stable';
      titleWrap.append(b);
    } else if (rel.prerelease) {
      const b = document.createElement('span');
      b.className = 'channel-badge channel-badge-unstable';
      b.textContent = 'Pre-release';
      titleWrap.append(b);
    }

    const meta = document.createElement('div');
    meta.className = 'release-meta';
    const dStr = formatDate(rel.publishedAt);
    if (rel.url) {
      const a = document.createElement('a');
      a.href = rel.url;
      a.target = '_blank';
      a.rel = 'noreferrer';
      a.textContent = dStr ? `${dStr} · View on GitHub` : 'View on GitHub';
      meta.append(a);
    } else if (dStr) {
      meta.textContent = dStr;
    }

    head.append(titleWrap, meta);

    const body = document.createElement('div');
    body.className = 'md-body';
    renderMarkdown(body, rel.body || 'No changelog provided.');

    card.append(head, body);
    host.append(card);
  }
}

async function loadReleaseHistory() {
  const repo = catalogue.repository || DEFAULT_REPO;
  const [owner, name] = repo.split('/');
  const pill = byId('releases-pill');
  if (pill) pill.href = `https://github.com/${repo}/releases`;

  try {
    const api = `https://api.github.com/repos/${encodeURIComponent(owner)}/${encodeURIComponent(name)}/releases?per_page=10`;
    const apiReleases = await fetchJsonNoCache(api, { Accept: 'application/vnd.github+json' });
    const items = apiReleases
      .filter((r) => !r.draft)
      .map((r) => {
        const body = (r.body || '').trim();
        if (r.tag_name && body) releaseBodyByTag.set(r.tag_name, body);
        return {
          tag: r.tag_name,
          title: r.name || `yoto-touch ${r.tag_name}`,
          publishedAt: r.published_at,
          prerelease: Boolean(r.prerelease),
          url: r.html_url,
          body: body || 'No changelog provided for this release.',
        };
      });

    if (items.length > 0) {
      if (pill) pill.textContent = `Releases (${items[0].tag} latest)`;
      renderReleaseHistory(items);
      const selected = catalogue.editions.find((e) => e.id === selectedEditionId);
      if (selected && selected.id === 'stable') {
        await updateSelectedChangelog(selected);
      }
      return;
    }
  } catch (_) {
    // Fall back to bundled release notes if GitHub API is offline or rate-limited.
  }

  try {
    const index = await fetchJsonNoCache('release-notes/index.json');
    const items = await Promise.all(
      index.map(async (entry) => {
        let body = '';
        try { body = (await fetchTextNoCache(entry.path)).trim(); } catch (_) {}
        if (entry.tag && body) releaseBodyByTag.set(entry.tag, body);
        return {
          tag: entry.tag,
          title: `yoto-touch ${entry.tag}`,
          publishedAt: '',
          prerelease: false,
          url: `https://github.com/${repo}/releases/tag/${encodeURIComponent(entry.tag)}`,
          body: body || 'See GitHub Releases for details.',
        };
      }),
    );
    renderReleaseHistory(items, 'Showing bundled changelogs (GitHub Releases API unavailable).');
  } catch (err) {
    renderReleaseHistory([], `Could not load release history (${err.message}).`);
  }
}

async function initFirmwareCatalogue() {
  const verEl = byId('fw-version');
  const infoEl = byId('manifest-info');
  try {
    catalogue = await fetchJsonNoCache('editions.json');
  } catch (_) {
    try {
      const manifestAttr = byId('flash-button').getAttribute('manifest') || 'manifest.json';
      const manifest = await fetchJsonNoCache(manifestAttr);
      const v = manifest.version || 'dev';
      catalogue = {
        repository: DEFAULT_REPO,
        editions: [{
          id: 'stable',
          name: 'Stable',
          badge: 'Current',
          version: v,
          tag: `v${v}`,
          released: false,
          manifest: manifestAttr,
          releaseUrl: `https://github.com/${DEFAULT_REPO}/releases`,
          notesPath: `release-notes/v${v}.md`,
          description: 'Current firmware build hosted on GitHub Pages.',
        }],
      };
    } catch (err) {
      if (verEl) verEl.textContent = 'Firmware: build pending';
      if (infoEl) infoEl.textContent = `Could not load manifest (${err.message})`;
      return;
    }
  }

  await selectEdition('stable');
  await loadReleaseHistory();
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
        if (line.startsWith('YOTO CHUNK ')) {
          if (lineWaiter) lineWaiter.chunks.push(line.slice(11));
          continue;
        }
        appendLog(line);
        if (lineWaiter && (line.startsWith('YOTO OK') || line.startsWith('YOTO ERR'))) {
          const { resolve, chunks } = lineWaiter;
          lineWaiter = null;
          let data = '';
          try {
            data = decodeBase64ChunksUtf8(chunks);
          } catch (err) {
            appendLog(`Chunk decode warning: ${err.message}`);
          }
          resolve({ reply: line, data });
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

async function sendCommandWithData(cmd, timeoutMs = 4000) {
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
      chunks: [],
      resolve: (res) => { clearTimeout(timer); resolve(res); },
      reject:  (err) => { clearTimeout(timer); reject(err); },
    };
  });

  await writer.write(enc.encode(`${cmd}\n`));
  const res = await replyPromise;
  if (res.reply.startsWith('YOTO ERR')) {
    throw new Error(res.reply.replace(/^YOTO ERR\s*/, '') || 'device rejected command');
  }
  return res;
}

async function sendCommand(cmd, timeoutMs = 4000) {
  const res = await sendCommandWithData(cmd, timeoutMs);
  return res.reply;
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
  lastBoardFw = kv.fw || '';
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

function redactJsonValue(val) {
  const sensitiveKeys = new Set(['userid', 'familyid', 'accountid', 'createdby', 'ownerid', 'email']);
  if (Array.isArray(val)) return val.map(redactJsonValue);
  if (val && typeof val === 'object') {
    const out = {};
    for (const [k, v] of Object.entries(val)) {
      if (sensitiveKeys.has(k.toLowerCase()) && typeof v === 'string' && v.length > 0) {
        out[k] = '<redacted>';
      } else {
        out[k] = redactJsonValue(v);
      }
    }
    return out;
  }
  if (typeof val === 'string') {
    if (val.startsWith('auth0|')) return '<redacted-auth0>';
    if (/^[^@\s]+@[^@\s]+\.[^@\s]+$/.test(val)) return '<redacted-email>';
  }
  return val;
}

function getFormattedDumpJson() {
  if (!lastRawDumpJson) return '';
  const shouldRedact = Boolean(byId('diag-redact')?.checked);
  try {
    let parsed = JSON.parse(lastRawDumpJson);
    if (shouldRedact) parsed = redactJsonValue(parsed);
    return JSON.stringify(parsed, null, 2);
  } catch (_) {
    return lastRawDumpJson;
  }
}

function refreshDumpPreview() {
  const box = byId('diag-json');
  const hasDump = Boolean(lastRawDumpJson);
  byId('diag-copy-btn').disabled = !hasDump;
  byId('diag-dl-btn').disabled = !hasDump;
  if (box && hasDump) {
    box.textContent = getFormattedDumpJson();
  }
}

async function handleDiagLoad() {
  const loadBtn = byId('diag-load-btn');
  const sysEl = byId('diag-sysinfo');
  const sel = byId('diag-card-select');
  loadBtn.disabled = true;
  try {
    const sysReply = await sendCommand('YOTO SYSINFO', 4000);
    const kv = parseKv(sysReply);
    const intKb = kv.internal ? Math.round(Number(kv.internal) / 1024) : '?';
    const psMb = kv.psram ? (Number(kv.psram) / 1048576).toFixed(1) : '?';
    sysEl.hidden = false;
    sysEl.textContent = `fw=v${kv.fw || '?'} · cards=${kv.cards || '0'} · psramCovers=${kv.covers || '0'} · freeInt=${intKb}KB · freePsram=${psMb}MB · SD=${kv.sd_free_mb || '?'}/${kv.sd_total_mb || '?'}MB · rssi=${kv.rssi || '0'} · bl=${kv.bl || '?'}% · player=${kv.dev || '-'}`;

    const listRes = await sendCommandWithData('YOTO LIST 50', 10000);
    const cards = listRes.data ? JSON.parse(listRes.data) : [];
    sel.textContent = '';
    if (!cards.length) {
      const opt = document.createElement('option');
      opt.value = '';
      opt.textContent = 'No cards loaded on device yet';
      sel.append(opt);
      setDiagCardsEnabled(false);
    } else {
      for (const c of cards) {
        const opt = document.createElement('option');
        opt.value = c.id;
        opt.textContent = `${c.title || c.id} (${c.id}${c.shareType ? `, ${c.shareType}` : ''})`;
        sel.append(opt);
      }
      setDiagCardsEnabled(true);
    }
    setCfgStatus('ok', `Loaded ${cards.length} cards from device.`);
  } catch (err) {
    setCfgStatus('err', `Diagnostics load failed: ${err.message}`);
  } finally {
    loadBtn.disabled = !writer;
  }
}

async function handleDiagDump(source) {
  const cardId = byId('diag-card-select')?.value;
  if (!cardId) return;
  setDiagCardsEnabled(false);
  byId('diag-json').textContent = `Fetching ${source} JSON for ${cardId}...`;
  try {
    const cmd = source === 'live' ? `YOTO DUMP LIVE ${cardId}` : `YOTO DUMP SD ${cardId}`;
    const res = await sendCommandWithData(cmd, source === 'live' ? 15000 : 8000);
    lastRawDumpJson = res.data || '';
    lastDumpMeta = { id: cardId, source };
    refreshDumpPreview();
    setCfgStatus('ok', `Fetched ${lastRawDumpJson.length} bytes (${source}) for ${cardId}.`);
  } catch (err) {
    byId('diag-json').textContent = `Failed (${source}): ${err.message}`;
    setCfgStatus('err', `Dump failed: ${err.message}`);
  } finally {
    setDiagCardsEnabled(Boolean(writer && byId('diag-card-select')?.value));
  }
}

async function handleDiagExportLibrary() {
  const btn = byId('diag-export-btn');
  const includeContent = Boolean(byId('diag-export-content')?.checked);
  const box = byId('diag-json');
  btn.disabled = true;
  setDiagCardsEnabled(false);
  try {
    box.textContent = 'Fetching full /card/family/library JSON from device (may take a minute for large libraries)...';
    const libRes = await sendCommandWithData('YOTO DUMP LIBRARY', 180000);
    if (!libRes.data) throw new Error('device returned an empty library');
    const out = {
      exportedAt: new Date().toISOString(),
      firmware: lastBoardFw,
      library: JSON.parse(libRes.data),
    };

    if (includeContent) {
      const listRes = await sendCommandWithData('YOTO LIST 1000', 30000);
      const cards = listRes.data ? JSON.parse(listRes.data) : [];
      out.content = {};
      out.contentErrors = {};
      for (let i = 0; i < cards.length; i++) {
        const id = cards[i].id;
        box.textContent = `Fetching live /content/ ${i + 1}/${cards.length}: ${cards[i].title || id}`;
        try {
          const res = await sendCommandWithData(`YOTO DUMP LIVE ${id}`, 20000);
          out.content[id] = res.data ? JSON.parse(res.data) : null;
        } catch (err) {
          out.contentErrors[id] = err.message;
        }
        // Be gentle with the Yoto API between per-card requests.
        await new Promise((r) => setTimeout(r, 400));
      }
    }

    lastRawDumpJson = JSON.stringify(out);
    lastDumpMeta = { id: 'library', source: includeContent ? 'full-export' : 'export' };
    refreshDumpPreview();
    const nCards = Array.isArray(out.library?.cards) ? out.library.cards.length : '?';
    const nContent = out.content ? Object.keys(out.content).length : 0;
    setCfgStatus('ok', `Exported library (${nCards} cards, ${libRes.data.length} bytes)` +
      (includeContent ? ` + ${nContent} /content/ blobs` : '') + '. Use Download .json to save.');
  } catch (err) {
    box.textContent = `Library export failed: ${err.message}`;
    setCfgStatus('err', `Library export failed: ${err.message}`);
  } finally {
    btn.disabled = !writer;
    setDiagCardsEnabled(Boolean(writer && byId('diag-card-select')?.value));
  }
}

byId('connect-btn').addEventListener('click', connectBoard);
byId('disconnect-btn').addEventListener('click', () => disconnectSerial(false));
byId('cfg-form').addEventListener('submit', handleSave);
byId('reboot-btn').addEventListener('click', handleReboot);
byId('clear-btn').addEventListener('click', handleClearConfig);
byId('diag-load-btn').addEventListener('click', handleDiagLoad);
byId('diag-export-btn').addEventListener('click', handleDiagExportLibrary);
byId('diag-sd-btn').addEventListener('click', () => handleDiagDump('sd'));
byId('diag-live-btn').addEventListener('click', () => handleDiagDump('live'));
byId('diag-redact').addEventListener('change', refreshDumpPreview);
byId('diag-copy-btn').addEventListener('click', async () => {
  const txt = getFormattedDumpJson();
  if (!txt) return;
  try {
    await navigator.clipboard.writeText(txt);
    setCfgStatus('ok', 'Copied formatted JSON to clipboard.');
  } catch (err) {
    setCfgStatus('err', `Clipboard copy failed: ${err.message}`);
  }
});
byId('diag-dl-btn').addEventListener('click', () => {
  const txt = getFormattedDumpJson();
  if (!txt) return;
  const blob = new Blob([txt + '\n'], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = `yoto-${lastDumpMeta.id}-${lastDumpMeta.source}.json`;
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
});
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
initFirmwareCatalogue();
