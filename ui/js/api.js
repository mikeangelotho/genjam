/**
 * GenJam API Transport & Zero-GC Binary /api/viz Packet Parser
 * Matches exact 3,392-byte VizBinaryPacket layout in src/dsp_analyzer.h
 */

export const VIZ_PACKET_BYTES = 3392;
export const VIZ_PACKET_MAGIC = 0x474A5631; // "GJV1"
export const VIZ_PACKET_VERSION = 1;

const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const CODE_LABELS = new Array(24);
for (let i = 0; i < 12; i++) {
  CODE_LABELS[i] = `${NOTE_NAMES[i]} maj`;
  CODE_LABELS[i + 12] = `${NOTE_NAMES[i]} min`;
}

const TAP_NAMES = ['input', 'band', 'mix'];

/**
 * Converts a chord/key code (-1, 0..23) to human-readable musical label.
 *   -1     -> "---"
 *   0..11  -> "C maj" .. "B maj"
 *   12..23 -> "C min" .. "B min"
 */
export function codeToNoteLabel(code) {
  if (typeof code !== 'number' || code < 0 || code >= 24) {
    return '---';
  }
  return CODE_LABELS[code | 0] || '---';
}

export function tapCodeToName(code) {
  if (typeof code === 'string') {
    const low = code.toLowerCase();
    if (low === 'input' || low === 'band' || low === 'mix') return low;
    return 'input';
  }
  return TAP_NAMES[code] || 'input';
}

/**
 * Allocates a reusable VizFrame object with fixed-length Float32Array buffers.
 */
export function createVizFrame() {
  return {
    magic: 0,
    version: 0,
    seq: 0,
    sampleRate: 48000,
    tapSource: 0,
    tapSourceName: 'input',
    flags: 0,
    bpmLocked: false,
    active: false,
    chordCode: -1,
    keyCode: -1,
    chordLabel: '---',
    keyLabel: '---',

    db: -120,
    peak: 0,
    flux: 0,
    pitchHz: 0,
    pitchNorm: 0.35,
    centroid: 0.3,
    grit: 0,
    polyphony: 0,
    valence: 0,
    crestFactor: 0,
    beatPhase: 0,
    bpm: 0,
    keyScore: 0,
    chordScore: 0,
    reserved0: 0,
    reserved1: 0,

    pcmScope: new Float32Array(512),
    fluxTrace: new Float32Array(240),
    spectrum: new Float32Array(32),
    bands: new Float32Array(8),
    fastChroma: new Float32Array(12),
    slowChroma: new Float32Array(12),
    rawHead: new Float32Array(8),
  };
}

// Single pre-allocated shared frame for 60 FPS polling without GC churn
const sharedVizFrame = createVizFrame();

export function getVizFrame() {
  return sharedVizFrame;
}

/**
 * Parses a 3,392-byte little-endian VizBinaryPacket in-place into targetFrame.
 * Returns targetFrame on success, or null if invalid/truncated.
 */
export function parseVizPacket(buffer, targetFrame = sharedVizFrame) {
  if (!buffer || buffer.byteLength < VIZ_PACKET_BYTES) {
    return null;
  }

  const dv = new DataView(buffer);
  const magic = dv.getUint32(0, true);
  const version = dv.getUint32(4, true);
  if (magic !== VIZ_PACKET_MAGIC || version !== VIZ_PACKET_VERSION) {
    return null;
  }

  targetFrame.magic = magic;
  targetFrame.version = version;
  targetFrame.seq = dv.getUint32(8, true);
  targetFrame.sampleRate = dv.getUint32(12, true);
  targetFrame.tapSource = dv.getInt32(16, true);
  targetFrame.tapSourceName = TAP_NAMES[targetFrame.tapSource] || 'input';

  const flags = dv.getUint32(20, true);
  targetFrame.flags = flags;
  targetFrame.bpmLocked = (flags & 1) !== 0;
  targetFrame.active = (flags & 2) !== 0;

  const chordCode = dv.getInt32(24, true);
  const keyCode = dv.getInt32(28, true);
  targetFrame.chordCode = chordCode;
  targetFrame.keyCode = keyCode;
  targetFrame.chordLabel = codeToNoteLabel(chordCode);
  targetFrame.keyLabel = codeToNoteLabel(keyCode);

  // Scalar floats at byte offsets 32..95 (float indices 8..23)
  const f32 = new Float32Array(buffer, 0, VIZ_PACKET_BYTES / 4);
  targetFrame.db = f32[8];
  targetFrame.peak = f32[9];
  targetFrame.flux = f32[10];
  targetFrame.pitchHz = f32[11];
  targetFrame.pitchNorm = f32[12];
  targetFrame.centroid = f32[13];
  targetFrame.grit = f32[14];
  targetFrame.polyphony = f32[15];
  targetFrame.valence = f32[16];
  targetFrame.crestFactor = f32[17];
  targetFrame.beatPhase = f32[18];
  targetFrame.bpm = f32[19];
  targetFrame.keyScore = f32[20];
  targetFrame.chordScore = f32[21];
  targetFrame.reserved0 = f32[22];
  targetFrame.reserved1 = f32[23];

  // Zero-allocation copies into pre-allocated Float32Array slices:
  // byte 96   (float 24):  pcmScope[512]
  // byte 2144 (float 536): fluxTrace[240]
  // byte 3104 (float 776): spectrum[32]
  // byte 3232 (float 808): bands[8]
  // byte 3264 (float 816): fastChroma[12]
  // byte 3312 (float 828): slowChroma[12]
  // byte 3360 (float 840): rawHead[8]
  targetFrame.pcmScope.set(f32.subarray(24, 536));
  targetFrame.fluxTrace.set(f32.subarray(536, 776));
  targetFrame.spectrum.set(f32.subarray(776, 808));
  targetFrame.bands.set(f32.subarray(808, 816));
  targetFrame.fastChroma.set(f32.subarray(816, 828));
  targetFrame.slowChroma.set(f32.subarray(828, 840));
  targetFrame.rawHead.set(f32.subarray(840, 848));

  return targetFrame;
}

// ==================== HTTP TRANSPORT HELPERS ====================

export async function apiGetJson(url, timeoutMs = 4000) {
  const ctrl = typeof AbortController !== 'undefined' ? new AbortController() : null;
  const tid = ctrl ? setTimeout(() => ctrl.abort(), timeoutMs) : null;
  try {
    const res = await fetch(url, {
      method: 'GET',
      cache: 'no-store',
      signal: ctrl ? ctrl.signal : undefined,
    });
    const data = await res.json().catch(() => ({}));
    if (!res.ok || data.ok === false) {
      throw new Error(data.error || `HTTP ${res.status}`);
    }
    return data;
  } finally {
    if (tid) clearTimeout(tid);
  }
}

export async function apiPostJson(url, payload = {}) {
  const res = await fetch(url, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload),
  });
  const data = await res.json().catch(() => ({}));
  if (!res.ok || data.ok === false) {
    throw new Error(data.error || `HTTP ${res.status}`);
  }
  return data;
}

function sanitizeHeaderFilename(name) {
  return String(name || 'style_ref.wav').replace(/[^\x20-\x7E]/g, '_');
}

// ==================== GENJAM REST ENDPOINTS ====================

export function getState(timeoutMs = 2500) {
  return apiGetJson('/api/state', timeoutMs);
}

export async function fetchVizFrame(timeoutMs = 1500) {
  const ctrl = typeof AbortController !== 'undefined' ? new AbortController() : null;
  const tid = ctrl ? setTimeout(() => ctrl.abort(), timeoutMs) : null;
  try {
    const res = await fetch('/api/viz', {
      method: 'GET',
      cache: 'no-store',
      signal: ctrl ? ctrl.signal : undefined,
    });
    if (res.status === 204 || !res.ok) {
      return null;
    }
    const buf = await res.arrayBuffer();
    return parseVizPacket(buf, sharedVizFrame);
  } finally {
    if (tid) clearTimeout(tid);
  }
}

export function getDevices(timeoutMs = 5000) {
  return apiGetJson('/api/devices', timeoutMs);
}

export function getModels(timeoutMs = 5000) {
  return apiGetJson('/api/models', timeoutMs);
}

export function getPresets(timeoutMs = 4000) {
  return apiGetJson('/api/presets', timeoutMs);
}

export function setMode(mode, unloadGpu = false) {
  return apiPostJson('/api/mode', { mode, unload_gpu: !!unloadGpu });
}

export function setVizTap(source) {
  return apiPostJson('/api/viz/tap', { source });
}

export function unloadEngine() {
  return apiPostJson('/api/engine/unload', {});
}

export function postParams(partial) {
  return apiPostJson('/api/params', partial);
}

export function postStyle(text, useMapper) {
  return apiPostJson('/api/style', { text, use_mapper: !!useMapper });
}

export async function uploadStyleRef(file) {
  const buf = await file.arrayBuffer();
  const res = await fetch('/api/style-ref', {
    method: 'POST',
    headers: {
      'Content-Type': 'audio/wav',
      'X-Filename': sanitizeHeaderFilename(file.name),
    },
    body: buf,
  });
  const data = await res.json().catch(() => ({}));
  if (!res.ok || data.ok === false) {
    throw new Error(data.error || `HTTP ${res.status}`);
  }
  return data;
}

export function postPreset(name) {
  return apiPostJson('/api/preset', { name });
}

export function postSampling(payload) {
  return apiPostJson('/api/sampling', payload);
}

export function postReset() {
  return apiPostJson('/api/reset', {});
}

export function postAudio(payload) {
  return apiPostJson('/api/audio', payload);
}

export function postRecord(target, action) {
  return apiPostJson('/api/record', { target, action });
}

export function reloadEngine(payload) {
  return apiPostJson('/api/engine/reload', payload);
}
