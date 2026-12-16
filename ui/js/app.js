/**
 * GenJam Studio Rack Controller
 * Coordinates Unit 01 (Master Router), Unit 02 (Jam-Ear MK-II CRT Visualizer),
 * Unit 03 (Magenta RT-3 Neural Engine), Unit 04 (Rust-Line 3CH Mixer & Reel Deck),
 * and Unit 05 (Studio Patchbay & CUDA Core).
 */

import { ScopeVisualizer } from './viz-scope.js';
import { CascadeVisualizer } from './viz-cascade.js';
import { BitbendVisualizer } from './viz-bitbend.js';
import * as api from './api.js';
import { RotaryKnob, updatePatchCables } from './rack-controls.js';

const $ = (id) => document.getElementById(id);

// ==================== DOM CACHE ====================
const dom = {
  // Unit 01: Master Router & Meter Bridge
  mustangHeaderBadge: $('mustangHeaderBadge'),
  modeLatchBank: $('modeLatchBank'),
  teleFrameWrap: $('teleFrameWrap'),
  teleAvgMs: $('teleAvgMs'),
  teleBreakdown: $('teleBreakdown'),
  teleRtf: $('teleRtf'),
  teleVramWrap: $('teleVramWrap'),
  teleVram: $('teleVram'),
  teleRingWrap: $('teleRingWrap'),
  teleXrun: $('teleXrun'),
  headerReloadBadge: $('headerReloadBadge'),
  btnListen: $('btnListen'),
  listenLed: $('listenLed'),
  btnListenText: $('btnListenText'),
  btnReset: $('btnReset'),
  connPill: $('connPill'),
  connText: $('connText'),

  inDbVal: $('inDbVal'),
  inRmsVal: $('inRmsVal'),
  inStatusPill: $('inStatusPill'),
  inVuMask: $('inVuMask'),
  inVuPeak: $('inVuPeak'),

  outDbVal: $('outDbVal'),
  outPeakVal: $('outPeakVal'),
  outStatusPill: $('outStatusPill'),
  outVuMask: $('outVuMask'),
  outVuPeak: $('outVuPeak'),

  errorBanner: $('errorBanner'),
  errorBannerText: $('errorBannerText'),
  btnDismissError: $('btnDismissError'),

  // Unit 02: Jam-Ear MK-II CRT Visualizer
  unitScope: $('unitScope'),
  btnEngageViz: $('btnEngageViz'),
  tapJackInput: $('tapJackInput'),
  tapJackBand: $('tapJackBand'),
  tapJackMix: $('tapJackMix'),
  vizModeBank: $('vizModeBank'),
  chkAutoScale: $('chkAutoScale'),
  btnFreezeViz: $('btnFreezeViz'),
  freezeLed: $('freezeLed'),
  btnResetViz: $('btnResetViz'),
  btnFullscreenViz: $('btnFullscreenViz'),

  bitbendDeckBar: $('bitbendDeckBar'),
  bitbendFileInput: $('bitbendFileInput'),
  btnUploadMedia: $('btnUploadMedia'),
  btnClearMedia: $('btnClearMedia'),
  bitbendModeGroup: $('bitbendModeGroup'),
  knobBitbendWarp: $('knobBitbendWarp'),
  valBitbendWarp: $('valBitbendWarp'),
  chkBitbendFill: $('chkBitbendFill'),
  bitbendStatusVfd: $('bitbendStatusVfd'),

  crtStage: $('crtStage'),
  crtViewport: $('crtViewport'),
  vizHostScope: $('vizHostScope'),
  vizHostCascade: $('vizHostCascade'),
  vizHostBitbend: $('vizHostBitbend'),

  fsVizModeGroup: $('fsVizModeGroup'),
  fsTapGroup: $('fsTapGroup'),
  fsBtnFreeze: $('fsBtnFreeze'),
  fsMetricDb: $('fsMetricDb'),
  fsBeatLed: $('fsBeatLed'),
  fsMetricBpm: $('fsMetricBpm'),
  fsMetricChord: $('fsMetricChord'),
  fsMetricKey: $('fsMetricKey'),
  fsMetricPitch: $('fsMetricPitch'),
  fsBtnHideHud: $('fsBtnHideHud'),
  fsBtnExit: $('fsBtnExit'),
  fsHudRestoreHint: $('fsHudRestoreHint'),

  vfdDb: $('vfdDb'),
  vfdBeatLed: $('vfdBeatLed'),
  vfdBpm: $('vfdBpm'),
  vfdChord: $('vfdChord'),
  vfdKey: $('vfdKey'),
  vfdPitch: $('vfdPitch'),
  valBright: $('valBright'),
  barBright: $('barBright'),
  valGrit: $('valGrit'),
  barGrit: $('barGrit'),
  valPoly: $('valPoly'),
  barPoly: $('barPoly'),
  valMood: $('valMood'),
  barMood: $('barMood'),

  // Middle Grid & Unit 03: Magenta RT-3
  midRackGrid: $('midRackGrid'),
  unitMagenta: $('unitMagenta'),
  neuralFilamentCore: $('neuralFilamentCore'),
  activePresetLabel: $('activePresetLabel'),
  magentaStandbyVram: $('magentaStandbyVram'),
  btnEjectVramStandby: $('btnEjectVramStandby'),
  btnPowerOnMagenta: $('btnPowerOnMagenta'),
  bootBanner: $('bootBanner'),

  presetGrid: $('presetGrid'),
  roleActivePill: $('roleActivePill'),
  roleBass: $('roleBass'),
  roleDrums: $('roleDrums'),
  roleOther: $('roleOther'),
  roleMasked: $('roleMasked'),

  styleForm: $('styleForm'),
  styleText: $('styleText'),
  btnApplyStyle: $('btnApplyStyle'),
  btnClearStyle: $('btnClearStyle'),
  chkUseMapper: $('chkUseMapper'),
  styleDirtyHint: $('styleDirtyHint'),
  styleSourcePill: $('styleSourcePill'),
  encodeFeedbackPill: $('encodeFeedbackPill'),

  wavDropzone: $('wavDropzone'),
  wavBadge: $('wavBadge'),
  wavStatusText: $('wavStatusText'),
  wavFileInput: $('wavFileInput'),
  btnBrowseWav: $('btnBrowseWav'),
  btnClearWav: $('btnClearWav'),

  knobGuidance: $('knobGuidance'),
  valGuidance: $('valGuidance'),
  knobAudioGuidance: $('knobAudioGuidance'),
  valAudioGuidance: $('valAudioGuidance'),
  knobRoleGuidance: $('knobRoleGuidance'),
  valRoleGuidance: $('valRoleGuidance'),
  knobRvq: $('knobRvq'),
  valRvq: $('valRvq'),

  // Unit 04: Rust-Line 3CH Mixer & Reel-to-Reel
  unitMixer: $('unitMixer'),
  slInputGain: $('slInputGain'),
  valInputGain: $('valInputGain'),
  inputChannelGroup: $('inputChannelGroup'),
  slWetGain: $('slWetGain'),
  valWetGain: $('valWetGain'),
  btnMuteWet: $('btnMuteWet'),
  btnMuteWetText: $('btnMuteWetText'),
  slDryGain: $('slDryGain'),
  valDryGain: $('valDryGain'),

  reelDeck: $('reelDeck'),
  reelTallyText: $('reelTallyText'),
  btnRecBoth: $('btnRecBoth'),
  recWetCard: $('recWetCard'),
  btnRecWet: $('btnRecWet'),
  btnRecWetLabel: $('btnRecWetLabel'),
  recWetTime: $('recWetTime'),
  recWetFile: $('recWetFile'),
  recMixCard: $('recMixCard'),
  btnRecMix: $('btnRecMix'),
  btnRecMixLabel: $('btnRecMixLabel'),
  recMixTime: $('recMixTime'),
  recMixFile: $('recMixFile'),

  // Unit 05: Studio Patchbay
  btnToggleRack: $('btnToggleRack'),
  rackSummary: $('rackSummary'),
  rackChevron: $('rackChevron'),
  rackBody: $('rackBody'),

  audioDirtyDot: $('audioDirtyDot'),
  selInputDevice: $('selInputDevice'),
  selOutputDevice: $('selOutputDevice'),
  inputRateInfo: $('inputRateInfo'),
  outputRateInfo: $('outputRateInfo'),
  slBufferFrames: $('slBufferFrames'),
  valBufferFrames: $('valBufferFrames'),
  btnRefreshDevices: $('btnRefreshDevices'),
  btnApplyAudio: $('btnApplyAudio'),

  samplingDirtyDot: $('samplingDirtyDot'),
  slTemperature: $('slTemperature'),
  valTemperature: $('valTemperature'),
  numTopK: $('numTopK'),
  numSeed: $('numSeed'),
  btnRandomSeed: $('btnRandomSeed'),
  btnApplySampling: $('btnApplySampling'),

  engineDirtyDot: $('engineDirtyDot'),
  selModel: $('selModel'),
  selCodecF16: $('selCodecF16'),
  selWeightType: $('selWeightType'),
  slGpuThreads: $('slGpuThreads'),
  valGpuThreads: $('valGpuThreads'),
  btnUnloadEngine: $('btnUnloadEngine'),
  btnReloadEngine: $('btnReloadEngine'),

  footerFrames: $('footerFrames'),
  reloadOverlay: $('reloadOverlay'),
  reloadModalSub: $('reloadModalSub'),
  toastStack: $('toastStack'),
};

// ==================== CONSTANTS & FALLBACK PRESETS ====================
const POLL_MS = 65;
const POLL_OFFLINE_MS = 500;
const SLIDER_DEBOUNCE_MS = 50;
const SLIDER_GRACE_MS = 550;
const VIZ_VFD_THROTTLE_MS = 45;

const FALLBACK_PRESETS = [
  { name: 'lofi',      description: 'Lo-fi hip hop beat + bass (great for guitar chords)',       role: 'bass+drums',       style: 'lo-fi hip hop beat',                              guidance: 1.6, audio_guidance: 0.35, role_guidance: 3.6, rvq: 6 },
  { name: 'lofi-keys', description: 'Lo-fi hip hop beat + Rhodes keys + bass (great for leads)', role: 'bass+drums+other', style: 'lo-fi hip hop',                                   guidance: 1.4, audio_guidance: 0.4,  role_guidance: 3.6, rvq: 6 },
  { name: 'blues',     description: 'Blues rock bass + drums',                                   role: 'bass+drums',       style: 'blues rock backing band',                         guidance: 1.4, audio_guidance: 0.6,  role_guidance: 3.6, rvq: 6 },
  { name: 'funk',      description: 'Tight funk bass + drums groove',                            role: 'bass+drums',       style: 'funk groove bass and drums',                      guidance: 1.6, audio_guidance: 0.5,  role_guidance: 3.6, rvq: 6 },
  { name: 'jazz',      description: 'Warm jazz trio (piano + bass + brushed drums)',             role: 'bass+drums+other', style: 'warm jazz trio piano bass brushed drums',         guidance: 1.5, audio_guidance: 0.5,  role_guidance: 3.6, rvq: 6 },
  { name: 'piano',     description: 'Solo acoustic grand piano accompaniment',                   role: 'other',            style: 'warm acoustic grand piano',                       guidance: 1.8, audio_guidance: 0.5,  role_guidance: 3.8, rvq: 6 },
  { name: 'rhodes',    description: 'Neo-soul Fender Rhodes + drums',                            role: 'drums+other',      style: 'neo-soul Fender Rhodes electric piano and drums', guidance: 1.6, audio_guidance: 0.45, role_guidance: 3.6, rvq: 6 },
  { name: 'synth',     description: 'Warm analog synth pads + synth bass',                       role: 'bass+other',       style: 'warm analog synthwave pads and synth bass',       guidance: 1.8, audio_guidance: 0.45, role_guidance: 3.6, rvq: 6 },
  { name: 'rock',      description: 'Classic rock drums + electric bass',                        role: 'bass+drums',       style: 'classic rock drums and electric bass',            guidance: 1.5, audio_guidance: 0.6,  role_guidance: 3.6, rvq: 6 },
  { name: 'drums',     description: 'Drums only (tight acoustic drum groove)',                   role: 'drums',            style: 'tight acoustic drum groove',                      guidance: 1.5, audio_guidance: 0.5,  role_guidance: 3.8, rvq: 6 },
];

// ==================== APPLICATION STATE ====================
const app = {
  connected: false,
  everLoadedMeta: false,
  pollInFlight: false,
  pollTimer: null,
  localReloading: false,
  dismissedErrorText: '',

  lastState: null,
  presets: [],
  devices: { capture: [], render: [] },
  models: [],

  // Operating mode & visualizer state
  mode: 'both',           // 'visualizer' | 'both' | 'magenta'
  modeGraceUntil: 0,
  vizTap: 'input',        // 'input' | 'band' | 'mix'
  vizTapGraceUntil: 0,
  bootingEngine: false,
  gpuLoaded: true,
  inApplyState: false,

  activeVizMode: 'scope', // 'scope' | 'cascade' | 'bitbend'
  vizAutoScale: true,
  vizFrozen: false,
  vizRafId: 0,
  vizFetchInFlight: false,
  lastVfdUpdateMs: 0,
  isFullscreenFallback: false,
  fsHudHidden: false,
  crtDragDepth: 0,

  bitbendMode: 'harmonic',
  bitbendWarp: 1.0,
  bitbendFill: false,
  bitbendHasMedia: false,

  // Magenta & mixer state
  currentRole: 'bass+drums',
  roleGraceUntil: 0,
  listenState: true,
  listenGraceUntil: 0,
  inputChannel: 'stereo',
  channelGraceUntil: 0,
  mapperGraceUntil: 0,
  lastNonZeroWet: 1.4,
  currentWetGain: 1.4,
  currentDryGain: 0.0,

  styleDirty: false,
  styleGraceUntil: 0,

  rackExpanded: false,
  rackDirty: { audio: false, sampling: false, engine: false },
  rackGraceUntil: { audio: 0, sampling: 0, engine: 0 },

  sliderGuards: {},
  pendingParams: {},
  paramsDebounceTimer: null,
  encodeFeedbackTimer: null,
};

// Visualizer instances (lazily created once their container is active/sized)
const vizInstances = {
  scope: null,
  cascade: null,
  bitbend: null,
};

// ==================== UTILITY HELPERS ====================
function setText(el, text) {
  if (!el) return;
  if (el._t !== text) {
    el._t = text;
    el.textContent = text;
  }
}

function setClass(el, cls) {
  if (!el) return;
  if (el._c !== cls) {
    el._c = cls;
    el.className = cls;
  }
}

function clamp(v, lo, hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

function num(v, fallback) {
  return typeof v === 'number' && Number.isFinite(v) ? v : fallback;
}

function normalizeMode(raw) {
  const s = String(raw || '').toLowerCase();
  if (s === 'visualizer' || s === 'viz' || s === 'visualizer-only') return 'visualizer';
  if (s === 'magenta' || s === 'mrt3' || s === 'magenta-only') return 'magenta';
  if (s === 'both' || s === 'full' || s === 'all') return 'both';
  return 'both';
}

function formatDb(db) {
  if (!Number.isFinite(db) || db <= -99.5) return '-∞ dB';
  return `${db.toFixed(1)} dB`;
}

function formatGainDb(gain) {
  if (!Number.isFinite(gain) || gain <= 0.0001) return '-∞ dB';
  const d = 20 * Math.log10(gain);
  return `${d >= 0 ? '+' : ''}${d.toFixed(1)} dB`;
}

function formatDuration(sec) {
  const s = Math.max(0, Math.floor(num(sec, 0)));
  const hrs = Math.floor(s / 3600);
  const mins = Math.floor((s % 3600) / 60);
  const rem = s % 60;
  const mm = String(mins).padStart(2, '0');
  const ss = String(rem).padStart(2, '0');
  return hrs > 0 ? `${hrs}:${mm}:${ss}` : `${mm}:${ss}`;
}

function basename(path) {
  if (!path || typeof path !== 'string') return '';
  const parts = path.split(/[\\/]/);
  return parts[parts.length - 1] || path;
}

function normPath(path) {
  return String(path || '').replace(/\\/g, '/').toLowerCase();
}

function hasOptionValue(selectEl, val) {
  if (!selectEl) return false;
  const opts = selectEl.options;
  for (let i = 0; i < opts.length; i++) {
    if (opts[i].value === val) return true;
  }
  return false;
}

function findMatchingModelOptionValue(selectEl, modelPath) {
  if (!selectEl || !modelPath) return null;
  const targetNorm = normPath(modelPath);
  const targetBase = basename(modelPath).toLowerCase();
  const opts = selectEl.options;
  for (let i = 0; i < opts.length; i++) {
    if (opts[i].value === modelPath || normPath(opts[i].value) === targetNorm) {
      return opts[i].value;
    }
  }
  for (let i = 0; i < opts.length; i++) {
    if (basename(opts[i].value).toLowerCase() === targetBase) {
      return opts[i].value;
    }
  }
  return null;
}

function shortRoleTag(role) {
  switch (role) {
    case 'bass': return 'B';
    case 'drums': return 'D';
    case 'other': return 'K';
    case 'bass+drums': return 'B+D';
    case 'bass+other': return 'B+K';
    case 'drums+other': return 'D+K';
    case 'bass+drums+other': return 'B+D+K';
    case 'masked': return 'AUTO';
    default: return role || 'AUTO';
  }
}

function dbToNorm(db) {
  if (!Number.isFinite(db) || db <= -60) return 0;
  return clamp((db + 60) / 60, 0, 1);
}

function updateVuMeter(maskEl, peakEl, smoothDb, holdDb) {
  const levelNorm = dbToNorm(smoothDb);
  const maskScale = (1 - levelNorm).toFixed(4);
  if (maskEl._s !== maskScale) {
    maskEl._s = maskScale;
    maskEl.style.transform = `scaleX(${maskScale})`;
  }

  const holdNorm = dbToNorm(holdDb);
  const showPeak = holdNorm > 0.005;
  const peakKey = showPeak ? holdNorm.toFixed(3) : 'off';
  if (peakEl._p !== peakKey) {
    peakEl._p = peakKey;
    if (showPeak) {
      const shiftPct = ((holdNorm - 1) * 100).toFixed(2);
      peakEl.style.opacity = '1';
      peakEl.style.transform = `translateX(${shiftPct}%)`;
    } else {
      peakEl.style.opacity = '0';
      peakEl.style.transform = 'translateX(-100%)';
    }
  }
}

function showToast(message, type = 'warn', durationMs = 3400) {
  const el = document.createElement('div');
  el.className = `toast ${type}`;
  el.textContent = message;
  dom.toastStack.appendChild(el);
  while (dom.toastStack.children.length > 4) {
    dom.toastStack.removeChild(dom.toastStack.firstChild);
  }
  setTimeout(() => {
    if (el.parentNode) el.parentNode.removeChild(el);
  }, durationMs);
}

function showEncodeFeedback(text) {
  if (!text) return;
  dom.encodeFeedbackPill.textContent = text;
  dom.encodeFeedbackPill.style.display = 'inline-flex';
  if (app.encodeFeedbackTimer) clearTimeout(app.encodeFeedbackTimer);
  app.encodeFeedbackTimer = setTimeout(() => {
    dom.encodeFeedbackPill.style.display = 'none';
  }, 9000);
}

// Generate a single tiny 96x96 monochrome noise PNG tile once at startup (replaces heavy SVG feTurbulence filters)
function initChassisNoiseTexture() {
  try {
    const size = 96;
    const c = document.createElement('canvas');
    c.width = size;
    c.height = size;
    const ctx = c.getContext('2d');
    if (!ctx) return;
    const img = ctx.createImageData(size, size);
    const data = img.data;
    let seed = 0x9E3779B9;
    for (let i = 0; i < data.length; i += 4) {
      seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
      const v = (seed >>> 24) & 0xFF;
      data[i] = v;
      data[i + 1] = v;
      data[i + 2] = v;
      data[i + 3] = 13;
    }
    ctx.putImageData(img, 0, 0);
    document.documentElement.style.setProperty('--tex-noise', `url(${c.toDataURL('image/png')})`);
  } catch (_) {}
}

function syncPatchCableVisuals(force = false) {
  updatePatchCables({
    mode: app.mode,
    vizTap: app.vizTap,
    booting: app.bootingEngine,
    gpuLoaded: app.gpuLoaded,
    listening: app.listenState,
    muted: app.currentWetGain <= 0.001,
    dryGain: app.currentDryGain,
    patchbayOpen: app.rackExpanded,
    force,
  });
}

// ==================== DEBOUNCED / IMMEDIATE /api/params ====================
function queueParamUpdate(partial) {
  Object.assign(app.pendingParams, partial);
  if (app.paramsDebounceTimer) clearTimeout(app.paramsDebounceTimer);
  app.paramsDebounceTimer = setTimeout(flushParamUpdates, SLIDER_DEBOUNCE_MS);
}

function flushParamUpdates() {
  if (app.paramsDebounceTimer) {
    clearTimeout(app.paramsDebounceTimer);
    app.paramsDebounceTimer = null;
  }
  if (Object.keys(app.pendingParams).length === 0) return;
  const batch = app.pendingParams;
  app.pendingParams = {};
  api.postParams(batch).catch((err) => {
    showToast(`Param update failed: ${err.message}`, 'err');
  });
}

async function sendParamsImmediate(partial) {
  Object.assign(app.pendingParams, partial);
  if (app.paramsDebounceTimer) {
    clearTimeout(app.paramsDebounceTimer);
    app.paramsDebounceTimer = null;
  }
  const batch = app.pendingParams;
  app.pendingParams = {};
  return api.postParams(batch);
}

// ==================== POLL-CLOBBER GUARDS (KNOBS & FADERS) ====================
function bindLiveKnob(opts) {
  const { containerEl, paramKey, min, max, step, defaultValue, accent, label, bipolar, format, parse, onLocalUpdate } = opts;
  const guard = { dragging: false, graceUntil: 0 };
  app.sliderGuards[paramKey] = guard;

  const parseVal = parse || ((v) => v);

  const knob = new RotaryKnob(containerEl, {
    min,
    max,
    step,
    value: defaultValue,
    defaultValue,
    accent,
    label,
    bipolar,
    format: (v) => String(v),
    onDragStart: () => {
      guard.dragging = true;
      guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
    },
    onInput: (raw) => {
      guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
      const val = parseVal(raw);
      format(val);
      if (onLocalUpdate) onLocalUpdate(val);
      queueParamUpdate({ [paramKey]: val });
    },
    onDragEnd: (raw) => {
      guard.dragging = false;
      guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
      const val = parseVal(raw);
      format(val);
      if (onLocalUpdate) onLocalUpdate(val);
      queueParamUpdate({ [paramKey]: val });
      flushParamUpdates();
    },
    onChange: (raw) => {
      if (guard.dragging) return;
      guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
      const val = parseVal(raw);
      format(val);
      if (onLocalUpdate) onLocalUpdate(val);
      queueParamUpdate({ [paramKey]: val });
    },
    onReset: (raw) => {
      guard.dragging = false;
      guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
      const val = parseVal(raw);
      format(val);
      if (onLocalUpdate) onLocalUpdate(val);
      sendParamsImmediate({ [paramKey]: val }).catch((err) => {
        showToast(`Reset failed: ${err.message}`, 'err');
      });
    },
  });

  format(defaultValue);

  return {
    knob,
    syncFromServer(serverVal) {
      if (!Number.isFinite(serverVal)) return;
      if (guard.dragging || knob.isDragging() || performance.now() < guard.graceUntil) return;
      const val = parseVal(serverVal);
      knob.setValue(val, { silent: true });
      format(val);
      if (onLocalUpdate) onLocalUpdate(val);
    },
  };
}

function bindLiveSlider(opts) {
  const { el, paramKey, format, parse, onLocalUpdate } = opts;
  const guard = { dragging: false, graceUntil: 0 };
  app.sliderGuards[paramKey] = guard;

  const startDrag = () => {
    guard.dragging = true;
    guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
  };

  const endDrag = () => {
    if (!guard.dragging) return;
    guard.dragging = false;
    guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
    const val = parse(el.value);
    if (onLocalUpdate) onLocalUpdate(val);
    queueParamUpdate({ [paramKey]: val });
    flushParamUpdates();
  };

  el.addEventListener('pointerdown', startDrag);
  el.addEventListener('mousedown', startDrag);
  el.addEventListener('touchstart', startDrag, { passive: true });
  el.addEventListener('focus', () => {
    guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
  });

  el.addEventListener('input', () => {
    guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
    const val = parse(el.value);
    format(val);
    if (onLocalUpdate) onLocalUpdate(val);
    queueParamUpdate({ [paramKey]: val });
  });

  el.addEventListener('change', () => {
    guard.dragging = false;
    guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
    const val = parse(el.value);
    format(val);
    if (onLocalUpdate) onLocalUpdate(val);
    queueParamUpdate({ [paramKey]: val });
    flushParamUpdates();
  });

  el.addEventListener('pointerup', endDrag);
  el.addEventListener('mouseup', endDrag);
  el.addEventListener('touchend', endDrag);
  el.addEventListener('blur', () => {
    guard.dragging = false;
  });

  el.addEventListener('dblclick', () => {
    const defAttr = el.getAttribute('data-default');
    if (defAttr === null) return;
    const val = parse(defAttr);
    el.value = String(val);
    guard.graceUntil = performance.now() + SLIDER_GRACE_MS;
    format(val);
    if (onLocalUpdate) onLocalUpdate(val);
    sendParamsImmediate({ [paramKey]: val }).catch((err) => {
      showToast(`Reset failed: ${err.message}`, 'err');
    });
  });

  return {
    syncFromServer(serverVal) {
      if (!Number.isFinite(serverVal)) return;
      if (guard.dragging || performance.now() < guard.graceUntil) return;
      const parsed = parse(el.value);
      if (Math.abs(parsed - serverVal) > 1e-4) {
        el.value = String(serverVal);
      }
      format(serverVal);
      if (onLocalUpdate) onLocalUpdate(serverVal);
    },
  };
}

// ==================== UNIT 01: OPERATING MODE SWITCHING ====================
function applyModeVisuals(mode) {
  const prevMode = app.mode;
  app.mode = normalizeMode(mode);

  const vizOn = app.mode === 'visualizer' || app.mode === 'both';
  const magOn = app.mode === 'magenta' || app.mode === 'both';

  // 3-Way illuminated hardware latch buttons
  dom.modeLatchBank.querySelectorAll('.mode-latch-btn').forEach((btn) => {
    btn.classList.toggle('active', btn.dataset.mode === app.mode);
  });

  // Power modules ON/OFF into standby blanking plates
  dom.unitScope.classList.toggle('is-standby', !vizOn);
  dom.unitMagenta.classList.toggle('is-standby', !magOn);
  dom.midRackGrid.classList.toggle('mode-visualizer', !magOn);
  dom.unitMixer.classList.toggle('is-viz-compact', !magOn);

  // Dim Band/Mix signal taps when Magenta is in standby
  dom.tapJackBand.classList.toggle('standby', !magOn);
  dom.tapJackMix.classList.toggle('standby', !magOn);

  // Header Magenta transport buttons
  dom.btnListen.disabled = !magOn;
  dom.btnReset.disabled = !magOn;

  // Start or stop 60 FPS /api/viz polling + rAF rendering cleanly!
  if (vizOn) {
    ensureActiveVisualizer();
    startVizLoop();
    if (prevMode === 'magenta') {
      requestAnimationFrame(() => {
        resizeActiveVisualizer();
        syncPatchCableVisuals(true);
      });
    }
  } else {
    stopVizLoop();
    if (isVizFullscreen()) {
      exitFullscreenViz();
    }
  }

  if (!app.inApplyState) {
    requestAnimationFrame(() => syncPatchCableVisuals(false));
  }
}

async function switchOperatingMode(nextMode, unloadGpu = false) {
  const norm = normalizeMode(nextMode);
  app.modeGraceUntil = performance.now() + 950;
  applyModeVisuals(norm);

  try {
    await api.setMode(norm, unloadGpu);
    const labelMap = {
      visualizer: 'Visualizer Only (0% GPU inference)',
      both: 'Both — Full GenJam Rig',
      magenta: 'Magenta Only (Visualizer paused)',
    };
    showToast(`Mode -> ${labelMap[norm]}`, 'ok', 2400);
  } catch (err) {
    showToast(`Mode switch failed: ${err.message}`, 'err');
  }
}

// ==================== UNIT 02: JAM-EAR MK-II VISUALIZERS ====================
function handleBitbendStatusChange(status) {
  if (!status) return;
  const st = typeof status === 'object' ? status : {};
  const hasUserMedia = Boolean(st.hasUserMedia ?? (st.loaded && !st.isDefault));
  app.bitbendHasMedia = hasUserMedia;
  dom.btnClearMedia.style.display = hasUserMedia ? 'inline-flex' : 'none';

  if (st.loading) {
    setText(dom.bitbendStatusVfd, st.statusMsg || 'DECODING MEDIA...');
    return;
  }

  const bits = Number.isFinite(st.lastBitsDepth) ? st.lastBitsDepth : 0;
  const env = Number.isFinite(st.warpEnv) ? st.warpEnv : 0;
  const inten = Number.isFinite(st.intensity) ? st.intensity : app.bitbendWarp;
  const warpPct = Math.round(clamp(env * inten, 0, 2.5) * 100);

  if (!hasUserMedia) {
    setText(
      dom.bitbendStatusVfd,
      warpPct > 0 ? `STUDIO PRISM · LSB ${bits} · WARP ${warpPct}%` : 'STUDIO PRISM · DROP IMG/VID'
    );
    return;
  }

  const name = st.name || '';
  const shortName = name.length > 22 ? `${name.slice(0, 19)}...` : name;
  const prefix = shortName ? `${shortName} · ` : '';
  setText(dom.bitbendStatusVfd, `${prefix}LSB ${bits} · WARP ${warpPct}%`);
}

function ensureVisualizer(kind) {
  if (vizInstances[kind]) return vizInstances[kind];
  try {
    if (kind === 'scope') {
      vizInstances.scope = new ScopeVisualizer(dom.vizHostScope);
    } else if (kind === 'cascade') {
      vizInstances.cascade = new CascadeVisualizer(dom.vizHostCascade);
    } else if (kind === 'bitbend') {
      vizInstances.bitbend = new BitbendVisualizer(dom.vizHostBitbend, {
        onStatusChange: handleBitbendStatusChange,
      });
      vizInstances.bitbend.setMode(app.bitbendMode);
      vizInstances.bitbend.setIntensity(app.bitbendWarp);
      vizInstances.bitbend.setFillScreen(app.bitbendFill);
    }
  } catch (err) {
    console.error(`[GenJam] Failed to initialize ${kind} visualizer:`, err);
  }
  return vizInstances[kind];
}

function ensureActiveVisualizer() {
  return ensureVisualizer(app.activeVizMode);
}

function resizeActiveVisualizer() {
  const viz = vizInstances[app.activeVizMode];
  if (viz && typeof viz.resize === 'function') {
    try { viz.resize(); } catch (_) {}
  }
}

function setActiveVizMode(kind) {
  if (kind !== 'scope' && kind !== 'cascade' && kind !== 'bitbend') return;
  app.activeVizMode = kind;

  dom.vizHostScope.classList.toggle('active', kind === 'scope');
  dom.vizHostCascade.classList.toggle('active', kind === 'cascade');
  dom.vizHostBitbend.classList.toggle('active', kind === 'bitbend');

  dom.vizModeBank.querySelectorAll('.bakelite-btn').forEach((b) => {
    b.classList.toggle('active', b.dataset.viz === kind);
  });
  dom.fsVizModeGroup.querySelectorAll('.seg-btn').forEach((b) => {
    b.classList.toggle('active', b.dataset.viz === kind);
  });

  dom.bitbendDeckBar.classList.toggle('visible', kind === 'bitbend');

  const viz = ensureVisualizer(kind);
  requestAnimationFrame(() => {
    if (viz && typeof viz.resize === 'function') {
      try { viz.resize(); } catch (_) {}
    }
  });
}

function cycleVizMode() {
  const order = ['scope', 'cascade', 'bitbend'];
  const idx = order.indexOf(app.activeVizMode);
  const next = order[(idx + 1) % order.length];
  setActiveVizMode(next);
}

function renderVizTapSelection(source) {
  const src = api.tapCodeToName(source);
  app.vizTap = src;

  dom.tapJackInput.classList.toggle('active', src === 'input');
  dom.tapJackBand.classList.toggle('active', src === 'band');
  dom.tapJackMix.classList.toggle('active', src === 'mix');

  dom.fsTapGroup.querySelectorAll('.seg-btn').forEach((b) => {
    b.classList.toggle('active', b.dataset.tap === src);
  });

  if (!app.inApplyState) {
    syncPatchCableVisuals(false);
  }
}

async function selectVizTap(source) {
  const src = api.tapCodeToName(source);
  app.vizTapGraceUntil = performance.now() + 800;
  renderVizTapSelection(src);

  if (app.mode === 'visualizer' && (src === 'band' || src === 'mix')) {
    showToast('Switch to BOTH mode to feed Magenta Band audio into Band/Mix tap', 'info', 2800);
  }

  try {
    await api.setVizTap(src);
  } catch (err) {
    showToast(`Signal tap failed: ${err.message}`, 'err');
  }
}

function toggleFreezeViz() {
  app.vizFrozen = !app.vizFrozen;
  dom.crtStage.classList.toggle('is-frozen', app.vizFrozen);
  dom.btnFreezeViz.classList.toggle('is-latched', app.vizFrozen);
  dom.freezeLed.className = app.vizFrozen ? 'jewel-led on-amber' : 'jewel-led';
  dom.fsBtnFreeze.classList.toggle('is-latched', app.vizFrozen);
  setText(dom.fsBtnFreeze, app.vizFrozen ? 'UNFREEZE' : 'FREEZE');
}

function isVizFullscreen() {
  return document.fullscreenElement === dom.crtStage || app.isFullscreenFallback;
}

function syncFullscreenButtons() {
  const fs = isVizFullscreen();
  dom.btnFullscreenViz.classList.toggle('is-latched', fs);
  if (!fs) {
    app.fsHudHidden = false;
    dom.crtStage.classList.remove('hud-hidden');
  }
  requestAnimationFrame(resizeActiveVisualizer);
}

async function enterFullscreenViz() {
  if (app.mode === 'magenta') return;
  try {
    if (document.fullscreenEnabled && dom.crtStage.requestFullscreen) {
      await Promise.race([
        dom.crtStage.requestFullscreen(),
        new Promise((resolve) => setTimeout(resolve, 180)),
      ]);
      if (document.fullscreenElement === dom.crtStage) {
        app.isFullscreenFallback = false;
        dom.crtStage.classList.remove('stage-fullscreen-fallback');
        document.body.classList.remove('stage-fullscreen-active');
        syncFullscreenButtons();
        return;
      }
    }
  } catch (_) {
    // Fall back to CSS fixed full-viewport stage
  }
  app.isFullscreenFallback = true;
  dom.crtStage.classList.add('stage-fullscreen-fallback');
  document.body.classList.add('stage-fullscreen-active');
  syncFullscreenButtons();
}

async function exitFullscreenViz() {
  if (document.fullscreenElement === dom.crtStage && document.exitFullscreen) {
    try { await document.exitFullscreen(); } catch (_) {}
  }
  if (app.isFullscreenFallback) {
    app.isFullscreenFallback = false;
    dom.crtStage.classList.remove('stage-fullscreen-fallback');
  }
  document.body.classList.remove('stage-fullscreen-active');
  syncFullscreenButtons();
}

function toggleFullscreenViz() {
  if (isVizFullscreen()) exitFullscreenViz();
  else enterFullscreenViz();
}

function toggleFsHud() {
  if (!isVizFullscreen()) return;
  app.fsHudHidden = !app.fsHudHidden;
  dom.crtStage.classList.toggle('hud-hidden', app.fsHudHidden);
}

// Bitbend Media Loader
function isBitbendMediaFile(file) {
  if (!file) return false;
  const type = String(file.type || '').toLowerCase();
  if (type.startsWith('image/') || type.startsWith('video/')) return true;
  return /\.(png|jpe?g|webp|gif|bmp|avif|mp4|webm|mov|m4v|ogv)$/i.test(file.name || '');
}

async function loadBitbendMediaFile(file) {
  if (!file) return;
  if (!isBitbendMediaFile(file)) {
    showToast('Drop an image or video file for the Bitbend Deck', 'warn');
    return;
  }
  if (app.mode === 'magenta') {
    await switchOperatingMode('both', false);
  }
  setActiveVizMode('bitbend');
  const bb = ensureVisualizer('bitbend');
  if (!bb || typeof bb.loadFile !== 'function') {
    showToast('Bitbend visualizer unavailable', 'err');
    return;
  }
  try {
    await bb.loadFile(file);
    app.bitbendHasMedia = true;
    dom.btnClearMedia.style.display = 'inline-flex';
    const st = typeof bb.getState === 'function' ? bb.getState() : null;
    handleBitbendStatusChange(st || { hasUserMedia: true, name: file.name });
    showToast(`Bitbend loaded: ${file.name}`, 'ok', 2400);
  } catch (err) {
    showToast(`Media load failed: ${err.message || err}`, 'err');
  }
}

// ==================== VFD MUSICAL READOUT UPDATE ====================
function updateBeatJewel(el, beatPhase, bpm, db, locked) {
  if (!el) return;
  const active = bpm >= 30 && db > -54;
  if (!active) {
    if (el._b !== 'off') {
      el._b = 'off';
      el.style.background = '#2b2114';
      el.style.boxShadow = 'none';
      el.style.transform = 'scale(1)';
    }
    return;
  }
  const ph = ((beatPhase % 1) + 1) % 1;
  const pulse = Math.pow(Math.max(0, 1 - ph * 2.4), 2);
  const key = `${Math.round(pulse * 12)}-${locked ? 1 : 0}`;
  if (el._b === key) return;
  el._b = key;

  const baseColor = locked ? '56, 217, 124' : '242, 157, 44';
  const alpha = (0.28 + pulse * 0.72).toFixed(2);
  const glow = (pulse * 12).toFixed(1);
  const scale = (1 + pulse * 0.25).toFixed(2);
  el.style.background = `rgba(${baseColor}, ${alpha})`;
  el.style.boxShadow = pulse > 0.12 ? `0 0 ${glow}px rgba(${baseColor}, 0.9)` : 'none';
  el.style.transform = `scale(${scale})`;
}

function updateMusicalVfd(frame, now) {
  // Update beat-phase jewel smoothly every rAF frame
  updateBeatJewel(dom.vfdBeatLed, frame.beatPhase, frame.bpm, frame.db, frame.bpmLocked);
  if (isVizFullscreen()) {
    updateBeatJewel(dom.fsBeatLed, frame.beatPhase, frame.bpm, frame.db, frame.bpmLocked);
  }

  // Throttle numeric & bar DOM updates cleanly (~22 Hz)
  if (now - app.lastVfdUpdateMs < VIZ_VFD_THROTTLE_MS) return;
  app.lastVfdUpdateMs = now;

  // Live Bitbend LSB / Warp % VFD telemetry
  if (app.activeVizMode === 'bitbend' && vizInstances.bitbend && typeof vizInstances.bitbend.getState === 'function') {
    const bbState = vizInstances.bitbend.getState();
    if (bbState && bbState.loaded) {
      handleBitbendStatusChange(bbState);
    }
  }

  const dbStr = formatDb(frame.db);
  const bpmStr = frame.bpm >= 30 ? `${Math.round(frame.bpm)}${frame.bpmLocked ? '' : '?'}` : '---';
  const chordStr = frame.chordLabel || '---';
  const keyScorePct = Math.round(clamp(frame.keyScore, 0, 1) * 100);
  const keyStr = frame.keyLabel && frame.keyLabel !== '---'
    ? `${frame.keyLabel} (${keyScorePct}%)`
    : '---';
  const pitchStr = frame.pitchHz >= 25 && frame.db > -55
    ? `${frame.pitchHz.toFixed(1)} Hz`
    : '--- Hz';

  setText(dom.vfdDb, dbStr);
  setText(dom.vfdBpm, bpmStr);
  setText(dom.vfdChord, chordStr);
  setText(dom.vfdKey, keyStr);
  setText(dom.vfdPitch, pitchStr);

  if (isVizFullscreen()) {
    setText(dom.fsMetricDb, dbStr);
    setText(dom.fsMetricBpm, `${bpmStr} BPM`);
    setText(dom.fsMetricChord, `CHORD ${chordStr}`);
    setText(dom.fsMetricKey, `KEY ${frame.keyLabel || '---'}`);
    setText(dom.fsMetricPitch, pitchStr);
  }

  // Mini phosphor bars (compositor-only transform: scaleX — zero layout recalcs!)
  const brightNorm = clamp(frame.centroid, 0, 1);
  const gritNorm = clamp(frame.grit, 0, 1);
  const polyNorm = clamp(frame.polyphony, 0, 1);
  const valClamped = clamp(frame.valence, -1, 1);

  setText(dom.valBright, `${Math.round(brightNorm * 100)}%`);
  const brightTf = `scaleX(${brightNorm.toFixed(3)})`;
  if (dom.barBright._tf !== brightTf) {
    dom.barBright._tf = brightTf;
    dom.barBright.style.transform = brightTf;
  }

  setText(dom.valGrit, `${Math.round(gritNorm * 100)}%`);
  const gritTf = `scaleX(${gritNorm.toFixed(3)})`;
  if (dom.barGrit._tf !== gritTf) {
    dom.barGrit._tf = gritTf;
    dom.barGrit.style.transform = gritTf;
  }

  setText(dom.valPoly, `${Math.round(polyNorm * 100)}%`);
  const polyTf = `scaleX(${polyNorm.toFixed(3)})`;
  if (dom.barPoly._tf !== polyTf) {
    dom.barPoly._tf = polyTf;
    dom.barPoly.style.transform = polyTf;
  }

  // Bipolar MOOD bar (MIN <-> MAJ) via compositor-only scaleX from center
  const moodMag = Math.abs(valClamped);
  let moodKind = 'neut';
  let moodTf = 'translateX(-1px) scaleX(0.03)';
  if (valClamped > 0.12) {
    moodKind = 'maj';
    moodTf = `scaleX(${moodMag.toFixed(3)})`;
    setText(dom.valMood, 'MAJ');
  } else if (valClamped < -0.12) {
    moodKind = 'min';
    moodTf = `scaleX(${(-moodMag).toFixed(3)})`;
    setText(dom.valMood, 'MIN');
  } else {
    setText(dom.valMood, 'NEUT');
  }

  if (dom.barMood._mk !== moodKind) {
    dom.barMood._mk = moodKind;
    if (moodKind === 'maj') {
      dom.barMood.style.background = 'linear-gradient(90deg, #c97f1d, #ffc461)';
    } else if (moodKind === 'min') {
      dom.barMood.style.background = 'linear-gradient(90deg, #4cc9f0, #8b6ce0)';
    } else {
      dom.barMood.style.background = '#6e6255';
    }
  }
  if (dom.barMood._tf !== moodTf) {
    dom.barMood._tf = moodTf;
    dom.barMood.style.transform = moodTf;
  }

  // Live ambient CRT hood phosphor bounce reflection (pure atmosphere, throttled ~22 Hz)
  const audioEnergy = clamp((frame.db + 58) / 42, 0, 1);
  let bounceRgb = '91, 232, 168';
  if (frame.peak >= 0.96 && app.activeVizMode === 'scope') {
    bounceRgb = '242, 126, 86';
  } else if (app.activeVizMode === 'scope') {
    bounceRgb = valClamped > 0.15 ? '136, 224, 146' : (valClamped < -0.15 ? '76, 212, 224' : '91, 232, 168');
  } else {
    bounceRgb = valClamped > 0.15 ? '242, 164, 72' : (valClamped < -0.15 ? '102, 198, 242' : '112, 230, 178');
  }
  const bounceAlpha = (0.05 + audioEnergy * 0.24).toFixed(2);
  if (dom.crtStage._brgb !== bounceRgb) {
    dom.crtStage._brgb = bounceRgb;
    dom.crtStage.style.setProperty('--crt-bounce-rgb', bounceRgb);
  }
  if (dom.crtStage._ba !== bounceAlpha) {
    dom.crtStage._ba = bounceAlpha;
    dom.crtStage.style.setProperty('--crt-bounce-alpha', bounceAlpha);
  }

  // Unit 03 kinetic neural inference filament seam pulse (active when Magenta RT-3 is engaged)
  if (app.mode !== 'visualizer' && dom.neuralFilamentCore) {
    const ph = ((frame.beatPhase % 1) + 1) % 1;
    const beatBoost = frame.bpm >= 30 && frame.db > -54 ? Math.pow(Math.max(0, 1 - ph * 2.2), 2) : 0;
    const drive = clamp(0.22 + audioEnergy * 0.56 + beatBoost * 0.34, 0.2, 1.0);
    updateNeuralFilament(drive);
  }
}

function updateNeuralFilament(drive) {
  const el = dom.neuralFilamentCore;
  if (!el) return;
  const clamped = clamp(drive, 0, 1);
  const scaleStr = `scaleX(${(0.30 + clamped * 0.70).toFixed(3)})`;
  const opStr = (0.20 + clamped * 0.78).toFixed(2);
  if (el._tf !== scaleStr) {
    el._tf = scaleStr;
    el.style.transform = scaleStr;
  }
  if (el._op !== opStr) {
    el._op = opStr;
    el.style.opacity = opStr;
  }
}

// ==================== 60 FPS VISUALIZER rAF + /api/viz LOOP ====================
function vizTick(now) {
  if (app.mode === 'magenta' || document.hidden) {
    app.vizRafId = 0;
    return;
  }

  // Max 1 in-flight binary fetch synced cleanly with rAF
  if (!app.vizFrozen && !app.vizFetchInFlight && app.connected) {
    app.vizFetchInFlight = true;
    api.fetchVizFrame(1200)
      .catch(() => null)
      .finally(() => {
        app.vizFetchInFlight = false;
      });
  }

  const frame = api.getVizFrame();
  const viz = vizInstances[app.activeVizMode];
  if (viz && typeof viz.render === 'function') {
    try {
      if (app.activeVizMode === 'bitbend') {
        viz.render(frame, { frozen: app.vizFrozen });
      } else {
        viz.render(frame, { autoScale: app.vizAutoScale, frozen: app.vizFrozen });
      }
    } catch (err) {
      // Keep rack loop alive if visualizer throws on transient sizing
      console.error('[GenJam] Visualizer render error:', err);
    }
  }

  if (!app.vizFrozen) {
    updateMusicalVfd(frame, now);
  }

  app.vizRafId = requestAnimationFrame(vizTick);
}

function startVizLoop() {
  if (app.vizRafId || document.hidden || app.mode === 'magenta') return;
  app.vizRafId = requestAnimationFrame(vizTick);
}

function stopVizLoop() {
  if (app.vizRafId) {
    cancelAnimationFrame(app.vizRafId);
    app.vizRafId = 0;
  }
}

// ==================== UNIT 03: ROLE MATRIX, PRESETS & STYLE ====================
function parseRoleFlags(roleStr) {
  const r = String(roleStr || 'masked').toLowerCase();
  if (r === 'masked') return { bass: false, drums: false, other: false, masked: true };
  const parts = r.split('+');
  const bass = parts.includes('bass');
  const drums = parts.includes('drums');
  const other = parts.includes('other');
  const masked = !bass && !drums && !other;
  return { bass, drums, other, masked };
}

function composeRoleString(flags) {
  if (flags.masked) return 'masked';
  const out = [];
  if (flags.bass) out.push('bass');
  if (flags.drums) out.push('drums');
  if (flags.other) out.push('other');
  return out.length > 0 ? out.join('+') : 'masked';
}

function renderRoleMatrix(roleStr) {
  app.currentRole = roleStr || 'masked';
  const f = parseRoleFlags(app.currentRole);
  setClass(dom.roleBass, f.bass ? 'role-pad active-bass' : 'role-pad');
  setClass(dom.roleDrums, f.drums ? 'role-pad active-drums' : 'role-pad');
  setClass(dom.roleOther, f.other ? 'role-pad active-other' : 'role-pad');
  setClass(dom.roleMasked, f.masked ? 'role-pad active-masked' : 'role-pad');
  setText(dom.roleActivePill, app.currentRole);
  setClass(dom.roleActivePill, f.masked ? 'pill pill-muted mono' : 'pill pill-amber mono');
}

function handleRoleClick(stem) {
  let nextRole;
  if (stem === 'masked') {
    nextRole = 'masked';
  } else {
    const f = parseRoleFlags(app.currentRole);
    f.masked = false;
    f[stem] = !f[stem];
    nextRole = composeRoleString(f);
  }
  app.roleGraceUntil = performance.now() + 600;
  renderRoleMatrix(nextRole);
  sendParamsImmediate({ role: nextRole })
    .then(() => showToast(`Role -> ${nextRole}`, 'ok', 2000))
    .catch((err) => showToast(`Role change failed: ${err.message}`, 'err'));
}

function renderPresets(list) {
  const presets = Array.isArray(list) && list.length > 0 ? list : FALLBACK_PRESETS;
  app.presets = presets;
  dom.presetGrid.innerHTML = '';

  presets.forEach((p, idx) => {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'preset-pad';
    btn.dataset.preset = p.name;
    const shortcutNum = idx < 9 ? String(idx + 1) : (idx === 9 ? '0' : '');
    const tipLines = [
      `${p.name.toUpperCase()}${shortcutNum ? ` [${shortcutNum}]` : ''}`,
      p.description || '',
      `Role: ${p.role || 'masked'}`,
      p.style ? `Style: "${p.style}"` : '',
      `Guidance: ${p.guidance} | Guitar Follow: ${p.audio_guidance} | Role Lock: ${p.role_guidance} | RVQ: ${p.rvq}`,
    ].filter(Boolean);
    btn.title = tipLines.join('\n');

    const top = document.createElement('div');
    top.className = 'preset-pad-top';

    const nameEl = document.createElement('span');
    nameEl.className = 'preset-name';
    nameEl.textContent = p.name;

    const badges = document.createElement('span');
    badges.className = 'preset-badges';

    if (shortcutNum) {
      const keyEl = document.createElement('span');
      keyEl.className = 'kbd-hint';
      keyEl.textContent = shortcutNum;
      badges.appendChild(keyEl);
    }

    const roleEl = document.createElement('span');
    roleEl.className = 'preset-role-tag';
    roleEl.textContent = shortRoleTag(p.role);
    badges.appendChild(roleEl);

    const descEl = document.createElement('span');
    descEl.className = 'preset-desc';
    descEl.textContent = p.description || p.style || '';

    top.appendChild(nameEl);
    top.appendChild(badges);
    btn.appendChild(top);
    btn.appendChild(descEl);

    btn.addEventListener('click', () => triggerPreset(p, btn));
    dom.presetGrid.appendChild(btn);
  });

  if (app.lastState && app.lastState.params) {
    highlightActivePreset(app.lastState.params.active_preset);
  }
}

function highlightActivePreset(activeName) {
  const norm = (activeName || '').toLowerCase();
  setText(dom.activePresetLabel, norm ? `PRESET: ${norm.toUpperCase()}` : 'PRESET: CUSTOM');
  setClass(dom.activePresetLabel, norm ? 'pill pill-amber mono' : 'pill pill-muted mono');

  const pads = dom.presetGrid.children;
  for (let i = 0; i < pads.length; i++) {
    const pad = pads[i];
    const isAct = norm !== '' && pad.dataset.preset.toLowerCase() === norm;
    pad.classList.toggle('active', isAct);
  }
}

async function triggerPreset(preset, btnEl) {
  if (!preset || !preset.name) return;
  if (btnEl) btnEl.classList.add('loading');

  app.styleDirty = false;
  dom.styleText.classList.remove('dirty');
  dom.styleDirtyHint.classList.remove('visible');
  app.styleGraceUntil = 0;
  app.roleGraceUntil = 0;
  Object.keys(app.sliderGuards).forEach((k) => {
    app.sliderGuards[k].graceUntil = 0;
  });

  highlightActivePreset(preset.name);
  if (preset.role) renderRoleMatrix(preset.role);
  if (typeof preset.style === 'string') dom.styleText.value = preset.style;

  try {
    const res = await api.postPreset(preset.name);
    const ms = num(res.encode_ms, -1);
    if (ms >= 0) {
      const msStr = Math.round(ms);
      showEncodeFeedback(`Encoded in ${msStr} ms`);
      showToast(`Preset -> ${preset.name} (${msStr} ms)`, 'ok');
    } else {
      showToast(`Preset -> ${preset.name}`, 'ok');
    }
  } catch (err) {
    showToast(`Preset failed: ${err.message}`, 'err');
  } finally {
    if (btnEl) btnEl.classList.remove('loading');
  }
}

async function applyTextStyle(textVal) {
  const text = String(textVal || '').trim();
  const useMapper = !!dom.chkUseMapper.checked;
  dom.btnApplyStyle.disabled = true;
  dom.btnApplyStyle.textContent = 'ENCODING...';
  app.styleDirty = false;
  dom.styleText.classList.remove('dirty');
  dom.styleDirtyHint.classList.remove('visible');
  app.styleGraceUntil = performance.now() + 1200;

  try {
    const res = await api.postStyle(text, useMapper);
    const ms = num(res.encode_ms, -1);
    if (text === '') {
      showEncodeFeedback('Style cleared (masked)');
      showToast('Style prompt cleared', 'info');
    } else if (ms >= 0) {
      const msStr = Math.round(ms);
      showEncodeFeedback(`Encoded in ${msStr} ms`);
      showToast(`Style encoded in ${msStr} ms`, 'ok');
    } else {
      showToast('Style prompt applied', 'ok');
    }
  } catch (err) {
    showToast(`Style apply failed: ${err.message}`, 'err');
  } finally {
    dom.btnApplyStyle.disabled = false;
    dom.btnApplyStyle.textContent = 'APPLY';
  }
}

async function uploadStyleWav(file) {
  if (!file) return;
  if (file.size === 0) {
    showToast('Selected WAV file is empty', 'err');
    return;
  }
  if (file.size > 64 * 1024 * 1024) {
    showToast('WAV file too large (max 64 MB)', 'err');
    return;
  }
  dom.btnBrowseWav.disabled = true;
  dom.btnBrowseWav.textContent = 'ENCODING...';
  try {
    const data = await api.uploadStyleRef(file);
    const refName = data.name || file.name;
    const ms = num(data.encode_ms, -1);
    if (ms >= 0) {
      const msStr = Math.round(ms);
      showEncodeFeedback(`Audio ref in ${msStr} ms`);
      showToast(`Audio ref loaded: ${refName} (${msStr} ms)`, 'ok');
    } else {
      showToast(`Audio ref loaded: ${refName}`, 'ok');
    }
  } catch (err) {
    showToast(`Audio ref failed: ${err.message}`, 'err');
  } finally {
    dom.btnBrowseWav.disabled = false;
    dom.btnBrowseWav.textContent = 'BROWSE .WAV';
    dom.wavFileInput.value = '';
  }
}

// ==================== UNIT 04: MIXER & REEL-TO-REEL ====================
function renderInputChannel(ch) {
  app.inputChannel = ch || 'stereo';
  dom.inputChannelGroup.querySelectorAll('.seg-btn').forEach((b) => {
    b.classList.toggle('active', b.dataset.ch === app.inputChannel);
  });
}

function highlightQuickInputGain(gain) {
  document.querySelectorAll('.quick-gain').forEach((b) => {
    const g = parseFloat(b.dataset.gain);
    const match = Math.abs(g - gain) < 0.06;
    b.classList.toggle('hw-btn-amber', match);
  });
}

function updateMuteButton(wetGain) {
  app.currentWetGain = wetGain;
  const isMuted = wetGain <= 0.001;
  if (!isMuted) {
    app.lastNonZeroWet = wetGain;
  }
  setText(dom.btnMuteWetText, isMuted ? 'UNMUTE' : 'MUTE');
  setClass(dom.btnMuteWet, isMuted ? 'hw-btn hw-btn-sm hw-btn-red' : 'hw-btn hw-btn-sm');
  if (!app.inApplyState) {
    syncPatchCableVisuals(false);
  }
}

function toggleMuteWet() {
  const cur = parseFloat(dom.slWetGain.value) || 0;
  const next = cur <= 0.001 ? (app.lastNonZeroWet > 0.05 ? app.lastNonZeroWet : 1.4) : 0.0;
  app.sliderGuards.wet_gain.graceUntil = performance.now() + SLIDER_GRACE_MS;
  dom.slWetGain.value = String(next);
  setText(dom.valWetGain, `${next.toFixed(2)}x`);
  updateMuteButton(next);
  sendParamsImmediate({ wet_gain: next })
    .then(() => showToast(next === 0 ? 'Band muted' : `Band volume ${next.toFixed(2)}x`, 'info', 1800))
    .catch((err) => showToast(`Mute failed: ${err.message}`, 'err'));
}

function renderListenButton(isListening) {
  app.listenState = !!isListening;
  setText(dom.btnListenText, app.listenState ? 'LISTEN: ON' : 'FREE-RUN');
  setClass(dom.btnListen, app.listenState ? 'hw-btn hw-btn-green' : 'hw-btn hw-btn-cyan');
  setClass(dom.listenLed, app.listenState ? 'jewel-led on-green' : 'jewel-led on-cyan');
  if (!app.inApplyState) {
    syncPatchCableVisuals(false);
  }
}

async function toggleListen() {
  if (app.mode === 'visualizer') return;
  const next = !app.listenState;
  app.listenGraceUntil = performance.now() + 650;
  renderListenButton(next);
  try {
    await sendParamsImmediate({ listen: next });
    showToast(next ? 'Listening to live guitar input' : 'Free-run mode (band plays independently)', 'info', 2200);
  } catch (err) {
    showToast(`Listen toggle failed: ${err.message}`, 'err');
  }
}

async function triggerResetGroove() {
  if (app.mode === 'visualizer') return;
  dom.btnReset.disabled = true;
  try {
    await api.postReset();
    showToast('Groove reset — fresh musical context', 'ok', 2200);
  } catch (err) {
    showToast(`Reset failed: ${err.message}`, 'err');
  } finally {
    dom.btnReset.disabled = app.mode === 'visualizer';
  }
}

function renderRecording(rec) {
  const r = rec || {};
  const wetActive = !!r.wet_active;
  const mixActive = !!r.mix_active;
  const anyActive = wetActive || mixActive;

  dom.reelDeck.classList.toggle('is-recording', anyActive);
  setText(dom.reelTallyText, anyActive ? 'REC ROLLING' : 'TAPE READY');

  dom.recWetCard.classList.toggle('recording', wetActive);
  setClass(dom.btnRecWet, wetActive ? 'hw-btn rec-btn hw-btn-red' : 'hw-btn rec-btn');
  setText(dom.btnRecWetLabel, wetActive ? 'STOP BAND' : 'REC BAND (WET)');
  setText(dom.recWetTime, formatDuration(r.wet_seconds));
  const wetBase = basename(r.wet_path);
  setText(dom.recWetFile, wetBase || (wetActive ? 'Recording...' : 'Ready'));
  dom.recWetFile.title = r.wet_path || '';

  dom.recMixCard.classList.toggle('recording', mixActive);
  setClass(dom.btnRecMix, mixActive ? 'hw-btn rec-btn hw-btn-red' : 'hw-btn rec-btn');
  setText(dom.btnRecMixLabel, mixActive ? 'STOP MIX' : 'REC FULL MIX');
  setText(dom.recMixTime, formatDuration(r.mix_seconds));
  const mixBase = basename(r.mix_path);
  setText(dom.recMixFile, mixBase || (mixActive ? 'Recording...' : 'Ready'));
  dom.recMixFile.title = r.mix_path || '';

  setText(dom.btnRecBoth, anyActive ? 'STOP ALL' : 'REC BOTH');
  setClass(dom.btnRecBoth, anyActive ? 'hw-btn hw-btn-sm hw-btn-red' : 'hw-btn hw-btn-sm');
}

async function toggleRecording(target) {
  const rec = (app.lastState && app.lastState.recording) || {};
  let action = 'start';
  if (target === 'wet') action = rec.wet_active ? 'stop' : 'start';
  else if (target === 'mix') action = rec.mix_active ? 'stop' : 'start';
  else if (target === 'both') action = (rec.wet_active || rec.mix_active) ? 'stop' : 'start';

  try {
    const res = await api.postRecord(target, action);
    if (res.recording) {
      if (app.lastState) app.lastState.recording = res.recording;
      renderRecording(res.recording);
    }
    if (action === 'start') {
      const label = target === 'wet' ? 'Band (Wet)' : (target === 'mix' ? 'Full Mix' : 'Band + Full Mix');
      showToast(`Tape rolling: ${label}`, 'warn');
    } else {
      const savedPath = target === 'wet'
        ? (res.recording && res.recording.wet_path)
        : (target === 'mix' ? (res.recording && res.recording.mix_path) : '');
      const fileNote = savedPath ? `: ${basename(savedPath)}` : '';
      showToast(`Recording saved${fileNote}`, 'ok', 4200);
    }
  } catch (err) {
    showToast(`Recording error: ${err.message}`, 'err');
  }
}

// ==================== UNIT 05: STUDIO PATCHBAY (AUDIO / SAMPLING / CUDA) ====================
function setRackDirty(section, dirty) {
  app.rackDirty[section] = !!dirty;
  if (section === 'audio') dom.audioDirtyDot.classList.toggle('visible', !!dirty);
  if (section === 'sampling') dom.samplingDirtyDot.classList.toggle('visible', !!dirty);
  if (section === 'engine') dom.engineDirtyDot.classList.toggle('visible', !!dirty);
}

function populateDeviceSelect(selectEl, devices, selectedIdx, fallbackName) {
  const prevVal = selectEl.value;
  selectEl.innerHTML = '';

  const autoOpt = document.createElement('option');
  autoOpt.value = '';
  autoOpt.textContent = 'Auto (Mustang LT / System Default)';
  selectEl.appendChild(autoOpt);

  let foundSelected = false;
  (devices || []).forEach((dev) => {
    const opt = document.createElement('option');
    opt.value = String(dev.index);
    const prefix = dev.is_mustang ? '[MUSTANG LT] ' : '';
    const rateStr = dev.native_rate ? `${(dev.native_rate / 1000).toFixed(dev.native_rate % 1000 === 0 ? 0 : 1)}kHz` : '';
    const chStr = dev.native_channels ? `${dev.native_channels}ch` : '';
    const meta = [rateStr, chStr].filter(Boolean).join(' ');
    const defTag = dev.is_default ? ' [DEFAULT]' : '';
    opt.textContent = `#${dev.index} ${prefix}${dev.name}${meta ? ` (${meta})` : ''}${defTag}`;
    selectEl.appendChild(opt);
    if (selectedIdx !== undefined && selectedIdx !== null && String(dev.index) === String(selectedIdx)) {
      foundSelected = true;
    }
  });

  if (foundSelected) {
    selectEl.value = String(selectedIdx);
  } else if (app.rackDirty.audio && prevVal !== '') {
    selectEl.value = prevVal;
  } else if (fallbackName && (!devices || devices.length === 0)) {
    const fb = document.createElement('option');
    fb.value = selectedIdx !== undefined && selectedIdx !== null ? String(selectedIdx) : '';
    fb.textContent = fallbackName;
    selectEl.appendChild(fb);
    selectEl.value = fb.value;
  }
}

function populateModelSelect(models, currentPath, currentName) {
  const prevVal = dom.selModel.value;
  dom.selModel.innerHTML = '';

  let matchedValue = null;
  const targetNorm = normPath(currentPath);
  const targetBase = basename(currentPath).toLowerCase();
  (models || []).forEach((m) => {
    const opt = document.createElement('option');
    opt.value = m.path;
    const sizeStr = Number.isFinite(m.size_mb)
      ? (m.size_mb >= 1024 ? `${(m.size_mb / 1024).toFixed(2)} GB` : `${Math.round(m.size_mb)} MB`)
      : '';
    opt.textContent = sizeStr ? `${m.name} (${sizeStr})` : m.name;
    dom.selModel.appendChild(opt);
    if (currentPath && !matchedValue) {
      if (m.path === currentPath || normPath(m.path) === targetNorm || basename(m.path).toLowerCase() === targetBase) {
        matchedValue = m.path;
      }
    }
  });

  if (currentPath && !matchedValue) {
    const opt = document.createElement('option');
    opt.value = currentPath;
    opt.textContent = currentName || basename(currentPath);
    dom.selModel.appendChild(opt);
    matchedValue = currentPath;
  }

  if (!app.rackDirty.engine && matchedValue) {
    dom.selModel.value = matchedValue;
  } else if (app.rackDirty.engine && prevVal && hasOptionValue(dom.selModel, prevVal)) {
    dom.selModel.value = prevVal;
  }
}

async function loadPresets() {
  try {
    const data = await api.getPresets(4000);
    renderPresets(data.presets);
  } catch (_) {
    if (app.presets.length === 0) renderPresets(FALLBACK_PRESETS);
  }
}

async function loadDevices(showFeedback = false) {
  dom.btnRefreshDevices.disabled = true;
  try {
    const data = await api.getDevices(5000);
    app.devices.capture = Array.isArray(data.capture) ? data.capture : [];
    app.devices.render = Array.isArray(data.render) ? data.render : [];
    const aud = (app.lastState && app.lastState.audio) || {};
    if (!app.rackDirty.audio) {
      populateDeviceSelect(dom.selInputDevice, app.devices.capture, aud.input_index, aud.input_name);
      populateDeviceSelect(dom.selOutputDevice, app.devices.render, aud.output_index, aud.output_name);
    } else {
      populateDeviceSelect(dom.selInputDevice, app.devices.capture, undefined, aud.input_name);
      populateDeviceSelect(dom.selOutputDevice, app.devices.render, undefined, aud.output_name);
    }
    if (showFeedback) {
      showToast(`Devices refreshed (${app.devices.capture.length} in / ${app.devices.render.length} out)`, 'info', 2200);
    }
  } catch (err) {
    if (showFeedback) showToast(`Device refresh failed: ${err.message}`, 'err');
  } finally {
    dom.btnRefreshDevices.disabled = false;
  }
}

async function loadModels() {
  try {
    const data = await api.getModels(5000);
    app.models = Array.isArray(data.models) ? data.models : [];
    const eng = (app.lastState && app.lastState.engine) || {};
    populateModelSelect(app.models, eng.model_path, eng.model_name);
  } catch (_) {
    // Wait quietly until connected
  }
}

async function applyAudioSettings() {
  dom.btnApplyAudio.disabled = true;
  const payload = {
    input: dom.selInputDevice.value,
    output: dom.selOutputDevice.value,
    buffer_frames: parseInt(dom.slBufferFrames.value, 10) || 2,
    input_channel: app.inputChannel,
  };
  try {
    await api.postAudio(payload);
    setRackDirty('audio', false);
    app.rackGraceUntil.audio = performance.now() + 800;
    showToast('Audio devices & buffer applied', 'ok');
  } catch (err) {
    showToast(`Audio apply failed: ${err.message}`, 'err');
  } finally {
    dom.btnApplyAudio.disabled = false;
  }
}

async function applySamplingSettings() {
  dom.btnApplySampling.disabled = true;
  const temperature = clamp(parseFloat(dom.slTemperature.value) || 0, 0, 2);
  const top_k = clamp(parseInt(dom.numTopK.value, 10) || 0, 0, 1024);
  const seed = Math.max(0, Math.floor(Number(dom.numSeed.value) || 0));
  dom.numTopK.value = String(top_k);
  dom.numSeed.value = String(seed);

  try {
    await api.postSampling({ temperature, top_k, seed });
    setRackDirty('sampling', false);
    app.rackGraceUntil.sampling = performance.now() + 700;
    showToast(`Sampling applied (T=${temperature.toFixed(2)}, TopK=${top_k}, Seed=${seed})`, 'ok');
  } catch (err) {
    showToast(`Sampling apply failed: ${err.message}`, 'err');
  } finally {
    dom.btnApplySampling.disabled = false;
  }
}

function updateReloadVisuals(isReloading, customMsg) {
  dom.headerReloadBadge.classList.toggle('visible', !!isReloading);
  dom.reloadOverlay.classList.toggle('visible', !!isReloading);
  if (customMsg) setText(dom.reloadModalSub, customMsg);
}

async function reloadEngine() {
  const payload = {
    weight_type: dom.selWeightType.value,
    codec_f16_mode: dom.selCodecF16.value,
    gpu_threads: clamp(parseInt(dom.slGpuThreads.value, 10) || 6, 2, 12),
  };
  if (dom.selModel.value) {
    payload.model_path = dom.selModel.value;
  }
  app.localReloading = true;
  updateReloadVisuals(true, `Loading ${basename(payload.model_path) || 'model'} (${payload.weight_type}, codec FP16: ${payload.codec_f16_mode})...`);
  dom.btnReloadEngine.disabled = true;
  try {
    const res = await api.reloadEngine(payload);
    setRackDirty('engine', false);
    app.rackGraceUntil.engine = performance.now() + 1000;
    const loadMs = Math.round(num(res.load_ms, 0));
    const warmMs = Math.round(num(res.warmup_ms, 0));
    showToast(`Model reloaded (load ${loadMs} ms · warmup ${warmMs} ms)`, 'ok', 4500);
  } catch (err) {
    showToast(`Model reload failed: ${err.message}`, 'err', 5000);
  } finally {
    app.localReloading = false;
    dom.btnReloadEngine.disabled = false;
    const serverReloading = !!(app.lastState && app.lastState.reloading);
    updateReloadVisuals(serverReloading);
  }
}

async function unloadGpuEngine() {
  dom.btnUnloadEngine.disabled = true;
  dom.btnEjectVramStandby.disabled = true;
  try {
    const res = await api.unloadEngine();
    app.gpuLoaded = false;
    if (res && res.mode) {
      app.modeGraceUntil = performance.now() + 800;
      applyModeVisuals(res.mode);
    } else {
      syncPatchCableVisuals();
    }
    showToast('CUDA engine ejected — GPU VRAM freed', 'ok', 3600);
  } catch (err) {
    showToast(`GPU eject failed: ${err.message}`, 'err');
  } finally {
    dom.btnUnloadEngine.disabled = false;
    dom.btnEjectVramStandby.disabled = false;
  }
}

// ==================== INITIALIZE ROTARY KNOBS & LIVE FADERS ====================
const liveControls = {
  guidance: bindLiveKnob({
    containerEl: dom.knobGuidance,
    paramKey: 'guidance',
    min: -1.0,
    max: 4.0,
    step: 0.2,
    defaultValue: 1.4,
    accent: 'amber',
    label: 'Style Guidance',
    bipolar: true,
    parse: (v) => Math.round(parseFloat(v) * 10) / 10,
    format: (v) => setText(dom.valGuidance, v.toFixed(1)),
  }),
  audio_guidance: bindLiveKnob({
    containerEl: dom.knobAudioGuidance,
    paramKey: 'audio_guidance',
    min: 0.0,
    max: 2.0,
    step: 0.1,
    defaultValue: 0.6,
    accent: 'green',
    label: 'Guitar Follow',
    bipolar: false,
    parse: (v) => Math.round(parseFloat(v) * 100) / 100,
    format: (v) => {
      const str = Math.abs(v * 10 - Math.round(v * 10)) > 0.01 ? v.toFixed(2) : v.toFixed(1);
      setText(dom.valAudioGuidance, str);
    },
  }),
  role_guidance: bindLiveKnob({
    containerEl: dom.knobRoleGuidance,
    paramKey: 'role_guidance',
    min: -1.0,
    max: 4.0,
    step: 0.2,
    defaultValue: 3.6,
    accent: 'copper',
    label: 'Role Lock',
    bipolar: true,
    parse: (v) => Math.round(parseFloat(v) * 10) / 10,
    format: (v) => setText(dom.valRoleGuidance, v.toFixed(1)),
  }),
  rvq: bindLiveKnob({
    containerEl: dom.knobRvq,
    paramKey: 'rvq',
    min: 0,
    max: 12,
    step: 1,
    defaultValue: 6,
    accent: 'cyan',
    label: 'Style Detail RVQ',
    bipolar: false,
    parse: (v) => clamp(parseInt(v, 10) || 0, 0, 12),
    format: (v) => setText(dom.valRvq, `${v} / 12`),
  }),
  input_gain: bindLiveSlider({
    el: dom.slInputGain,
    paramKey: 'input_gain',
    parse: (v) => Math.round(parseFloat(v) * 10) / 10,
    format: (v) => setText(dom.valInputGain, `${v.toFixed(1)}x (${formatGainDb(v)})`),
    onLocalUpdate: (v) => highlightQuickInputGain(v),
  }),
  wet_gain: bindLiveSlider({
    el: dom.slWetGain,
    paramKey: 'wet_gain',
    parse: (v) => Math.round(parseFloat(v) * 100) / 100,
    format: (v) => setText(dom.valWetGain, `${v.toFixed(2)}x`),
    onLocalUpdate: (v) => updateMuteButton(v),
  }),
  dry_gain: bindLiveSlider({
    el: dom.slDryGain,
    paramKey: 'dry_gain',
    parse: (v) => Math.round(parseFloat(v) * 100) / 100,
    format: (v) => setText(dom.valDryGain, `${v.toFixed(2)}x`),
    onLocalUpdate: (v) => {
      app.currentDryGain = v;
      if (!app.inApplyState) {
        syncPatchCableVisuals(false);
      }
    },
  }),
};

// Bitbend Rotary Warp Knob (0.2..2.5)
liveControls.bitbend_warp = new RotaryKnob(dom.knobBitbendWarp, {
  min: 0.2,
  max: 2.5,
  step: 0.05,
  value: 1.0,
  defaultValue: 1.0,
  accent: 'cyan',
  size: 'sm',
  label: 'Bitbend Warp Intensity',
  format: (v) => `${v.toFixed(2)}x`,
  onInput: (v) => {
    app.bitbendWarp = v;
    setText(dom.valBitbendWarp, `${v.toFixed(2)}x`);
    if (vizInstances.bitbend && typeof vizInstances.bitbend.setIntensity === 'function') {
      vizInstances.bitbend.setIntensity(v);
    }
  },
  onReset: (v) => {
    app.bitbendWarp = v;
    setText(dom.valBitbendWarp, `${v.toFixed(2)}x`);
    if (vizInstances.bitbend && typeof vizInstances.bitbend.setIntensity === 'function') {
      vizInstances.bitbend.setIntensity(v);
    }
  },
});

// ==================== APPLY /api/state TO RACK UI ====================
function applyState(state) {
  app.lastState = state;
  app.inApplyState = true;
  try {
    const now = performance.now();

    const m = state.meters || {};
    const t = state.timing || {};
    const v = state.vram || {};
    const r = state.rings || {};
    const p = state.params || {};
    const a = state.audio || {};
    const e = state.engine || {};
    const rec = state.recording || {};

    // Operating mode sync
    const rawMode = state.mode ?? null;
    if (rawMode && now >= app.modeGraceUntil) {
      const serverMode = normalizeMode(rawMode);
      if (serverMode !== app.mode) {
        applyModeVisuals(serverMode);
      }
    }

    // Viz signal tap sync
    const rawTap = state.viz_tap ?? null;
    if (rawTap !== null && rawTap !== undefined && now >= app.vizTapGraceUntil) {
      const serverTap = api.tapCodeToName(rawTap);
      if (serverTap !== app.vizTap) {
        renderVizTapSelection(serverTap);
      }
    }

    // Non-blocking Boot / Warmup Banner inside Unit 03
    const booting = Boolean(state.booting_engine);
    app.bootingEngine = booting;
    dom.bootBanner.classList.toggle('visible', booting);

    // GPU Loaded status & Standby Plate VRAM text
    const loaded = typeof state.engine_loaded === 'boolean'
      ? state.engine_loaded
      : (v.available ? num(v.used_mb, 0) > 256 : true);
    app.gpuLoaded = loaded;

    if (v.available) {
      const usedGb = (num(v.used_mb, 0) / 1024).toFixed(2);
      const totGb = (num(v.total_mb, 0) / 1024).toFixed(1);
      setText(
        dom.magentaStandbyVram,
        loaded
          ? `GPU warm in standby (${usedGb} / ${totGb} GB VRAM) — instant resume or eject to free VRAM`
          : `GPU model ejected (${usedGb} / ${totGb} GB system VRAM) — Power On will reload CUDA engine`
      );
    } else {
      setText(dom.magentaStandbyVram, loaded ? 'CUDA engine warm in standby' : 'CUDA engine unloaded');
    }
    dom.btnEjectVramStandby.disabled = !loaded || booting;
    dom.btnUnloadEngine.disabled = !loaded || booting;

    // Explicit Reload modal (NOT triggered for non-blocking initial boot!)
    updateReloadVisuals(app.localReloading || !!state.reloading);

    // Backend Error Banner
    const errText = (state.error || '').trim();
    if (errText && errText !== app.dismissedErrorText) {
      setText(dom.errorBannerText, errText);
      dom.errorBanner.classList.add('visible');
    } else if (!errText) {
      app.dismissedErrorText = '';
      dom.errorBanner.classList.remove('visible');
    }

    // Mustang LT header badge & dynamic default input gain for double-click reset
    const isMustang = !!a.input_is_mustang;
    dom.mustangHeaderBadge.classList.toggle('visible', isMustang);
    const desiredInDefault = isMustang ? '3.0' : '1.0';
    if (dom.slInputGain.dataset.default !== desiredInDefault) {
      dom.slInputGain.dataset.default = desiredInDefault;
    }

    // ---- DUAL BRIDGE VU METERS ----
    const inSmooth = num(m.in_smooth_db, num(m.in_peak_db, -120));
    const inHold = num(m.in_hold_db, num(m.in_peak_db, -120));
    const inRms = num(m.in_rms_db, -120);
    updateVuMeter(dom.inVuMask, dom.inVuPeak, inSmooth, inHold);
    setText(dom.inDbVal, formatDb(inSmooth));
    setText(dom.inRmsVal, `RMS ${formatDb(inRms)}`);

    const inStatus = String(m.in_status || 'silent').toLowerCase();
    if (inStatus === 'clip') {
      setText(dom.inStatusPill, 'HOT / CLIP!');
      setClass(dom.inStatusPill, 'pill pill-red');
    } else if (inStatus === 'ok') {
      setText(dom.inStatusPill, 'GUITAR OK');
      setClass(dom.inStatusPill, 'pill pill-green');
    } else if (inStatus === 'low') {
      setText(dom.inStatusPill, 'LOW — BOOST IN GAIN');
      setClass(dom.inStatusPill, 'pill pill-amber');
    } else {
      setText(dom.inStatusPill, 'NO SIGNAL');
      setClass(dom.inStatusPill, 'pill pill-muted');
    }

    const outSmooth = num(m.out_smooth_db, num(m.out_peak_db, -120));
    const outHold = num(m.out_hold_db, num(m.out_peak_db, -120));
    updateVuMeter(dom.outVuMask, dom.outVuPeak, outSmooth, outHold);
    setText(dom.outDbVal, formatDb(outSmooth));
    setText(dom.outPeakVal, `PK ${formatDb(outHold)}`);

    if (app.mode === 'magenta') {
      const magEnergy = clamp((Math.max(inSmooth, outSmooth) + 58) / 42, 0, 1);
      updateNeuralFilament(0.24 + magEnergy * 0.72);
    }

    if (app.mode === 'visualizer') {
      setText(dom.outStatusPill, 'STANDBY');
      setClass(dom.outStatusPill, 'pill pill-muted');
    } else if (booting) {
      setText(dom.outStatusPill, 'WARMING');
      setClass(dom.outStatusPill, 'pill pill-amber');
    } else if (m.render_primed) {
      setText(dom.outStatusPill, 'PRIMED');
      setClass(dom.outStatusPill, 'pill pill-green');
    } else {
      setText(dom.outStatusPill, 'BUFFERING');
      setClass(dom.outStatusPill, 'pill pill-amber');
    }

    // ---- GPU TELEMETRY VFD STRIP ----
    const avgMs = num(t.avg_ms, 0);
    const encMs = num(t.enc_ms, 0);
    const tfMs = num(t.tf_ms, 0);
    const decMs = num(t.dec_ms, 0);
    const rtf = num(t.rtf, 0);
    setText(dom.teleAvgMs, `${avgMs.toFixed(1)} ms`);
    setText(dom.teleBreakdown, `(${encMs.toFixed(1)}/${tfMs.toFixed(1)}/${decMs.toFixed(1)})`);
    const frameTip = `enc: ${encMs.toFixed(1)} ms | tf: ${tfMs.toFixed(1)} ms | dec: ${decMs.toFixed(1)} ms\np50: ${num(t.p50_ms, 0).toFixed(1)} ms | p95: ${num(t.p95_ms, 0).toFixed(1)} ms | max: ${num(t.max_ms, 0).toFixed(1)} ms\nLoad: ${Math.round(num(t.load_ms, 0))} ms | Warmup: ${Math.round(num(t.warmup_ms, 0))} ms`;
    if (dom.teleFrameWrap._tip !== frameTip) {
      dom.teleFrameWrap._tip = frameTip;
      dom.teleFrameWrap.title = frameTip;
    }

    setText(dom.teleRtf, `${rtf.toFixed(2)}x`);
    if (rtf <= 0 || app.mode === 'visualizer') {
      setClass(dom.teleRtf, 'pill pill-muted mono');
    } else if (rtf < 0.92) {
      setClass(dom.teleRtf, 'pill pill-green mono');
    } else if (rtf <= 1.0) {
      setClass(dom.teleRtf, 'pill pill-amber mono');
    } else {
      setClass(dom.teleRtf, 'pill pill-red mono');
    }

    if (v.available) {
      const usedGb = num(v.used_mb, 0) / 1024;
      const totGb = num(v.total_mb, 0) / 1024;
      setText(dom.teleVram, `${usedGb.toFixed(1)}/${totGb.toFixed(1)}G`);
      const vTip = `Used: ${Math.round(num(v.used_mb, 0))} MB | Free: ${Math.round(num(v.free_mb, 0))} MB | Total: ${Math.round(num(v.total_mb, 0))} MB`;
      if (dom.teleVramWrap._tip !== vTip) {
        dom.teleVramWrap._tip = vTip;
        dom.teleVramWrap.title = vTip;
      }
    } else {
      setText(dom.teleVram, 'N/A');
    }

    const underruns = Math.round(num(r.underruns, 0));
    const overruns = Math.round(num(r.overruns, 0));
    setText(dom.teleXrun, `U:${underruns} O:${overruns}`);
    setClass(
      dom.teleXrun,
      (underruns === 0 && overruns === 0)
        ? 'pill pill-green mono'
        : ((underruns > 5 || overruns > 5) ? 'pill pill-red mono' : 'pill pill-amber mono')
    );
    const capRing = Math.round(num(r.capture_frames, 0));
    const renRing = Math.round(num(r.render_frames, 0));
    const ringTip = `Capture Ring: ${capRing} smp (${Math.round(capRing / 48)} ms) | Render Ring: ${renRing} smp (${Math.round(renRing / 48)} ms) | Underruns: ${underruns} | Overruns: ${overruns}`;
    if (dom.teleRingWrap._tip !== ringTip) {
      dom.teleRingWrap._tip = ringTip;
      dom.teleRingWrap.title = ringTip;
    }

    setText(dom.footerFrames, `Frames: ${Math.round(num(t.total_frames, 0))}`);

    // ---- LISTEN, PRESETS & ROLES ----
    if (now >= app.listenGraceUntil && typeof p.listen === 'boolean') {
      renderListenButton(p.listen);
    }
    highlightActivePreset(p.active_preset || '');
    if (now >= app.roleGraceUntil && p.role) {
      renderRoleMatrix(p.role);
    }

    // ---- STYLE PROMPT & WAV REFERENCE ----
    const styleSrc = String(p.style_source || 'masked').toLowerCase();
    if (styleSrc === 'audio') {
      setText(dom.styleSourcePill, 'AUDIO REF');
      setClass(dom.styleSourcePill, 'pill pill-cyan mono');
    } else if (styleSrc === 'text') {
      setText(dom.styleSourcePill, 'TEXT');
      setClass(dom.styleSourcePill, 'pill pill-amber mono');
    } else {
      setText(dom.styleSourcePill, 'MASKED');
      setClass(dom.styleSourcePill, 'pill pill-muted mono');
    }

    const styleFocused = document.activeElement === dom.styleText;
    if (!styleFocused && !app.styleDirty && now >= app.styleGraceUntil && typeof p.style === 'string') {
      if (dom.styleText.value !== p.style) {
        dom.styleText.value = p.style;
      }
    }

    if (now >= app.mapperGraceUntil && typeof p.use_mapper === 'boolean') {
      dom.chkUseMapper.checked = p.use_mapper;
    }

    const hasAudioRef = styleSrc === 'audio' && !!(p.style_ref_name);
    dom.wavDropzone.classList.toggle('has-ref', hasAudioRef);
    dom.btnClearWav.style.display = hasAudioRef ? 'inline-flex' : 'none';
    if (hasAudioRef) {
      setText(dom.wavBadge, 'ACTIVE TAPE');
      setClass(dom.wavBadge, 'pill pill-cyan');
      setText(dom.wavStatusText, p.style_ref_name);
      setClass(dom.wavStatusText, 'wav-ref-name mono');
    } else {
      setText(dom.wavBadge, 'WAV TAPE');
      setClass(dom.wavBadge, 'pill pill-muted');
      setText(dom.wavStatusText, 'Drop a .wav style reference here or browse');
      setClass(dom.wavStatusText, '');
    }

    // ---- LIVE KNOBS & MIXER FADERS ----
    liveControls.guidance.syncFromServer(num(p.guidance, NaN));
    liveControls.audio_guidance.syncFromServer(num(p.audio_guidance, NaN));
    liveControls.role_guidance.syncFromServer(num(p.role_guidance, NaN));
    liveControls.rvq.syncFromServer(num(p.rvq, NaN));
    liveControls.input_gain.syncFromServer(num(p.input_gain, NaN));
    liveControls.wet_gain.syncFromServer(num(p.wet_gain, NaN));
    liveControls.dry_gain.syncFromServer(num(p.dry_gain, NaN));

    if (now >= app.channelGraceUntil && p.input_channel) {
      renderInputChannel(p.input_channel);
    }

    // ---- RECORDING ----
    renderRecording(rec);

    // ---- STUDIO PATCHBAY ----
    const inRate = num(a.input_native_rate, 0);
    const outRate = num(a.output_native_rate, 0);
    setText(dom.inputRateInfo, inRate ? `${(inRate / 1000).toFixed(inRate % 1000 === 0 ? 0 : 1)} kHz${isMustang ? ' · MUSTANG' : ''}` : '--');
    setText(dom.outputRateInfo, outRate ? `${(outRate / 1000).toFixed(outRate % 1000 === 0 ? 0 : 1)} kHz` : '--');

    if (!app.rackDirty.audio && now >= app.rackGraceUntil.audio) {
      if (a.input_index !== undefined && a.input_index !== null) {
        const wantIn = String(a.input_index);
        if (hasOptionValue(dom.selInputDevice, wantIn) && document.activeElement !== dom.selInputDevice) {
          dom.selInputDevice.value = wantIn;
        }
      }
      if (a.output_index !== undefined && a.output_index !== null) {
        const wantOut = String(a.output_index);
        if (hasOptionValue(dom.selOutputDevice, wantOut) && document.activeElement !== dom.selOutputDevice) {
          dom.selOutputDevice.value = wantOut;
        }
      }
      const bf = clamp(Math.round(num(p.buffer_frames, 2)), 1, 8);
      if (document.activeElement !== dom.slBufferFrames) {
        dom.slBufferFrames.value = String(bf);
        setText(dom.valBufferFrames, `${bf}f (${bf * 40} ms)`);
      }
    }

    if (!app.rackDirty.sampling && now >= app.rackGraceUntil.sampling) {
      const temp = clamp(num(p.temperature, 1.0), 0, 2);
      if (document.activeElement !== dom.slTemperature) {
        dom.slTemperature.value = String(temp);
        setText(dom.valTemperature, temp === 0 ? '0.00 (greedy)' : temp.toFixed(2));
      }
      if (document.activeElement !== dom.numTopK && Number.isFinite(p.top_k)) {
        dom.numTopK.value = String(p.top_k);
      }
      if (document.activeElement !== dom.numSeed && Number.isFinite(p.seed)) {
        dom.numSeed.value = String(p.seed);
      }
    }

    if (!app.rackDirty.engine && now >= app.rackGraceUntil.engine) {
      if (e.model_path) {
        const matched = findMatchingModelOptionValue(dom.selModel, e.model_path);
        if (!matched) {
          populateModelSelect(app.models, e.model_path, e.model_name);
        } else if (document.activeElement !== dom.selModel) {
          dom.selModel.value = matched;
        }
      }
      if (e.codec_f16_mode && document.activeElement !== dom.selCodecF16) {
        dom.selCodecF16.value = e.codec_f16_mode;
      }
      if (e.weight_type && document.activeElement !== dom.selWeightType) {
        dom.selWeightType.value = e.weight_type;
      }
      const gt = clamp(Math.round(num(e.gpu_threads, 6)), 2, 12);
      if (document.activeElement !== dom.slGpuThreads) {
        dom.slGpuThreads.value = String(gt);
        setText(dom.valGpuThreads, String(gt));
      }
    }

    const inShort = isMustang ? 'Mustang LT' : (a.input_name || '--');
    const outShort = a.output_name || '--';
    const modelShort = e.model_name || basename(e.model_path) || '--';
    const bfNow = Math.round(num(p.buffer_frames, 2));
    setText(
      dom.rackSummary,
      `In: ${inShort} · Out: ${outShort} · Buf: ${bfNow}f (${bfNow * 40}ms) · Model: ${modelShort}`
    );
  } finally {
    app.inApplyState = false;
  }

  // Memoized single pass at end of applyState (O(1) no-op when routing unchanged)
  syncPatchCableVisuals(false);
}

// ==================== 15 Hz STATE POLL LOOP (VISIBILITY-AWARE) ====================
function setConnectionStatus(connected) {
  if (app.connected === connected && dom.connText._t) return;
  app.connected = connected;
  if (connected) {
    setClass(dom.connPill, 'conn-pill connected');
    setText(dom.connText, 'CONNECTED');
  } else {
    setClass(dom.connPill, 'conn-pill disconnected');
    setText(dom.connText, 'OFFLINE...');
  }
}

async function pollOnce() {
  if (app.pollInFlight || document.hidden) return;
  if (app.pollTimer) {
    clearTimeout(app.pollTimer);
    app.pollTimer = null;
  }
  app.pollInFlight = true;
  const t0 = performance.now();
  let nextDelay = POLL_MS;

  try {
    const state = await api.getState(2500);
    const wasDisconnected = !app.connected;
    setConnectionStatus(true);
    applyState(state);

    if (wasDisconnected || !app.everLoadedMeta) {
      app.everLoadedMeta = true;
      loadPresets();
      loadDevices(false);
      loadModels();
    }
    const elapsed = performance.now() - t0;
    nextDelay = Math.max(15, POLL_MS - elapsed);
  } catch (_) {
    setConnectionStatus(false);
    nextDelay = POLL_OFFLINE_MS;
  } finally {
    app.pollInFlight = false;
    if (!document.hidden) {
      app.pollTimer = setTimeout(pollOnce, nextDelay);
    }
  }
}

document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    if (app.pollTimer) {
      clearTimeout(app.pollTimer);
      app.pollTimer = null;
    }
    stopVizLoop();
  } else {
    pollOnce();
    if (app.mode !== 'magenta') {
      startVizLoop();
    }
  }
});

// ==================== EVENT LISTENERS ====================

// Unit 01: Mode latch, Listen, Reset, Error Dismiss
dom.modeLatchBank.querySelectorAll('.mode-latch-btn').forEach((btn) => {
  btn.addEventListener('click', () => switchOperatingMode(btn.dataset.mode, false));
});
dom.btnListen.addEventListener('click', toggleListen);
dom.btnReset.addEventListener('click', triggerResetGroove);
dom.btnDismissError.addEventListener('click', () => {
  app.dismissedErrorText = dom.errorBannerText.textContent || '';
  dom.errorBanner.classList.remove('visible');
});

// Unit 02: Standby Engage, Signal Tap Jacks, Bakelite Mode Buttons, CRT Toolbar
dom.btnEngageViz.addEventListener('click', () => switchOperatingMode('both', false));

[dom.tapJackInput, dom.tapJackBand, dom.tapJackMix].forEach((btn) => {
  btn.addEventListener('click', () => selectVizTap(btn.dataset.tap));
});

dom.vizModeBank.querySelectorAll('.bakelite-btn').forEach((btn) => {
  btn.addEventListener('click', () => setActiveVizMode(btn.dataset.viz));
});

dom.chkAutoScale.addEventListener('change', () => {
  app.vizAutoScale = !!dom.chkAutoScale.checked;
});
dom.btnFreezeViz.addEventListener('click', toggleFreezeViz);
dom.btnResetViz.addEventListener('click', () => {
  const viz = vizInstances[app.activeVizMode];
  if (viz && typeof viz.reset === 'function') viz.reset();
});
dom.btnFullscreenViz.addEventListener('click', toggleFullscreenViz);

// Fullscreen Stage HUD controls
dom.fsVizModeGroup.querySelectorAll('.seg-btn').forEach((btn) => {
  btn.addEventListener('click', () => setActiveVizMode(btn.dataset.viz));
});
dom.fsTapGroup.querySelectorAll('.seg-btn').forEach((btn) => {
  btn.addEventListener('click', () => selectVizTap(btn.dataset.tap));
});
dom.fsBtnFreeze.addEventListener('click', toggleFreezeViz);
dom.fsBtnHideHud.addEventListener('click', toggleFsHud);
dom.fsHudRestoreHint.addEventListener('click', toggleFsHud);
dom.fsBtnExit.addEventListener('click', exitFullscreenViz);
document.addEventListener('fullscreenchange', syncFullscreenButtons);

// Bitbend Deck Controls
dom.btnUploadMedia.addEventListener('click', () => dom.bitbendFileInput.click());
dom.bitbendFileInput.addEventListener('change', () => {
  if (dom.bitbendFileInput.files && dom.bitbendFileInput.files[0]) {
    loadBitbendMediaFile(dom.bitbendFileInput.files[0]);
    dom.bitbendFileInput.value = '';
  }
});
dom.btnClearMedia.addEventListener('click', () => {
  if (vizInstances.bitbend && typeof vizInstances.bitbend.clearMedia === 'function') {
    vizInstances.bitbend.clearMedia();
  }
  app.bitbendHasMedia = false;
  dom.btnClearMedia.style.display = 'none';
  setText(dom.bitbendStatusVfd, 'STUDIO PRISM · DROP IMG/VID');
});

dom.bitbendModeGroup.querySelectorAll('.seg-btn').forEach((btn) => {
  btn.addEventListener('click', () => {
    const mode = btn.dataset.bbmode;
    app.bitbendMode = mode;
    dom.bitbendModeGroup.querySelectorAll('.seg-btn').forEach((b) => {
      b.classList.toggle('active', b.dataset.bbmode === mode);
    });
    if (vizInstances.bitbend && typeof vizInstances.bitbend.setMode === 'function') {
      vizInstances.bitbend.setMode(mode);
    }
  });
});

dom.chkBitbendFill.addEventListener('change', () => {
  app.bitbendFill = !!dom.chkBitbendFill.checked;
  if (vizInstances.bitbend && typeof vizInstances.bitbend.setFillScreen === 'function') {
    vizInstances.bitbend.setFillScreen(app.bitbendFill);
  }
});

// Drag-and-Drop Media onto CRT Viewport -> Unified capture handler loads into Bitbend Deck
dom.crtViewport.addEventListener('dragenter', (e) => {
  e.preventDefault();
  e.stopPropagation();
  app.crtDragDepth++;
  dom.crtViewport.classList.add('dragover');
}, { capture: true });
dom.crtViewport.addEventListener('dragover', (e) => {
  e.preventDefault();
  e.stopPropagation();
}, { capture: true });
dom.crtViewport.addEventListener('dragleave', (e) => {
  e.preventDefault();
  e.stopPropagation();
  app.crtDragDepth = Math.max(0, app.crtDragDepth - 1);
  if (app.crtDragDepth === 0) dom.crtViewport.classList.remove('dragover');
}, { capture: true });
dom.crtViewport.addEventListener('drop', (e) => {
  e.preventDefault();
  e.stopPropagation();
  app.crtDragDepth = 0;
  dom.crtViewport.classList.remove('dragover');
  const files = e.dataTransfer && e.dataTransfer.files;
  if (files && files.length > 0) {
    loadBitbendMediaFile(files[0]);
  }
}, { capture: true });

// Unit 03: Magenta Standby, Role Matrix, Style Form & WAV Tape Slot
dom.btnPowerOnMagenta.addEventListener('click', () => switchOperatingMode('both', false));
dom.btnEjectVramStandby.addEventListener('click', unloadGpuEngine);

dom.roleBass.addEventListener('click', () => handleRoleClick('bass'));
dom.roleDrums.addEventListener('click', () => handleRoleClick('drums'));
dom.roleOther.addEventListener('click', () => handleRoleClick('other'));
dom.roleMasked.addEventListener('click', () => handleRoleClick('masked'));

dom.styleText.addEventListener('input', () => {
  app.styleDirty = true;
  dom.styleText.classList.add('dirty');
  dom.styleDirtyHint.classList.add('visible');
});
dom.styleForm.addEventListener('submit', (ev) => {
  ev.preventDefault();
  applyTextStyle(dom.styleText.value);
});
dom.btnClearStyle.addEventListener('click', () => {
  dom.styleText.value = '';
  applyTextStyle('');
});
dom.chkUseMapper.addEventListener('change', () => {
  app.mapperGraceUntil = performance.now() + 650;
  const useMapper = !!dom.chkUseMapper.checked;
  sendParamsImmediate({ use_mapper: useMapper })
    .then(() => showToast(`Text Mapper: ${useMapper ? 'ON' : 'OFF'}`, 'info', 2000))
    .catch((err) => showToast(`Mapper update failed: ${err.message}`, 'err'));
});

dom.btnBrowseWav.addEventListener('click', () => dom.wavFileInput.click());
dom.wavFileInput.addEventListener('change', () => {
  if (dom.wavFileInput.files && dom.wavFileInput.files[0]) {
    uploadStyleWav(dom.wavFileInput.files[0]);
  }
});
dom.btnClearWav.addEventListener('click', () => {
  dom.styleText.value = '';
  applyTextStyle('');
});

['dragenter', 'dragover'].forEach((evt) => {
  dom.wavDropzone.addEventListener(evt, (e) => {
    e.preventDefault();
    e.stopPropagation();
    dom.wavDropzone.classList.add('dragover');
  });
});
['dragleave', 'drop'].forEach((evt) => {
  dom.wavDropzone.addEventListener(evt, (e) => {
    e.preventDefault();
    e.stopPropagation();
    dom.wavDropzone.classList.remove('dragover');
  });
});
dom.wavDropzone.addEventListener('drop', (e) => {
  const files = e.dataTransfer && e.dataTransfer.files;
  if (files && files.length > 0) {
    uploadStyleWav(files[0]);
  }
});

// Unit 04: Mixer Quick Gains, Channel Routing, Mute, Recording
document.querySelectorAll('.quick-gain').forEach((btn) => {
  btn.addEventListener('click', () => {
    const gain = parseFloat(btn.dataset.gain);
    app.sliderGuards.input_gain.graceUntil = performance.now() + SLIDER_GRACE_MS;
    dom.slInputGain.value = String(gain);
    setText(dom.valInputGain, `${gain.toFixed(1)}x (${formatGainDb(gain)})`);
    highlightQuickInputGain(gain);
    sendParamsImmediate({ input_gain: gain })
      .then(() => showToast(`Guitar Input Gain -> ${gain.toFixed(1)}x`, 'info', 1800))
      .catch((err) => showToast(`Input gain failed: ${err.message}`, 'err'));
  });
});

dom.inputChannelGroup.querySelectorAll('.seg-btn').forEach((btn) => {
  btn.addEventListener('click', () => {
    const ch = btn.dataset.ch;
    app.channelGraceUntil = performance.now() + 650;
    renderInputChannel(ch);
    sendParamsImmediate({ input_channel: ch })
      .then(() => showToast(`Input Channel -> ${ch}`, 'info', 1800))
      .catch((err) => showToast(`Channel update failed: ${err.message}`, 'err'));
  });
});

dom.btnMuteWet.addEventListener('click', toggleMuteWet);
dom.btnRecWet.addEventListener('click', () => toggleRecording('wet'));
dom.btnRecMix.addEventListener('click', () => toggleRecording('mix'));
dom.btnRecBoth.addEventListener('click', () => toggleRecording('both'));

// Unit 05: Patchbay Drawer Toggle & Sub-Bay Listeners
dom.btnToggleRack.addEventListener('click', () => {
  app.rackExpanded = !app.rackExpanded;
  dom.rackBody.classList.toggle('collapsed', !app.rackExpanded);
  dom.btnToggleRack.setAttribute('aria-expanded', String(app.rackExpanded));
  setText(dom.rackChevron, app.rackExpanded ? '▼ HIDE' : '▶ EXPAND');
  if (app.rackExpanded) {
    requestAnimationFrame(() => syncPatchCableVisuals(true));
  }
});

dom.selInputDevice.addEventListener('change', () => setRackDirty('audio', true));
dom.selOutputDevice.addEventListener('change', () => setRackDirty('audio', true));
dom.slBufferFrames.addEventListener('input', () => {
  const bf = clamp(parseInt(dom.slBufferFrames.value, 10) || 2, 1, 8);
  setText(dom.valBufferFrames, `${bf}f (${bf * 40} ms)`);
  setRackDirty('audio', true);
});
dom.btnRefreshDevices.addEventListener('click', () => loadDevices(true));
dom.btnApplyAudio.addEventListener('click', applyAudioSettings);

dom.slTemperature.addEventListener('input', () => {
  const t = clamp(parseFloat(dom.slTemperature.value) || 0, 0, 2);
  setText(dom.valTemperature, t === 0 ? '0.00 (greedy)' : t.toFixed(2));
  setRackDirty('sampling', true);
});
dom.numTopK.addEventListener('input', () => setRackDirty('sampling', true));
dom.numSeed.addEventListener('input', () => setRackDirty('sampling', true));
dom.btnRandomSeed.addEventListener('click', () => {
  const rnd = Math.floor(Math.random() * 2147483646) + 1;
  dom.numSeed.value = String(rnd);
  setRackDirty('sampling', true);
});
dom.btnApplySampling.addEventListener('click', applySamplingSettings);

dom.selModel.addEventListener('change', () => setRackDirty('engine', true));
dom.selCodecF16.addEventListener('change', () => setRackDirty('engine', true));
dom.selWeightType.addEventListener('change', () => setRackDirty('engine', true));
dom.slGpuThreads.addEventListener('input', () => {
  setText(dom.valGpuThreads, String(dom.slGpuThreads.value));
  setRackDirty('engine', true);
});
dom.btnReloadEngine.addEventListener('click', reloadEngine);
dom.btnUnloadEngine.addEventListener('click', unloadGpuEngine);

// ==================== GLOBAL KEYBOARD SHORTCUTS ====================
document.addEventListener('keydown', (e) => {
  const tag = (e.target && e.target.tagName) ? e.target.tagName.toUpperCase() : '';
  const inTextField = tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT' || (e.target && e.target.isContentEditable);

  // Escape always exits CSS fallback fullscreen
  if (e.key === 'Escape' && app.isFullscreenFallback) {
    e.preventDefault();
    exitFullscreenViz();
    return;
  }

  if (inTextField) return;

  // Alt+1 / Alt+2 / Alt+3 -> Operating Mode Switch
  if (e.altKey && !e.ctrlKey && !e.metaKey) {
    if (e.key === '1') {
      e.preventDefault();
      switchOperatingMode('visualizer', false);
      return;
    }
    if (e.key === '2') {
      e.preventDefault();
      switchOperatingMode('both', false);
      return;
    }
    if (e.key === '3') {
      e.preventDefault();
      switchOperatingMode('magenta', false);
      return;
    }
  }

  if (e.ctrlKey || e.metaKey || e.altKey) return;

  const key = e.key.toLowerCase();

  // Tab -> Cycle Visualizer view (Scope -> ASCII -> Bitbend)
  if (e.key === 'Tab' && app.mode !== 'magenta') {
    e.preventDefault();
    cycleVizMode();
    return;
  }

  // Space -> Freeze visualizer
  if (e.code === 'Space' && app.mode !== 'magenta') {
    e.preventDefault();
    toggleFreezeViz();
    return;
  }

  if (key === 'f' && app.mode !== 'magenta') {
    e.preventDefault();
    toggleFullscreenViz();
  } else if (key === 'h' && isVizFullscreen()) {
    e.preventDefault();
    toggleFsHud();
  } else if (key === 'l') {
    e.preventDefault();
    toggleListen();
  } else if (key === 'r') {
    e.preventDefault();
    triggerResetGroove();
  } else if (key === 'm') {
    e.preventDefault();
    toggleMuteWet();
  } else if (/^[0-9]$/.test(key) && app.mode !== 'visualizer') {
    const idx = key === '0' ? 9 : (parseInt(key, 10) - 1);
    if (idx >= 0 && idx < app.presets.length) {
      e.preventDefault();
      const padEl = dom.presetGrid.children[idx];
      triggerPreset(app.presets[idx], padEl);
    }
  }
});

// ==================== BOOTSTRAP ====================
initChassisNoiseTexture();
renderPresets(FALLBACK_PRESETS);
renderRoleMatrix('bass+drums');
renderInputChannel('stereo');
highlightQuickInputGain(1.0);
renderVizTapSelection('input');
setActiveVizMode('scope');
applyModeVisuals('both');
pollOnce();
