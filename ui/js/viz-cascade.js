// GenJam — Full-Viewport Cascading ASCII Dither Visualizer
// Faithful 1:1 port of jam-ear's push_cascade_slice, draw_ascii_cascade, and hsv_dithered_q16.
// Zero per-frame heap allocations in ring buffer & color LUT, batched horizontal text runs for 60 FPS.

const CASCADE_BINS = 160;
const CASCADE_MAX_ROWS = 128;

// 4x4 ordered Bayer dither matrix (0..16 normalized to 0.0..1.0)
const BAYER4 = [
  [0.0 / 16.0, 8.0 / 16.0, 2.0 / 16.0, 10.0 / 16.0],
  [12.0 / 16.0, 4.0 / 16.0, 14.0 / 16.0, 6.0 / 16.0],
  [3.0 / 16.0, 11.0 / 16.0, 1.0 / 16.0, 9.0 / 16.0],
  [15.0 / 16.0, 7.0 / 16.0, 13.0 / 16.0, 5.0 / 16.0],
];

// Density-ordered ASCII vocabularies selected by tone grit (clean vs. overdrive/pick attack)
// and wave polarity (positive vs. negative phase) — exact jam-ear ramps:
const RAMP_CLEAN_POS = ' .,:;-~=()oO@';
const RAMP_CLEAN_NEG = " .'`~-=cCo08@";
const RAMP_GRIT_POS  = ' .,:;-/=*+#%@';
const RAMP_GRIT_NEG  = " .'`^\\=+xX$#@";
const RAMP_MAX = RAMP_CLEAN_POS.length - 1; // 12

const SPACE_PAD = ['', ' ', '  ', '   '];
const FONT_SIZE = 13.5;
const FONT_CSS = `${FONT_SIZE}px "JetBrains Mono", "Cascadia Mono", "Consolas", "SFMono-Regular", monospace`;

// Pre-computed 4096-entry CSS color table for 16-step quantized RGB (0x08..0xF8 per channel)
const COLOR_Q16_CSS = new Array(4096);
{
  const hex = (n) => {
    const v = ((n << 4) + 8) & 0xFF;
    return v < 16 ? '0' + v.toString(16) : v.toString(16);
  };
  for (let r = 0; r < 16; r++) {
    const rh = hex(r);
    for (let g = 0; g < 16; g++) {
      const gh = hex(g);
      const rgBase = (r << 8) | (g << 4);
      for (let b = 0; b < 16; b++) {
        COLOR_Q16_CSS[rgBase | b] = `#${rh}${gh}${hex(b)}`;
      }
    }
  }
}

// Pre-computed fractional power LUTs on [0, 1] (512 steps -> <0.0005 error, zero Math.pow in inner cell loop)
const POW_LUT_N = 512;
const POW65_LUT = new Float32Array(POW_LUT_N + 1);
const POW115_LUT = new Float32Array(POW_LUT_N + 1);
for (let i = 0; i <= POW_LUT_N; i++) {
  const t = i / POW_LUT_N;
  POW65_LUT[i] = Math.pow(t, 0.65);
  POW115_LUT[i] = Math.pow(t, 1.15);
}

function clamp(v, lo, hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

function remEuclid1(x) {
  const r = x % 1.0;
  return r < 0.0 ? r + 1.0 : r || 0.0;
}

/**
 * Convert HSV (0..1) -> ordered-dithered 16-step quantized 12-bit key into COLOR_Q16_CSS.
 * Exact port of jam-ear's hsv_dithered_q16.
 */
function hsvDitheredQ16Key(h, s, v, bayerCentered) {
  const h6 = remEuclid1(h) * 6.0;
  const c = v * s;
  const x = c * (1.0 - Math.abs((h6 % 2.0) - 1.0));
  const m = v - c;
  let r1;
  let g1;
  let b1;
  const sector = h6 | 0;
  if (sector === 0) {
    r1 = c; g1 = x; b1 = 0.0;
  } else if (sector === 1) {
    r1 = x; g1 = c; b1 = 0.0;
  } else if (sector === 2) {
    r1 = 0.0; g1 = c; b1 = x;
  } else if (sector === 3) {
    r1 = 0.0; g1 = x; b1 = c;
  } else if (sector === 4) {
    r1 = x; g1 = 0.0; b1 = c;
  } else {
    r1 = c; g1 = 0.0; b1 = x;
  }

  const d = bayerCentered * 14.0;
  let rr = (r1 + m) * 255.0 + d;
  if (rr < 0.0) rr = 0.0;
  else if (rr > 255.0) rr = 255.0;

  let gg = (g1 + m) * 255.0 + d;
  if (gg < 0.0) gg = 0.0;
  else if (gg > 255.0) gg = 255.0;

  let bb = (b1 + m) * 255.0 + d;
  if (bb < 0.0) bb = 0.0;
  else if (bb > 255.0) bb = 255.0;

  return (((rr | 0) & 0xF0) << 4) | ((gg | 0) & 0xF0) | (((bb | 0) & 0xF0) >> 4);
}

function createCascadeRow() {
  return {
    signed: new Float32Array(CASCADE_BINS),
    amp: new Float32Array(CASCADE_BINS),
    ampPow72: new Float32Array(CASCADE_BINS),
    spec: new Float32Array(CASCADE_BINS),
    hue: 0.55,
    energy: 0.0,
    grit: 0.0,
    centroid: 0.3,
    valence: 0.0,
    polyphony: 0.0,
    bass: 0.0,
    pulse: 0.0,
  };
}

export class CascadeVisualizer {
  /**
   * @param {HTMLElement} containerEl
   */
  constructor(containerEl) {
    this._container = containerEl;
    this._canvas = document.createElement('canvas');
    this._canvas.style.width = '100%';
    this._canvas.style.height = '100%';
    this._canvas.style.display = 'block';
    this._container.appendChild(this._canvas);

    this._ctx =
      this._canvas.getContext('2d', { alpha: false, desynchronized: true }) ||
      this._canvas.getContext('2d', { alpha: false });

    // Cached dark CRT glass backdrop (scanlines handled by single CSS layer on .crt-viewport::after)
    this._bgCanvas = document.createElement('canvas');
    this._bgCtx = this._bgCanvas.getContext('2d', { alpha: false });

    this._cssW = 0;
    this._cssH = 0;
    this._dpr = 1;
    this._cellW = 8.1;
    this._cellH = 14.5;
    this._cols = 1;
    this._rows = 1;

    // Pre-allocated per-column scratch arrays (resized only when cols changes)
    this._colBin = new Int32Array(1);
    this._colXFrac = new Float32Array(1);
    this._colHeight = new Float32Array(1);
    this._colCrestY = new Float32Array(1);

    // Pre-allocated ring buffer of CASCADE_MAX_ROWS row objects (zero per-frame GC)
    this._ring = new Array(CASCADE_MAX_ROWS);
    for (let i = 0; i < CASCADE_MAX_ROWS; i++) {
      this._ring[i] = createCascadeRow();
    }
    this._head = 0;
    this._count = 0;

    // Continuous envelope & hue state matching jam-ear ScopeApp
    this._displayScale = 0.1;
    this._smoothHue = 0.55;
    this._frameTick = 1; // so first live frame pushes slice immediately, then every 2nd frame (~30 rows/sec)
    this._lastSeq = -1;
    this._dirty = true;

    this._resizeObserver = new ResizeObserver(() => {
      if (this.resize()) {
        this._dirty = false;
        this._draw();
      }
    });
    this._resizeObserver.observe(this._container);

    this.resize();
    this._draw();
  }

  resize() {
    if (!this._container || !this._canvas || !this._ctx) return false;
    const rect = this._container.getBoundingClientRect();
    const cssW = Math.max(1, Math.floor(rect.width));
    const cssH = Math.max(1, Math.floor(rect.height));
    const dpr = Math.min(window.devicePixelRatio || 1, 2);

    if (cssW === this._cssW && cssH === this._cssH && dpr === this._dpr) {
      return false;
    }

    this._cssW = cssW;
    this._cssH = cssH;
    this._dpr = dpr;
    this._dirty = true;

    const pxW = Math.max(1, Math.round(cssW * dpr));
    const pxH = Math.max(1, Math.round(cssH * dpr));
    this._canvas.width = pxW;
    this._canvas.height = pxH;
    this._bgCanvas.width = pxW;
    this._bgCanvas.height = pxH;

    // Measure monospace cell grid sized to viewport
    this._ctx.save();
    this._ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    this._ctx.font = FONT_CSS;
    const measuredW = this._ctx.measureText('M').width;
    this._ctx.restore();

    this._cellW = Math.max(6.0, measuredW || 8.1);
    this._cellH = Math.max(11.0, Math.round(FONT_SIZE * 1.12));

    const cols = Math.max(1, Math.ceil(cssW / this._cellW));
    const rows = Math.max(1, Math.ceil(cssH / this._cellH));
    this._cols = cols;
    this._rows = rows;

    if (this._colBin.length !== cols) {
      this._colBin = new Int32Array(cols);
      this._colXFrac = new Float32Array(cols);
      this._colHeight = new Float32Array(cols);
      this._colCrestY = new Float32Array(cols);
    }

    const invCols = 1.0 / Math.max(1, cols);
    for (let c = 0; c < cols; c++) {
      const bin = ((c * CASCADE_BINS) / cols) | 0;
      this._colBin[c] = bin < CASCADE_BINS ? bin : CASCADE_BINS - 1;
      this._colXFrac[c] = c * invCols;
    }

    this._rebuildBackdrop();
    return true;
  }

  _rebuildBackdrop() {
    const ctx = this._bgCtx;
    if (!ctx) return;
    const w = this._cssW;
    const h = this._cssH;

    ctx.save();
    ctx.setTransform(this._dpr, 0, 0, this._dpr, 0, 0);

    // Deep warm-black CRT glass
    ctx.fillStyle = '#090a08';
    ctx.fillRect(0, 0, w, h);

    // Subtle CRT glass tube vignette
    const grad = ctx.createRadialGradient(
      w * 0.5,
      h * 0.38,
      Math.min(w, h) * 0.08,
      w * 0.5,
      h * 0.5,
      Math.max(w, h) * 0.72
    );
    grad.addColorStop(0, 'rgba(32, 42, 34, 0.14)');
    grad.addColorStop(0.65, 'rgba(14, 18, 14, 0.06)');
    grad.addColorStop(1, 'rgba(0, 0, 0, 0.48)');
    ctx.fillStyle = grad;
    ctx.fillRect(0, 0, w, h);

    // Faint etched vintage graticule whisper so dark glass feels tactile
    ctx.strokeStyle = 'rgba(176, 152, 86, 0.045)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (let i = 1; i < 8; i++) {
      const gx = Math.round((w * i) / 8) + 0.5;
      ctx.moveTo(gx, 0);
      ctx.lineTo(gx, h);
    }
    for (let j = 1; j < 4; j++) {
      const gy = Math.round((h * j) / 4) + 0.5;
      ctx.moveTo(0, gy);
      ctx.lineTo(w, gy);
    }
    ctx.stroke();

    ctx.restore();
  }

  _pushSlice(vf, autoScale) {
    const scale = autoScale ? this._displayScale : 1.0;
    const db = Number.isFinite(vf.db) ? vf.db : -120.0;
    const energy = Math.pow(clamp((db + 60.0) / 38.0, 0.0, 1.0), 0.82);

    const pitchHz = Number.isFinite(vf.pitchHz) ? vf.pitchHz : 0.0;
    const pitchNorm = Number.isFinite(vf.pitchNorm) ? vf.pitchNorm : 0.35;
    const valence = Number.isFinite(vf.valence) ? vf.valence : 0.0;
    const grit = Number.isFinite(vf.grit) ? vf.grit : 0.0;
    const centroid = Number.isFinite(vf.centroid) ? vf.centroid : 0.3;
    const polyphony = Number.isFinite(vf.polyphony) ? vf.polyphony : 0.0;
    const beatPhase = Number.isFinite(vf.beatPhase) ? vf.beatPhase : 0.0;
    const flux = Number.isFinite(vf.flux) ? vf.flux : 0.0;

    // Continuous fretboard pitch hue gliding + major/minor valence shift (exact jam-ear)
    if (energy > 0.04) {
      const basePitchHue =
        pitchHz > 40.0 ? remEuclid1(0.56 - pitchNorm * 0.48) : 0.55;
      const targetHue = remEuclid1(basePitchHue - valence * 0.10);
      let diff = targetHue - this._smoothHue;
      if (diff > 0.5) diff -= 1.0;
      else if (diff < -0.5) diff += 1.0;
      this._smoothHue = remEuclid1(this._smoothHue + diff * 0.14);
    }

    const bands = vf.bands;
    const bass = bands && bands.length >= 2 ? (bands[0] + bands[1]) * 0.5 : 0.0;
    const bpInv = 1.0 - clamp(beatPhase, 0.0, 1.0);
    const beatPulse = bpInv * bpInv * bpInv;
    const fluxPulse = clamp(flux / 12.0, 0.0, 1.0);
    const pulse = clamp(fluxPulse * 0.75 + beatPulse * 0.35 * energy, 0.0, 1.0);

    // Push front into pre-allocated ring buffer (zero allocation)
    this._head = (this._head - 1 + CASCADE_MAX_ROWS) % CASCADE_MAX_ROWS;
    if (this._count < CASCADE_MAX_ROWS) {
      this._count++;
    }
    const row = this._ring[this._head];
    row.hue = this._smoothHue;
    row.energy = energy;
    row.grit = grit;
    row.centroid = centroid;
    row.valence = valence;
    row.polyphony = polyphony;
    row.bass = bass;
    row.pulse = pulse;

    // Map live 32-band log frequency spectrum smoothly across CASCADE_BINS
    const spec = vf.spectrum;
    const rowSpec = row.spec;
    if (spec && spec.length >= 32) {
      const step = 31.0 / (CASCADE_BINS - 1);
      for (let b = 0; b < CASCADE_BINS; b++) {
        const pos = b * step;
        const i0 = pos < 30 ? pos | 0 : 30;
        const frac = pos - i0;
        rowSpec[b] = spec[i0] * (1.0 - frac) + spec[i0 + 1] * frac;
      }
    } else {
      rowSpec.fill(0.0);
    }

    // Downsample live PCM scope peak-preserving signed envelope across CASCADE_BINS
    const samples = vf.pcmScope;
    const rowSigned = row.signed;
    const rowAmp = row.amp;
    const rowAmpPow72 = row.ampPow72;
    if (samples && samples.length > 0) {
      const n = samples.length;
      const invScale = 1.0 / Math.max(scale, 1e-5);
      for (let b = 0; b < CASCADE_BINS; b++) {
        const lo = ((b * n) / CASCADE_BINS) | 0;
        let hi = (((b + 1) * n) / CASCADE_BINS) | 0;
        if (hi <= lo) hi = lo + 1;
        if (hi > n) hi = n;

        let best = 0.0;
        let bestAbs = 0.0;
        for (let j = lo; j < hi; j++) {
          const v = samples[j];
          const av = v < 0.0 ? -v : v;
          if (av > bestAbs) {
            bestAbs = av;
            best = v;
          }
        }
        const s = clamp(best * invScale, -1.0, 1.0);
        const a = s < 0.0 ? -s : s;
        rowSigned[b] = s;
        rowAmp[b] = a;
        rowAmpPow72[b] = Math.pow(a, 0.72);
      }
    } else {
      rowSigned.fill(0.0);
      rowAmp.fill(0.0);
      rowAmpPow72.fill(0.0);
    }
  }

  /**
   * @param {object|null} vizFrame
   * @param {{ autoScale?: boolean, frozen?: boolean }} [opts]
   */
  render(vizFrame, opts = { autoScale: true, frozen: false }) {
    const autoScale = opts && opts.autoScale !== undefined ? Boolean(opts.autoScale) : true;
    const frozen = Boolean(opts && opts.frozen);

    if (frozen) {
      if (this._dirty && this._cssW > 1 && this._cssH > 1) {
        this._dirty = false;
        this._draw();
      }
      return;
    }

    let pushed = false;
    const seq = vizFrame ? (vizFrame.seq | 0) : -1;
    if (vizFrame && seq !== this._lastSeq) {
      this._lastSeq = seq;
      const peak = Number.isFinite(vizFrame.peak) ? vizFrame.peak : 0.0;
      if (peak > this._displayScale) {
        this._displayScale = peak;
      } else {
        this._displayScale = Math.max(this._displayScale * 0.96, 0.05);
      }

      // Advance cascade every 2nd new DSP frame (~30 rows/sec) just like jam-ear
      this._frameTick = (this._frameTick + 1) | 0;
      if ((this._frameTick & 1) === 0) {
        this._pushSlice(vizFrame, autoScale);
        pushed = true;
      }
    }

    if (!pushed && !this._dirty) return;
    if (this._cssW <= 1 || this._cssH <= 1) return;
    this._dirty = false;
    this._draw();
  }

  _draw() {
    const ctx = this._ctx;
    if (!ctx) return;

    // Blit pre-rendered CRT glass backdrop
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.drawImage(this._bgCanvas, 0, 0);
    ctx.setTransform(this._dpr, 0, 0, this._dpr, 0, 0);

    if (this._count === 0) {
      return;
    }

    const cols = this._cols;
    const rows = this._rows;
    const cellW = this._cellW;
    const cellH = this._cellH;

    const ring = this._ring;
    const head = this._head;
    const count = this._count;
    const top = ring[head];
    const topSpec = top.spec;
    const topAmp = top.amp;
    const topSigned = top.signed;
    const topEnergy = top.energy;
    const topGrit = top.grit;
    const topCentroid = top.centroid;
    const topValence = top.valence;
    const topHue = top.hue;
    const topPoly = top.polyphony;

    const reachScale = 0.48 + top.bass * 0.28 + topPoly * 0.16 + top.pulse * 0.14;
    const heightMul = topEnergy * (rows * reachScale);
    const crestMul = rows * 0.34;
    const crestEnergyScale = 0.44 * topEnergy;
    const crestW = 1.8 + top.pulse * 1.4;
    const invCrestW = 1.0 / crestW;
    const hasCrest = topEnergy > 0.03;

    // Precompute column-invariant curtain height & wave crest Y once per frame
    const colBin = this._colBin;
    const colXFrac = this._colXFrac;
    const colHeight = this._colHeight;
    const colCrestY = this._colCrestY;

    for (let c = 0; c < cols; c++) {
      const bin = colBin[c];
      const colDrive = topSpec[bin] * 0.72 + topAmp[bin] * 0.48;
      colHeight[c] = colDrive > 0.0 ? Math.pow(colDrive, 0.75) * heightMul : 0.0;
      colCrestY[c] = (0.5 - topSigned[bin] * crestEnergyScale) * crestMul;
    }

    ctx.font = FONT_CSS;
    ctx.textBaseline = 'top';
    ctx.textAlign = 'left';

    const invRows = 1.0 / Math.max(1, rows);
    let lastFillKey = -1;

    for (let r = 0; r < rows; r++) {
      const slice = r < count ? ring[(head + r) % CASCADE_MAX_ROWS] : null;
      const age = r * invRows;
      const slPoly = slice ? slice.polyphony : topPoly;
      const fadePow = clamp(1.15 - slPoly * 0.45, 0.65, 1.2);
      const ageFade = Math.pow(1.0 - age, fadePow);

      const bayerRow = BAYER4[r & 3];
      const rowY = r * cellH;

      const slSpec = slice ? slice.spec : topSpec;
      const slSigned = slice ? slice.signed : topSigned;
      const slAmpPow72 = slice ? slice.ampPow72 : null;
      const slEnergyFade = slice ? slice.energy * ageFade : 0.0;
      const gritVal = slice ? slice.grit : topGrit;
      const centVal = slice ? slice.centroid : topCentroid;
      const valMood = slice ? slice.valence : topValence;
      const baseHue = slice ? slice.hue : topHue;

      const hueRowBase = baseHue - valMood * 0.07 + age * 0.20;
      const bloomThresh = clamp(0.82 - centVal * 0.22, 0.55, 0.85);
      const valGain = 0.68 + centVal * 0.16;

      // Horizontal same-color batched text run state
      let runColorKey = -1;
      let runStartCol = 0;
      let runStr = '';
      let pendingSpaces = 0;

      for (let c = 0; c < cols; c++) {
        const bin = colBin[c];

        // 1. Live curtain column height
        const chH = colHeight[c];
        let curtain = 0.0;
        if (chH > 0.5 && r <= chH) {
          const frac = r / (chH + 0.5);
          const lutIdx = (frac * POW_LUT_N + 0.5) | 0;
          const p = POW115_LUT[lutIdx <= POW_LUT_N ? lutIdx : POW_LUT_N];
          curtain = 1.0 - p;
          if (curtain < 0.0) curtain = 0.0;
        }

        // 2. Live signed PCM wave crest ribbon
        let crest = 0.0;
        if (hasCrest) {
          const d = r - colCrestY[c];
          const crestDist = d < 0.0 ? -d : d;
          if (crestDist < crestW) {
            crest = (1.0 - crestDist * invCrestW) * (0.45 + 0.55 * topAmp[bin]) * topEnergy;
          }
        }

        // 3. Cascading historical slice
        const specVal = slSpec[bin];
        const sVal = slSigned[bin];
        const hist = slice
          ? (specVal * 0.78 + slAmpPow72[bin] * 0.45) * slEnergyFade
          : 0.0;

        let intensity = hist * 1.10 + curtain * 0.68 + crest * 0.85;
        if (intensity <= 0.0) {
          if (runColorKey !== -1) pendingSpaces++;
          continue;
        }
        if (intensity > 1.0) intensity = 1.0;

        // Ordered 4x4 Bayer dithering -> clean vs. grit ASCII vocabulary + wave polarity
        const bayer = bayerRow[c & 3] - 0.5;
        let idx = Math.round(intensity * RAMP_MAX + bayer * 1.15);
        if (idx <= 0) {
          if (runColorKey !== -1) pendingSpaces++;
          continue;
        }
        if (idx > RAMP_MAX) idx = RAMP_MAX;

        const useGrit = gritVal + bayer * 0.25 >= 0.28;
        const ramp = useGrit
          ? sVal >= 0.0 ? RAMP_GRIT_POS : RAMP_GRIT_NEG
          : sVal >= 0.0 ? RAMP_CLEAN_POS : RAMP_CLEAN_NEG;
        const ch = ramp[idx];

        // Precision musical color
        const hue = hueRowBase + (colXFrac[c] - 0.5) * 0.22 + sVal * 0.08;
        const bloomExcess = intensity > bloomThresh ? intensity - bloomThresh : 0.0;
        const sat = clamp(0.90 - bloomExcess * 2.5, 0.16, 0.94);
        const iPow65 = POW65_LUT[(intensity * POW_LUT_N + 0.5) | 0];
        const val = clamp(0.18 + valGain * iPow65 + specVal * 0.08, 0.0, 1.0);
        const colorKey = hsvDitheredQ16Key(hue, sat, val, bayer);

        if (colorKey === runColorKey && pendingSpaces <= 3) {
          if (pendingSpaces > 0) {
            runStr += SPACE_PAD[pendingSpaces];
            pendingSpaces = 0;
          }
          runStr += ch;
        } else {
          if (runColorKey !== -1 && runStr.length > 0) {
            if (lastFillKey !== runColorKey) {
              ctx.fillStyle = COLOR_Q16_CSS[runColorKey];
              lastFillKey = runColorKey;
            }
            ctx.fillText(runStr, runStartCol * cellW, rowY);
          }
          runColorKey = colorKey;
          runStartCol = c;
          runStr = ch;
          pendingSpaces = 0;
        }
      }

      if (runColorKey !== -1 && runStr.length > 0) {
        if (lastFillKey !== runColorKey) {
          ctx.fillStyle = COLOR_Q16_CSS[runColorKey];
          lastFillKey = runColorKey;
        }
        ctx.fillText(runStr, runStartCol * cellW, rowY);
      }
    }
  }

  reset() {
    this._head = 0;
    this._count = 0;
    this._displayScale = 0.1;
    this._smoothHue = 0.55;
    this._frameTick = 1;
    this._lastSeq = -1;
    this._dirty = false;
    for (let i = 0; i < CASCADE_MAX_ROWS; i++) {
      const row = this._ring[i];
      row.signed.fill(0);
      row.amp.fill(0);
      row.ampPow72.fill(0);
      row.spec.fill(0);
      row.energy = 0;
    }
    this._draw();
  }

  destroy() {
    if (this._resizeObserver) {
      this._resizeObserver.disconnect();
      this._resizeObserver = null;
    }
    if (this._canvas && this._canvas.parentNode) {
      this._canvas.parentNode.removeChild(this._canvas);
    }
    this._canvas = null;
    this._ctx = null;
    this._bgCanvas = null;
    this._bgCtx = null;
    this._container = null;
  }
}
