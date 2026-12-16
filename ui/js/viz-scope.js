// GenJam — Vintage CRT Telemetry Oscilloscope, Onset Flux & 12-TET Chroma Visualizer
// Faithful port of jam-ear's Scope view with aged Tektronix / Reason hardware CRT aesthetic.
// Zero per-frame heap allocations in the render hot path.

const NOTES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const HOP_SAMPLES = 512;
const LOG_FLUX_DENOM = Math.log(21.0); // ln(1 + 20)

const COLOR_BG = '#090a08';
const COLOR_SCOPE_CORE = '#5be8a8';
const COLOR_SCOPE_MID = 'rgba(91, 232, 168, 0.42)';
const COLOR_SCOPE_GLOW = 'rgba(91, 232, 168, 0.16)';
const COLOR_SCOPE_CLIP = '#ff6b52';

const COLOR_FLUX_CORE = '#f2a03d';
const COLOR_FLUX_GLOW = 'rgba(242, 159, 56, 0.24)';

const COLOR_CHROMA_FAST = '#4fd4eb';
const COLOR_CHROMA_FAST_CAP = '#a6f2ff';
const COLOR_CHROMA_SLOW = '#e6a945';
const COLOR_CHROMA_SLOW_CAP = '#ffe099';

const COLOR_TEXT_LABEL = '#b5a87a';
const COLOR_TEXT_DIM = 'rgba(181, 168, 122, 0.58)';
const COLOR_TEXT_RAW = 'rgba(150, 214, 178, 0.78)';
const COLOR_GRID_TIME = 'rgba(186, 158, 88, 0.16)';

const FONT_MONO = '"JetBrains Mono", "Cascadia Mono", "Consolas", "SFMono-Regular", monospace';

function clamp(v, lo, hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

function formatSigned4(v) {
  const n = Number.isFinite(v) ? v : 0;
  return (n >= 0 ? '+' : '') + n.toFixed(4);
}

function formatSigned3(v) {
  const n = Number.isFinite(v) ? v : 0;
  return (n >= 0 ? '+' : '') + n.toFixed(3);
}

export class ScopeVisualizer {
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

    // Cached static CRT glass + etched graticule layer (rebuilt only on resize)
    this._bgCanvas = document.createElement('canvas');
    this._bgCtx = this._bgCanvas.getContext('2d', { alpha: false });
    this._fluxGrad = null;
    this._fastBarGrad = null;
    this._slowBarGrad = null;

    this._cssW = 0;
    this._cssH = 0;
    this._dpr = 1;

    // Layout rects (CSS px) computed on resize
    this._scopeRect = { x: 0, y: 0, w: 0, h: 0 };
    this._fluxRect = { x: 0, y: 0, w: 0, h: 0 };
    this._chromaRect = { x: 0, y: 0, w: 0, h: 0 };

    // Auto-scale envelope matching jam-ear ScopeApp (fast attack, 0.96 decay, min 0.05)
    this._displayScale = 0.1;
    this._lastRenderScale = 0.1;
    this._hasFrame = false;
    this._lastSeq = -1;
    this._dirty = true;

    // 2-frame P31 phosphor persistence ghost buffers (pre-allocated, zero GC)
    this._ghost1 = new Float32Array(512);
    this._ghost1Len = 0;
    this._ghost1Scale = 0.1;
    this._ghost2 = new Float32Array(512);
    this._ghost2Len = 0;
    this._ghost2Scale = 0.1;

    // Pre-allocated snapshot buffers so opts.frozen stays rock-solid even if caller reuses buffers
    this._snap = {
      sampleRate: 48000,
      active: false,
      bpmLocked: false,
      bpm: 0,
      db: -120,
      peak: 0,
      flux: 0,
      grit: 0,
      chordCode: -1,
      chordLabel: '---',
      keyCode: -1,
      keyLabel: '---',
      keyScore: 0,
      pcmScope: new Float32Array(512),
      fluxTrace: new Float32Array(240),
      fastChroma: new Float32Array(12),
      slowChroma: new Float32Array(12),
      rawHead: new Float32Array(8),
      pcmLen: 512,
      fluxLen: 240,
    };

    this._lastAutoScale = true;
    this._lastFrozen = false;

    this._resizeObserver = new ResizeObserver(() => {
      if (this.resize()) {
        this._dirty = false;
        if (this._hasFrame) {
          this._draw(this._lastAutoScale, this._lastFrozen);
        } else {
          this._drawIdle();
        }
      }
    });
    this._resizeObserver.observe(this._container);

    this.resize();
    this._drawIdle();
  }

  resize() {
    if (!this._container || !this._canvas) return false;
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

    // Panel geometry: ~47% Scope, ~24% Flux, ~29% Chroma
    const pad = cssW < 420 ? 6 : 10;
    const gap = cssH < 300 ? 6 : 8;
    const innerW = Math.max(10, cssW - pad * 2);
    const availH = Math.max(30, cssH - pad * 2 - gap * 2);

    const scopeH = Math.floor(availH * 0.47);
    const fluxH = Math.floor(availH * 0.24);
    const chromaH = Math.max(10, availH - scopeH - fluxH);

    this._scopeRect.x = pad;
    this._scopeRect.y = pad;
    this._scopeRect.w = innerW;
    this._scopeRect.h = scopeH;

    this._fluxRect.x = pad;
    this._fluxRect.y = pad + scopeH + gap;
    this._fluxRect.w = innerW;
    this._fluxRect.h = fluxH;

    this._chromaRect.x = pad;
    this._chromaRect.y = pad + scopeH + gap + fluxH + gap;
    this._chromaRect.w = innerW;
    this._chromaRect.h = chromaH;

    this._rebuildStaticBackdrop();
    this._rebuildGradients();
    return true;
  }

  _rebuildGradients() {
    const ctx = this._ctx;
    if (!ctx) return;

    const fr = this._fluxRect;
    const fGrad = ctx.createLinearGradient(0, fr.y + 18, 0, fr.y + fr.h - 4);
    fGrad.addColorStop(0, 'rgba(242, 160, 61, 0.28)');
    fGrad.addColorStop(0.65, 'rgba(242, 160, 61, 0.08)');
    fGrad.addColorStop(1, 'rgba(242, 160, 61, 0.0)');
    this._fluxGrad = fGrad;

    const cr = this._chromaRect;
    const barTop = cr.y + 22;
    const barBot = cr.y + cr.h - 22;

    const fastGrad = ctx.createLinearGradient(0, barTop, 0, barBot);
    fastGrad.addColorStop(0, '#6ce6fa');
    fastGrad.addColorStop(0.4, COLOR_CHROMA_FAST);
    fastGrad.addColorStop(1, 'rgba(54, 154, 178, 0.58)');
    this._fastBarGrad = fastGrad;

    const slowGrad = ctx.createLinearGradient(0, barTop, 0, barBot);
    slowGrad.addColorStop(0, '#f5c262');
    slowGrad.addColorStop(0.4, COLOR_CHROMA_SLOW);
    slowGrad.addColorStop(1, 'rgba(176, 120, 42, 0.56)');
    this._slowBarGrad = slowGrad;
  }

  _rebuildStaticBackdrop() {
    const ctx = this._bgCtx;
    if (!ctx) return;
    const w = this._cssW;
    const h = this._cssH;

    ctx.save();
    ctx.setTransform(this._dpr, 0, 0, this._dpr, 0, 0);

    // Outer deep CRT chassis glass
    ctx.fillStyle = COLOR_BG;
    ctx.fillRect(0, 0, w, h);

    // Subtle warm phosphor tube ambient glow in center
    const tubeGlow = ctx.createRadialGradient(
      w * 0.5,
      h * 0.44,
      Math.min(w, h) * 0.05,
      w * 0.5,
      h * 0.5,
      Math.max(w, h) * 0.72
    );
    tubeGlow.addColorStop(0, 'rgba(46, 62, 42, 0.14)');
    tubeGlow.addColorStop(0.6, 'rgba(22, 26, 18, 0.06)');
    tubeGlow.addColorStop(1, 'rgba(0, 0, 0, 0.45)');
    ctx.fillStyle = tubeGlow;
    ctx.fillRect(0, 0, w, h);

    // 1. Top Panel: CRT Scope Graticule (8x4 divisions, center ticks, ±0.5 lines)
    this._drawPanelFrame(ctx, this._scopeRect);
    {
      const r = this._scopeRect;
      const topPad = 20;
      const botPad = 6;
      const plotY = r.y + topPad;
      const plotH = Math.max(10, r.h - topPad - botPad);
      const midY = plotY + plotH * 0.5;
      const midX = r.x + r.w * 0.5;

      // Subtle CRT glass inner vignette
      const innerGrad = ctx.createRadialGradient(
        midX,
        midY,
        plotH * 0.05,
        midX,
        midY,
        Math.max(r.w, plotH) * 0.65
      );
      innerGrad.addColorStop(0, 'rgba(54, 92, 68, 0.11)');
      innerGrad.addColorStop(1, 'rgba(0, 0, 0, 0.25)');
      ctx.fillStyle = innerGrad;
      ctx.fillRect(r.x + 1, r.y + 1, r.w - 2, r.h - 2);

      // 8x4 divisions
      ctx.strokeStyle = 'rgba(176, 152, 86, 0.11)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      for (let i = 1; i < 8; i++) {
        const gx = Math.round(r.x + (r.w * i) / 8) + 0.5;
        ctx.moveTo(gx, plotY);
        ctx.lineTo(gx, plotY + plotH);
      }
      for (let j = 1; j < 4; j++) {
        if (j === 2) continue; // center axis drawn brighter below
        const gy = Math.round(plotY + (plotH * j) / 4) + 0.5;
        ctx.moveTo(r.x + 1, gy);
        ctx.lineTo(r.x + r.w - 1, gy);
      }
      ctx.stroke();

      // ±0.5 emphasis dashes
      ctx.strokeStyle = 'rgba(182, 156, 88, 0.18)';
      ctx.setLineDash([3, 5]);
      ctx.beginPath();
      const q1 = Math.round(midY - plotH * 0.23) + 0.5;
      const q3 = Math.round(midY + plotH * 0.23) + 0.5;
      ctx.moveTo(r.x + 1, q1);
      ctx.lineTo(r.x + r.w - 1, q1);
      ctx.moveTo(r.x + 1, q3);
      ctx.lineTo(r.x + r.w - 1, q3);
      ctx.stroke();
      ctx.setLineDash([]);

      // Center axes (0.0 horizontal + center vertical)
      ctx.strokeStyle = 'rgba(198, 170, 98, 0.28)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      const cy = Math.round(midY) + 0.5;
      const cx = Math.round(midX) + 0.5;
      ctx.moveTo(r.x + 1, cy);
      ctx.lineTo(r.x + r.w - 1, cy);
      ctx.moveTo(cx, plotY);
      ctx.lineTo(cx, plotY + plotH);
      ctx.stroke();

      // Fine Tektronix calibration sub-ticks along center axes (5 subdivisions per major div)
      ctx.strokeStyle = 'rgba(202, 174, 102, 0.34)';
      ctx.beginPath();
      const hSub = 40;
      for (let i = 1; i < hSub; i++) {
        if (i % 5 === 0) continue;
        const tx = Math.round(r.x + (r.w * i) / hSub) + 0.5;
        ctx.moveTo(tx, cy - 3);
        ctx.lineTo(tx, cy + 3);
      }
      const vSub = 20;
      for (let j = 1; j < vSub; j++) {
        if (j % 5 === 0) continue;
        const ty = Math.round(plotY + (plotH * j) / vSub) + 0.5;
        ctx.moveTo(cx - 3, ty);
        ctx.lineTo(cx + 3, ty);
      }
      ctx.stroke();

      // Etched scale markings on left margin
      ctx.font = `9.5px ${FONT_MONO}`;
      ctx.fillStyle = 'rgba(181, 168, 122, 0.42)';
      ctx.textAlign = 'left';
      ctx.textBaseline = 'middle';
      ctx.fillText('+0.5', r.x + 5, q1 - 6);
      ctx.fillText(' 0.0', r.x + 5, cy - 7);
      ctx.fillText('-0.5', r.x + 5, q3 + 7);
    }

    // 2. Middle Panel: Onset Flux Graticule
    this._drawPanelFrame(ctx, this._fluxRect);
    {
      const r = this._fluxRect;
      const plotTop = r.y + 18;
      const plotBot = r.y + r.h - 4;
      const plotH = Math.max(8, plotBot - plotTop);

      ctx.strokeStyle = 'rgba(176, 152, 86, 0.10)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      for (let k = 1; k <= 3; k++) {
        const gy = Math.round(plotBot - (plotH * k) / 4) + 0.5;
        ctx.moveTo(r.x + 1, gy);
        ctx.lineTo(r.x + r.w - 1, gy);
      }
      ctx.stroke();

      // Baseline
      ctx.strokeStyle = 'rgba(196, 158, 86, 0.24)';
      ctx.beginPath();
      const by = Math.round(plotBot) + 0.5;
      ctx.moveTo(r.x + 1, by);
      ctx.lineTo(r.x + r.w - 1, by);
      ctx.stroke();
    }

    // 3. Bottom Panel: 12-Note Chroma Histogram Graticule
    this._drawPanelFrame(ctx, this._chromaRect);
    {
      const r = this._chromaRect;
      const labelH = 20;
      const topPad = 20;
      const baseY = r.y + r.h - labelH;
      const barHMax = Math.max(10, baseY - (r.y + topPad));

      ctx.strokeStyle = 'rgba(176, 152, 86, 0.10)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      for (let k = 1; k <= 3; k++) {
        const gy = Math.round(baseY - (barHMax * k) / 4) + 0.5;
        ctx.moveTo(r.x + 1, gy);
        ctx.lineTo(r.x + r.w - 1, gy);
      }
      ctx.stroke();

      // Vertical note separators
      const colW = r.w / 12;
      ctx.strokeStyle = 'rgba(176, 152, 86, 0.08)';
      ctx.beginPath();
      for (let i = 1; i < 12; i++) {
        const sx = Math.round(r.x + i * colW) + 0.5;
        ctx.moveTo(sx, r.y + topPad);
        ctx.lineTo(sx, baseY);
      }
      ctx.stroke();

      // Baseline
      ctx.strokeStyle = 'rgba(198, 170, 98, 0.25)';
      ctx.beginPath();
      const by = Math.round(baseY) + 0.5;
      ctx.moveTo(r.x + 1, by);
      ctx.lineTo(r.x + r.w - 1, by);
      ctx.stroke();
    }

    ctx.restore();
  }

  _drawPanelFrame(ctx, r) {
    // Slightly darker recessed phosphor well
    ctx.fillStyle = '#0a0c0a';
    ctx.fillRect(r.x, r.y, r.w, r.h);

    // Recessed weathered hardware bezel
    ctx.strokeStyle = 'rgba(138, 122, 76, 0.34)';
    ctx.lineWidth = 1;
    ctx.strokeRect(r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);

    // Subtle dark inner top shadow for depth
    ctx.strokeStyle = 'rgba(0, 0, 0, 0.65)';
    ctx.beginPath();
    ctx.moveTo(r.x + 1, r.y + 1.5);
    ctx.lineTo(r.x + r.w - 1, r.y + 1.5);
    ctx.stroke();

    // Corner calibration brackets (military oscilloscope touch)
    const b = 6;
    ctx.strokeStyle = 'rgba(204, 172, 92, 0.42)';
    ctx.beginPath();
    // Top-left
    ctx.moveTo(r.x + 1, r.y + b);
    ctx.lineTo(r.x + 1, r.y + 1);
    ctx.lineTo(r.x + b, r.y + 1);
    // Top-right
    ctx.moveTo(r.x + r.w - b, r.y + 1);
    ctx.lineTo(r.x + r.w - 1, r.y + 1);
    ctx.lineTo(r.x + r.w - 1, r.y + b);
    // Bottom-left
    ctx.moveTo(r.x + 1, r.y + r.h - b);
    ctx.lineTo(r.x + 1, r.y + r.h - 1);
    ctx.lineTo(r.x + b, r.y + r.h - 1);
    // Bottom-right
    ctx.moveTo(r.x + r.w - b, r.y + r.h - 1);
    ctx.lineTo(r.x + r.w - 1, r.y + r.h - 1);
    ctx.lineTo(r.x + r.w - 1, r.y + r.h - b);
    ctx.stroke();
  }

  _captureSnapshot(vf) {
    const s = this._snap;

    // Shift 2-frame P31 phosphor persistence ghost history (zero allocation)
    if (this._hasFrame && s.pcmLen >= 2) {
      if (this._ghost1Len >= 2) {
        this._ghost2.set(this._ghost1);
        this._ghost2Len = this._ghost1Len;
        this._ghost2Scale = this._ghost1Scale;
      }
      this._ghost1.set(s.pcmScope);
      this._ghost1Len = s.pcmLen;
      this._ghost1Scale = this._lastRenderScale;
    }

    s.sampleRate = vf.sampleRate > 0 ? vf.sampleRate : 48000;
    s.active = Boolean(vf.active);
    s.bpmLocked = Boolean(vf.bpmLocked);
    s.bpm = Number.isFinite(vf.bpm) ? vf.bpm : 0;
    s.db = Number.isFinite(vf.db) ? vf.db : -120;
    s.peak = Number.isFinite(vf.peak) ? vf.peak : 0;
    s.flux = Number.isFinite(vf.flux) ? vf.flux : 0;
    s.grit = Number.isFinite(vf.grit) ? vf.grit : 0;
    s.chordCode = typeof vf.chordCode === 'number' ? vf.chordCode : -1;
    s.chordLabel = typeof vf.chordLabel === 'string' && vf.chordLabel ? vf.chordLabel : '---';
    s.keyCode = typeof vf.keyCode === 'number' ? vf.keyCode : -1;
    s.keyLabel = typeof vf.keyLabel === 'string' && vf.keyLabel ? vf.keyLabel : '---';
    s.keyScore = Number.isFinite(vf.keyScore) ? vf.keyScore : 0;

    if (vf.pcmScope && vf.pcmScope.length > 0) {
      const len = Math.min(vf.pcmScope.length, s.pcmScope.length);
      s.pcmLen = len;
      for (let i = 0; i < len; i++) s.pcmScope[i] = vf.pcmScope[i];
    } else {
      s.pcmScope.fill(0);
      s.pcmLen = s.pcmScope.length;
    }

    if (vf.fluxTrace && vf.fluxTrace.length > 0) {
      const len = Math.min(vf.fluxTrace.length, s.fluxTrace.length);
      s.fluxLen = len;
      for (let i = 0; i < len; i++) s.fluxTrace[i] = vf.fluxTrace[i];
    } else {
      s.fluxTrace.fill(0);
      s.fluxLen = s.fluxTrace.length;
    }

    if (vf.fastChroma && vf.fastChroma.length >= 12) {
      for (let i = 0; i < 12; i++) s.fastChroma[i] = vf.fastChroma[i];
    } else {
      s.fastChroma.fill(0);
    }

    if (vf.slowChroma && vf.slowChroma.length >= 12) {
      for (let i = 0; i < 12; i++) s.slowChroma[i] = vf.slowChroma[i];
    } else {
      s.slowChroma.fill(0);
    }

    if (vf.rawHead && vf.rawHead.length > 0) {
      const len = Math.min(vf.rawHead.length, 8);
      for (let i = 0; i < len; i++) s.rawHead[i] = vf.rawHead[i];
      for (let i = len; i < 8; i++) s.rawHead[i] = 0;
    } else {
      s.rawHead.fill(0);
    }
  }

  /**
   * @param {object|null} vizFrame
   * @param {{ autoScale?: boolean, frozen?: boolean }} [opts]
   */
  render(vizFrame, opts = { autoScale: true, frozen: false }) {
    const autoScale = opts && opts.autoScale !== undefined ? Boolean(opts.autoScale) : true;
    const frozen = Boolean(opts && opts.frozen);
    const optsChanged = autoScale !== this._lastAutoScale || frozen !== this._lastFrozen;

    if (frozen) {
      this._lastAutoScale = autoScale;
      this._lastFrozen = true;
      if ((optsChanged || this._dirty) && this._cssW > 1 && this._cssH > 1) {
        this._dirty = false;
        this._draw(autoScale, true);
      }
      return;
    }

    const seq = vizFrame ? (vizFrame.seq | 0) : -1;
    const seqChanged = Boolean(vizFrame && seq !== this._lastSeq);

    if (!seqChanged && !optsChanged && !this._dirty) {
      return;
    }

    this._lastAutoScale = autoScale;
    this._lastFrozen = false;

    if (seqChanged) {
      this._lastSeq = seq;
      this._captureSnapshot(vizFrame);
      this._hasFrame = true;

      // Auto-scale envelope: fast attack, 0.96 decay, min 0.05 (exact jam-ear behavior)
      const peak = this._snap.peak;
      if (peak > this._displayScale) {
        this._displayScale = peak;
      } else {
        this._displayScale = Math.max(this._displayScale * 0.96, 0.05);
      }
      this._lastRenderScale = autoScale ? this._displayScale : 1.0;
    }

    if (this._cssW <= 1 || this._cssH <= 1) return;
    this._dirty = false;
    this._draw(autoScale, false);
  }

  _drawIdle() {
    if (this._cssW <= 1 || this._cssH <= 1) return;
    this._draw(true, false);
  }

  _draw(autoScale, frozen) {
    const ctx = this._ctx;
    if (!ctx) return;

    const s = this._snap;
    const scale = autoScale ? this._displayScale : 1.0;

    // Blit pre-rendered CRT glass + graticules in 1 GPU copy (device px)
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.drawImage(this._bgCanvas, 0, 0);

    // Switch to CSS pixel transform for crisp HiDPI traces & labels
    ctx.setTransform(this._dpr, 0, 0, this._dpr, 0, 0);

    this._drawScopePanel(ctx, s, scale, frozen);
    this._drawFluxPanel(ctx, s);
    this._drawChromaPanel(ctx, s);
  }

  _buildWaveformPath(ctx, samples, n, invScale, xStart, plotW, midY, halfH) {
    const stepX = plotW / (n - 1);
    let lastX = xStart;
    let lastY = midY;
    ctx.beginPath();
    for (let i = 0; i < n; i++) {
      const x = xStart + i * stepX;
      const norm = clamp(samples[i] * invScale, -1.0, 1.0);
      const y = midY - norm * halfH;
      if (i === 0) {
        ctx.moveTo(x, y);
      } else {
        ctx.lineTo(x, y);
      }
      lastX = x;
      lastY = y;
    }
    return { lastX, lastY };
  }

  _drawScopePanel(ctx, s, scale, frozen) {
    const r = this._scopeRect;
    const topPad = 20;
    const botPad = 6;
    const plotY = r.y + topPad;
    const plotH = Math.max(10, r.h - topPad - botPad);
    const midY = plotY + plotH * 0.5;
    const halfH = plotH * 0.46;

    // Top-left stencil label
    ctx.font = `600 10.5px ${FONT_MONO}`;
    ctx.textAlign = 'left';
    ctx.textBaseline = 'top';
    ctx.fillStyle = COLOR_TEXT_LABEL;
    const scopeLabel = `CRT SCOPE \u00B7 LPF SCHMITT \u00B1${scale.toFixed(2)}`;
    ctx.fillText(scopeLabel, r.x + 8, r.y + 5);

    if (frozen) {
      ctx.fillStyle = '#f2a03d';
      ctx.fillText('HOLD', r.x + 216, r.y + 5);
    } else if (s.peak >= 0.99) {
      ctx.fillStyle = COLOR_SCOPE_CLIP;
      ctx.fillText('CLIP', r.x + 216, r.y + 5);
    }

    // Top-right raw PCM float readout: rawHead[0..5]
    if (r.w > 340) {
      const rh = s.rawHead;
      const compact = r.w < 580;
      const rawText = compact
        ? `${formatSigned3(rh[0])} ${formatSigned3(rh[1])} ${formatSigned3(rh[2])} ${formatSigned3(rh[3])} ${formatSigned3(rh[4])} ${formatSigned3(rh[5])}`
        : `RAW ${formatSigned4(rh[0])}  ${formatSigned4(rh[1])}  ${formatSigned4(rh[2])}  ${formatSigned4(rh[3])}  ${formatSigned4(rh[4])}  ${formatSigned4(rh[5])}`;
      ctx.font = `10px ${FONT_MONO}`;
      ctx.textAlign = 'right';
      ctx.fillStyle = COLOR_TEXT_RAW;
      ctx.fillText(rawText, r.x + r.w - 8, r.y + 5);
    }

    // Oscilloscope waveform trace (2-frame P31 phosphor persistence + transient-modulated bloom)
    const samples = s.pcmScope;
    const n = s.pcmLen;
    if (n >= 2) {
      const xStart = r.x + 2;
      const plotW = r.w - 4;
      const invScale = 1.0 / Math.max(scale, 1e-5);
      const clipping = s.peak >= 0.99;
      const bloomDrive = clamp(s.flux * 0.065 + s.grit * 0.52, 0.0, 1.0);

      ctx.save();
      ctx.beginPath();
      ctx.rect(r.x + 1, plotY, r.w - 2, plotH);
      ctx.clip();

      ctx.lineJoin = 'round';
      ctx.lineCap = 'round';

      // Decaying P31 phosphor persistence ghost frame -2
      if (this._ghost2Len >= 2) {
        this._buildWaveformPath(
          ctx,
          this._ghost2,
          this._ghost2Len,
          1.0 / Math.max(this._ghost2Scale, 1e-5),
          xStart,
          plotW,
          midY,
          halfH
        );
        ctx.strokeStyle = 'rgba(64, 206, 144, 0.11)';
        ctx.lineWidth = 2.6;
        ctx.stroke();
      }

      // Decaying P31 phosphor persistence ghost frame -1
      if (this._ghost1Len >= 2) {
        this._buildWaveformPath(
          ctx,
          this._ghost1,
          this._ghost1Len,
          1.0 / Math.max(this._ghost1Scale, 1e-5),
          xStart,
          plotW,
          midY,
          halfH
        );
        ctx.strokeStyle = 'rgba(82, 226, 162, 0.25)';
        ctx.lineWidth = 2.0;
        ctx.stroke();
      }

      // Live hot electron beam trace
      const { lastX, lastY } = this._buildWaveformPath(
        ctx,
        samples,
        n,
        invScale,
        xStart,
        plotW,
        midY,
        halfH
      );

      // Outer phosphor bloom (modulates subtly with transient energy / grit)
      ctx.strokeStyle = clipping
        ? 'rgba(255, 107, 82, 0.24)'
        : (bloomDrive > 0.25 ? 'rgba(91, 232, 168, 0.23)' : COLOR_SCOPE_GLOW);
      ctx.lineWidth = 5.6 + bloomDrive * 3.2;
      ctx.stroke();

      // Mid phosphor halo
      ctx.strokeStyle = clipping ? 'rgba(255, 128, 102, 0.50)' : COLOR_SCOPE_MID;
      ctx.lineWidth = 2.7 + bloomDrive * 1.0;
      ctx.stroke();

      // Hot beam core
      ctx.strokeStyle = clipping ? COLOR_SCOPE_CLIP : COLOR_SCOPE_CORE;
      ctx.lineWidth = 1.5 + bloomDrive * 0.4;
      ctx.stroke();

      // Glowing CRT electron beam terminus dot
      ctx.fillStyle = clipping ? '#ffd2c8' : '#d6ffec';
      ctx.beginPath();
      ctx.arc(lastX, lastY, 1.8 + bloomDrive * 0.7, 0, Math.PI * 2);
      ctx.fill();

      ctx.restore();
    }
  }

  _drawFluxPanel(ctx, s) {
    const r = this._fluxRect;
    const plotTop = r.y + 18;
    const plotBot = r.y + r.h - 4;
    const plotH = Math.max(8, plotBot - plotTop);
    const n = s.fluxLen;
    const spanSec = (n * HOP_SAMPLES) / Math.max(1, s.sampleRate);

    // Vertical -0.5s scrolling time gridlines (exact jam-ear spacing)
    if (spanSec > 0.5) {
      ctx.font = `9.5px ${FONT_MONO}`;
      ctx.textAlign = 'left';
      ctx.textBaseline = 'top';
      ctx.strokeStyle = COLOR_GRID_TIME;
      ctx.lineWidth = 1;
      ctx.fillStyle = COLOR_TEXT_DIM;

      ctx.beginPath();
      for (let sec = 0.5; sec < spanSec; sec += 0.5) {
        const gx = Math.round(r.x + r.w - (sec / spanSec) * r.w) + 0.5;
        if (gx <= r.x + 2) continue;
        ctx.moveTo(gx, plotTop);
        ctx.lineTo(gx, plotBot);
        if (gx < r.x + r.w - 30) {
          ctx.fillText(`-${sec.toFixed(1)}s`, gx + 3, plotTop + 1);
        }
      }
      ctx.stroke();
    }

    // Header labels
    ctx.font = `600 10.5px ${FONT_MONO}`;
    ctx.textAlign = 'left';
    ctx.textBaseline = 'top';
    ctx.fillStyle = COLOR_TEXT_LABEL;
    ctx.fillText(`ONSET FLUX \u00B7 ${spanSec.toFixed(1)}S LOG SCALE`, r.x + 8, r.y + 4);

    ctx.textAlign = 'right';
    ctx.fillStyle = 'rgba(242, 160, 61, 0.85)';
    ctx.fillText(`FLUX ${s.flux.toFixed(2)}`, r.x + r.w - 8, r.y + 4);

    // Fixed log Y-scale trace: ln(1 + v) / ln(21)
    const trace = s.fluxTrace;
    if (n >= 2) {
      const xStart = r.x + 2;
      const plotW = r.w - 4;
      const stepX = plotW / (n - 1);

      ctx.save();
      ctx.beginPath();
      ctx.rect(r.x + 1, plotTop, r.w - 2, plotH + 1);
      ctx.clip();

      // Build trace path
      ctx.beginPath();
      for (let i = 0; i < n; i++) {
        const v = trace[i] > 0 ? trace[i] : 0;
        const normY = clamp(Math.log(1.0 + v) / LOG_FLUX_DENOM, 0.0, 1.0);
        const x = xStart + i * stepX;
        const y = plotBot - normY * (plotH - 2);
        if (i === 0) {
          ctx.moveTo(x, y);
        } else {
          ctx.lineTo(x, y);
        }
      }

      // Stroke warm amber phosphor glow + core before closing path for fill
      ctx.lineJoin = 'round';
      ctx.strokeStyle = COLOR_FLUX_GLOW;
      ctx.lineWidth = 4.6;
      ctx.stroke();

      ctx.strokeStyle = COLOR_FLUX_CORE;
      ctx.lineWidth = 1.6;
      ctx.stroke();

      // Subtle gradient fill under curve
      ctx.lineTo(xStart + plotW, plotBot);
      ctx.lineTo(xStart, plotBot);
      ctx.closePath();
      ctx.fillStyle = this._fluxGrad || 'rgba(242, 160, 61, 0.14)';
      ctx.fill();

      ctx.restore();
    }
  }

  _drawChromaPanel(ctx, s) {
    const r = this._chromaRect;
    const labelH = 20;
    const topPad = 20;
    const baseY = r.y + r.h - labelH;
    const barHMax = Math.max(10, baseY - (r.y + topPad));

    // Header labels & legend
    ctx.font = `600 10.5px ${FONT_MONO}`;
    ctx.textAlign = 'left';
    ctx.textBaseline = 'top';
    ctx.fillStyle = COLOR_TEXT_LABEL;
    ctx.fillText('12-TET CHROMA', r.x + 8, r.y + 4);

    if (r.w > 300) {
      // Fast legend swatch
      const lx = r.x + 114;
      ctx.fillStyle = COLOR_CHROMA_FAST;
      ctx.fillRect(lx, r.y + 6, 7, 7);
      ctx.font = `9.5px ${FONT_MONO}`;
      ctx.fillStyle = COLOR_TEXT_DIM;
      ctx.fillText('CHORD', lx + 10, r.y + 5);

      // Slow legend swatch
      const sx = lx + 56;
      ctx.fillStyle = COLOR_CHROMA_SLOW;
      ctx.fillRect(sx, r.y + 6, 7, 7);
      ctx.fillStyle = COLOR_TEXT_DIM;
      ctx.fillText('KEY', sx + 10, r.y + 5);
    }

    // Right side chord / key stencil readout
    ctx.font = `600 10.5px ${FONT_MONO}`;
    ctx.textAlign = 'right';
    ctx.fillStyle = COLOR_CHROMA_SLOW;
    const keyTag = s.keyLabel !== '---' ? `KEY ${s.keyLabel}` : 'KEY ---';
    ctx.fillText(keyTag, r.x + r.w - 8, r.y + 4);

    if (r.w > 380) {
      ctx.fillStyle = COLOR_CHROMA_FAST;
      const chordTag = s.chordLabel !== '---' ? `CHORD ${s.chordLabel}` : 'CHORD ---';
      ctx.fillText(chordTag, r.x + r.w - 92, r.y + 4);
    }

    const fast = s.fastChroma;
    const slow = s.slowChroma;

    let maxF = 0.05;
    let maxS = 0.05;
    for (let i = 0; i < 12; i++) {
      if (fast[i] > maxF) maxF = fast[i];
      if (slow[i] > maxS) maxS = slow[i];
    }

    const chordRoot = s.chordCode >= 0 && s.chordCode < 24 ? s.chordCode % 12 : -1;
    const keyRoot = s.keyCode >= 0 && s.keyCode < 24 ? s.keyCode % 12 : -1;

    const colW = r.w / 12;
    const pad = Math.min(6, Math.max(2, colW * 0.12));
    const innerGap = colW > 32 ? 2 : 1;
    const bw = Math.max(3, (colW - pad * 2 - innerGap) * 0.5);

    ctx.font = `600 ${colW < 28 ? 10 : 11.5}px ${FONT_MONO}`;
    ctx.textAlign = 'center';
    ctx.textBaseline = 'middle';

    for (let i = 0; i < 12; i++) {
      const x0 = r.x + i * colW;
      const isChordRoot = i === chordRoot;
      const isKeyRoot = i === keyRoot;

      // Subtle CRT column highlight on detected chord root
      if (isChordRoot) {
        ctx.fillStyle = 'rgba(79, 212, 235, 0.11)';
        ctx.fillRect(x0 + 1, r.y + topPad, colW - 2, baseY - (r.y + topPad));
        ctx.fillStyle = 'rgba(79, 212, 235, 0.55)';
        ctx.fillRect(x0 + 2, baseY + 1, colW - 4, 1.5);
      } else if (isKeyRoot) {
        ctx.fillStyle = 'rgba(230, 169, 69, 0.07)';
        ctx.fillRect(x0 + 1, r.y + topPad, colW - 2, baseY - (r.y + topPad));
      }

      // Fast chord chroma bar
      const fh = clamp(fast[i] / maxF, 0.0, 1.0) * barHMax;
      if (fh >= 0.8) {
        const fx = x0 + pad;
        const fy = baseY - fh;
        ctx.fillStyle = this._fastBarGrad || COLOR_CHROMA_FAST;
        ctx.fillRect(fx, fy, bw, fh);
        ctx.fillStyle = COLOR_CHROMA_FAST_CAP;
        ctx.fillRect(fx, fy, bw, Math.min(2, fh));
      }

      // Slow accumulated key chroma bar
      const sh = clamp(slow[i] / maxS, 0.0, 1.0) * barHMax;
      if (sh >= 0.8) {
        const sx = x0 + pad + bw + innerGap;
        const sy = baseY - sh;
        ctx.fillStyle = this._slowBarGrad || COLOR_CHROMA_SLOW;
        ctx.fillRect(sx, sy, bw, sh);
        ctx.fillStyle = COLOR_CHROMA_SLOW_CAP;
        ctx.fillRect(sx, sy, bw, Math.min(2, sh));
      }

      // Note label
      const labelY = baseY + labelH * 0.52;
      if (isChordRoot) {
        ctx.fillStyle = '#8ef0ff';
      } else if (isKeyRoot) {
        ctx.fillStyle = '#ffd580';
      } else {
        ctx.fillStyle = COLOR_TEXT_LABEL;
      }
      ctx.fillText(NOTES[i], x0 + colW * 0.5, labelY);
    }
  }

  reset() {
    this._displayScale = 0.1;
    this._lastRenderScale = 0.1;
    this._hasFrame = false;
    this._lastSeq = -1;
    this._dirty = false;
    this._ghost1Len = 0;
    this._ghost2Len = 0;
    const s = this._snap;
    s.active = false;
    s.bpmLocked = false;
    s.bpm = 0;
    s.db = -120;
    s.peak = 0;
    s.flux = 0;
    s.grit = 0;
    s.chordCode = -1;
    s.chordLabel = '---';
    s.keyCode = -1;
    s.keyLabel = '---';
    s.keyScore = 0;
    s.pcmScope.fill(0);
    s.fluxTrace.fill(0);
    s.fastChroma.fill(0);
    s.slowChroma.fill(0);
    s.rawHead.fill(0);
    this._drawIdle();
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
