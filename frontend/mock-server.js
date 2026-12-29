import express from 'express';
import { mutationPolicy } from './mock-policy.js';
import fs from 'fs';
import path from 'path';
import { getBaseName, isSystemPayload } from './src/utils/helpers.js';
import { slug } from './src/utils/versions.js';

const app = express();
app.use(mutationPolicy);
app.use(express.json());
app.use(express.text({ type: 'text/plain', limit: '1mb' }));
app.use((req, res, next) => {
  if (typeof req.body === 'string') {
    try { req.body = JSON.parse(req.body); }
    catch { return res.status(400).json({ error: 'Invalid JSON' }); }
  }
  next();
});

// Public development fixture files are fetched as ordinary cross-origin GETs
// by the README view; this exception never authorizes API preflights/mutations.
const publicFixture = (req, res, next) => {
  res.set('Access-Control-Allow-Origin', '*'); next();
};
// Serve the locally generated details/ README folder (repo root)
app.use('/details', publicFixture, express.static(path.resolve(process.cwd(), '..', 'details')));
app.use('/test_icons.json', publicFixture, express.static(path.resolve(process.cwd(), '..', 'test_icons.json')));
app.use('/test_repo.json', publicFixture, express.static(path.resolve(process.cwd(), '..', 'test_repo.json')));

// Log all requests to terminal
app.use((req, res, next) => {
  console.log(`[Mock] ${req.method} ${req.url}`);
  next();
});

const PORT = 8081;
const mockRepoUrl = 'http://localhost:8081/test_repo.json';
const mockUsbPath = '/mnt/usb0/pldmgr/linux_loader.elf';
let mockItems = [
  { slot: 'local/goldhen', kind: 'local', filename: 'goldhen_v2.4b17.elf' },
  { slot: 'local/etahen', kind: 'local', filename: 'etaHEN_1.8.elf' },
  { slot: 'repo/kstuff', kind: 'repo', filename: 'kstuff_v1.6.7.elf', id: 'kstuff',
    name: 'kstuff', version: 'v1.6.7', source_url: mockRepoUrl, source_name: 'Official Repository' },
].map(item => ({ ...item, path: `/data/pldmgr/payloads/${item.slot}/${item.filename}` }));
const mockAppearances = new Map();

let logs = [
  "[PLDMGR] Mock Server initialized",
  "[PLDMGR] System ready",
  "[PLDMGR] Found 3 payloads on storage"
];

// Load the new-schema test repository (icons, author, release_notes, details_url)
let remoteRepository = [];
let remoteIcons = {};
try {
  const testRepo = JSON.parse(fs.readFileSync(path.resolve(process.cwd(), '..', 'test_repo.json'), 'utf8'));
  remoteRepository = testRepo.payloads || [];
  remoteIcons = JSON.parse(fs.readFileSync(path.resolve(process.cwd(), "..", "test_icons.json"), "utf8")).icons;
} catch {
  console.log('[Mock] Could not load ../test_repo.json — using built-in payloads');
  remoteRepository = [
    {
      name: "ftpsrv",
      filename: "ftpsrv_v0.19.elf",
      url: "https://itsplk.github.io/ps5_payloads/payloads/ftpsrv_v0.19.elf",
      description: "A simple FTP server that accepts connections on port 2121",
      version: "v0.19",
      checksum: "e6c1babbfd5e1b766d12b659853b514b9faedf6333cbe8cb514b1a3e79b7ce39"
    }
  ];
}

const communityRepository = [
  {
    name: "PS5 Hen Test",
    filename: "ps5_hen_test_v1.0.elf",
    url: "https://example.com/payloads/ps5_hen_test_v1.0.elf",
    description: "Community hen test payload — no checksum",
    version: "v1.0",
    author: "hen-community",
    release_notes: "## v1.0\n\n- No icon set — exercises the deterministic fake-icon fallback",
    details_url: "details/etahen.md"
  },
  {
    name: "Debug Tool",
    filename: "debug_tool_v2.1.elf",
    url: "https://example.com/payloads/debug_tool_v2.1.elf",
    description: "Debug utility from community repo",
    version: "v2.1",
    author: "ps5-payload-dev",
    release_notes: "## v2.1\n\n- Second community payload",
    details_url: "details/elfldr.md"
  }
];

let lastRepositoryUpdate = Math.floor(Date.now() / 1000);

let mockSources = [
  { id: 'default', name: 'Official Repository', url: 'https://itsplk.github.io/ps5-payloads-mirror/payloads.json', removable: false },
  { id: 'source_community', name: 'Community Payloads', url: 'https://example.com/community-payloads.json', removable: true }
];

let autoloadStatus = {
  remaining: 10,
  total: 2,
  done: 0,
  current: "IDLE",
  list: "goldhen_v2.4b17.elf,etaHEN_1.8.elf"
};

const autoloadList = autoloadStatus.list.split(',');
let mockAutoloadEnabled = true;
let mockAutoloadList = 'local/goldhen,local/etahen';
let mockAutoloadPresets = null;
let simulationTicks = 0;

setInterval(() => {
  if (autoloadStatus.remaining > 0) {
    autoloadStatus.remaining--;
    if (autoloadStatus.remaining === 0) {
      autoloadStatus.current = autoloadList[0];
      logs.push(`[PLDMGR] Autoload sequence started: ${autoloadList[0]}`);
    }
  } else if (autoloadStatus.remaining === 0 && autoloadStatus.current !== "DONE" && autoloadStatus.current !== "IDLE") {
    simulationTicks++;
    if (simulationTicks >= 3) { // 3 seconds per payload simulation
      simulationTicks = 0;
      autoloadStatus.done++;
      if (autoloadStatus.done < autoloadStatus.total) {
        autoloadStatus.current = autoloadList[autoloadStatus.done];
        logs.push(`[PLDMGR] Autoloading: ${autoloadStatus.current}`);
      } else {
        autoloadStatus.current = "DONE";
        logs.push(`[PLDMGR] Autoload sequence complete`);
      }
    }
  }
}, 1000);

// --- API Routes ---

app.get('/getip', (req, res) => {
  res.send('127.0.0.1');
});

app.get('/version', (req, res) => {
  res.send('1.0.2-mock');
});

app.get('/list_payloads', (req, res) => {
  res.json({
    items: mockItems.map(item => {
      const appearance = mockAppearances.get(item.slot);
      return appearance ? { ...item, custom_name: appearance.name, custom_category: appearance.category,
        has_custom_icon: Boolean(appearance.icon) } : item;
    }),
    usb: [mockUsbPath],
    payloads: [...mockItems.map(item => item.path), mockUsbPath],
  });
});

app.get('/payload_icon', (req, res) => {
  const icon = mockAppearances.get(req.query.slot)?.icon;
  if (!icon || !mockItems.some(item => item.slot === req.query.slot)) return res.sendStatus(404);
  res.set('Cache-Control', 'no-store').type('png').send(icon);
});

function validAppearanceText(value, maxLength) {
  return typeof value === 'string' && Buffer.byteLength(value) <= maxLength &&
    [...value].every(char => char.charCodeAt(0) >= 32 && char.charCodeAt(0) !== 127);
}

app.post('/manage\\:appearance', express.raw({ type: 'image/png', limit: 48 * 1024 }), (req, res) => {
  const { slot, name, category, keep_icon } = req.query;
  if (typeof slot !== 'string' || !/^(?:local|repo)\/[^./][^/]*$/.test(slot) || slot.includes('..') ||
      !validAppearanceText(name, 480) || (category !== undefined && !validAppearanceText(category, 192))) {
    return res.status(400).json({ error: 'Invalid payload name, category, or icon' });
  }
  if (!mockItems.some(item => item.slot === slot)) return res.status(404).json({ error: 'Payload slot not found' });
  const png = Buffer.isBuffer(req.body) && req.body.length ? req.body : null;
  if (png && (keep_icon === '1' || png.length < 33 ||
      png.subarray(0, 16).toString('hex') !== '89504e470d0a1a0a0000000d49484452' ||
      !png.readUInt32BE(16) || png.readUInt32BE(16) > 96 || !png.readUInt32BE(20) || png.readUInt32BE(20) > 96)) {
    return res.status(400).json({ error: 'Invalid payload name, category, or icon' });
  }
  const previous = mockAppearances.get(slot);
  const icon = keep_icon === '1' ? previous?.icon : png;
  const assignedCategory = category ?? previous?.category;
  if (name || icon || assignedCategory) mockAppearances.set(slot, { name, icon, category: assignedCategory });
  else mockAppearances.delete(slot);
  res.set('X-PLDMGR-Custom-Icon', icon ? '1' : '0').send('OK');
});

app.get('/autoload_status', (req, res) => {
  res.json(autoloadStatus);
});

app.get('/get_config', (req, res) => {
  res.json({
    AUTOLOAD_RETURN_TO_DASHBOARD: false,
    AUTOLOAD_RETURN_HOME: false,
    AUTOLOAD_ENABLED: mockAutoloadEnabled,
    AUTOLOAD_LIST: mockAutoloadPresets?.presets.find(preset => preset.id === mockAutoloadPresets.defaultId).list ?? mockAutoloadList,
    AUTOLOAD_PRESETS: mockAutoloadPresets,
    LAST_REPOSITORY_UPDATE: lastRepositoryUpdate,
    AUTO_INSTALL_APP: true,
    MULTI_SOURCES_ENABLED: true
  });
});

app.get('/repository_icons', (req, res) => {
  const items = req.query.source === 'default' ? remoteRepository : req.query.source === 'source_community' ? communityRepository : null;
  if (!items) return res.status(404).json({ icons: {} });
  res.json({ icons: req.query.source === 'default' ? remoteIcons : {} });
});
app.post('/repository_cache_clear', (req, res) => res.json({ ok: true }));

app.get('/repository_payloads', (req, res) => {
  // Return source-grouped format (multi-source mode always on in mock)
  res.json({
    sources: [
      {
        id: 'default',
        name: 'Official Repository',
        url: mockRepoUrl,
        last_update: lastRepositoryUpdate,
        error: false,
        icons_revision: 'mock-icons-v1',
        payloads: remoteRepository.map(p => ({ ...p, source_id: 'default', source_name: 'Official Repository' }))
      },
      {
        id: 'source_community',
        name: 'Community Payloads',
        url: 'https://example.com/community-payloads.json',
        last_update: lastRepositoryUpdate,
        error: false,
        icons_revision: 'mock-icons-v1',
        payloads: communityRepository.map(p => ({ ...p, source_id: 'source_community', source_name: 'Community Payloads' }))
      }
    ]
  });
});

app.post('/repository_refresh', (req, res) => {
  lastRepositoryUpdate = Math.floor(Date.now() / 1000);
  logs.push(`[PLDMGR] Repository manually refreshed`);
  res.json({
    sources: [
      {
        id: 'default',
        name: 'Official Repository',
        url: mockRepoUrl,
        last_update: lastRepositoryUpdate,
        error: false,
        icons_revision: 'mock-icons-v1',
        payloads: remoteRepository.map(p => ({ ...p, source_id: 'default', source_name: 'Official Repository' }))
      },
      {
        id: 'source_community',
        name: 'Community Payloads',
        url: 'https://example.com/community-payloads.json',
        last_update: lastRepositoryUpdate,
        error: false,
        icons_revision: 'mock-icons-v1',
        payloads: communityRepository.map(p => ({ ...p, source_id: 'source_community', source_name: 'Community Payloads' }))
      }
    ]
  });
});

app.get('/sources_list', (req, res) => {
  res.json({ sources: mockSources });
});

app.post('/sources_set', (req, res) => {
  const { sources } = req.body;
  if (Array.isArray(sources)) {
    mockSources = sources;
    logs.push(`[PLDMGR] Sources updated: ${sources.length} sources`);
  }
  res.send('OK');
});

app.post('/sources_add', (req, res) => {
  const { url } = req.query;
  if (!url) return res.status(400).json({ ok: false, message: 'Missing url' });
  // Mock: always succeed with a fake source name derived from the URL
  const fakeName = `Community Source (${new URL(url).hostname})`;
  const newSource = { id: `source_${Date.now()}`, name: fakeName, url, removable: true };
  mockSources.push(newSource);
  logs.push(`[PLDMGR] Source added: ${fakeName}`);
  res.json({ ok: true, name: fakeName });
});

app.post('/sources_remove', (req, res) => {
  const idx = parseInt(req.query.index);
  if (isNaN(idx) || idx <= 0 || idx >= mockSources.length) {
    return res.status(400).json({ ok: false, message: 'Invalid index or cannot remove default source' });
  }
  const removed = mockSources.splice(idx, 1);
  logs.push(`[PLDMGR] Source removed: ${removed[0]?.name}`);
  res.json({ ok: true, message: 'OK' });
});

app.post('/repository_install', (req, res) => {
  const { filename } = req.query;
  if (!filename) {
    return res.status(400).json({ ok: false, message: 'Missing filename' });
  }
  logs.push(`[PLDMGR] Repository install requested: ${filename}`);
  res.json({ ok: true, message: `Installed ${filename}` });
});

function validMockPresets(value) {
  if (!Array.isArray(value?.presets) || value.presets.length < 1 || value.presets.length > 8) return false;
  const ids = new Set();
  for (const preset of value.presets) {
    if (typeof preset?.id !== 'string' || !/^[a-z0-9_-]{1,32}$/i.test(preset.id) || ids.has(preset.id) ||
        !validAppearanceText(preset.name, 192) || (!preset.name && preset.id !== 'default') ||
        !validAppearanceText(preset.list, 4095)) return false;
    if (preset.list.split(',').some(entry => Buffer.byteLength(entry) > 511 ||
        (entry.startsWith('!') && (!/^!\d+$/.test(entry) || Number(entry.slice(1)) > 3600000)))) return false;
    ids.add(preset.id);
  }
  return ids.has(value.defaultId) && Buffer.byteLength(JSON.stringify(value)) <= 48 * 1024;
}

app.post('/set_config', (req, res) => {
  const { AUTOLOAD_ENABLED: enabled, AUTOLOAD_LIST: list, AUTOLOAD_PRESETS: presets } = req.body || {};
  if ((enabled !== undefined && typeof enabled !== 'boolean') ||
      (list !== undefined && !validAppearanceText(list, 4095)) ||
      (presets !== undefined && (list !== undefined || !validMockPresets(presets)))) return res.sendStatus(400);
  if (enabled !== undefined) mockAutoloadEnabled = enabled;
  if (presets) mockAutoloadPresets = presets;
  if (list !== undefined) {
    if (mockAutoloadPresets) mockAutoloadPresets.presets.find(preset => preset.id === mockAutoloadPresets.defaultId).list = list;
    else mockAutoloadList = list;
  }
  console.log('Received Config:', req.body);
  logs.push(`[PLDMGR] Config updated: ${JSON.stringify(req.body)}`);
  res.send('OK');
});

app.post(/^\/loadpayload:(.*)/, (req, res) => {
  const path = req.params[0];
  logs.push(`[PLDMGR] Executing payload: ${path}`);
  res.send('OK');
});

app.post('/manage\\:delete', (req, res) => {
  const { slot, filename } = req.query;
  for (const item of mockItems) {
    if (item.slot !== slot && item.filename !== filename) continue;
    mockAppearances.delete(item.slot);
    const removeItem = list => list.split(',').filter(key => key !== item.slot && key !== item.filename).join(',');
    mockAutoloadList = removeItem(mockAutoloadList);
    for (const preset of mockAutoloadPresets?.presets || []) preset.list = removeItem(preset.list);
  }
  mockItems = mockItems.filter(item => item.slot !== slot && item.filename !== filename);
  logs.push(`[PLDMGR] Deleted payload: ${slot || filename}`);
  res.send('OK');
});

function mockUploadSlot(filename) {
  if (!validAppearanceText(filename, 255) || !/\.(elf|bin)$/i.test(filename) || filename.startsWith('.') ||
      filename.includes('..') || filename.includes('/') || filename.includes('\\') || isSystemPayload(filename)) return null;
  return `local/${slug(getBaseName(filename)).slice(0, 100)}`;
}

app.get('/manage\\:check', (req, res) => {
  const slot = mockUploadSlot(req.query.filename);
  if (!slot) return res.sendStatus(400);
  const existing = mockItems.find(item => item.slot === slot) || null;
  res.json({ key: slot.split('/')[1], folder_exists: Boolean(existing), existing });
});

app.post('/manage\\:upload', async (req, res) => {
  const { filename, mode = 'new' } = req.query;
  const baseSlot = mockUploadSlot(filename);
  if (!baseSlot || !['new', 'replace', 'keep_both'].includes(mode)) return res.sendStatus(400);
  const limit = 512 * 1024 * 1024;
  if (Number(req.headers['content-length']) > limit) return res.sendStatus(413);
  let bytes = 0;
  // Consume the request like the native server. Mock files only exist as session metadata.
  for await (const chunk of req) bytes += chunk.length;
  if (!bytes) return res.sendStatus(400);
  if (bytes > limit) return res.sendStatus(413);

  let slot = baseSlot;
  const occupied = key => mockItems.some(item => item.slot === key);
  if (mode === 'new' && occupied(slot)) return res.sendStatus(409);
  if (mode === 'keep_both') {
    for (let suffix = 2; occupied(slot); suffix++) slot = `${baseSlot}-${suffix}`;
  }
  mockItems = mockItems.filter(item => item.slot !== slot);
  mockItems.push({ slot, filename, kind: 'local', path: `/data/pldmgr/payloads/${slot}/${filename}` });
  logs.push(`[PLDMGR] Uploaded payload: ${filename}`);
  res.set('X-PLDMGR-Slot', slot).send('OK');
});

app.post('/abort', (req, res) => {
  logs.push(`[PLDMGR] Autoload sequence aborted by user`);
  autoloadStatus.remaining = -1;
  autoloadStatus.current = "IDLE";
  res.send('OK');
});

app.post('/autoload_clear', (req, res) => {
  logs.push(`[PLDMGR] Autoload status cleared`);
  autoloadStatus.done = 0;
  autoloadStatus.current = "IDLE";
  autoloadStatus.remaining = -1;
  res.send('OK');
});

app.post('/shutdown', (req, res) => {
  logs.push(`[PLDMGR] System shutdown requested`);
  res.send('Shutting down...');
  process.exit(0);
});

// SSE for logs
app.get('/processes_list', (req, res) => res.json([]));
app.get('/history_list', (req, res) => res.json([]));
app.post('/process_kill', (req, res) => res.json({ ok: true }));
app.get('/usb_move_check', (req, res) => res.json({
  status: 'ready', path: req.query.path, filename: path.basename(req.query.path || 'test.elf'),
  folder_exists: false, existing: null,
}));
app.post('/usb_move_perform', (req, res) => res.json({ ok: true, message: 'Mock import complete' }));

app.get('/events', (req, res) => {
  res.setHeader('Content-Type', 'text/event-stream');
  res.setHeader('Cache-Control', 'no-cache');
  res.setHeader('Connection', 'keep-alive');

  const sendLog = (data) => {
    res.write(`data: ${data}\n\n`);
  };

  // Send history
  logs.forEach(sendLog);

  // Poll for new logs
  let lastCount = logs.length;
  const interval = setInterval(() => {
    if (logs.length > lastCount) {
      for (let i = lastCount; i < logs.length; i++) {
        sendLog(logs[i]);
      }
      lastCount = logs.length;
    }
  }, 500);

  req.on('close', () => {
    clearInterval(interval);
  });
});

app.listen(PORT, '127.0.0.1', () => {
  console.log(`\x1b[36m%s\x1b[0m`, `--- Payload Manager Mock Backend ---`);
  console.log(`Running at http://localhost:${PORT}`);
  console.log(`Proxy your Vite requests to this port to test the frontend locally.`);
});
