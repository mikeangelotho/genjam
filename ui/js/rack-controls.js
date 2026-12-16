/**
 * GenJam Hardware Rack Controls
 * - RotaryKnob: Skeuomorphic machined metal rotary knob with SVG LED ring,
 *   pointer drag (Shift = fine), mouse wheel, double-click reset, full ARIA keyboard support.
 * - updatePatchCables: Animates both the Unit 02 Front-Panel Signal Tap braided cloth
 *   patch cable and the Unit 05 Rear Studio Patchbay SVG signal flow diagram.
 */

const SVG_NS = 'http://www.w3.org/2000/svg';

function clamp(v, lo, hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

function countDecimals(step) {
  if (!Number.isFinite(step) || step <= 0) return 2;
  const s = String(step);
  const idx = s.indexOf('.');
  return idx >= 0 ? s.length - idx - 1 : 0;
}

function polarToCartesian(cx, cy, r, angleDeg) {
  // angleDeg: 0 = 12 o'clock, +90 = 3 o'clock, -135 = 7:30, +135 = 4:30
  const rad = ((angleDeg - 90) * Math.PI) / 180;
  return {
    x: cx + r * Math.cos(rad),
    y: cy + r * Math.sin(rad),
  };
}

function describeArc(cx, cy, r, startDeg, endDeg) {
  const span = Math.abs(endDeg - startDeg);
  if (span < 0.25) return '';
  const a0 = Math.min(startDeg, endDeg);
  const a1 = Math.max(startDeg, endDeg);
  const start = polarToCartesian(cx, cy, r, a0);
  const end = polarToCartesian(cx, cy, r, a1);
  const largeArc = a1 - a0 > 180 ? 1 : 0;
  return `M ${start.x.toFixed(2)} ${start.y.toFixed(2)} A ${r} ${r} 0 ${largeArc} 1 ${end.x.toFixed(2)} ${end.y.toFixed(2)}`;
}

function computeFineStep(step) {
  if (!Number.isFinite(step) || step >= 1) return Math.max(1, step || 1);
  if (step >= 0.1) return Number((step * 0.5).toFixed(4));
  return 0.01;
}

export class RotaryKnob {
  constructor(containerEl, opts = {}) {
    if (!containerEl) {
      throw new Error('RotaryKnob requires a container element');
    }
    this.container = containerEl;
    this.min = typeof opts.min === 'number' ? opts.min : 0;
    this.max = typeof opts.max === 'number' ? opts.max : 1;
    this.step = typeof opts.step === 'number' && opts.step > 0 ? opts.step : 0.1;
    this._fineStep = typeof opts.fineStep === 'number' && opts.fineStep > 0
      ? opts.fineStep
      : computeFineStep(this.step);
    this.decimals = countDecimals(this.step);
    this.defaultValue = typeof opts.defaultValue === 'number' ? opts.defaultValue : this.min;
    this.value = this._quantize(typeof opts.value === 'number' ? opts.value : this.defaultValue, false);
    this.accent = opts.accent || 'amber';
    this.size = opts.size || 'md';
    this.label = opts.label || 'Control';
    this.bipolar = Boolean(opts.bipolar ?? (this.min < 0 && this.max > 0));
    this.format = typeof opts.format === 'function' ? opts.format : (v) => v.toFixed(this.decimals);

    this.onInput = opts.onInput || null;
    this.onChange = opts.onChange || null;
    this.onDragStart = opts.onDragStart || null;
    this.onDragEnd = opts.onDragEnd || null;
    this.onReset = opts.onReset || null;

    this._dragging = false;
    this._dragStartY = 0;
    this._dragStartVal = this.value;
    this._disabled = false;

    this._buildDom();
    this._bindEvents();
    this._render();
  }

  _quantize(val, fine = false) {
    const clamped = clamp(Number(val), this.min, this.max);
    const qStep = fine ? this._fineStep : this.step;
    const qDecimals = Math.max(this.decimals, countDecimals(qStep), 4);
    const snapped = this.min + Math.round((clamped - this.min) / qStep) * qStep;
    return clamp(Number(snapped.toFixed(qDecimals)), this.min, this.max);
  }

  _buildDom() {
    this.container.innerHTML = '';

    const el = document.createElement('div');
    el.className = `rotary-knob${this.size === 'sm' ? ' knob-sm' : ''}`;
    el.dataset.accent = this.accent;
    el.setAttribute('role', 'slider');
    el.setAttribute('tabindex', '0');
    el.setAttribute('aria-label', this.label);
    el.setAttribute('aria-valuemin', String(this.min));
    el.setAttribute('aria-valuemax', String(this.max));
    el.title = `${this.label} (Drag vertically, Shift = fine, Double-click to reset)`;

    const svg = document.createElementNS(SVG_NS, 'svg');
    svg.setAttribute('class', 'knob-ring-svg');
    svg.setAttribute('viewBox', '0 0 68 68');
    svg.setAttribute('aria-hidden', 'true');

    // Crisp engraved radial tick marks encircling the machined LED arc
    const tickCount = this.size === 'sm' ? 9 : 11;
    const midIdx = (tickCount - 1) / 2;
    for (let i = 0; i < tickCount; i++) {
      const deg = -135 + (i / (tickCount - 1)) * 270;
      const isMajor = i === 0 || i === tickCount - 1 || i === midIdx;
      const rInner = isMajor ? 28.4 : 29.2;
      const rOuter = isMajor ? 33.1 : 32.3;
      const p0 = polarToCartesian(34, 34, rInner, deg);
      const p1 = polarToCartesian(34, 34, rOuter, deg);
      const tick = document.createElementNS(SVG_NS, 'line');
      tick.setAttribute('class', isMajor ? 'knob-tick major' : 'knob-tick');
      tick.setAttribute('x1', p0.x.toFixed(1));
      tick.setAttribute('y1', p0.y.toFixed(1));
      tick.setAttribute('x2', p1.x.toFixed(1));
      tick.setAttribute('y2', p1.y.toFixed(1));
      svg.appendChild(tick);
    }

    const track = document.createElementNS(SVG_NS, 'path');
    track.setAttribute('class', 'knob-ring-track');
    track.setAttribute('d', describeArc(34, 34, 25.5, -135, 135));
    svg.appendChild(track);

    // Optional calibrated zero-detent tick for bipolar knobs
    if (this.bipolar && this.min < 0 && this.max > 0) {
      const zeroNorm = (0 - this.min) / (this.max - this.min);
      const zeroDeg = -135 + zeroNorm * 270;
      const p0 = polarToCartesian(34, 34, 23.0, zeroDeg);
      const p1 = polarToCartesian(34, 34, 33.2, zeroDeg);
      const zeroTick = document.createElementNS(SVG_NS, 'line');
      zeroTick.setAttribute('class', 'knob-tick zero');
      zeroTick.setAttribute('x1', p0.x.toFixed(1));
      zeroTick.setAttribute('y1', p0.y.toFixed(1));
      zeroTick.setAttribute('x2', p1.x.toFixed(1));
      zeroTick.setAttribute('y2', p1.y.toFixed(1));
      svg.appendChild(zeroTick);
    }

    const arc = document.createElementNS(SVG_NS, 'path');
    arc.setAttribute('class', 'knob-ring-arc');
    svg.appendChild(arc);

    // Stationary machined housing -> rotating knurled rotor + pointer -> fixed studio lighting dome
    const housing = document.createElement('div');
    housing.className = 'knob-housing';

    const rotor = document.createElement('div');
    rotor.className = 'knob-rotor';

    const lighting = document.createElement('div');
    lighting.className = 'knob-lighting';

    housing.appendChild(rotor);
    housing.appendChild(lighting);

    el.appendChild(svg);
    el.appendChild(housing);
    this.container.appendChild(el);

    this.el = el;
    this.arcEl = arc;
    this.rotorEl = rotor;
  }

  _bindEvents() {
    this._onPointerDown = (e) => {
      if (this._disabled || (e.button !== undefined && e.button !== 0)) return;
      e.preventDefault();
      this.el.focus();
      this._dragging = true;
      this._dragStartY = e.clientY;
      this._dragStartVal = this.value;
      this.el.classList.add('is-dragging');
      if (this.el.setPointerCapture) {
        try { this.el.setPointerCapture(e.pointerId); } catch (_) {}
      }
      if (this.onDragStart) this.onDragStart(this.value);
    };

    this._onPointerMove = (e) => {
      if (!this._dragging) return;
      e.preventDefault();
      const dy = this._dragStartY - e.clientY;
      const pixelsForFull = e.shiftKey ? 440 : 145;
      const range = this.max - this.min;
      const next = this._quantize(this._dragStartVal + (dy / pixelsForFull) * range, e.shiftKey);
      if (Math.abs(next - this.value) > 1e-6) {
        this.value = next;
        this._render();
        if (this.onInput) this.onInput(this.value);
      }
    };

    this._onPointerUp = (e) => {
      if (!this._dragging) return;
      this._dragging = false;
      this.el.classList.remove('is-dragging');
      if (this.el.releasePointerCapture && e.pointerId !== undefined) {
        try { this.el.releasePointerCapture(e.pointerId); } catch (_) {}
      }
      if (this.onDragEnd) this.onDragEnd(this.value);
      if (this.onChange) this.onChange(this.value);
    };

    this._onWheel = (e) => {
      if (this._disabled) return;
      e.preventDefault();
      const dir = e.deltaY < 0 ? 1 : -1;
      const stepSize = e.shiftKey ? this._fineStep : this.step;
      const next = this._quantize(this.value + dir * stepSize, e.shiftKey);
      if (Math.abs(next - this.value) > 1e-6) {
        this.value = next;
        this._render();
        if (this.onInput) this.onInput(this.value);
        if (this.onChange) this.onChange(this.value);
      }
    };

    this._onDblClick = (e) => {
      if (this._disabled) return;
      e.preventDefault();
      const next = this._quantize(this.defaultValue, false);
      this.value = next;
      this._render();
      if (this.onReset) this.onReset(this.value);
      else {
        if (this.onInput) this.onInput(this.value);
        if (this.onChange) this.onChange(this.value);
      }
    };

    this._onKeyDown = (e) => {
      if (this._disabled) return;
      let handled = true;
      let next = this.value;
      const fine = e.shiftKey;
      const arrowStep = fine ? this._fineStep : this.step;

      if (e.key === 'ArrowUp' || e.key === 'ArrowRight') {
        next = this._quantize(this.value + arrowStep, fine);
      } else if (e.key === 'ArrowDown' || e.key === 'ArrowLeft') {
        next = this._quantize(this.value - arrowStep, fine);
      } else if (e.key === 'PageUp') {
        next = this._quantize(this.value + this.step * 5, false);
      } else if (e.key === 'PageDown') {
        next = this._quantize(this.value - this.step * 5, false);
      } else if (e.key === 'Home') {
        next = this.min;
      } else if (e.key === 'End') {
        next = this.max;
      } else if (e.key === 'Backspace' || e.key === 'Delete') {
        next = this._quantize(this.defaultValue, false);
      } else {
        handled = false;
      }

      if (handled) {
        e.preventDefault();
        if (Math.abs(next - this.value) > 1e-6) {
          this.value = next;
          this._render();
          if (this.onInput) this.onInput(this.value);
          if (this.onChange) this.onChange(this.value);
        }
      }
    };

    this.el.addEventListener('pointerdown', this._onPointerDown);
    this.el.addEventListener('pointermove', this._onPointerMove);
    this.el.addEventListener('pointerup', this._onPointerUp);
    this.el.addEventListener('pointercancel', this._onPointerUp);
    this.el.addEventListener('wheel', this._onWheel, { passive: false });
    this.el.addEventListener('dblclick', this._onDblClick);
    this.el.addEventListener('keydown', this._onKeyDown);
  }

  _render() {
    const range = Math.max(1e-6, this.max - this.min);
    const norm = clamp((this.value - this.min) / range, 0, 1);
    const deg = -135 + norm * 270;

    this.rotorEl.style.transform = `rotate(${deg.toFixed(1)}deg)`;

    let startDeg = -135;
    if (this.bipolar && this.min < 0 && this.max > 0) {
      const zeroNorm = clamp((0 - this.min) / range, 0, 1);
      startDeg = -135 + zeroNorm * 270;
    }
    const arcD = describeArc(34, 34, 25.5, startDeg, deg);
    this.arcEl.setAttribute('d', arcD);

    this.el.setAttribute('aria-valuenow', String(this.value));
    this.el.setAttribute('aria-valuetext', this.format(this.value));
  }

  setValue(val, { silent = true } = {}) {
    if (!Number.isFinite(val)) return;
    const fine = Math.abs(val - this._quantize(val, false)) > 1e-5;
    const next = this._quantize(val, fine);
    const changed = Math.abs(next - this.value) > 1e-6;
    this.value = next;
    this._render();
    if (!silent && changed) {
      if (this.onInput) this.onInput(this.value);
      if (this.onChange) this.onChange(this.value);
    }
  }

  getValue() {
    return this.value;
  }

  isDragging() {
    return this._dragging;
  }

  setDisabled(disabled) {
    this._disabled = !!disabled;
    this.el.style.opacity = this._disabled ? '0.5' : '1';
    this.el.setAttribute('aria-disabled', String(this._disabled));
  }

  destroy() {
    if (!this.el) return;
    this.el.removeEventListener('pointerdown', this._onPointerDown);
    this.el.removeEventListener('pointermove', this._onPointerMove);
    this.el.removeEventListener('pointerup', this._onPointerUp);
    this.el.removeEventListener('pointercancel', this._onPointerUp);
    this.el.removeEventListener('wheel', this._onWheel);
    this.el.removeEventListener('dblclick', this._onDblClick);
    this.el.removeEventListener('keydown', this._onKeyDown);
  }
}

// ==================== BRAIDED PATCH CABLE & SIGNAL FLOW RENDERER ====================

let lastCableState = null;
let lastFrontCableKey = '';
let lastRearCableKey = '';
let cachedStripWidth = 0;
let stripObserverBound = false;
let stripResizeRaf = 0;

function ensureTapStripObserver() {
  if (stripObserverBound || typeof ResizeObserver === 'undefined') return;
  const wrap = document.getElementById('tapStripWrap');
  if (!wrap) return;
  stripObserverBound = true;
  const ro = new ResizeObserver((entries) => {
    const entry = entries[0];
    if (!entry) return;
    const nextW = Math.round(entry.contentRect.width);
    if (nextW === cachedStripWidth || nextW < 10) return;
    cachedStripWidth = nextW;
    if (!lastCableState) return;
    if (stripResizeRaf) cancelAnimationFrame(stripResizeRaf);
    stripResizeRaf = requestAnimationFrame(() => {
      stripResizeRaf = 0;
      const vizOn = lastCableState.mode === 'visualizer' || lastCableState.mode === 'both';
      const vizTap = lastCableState.vizTap || 'input';
      const key = `${vizOn ? 1 : 0}|${vizTap}|${cachedStripWidth}`;
      if (key !== lastFrontCableKey) {
        if (updateFrontPanelTapCable({ vizOn, vizTap })) {
          lastFrontCableKey = key;
        }
      }
    });
  });
  ro.observe(wrap);
}

/**
 * Memoized updater for both the Unit 02 front-panel braided Signal Tap patch cable
 * and the Unit 05 rear-panel Studio Patchbay SVG signal routing diagram.
 * Avoids forced synchronous layout reads and skips Unit 05 SVG mutations while collapsed.
 */
export function updatePatchCables(state = {}) {
  ensureTapStripObserver();

  lastCableState = { ...lastCableState, ...state };
  const mode = lastCableState.mode || 'both';
  const vizTap = lastCableState.vizTap || 'input';
  const vizOn = mode === 'visualizer' || mode === 'both';
  const magOn = mode === 'magenta' || mode === 'both';
  const listening = lastCableState.listening !== false;
  const muted = Boolean(lastCableState.muted);
  const dryMonitorOn = (lastCableState.dryGain || 0) > 0.01;
  const booting = Boolean(lastCableState.booting);
  const gpuLoaded = lastCableState.gpuLoaded !== false;
  const patchbayOpen = Boolean(lastCableState.patchbayOpen);
  const force = Boolean(state.force);

  // 1) Unit 02 Front-Panel Signal Tap Patch Cable (only when state or observed strip width changed)
  const frontKey = `${vizOn ? 1 : 0}|${vizTap}|${cachedStripWidth}`;
  if (force || frontKey !== lastFrontCableKey) {
    if (updateFrontPanelTapCable({ vizOn, vizTap })) {
      lastFrontCableKey = `${vizOn ? 1 : 0}|${vizTap}|${cachedStripWidth}`;
    }
  }

  // 2) Unit 05 Rear Routing Patchbay SVG Diagram (skip completely while collapsed!)
  if (patchbayOpen) {
    const rearKey = `${mode}|${vizTap}|${booting ? 1 : 0}|${gpuLoaded ? 1 : 0}|${listening ? 1 : 0}|${muted ? 1 : 0}|${dryMonitorOn ? 1 : 0}`;
    if (force || rearKey !== lastRearCableKey) {
      updateRearPatchbayDiagram({
        mode,
        vizTap,
        vizOn,
        magOn,
        listening,
        muted,
        dryMonitorOn,
        booting,
        gpuLoaded,
      });
      lastRearCableKey = rearKey;
    }
  }
}

function updateFrontPanelTapCable({ vizOn, vizTap }) {
  const wrap = document.getElementById('tapStripWrap');
  const grommet = document.getElementById('tapCableGrommet');
  const svg = document.getElementById('tapCableSvg');
  const shadowPath = document.getElementById('tapCableShadow');
  const sheathPath = document.getElementById('tapCableSheath');
  const braidPath = document.getElementById('tapCableBraid');
  const plugDot = document.getElementById('tapCablePlug');

  if (!wrap || !svg || !sheathPath || !braidPath) return false;

  const jackMap = {
    input: document.getElementById('tapJackInput'),
    band: document.getElementById('tapJackBand'),
    mix: document.getElementById('tapJackMix'),
  };
  const targetBtn = jackMap[vizTap] || jackMap.input;
  const socketEl = targetBtn ? targetBtn.querySelector('.jack-socket') : null;
  if (!socketEl) return false;

  const wRect = wrap.getBoundingClientRect();
  if (wRect.width < 10 || wRect.height < 10) return false;
  cachedStripWidth = Math.round(wRect.width);

  const sRect = socketEl.getBoundingClientRect();
  const tx = sRect.left - wRect.left + sRect.width * 0.5;
  const ty = sRect.top - wRect.top + sRect.height * 0.5;

  // Anchor cleanly into the turned brass panel grommet inside the tap strip
  let sx = 14;
  let sy = wRect.height * 0.5;
  if (grommet) {
    const gRect = grommet.getBoundingClientRect();
    sx = gRect.left - wRect.left + gRect.width * 0.5;
    sy = gRect.top - wRect.top + gRect.height * 0.5;
  }

  // Gentle realistic catenary drape contained cleanly inside the Unit 02 header lip
  const span = Math.max(20, Math.abs(tx - sx));
  const drape = clamp(8 + span * 0.04, 8, 13);
  const sagY = Math.min(wRect.height + 4, Math.max(sy, ty) + drape);
  const c1x = sx + (tx - sx) * 0.28;
  const c2x = sx + (tx - sx) * 0.74;
  const d = `M ${sx.toFixed(1)} ${sy.toFixed(1)} C ${c1x.toFixed(1)} ${sagY.toFixed(1)}, ${c2x.toFixed(1)} ${(sagY + 1.5).toFixed(1)}, ${tx.toFixed(1)} ${ty.toFixed(1)}`;

  if (shadowPath) shadowPath.setAttribute('d', d);
  sheathPath.setAttribute('d', d);
  braidPath.setAttribute('d', d);

  const colorMap = {
    input: '#d98a36',
    band: '#44d685',
    mix: '#56ccf2',
  };
  const activeColor = colorMap[vizTap] || '#d98a36';
  sheathPath.setAttribute('stroke', vizOn ? '#3b2414' : '#26221e');
  braidPath.setAttribute('stroke', vizOn ? activeColor : '#574e46');
  svg.style.opacity = vizOn ? '1' : '0.3';

  if (plugDot) {
    plugDot.setAttribute('cx', tx.toFixed(1));
    plugDot.setAttribute('cy', ty.toFixed(1));
    plugDot.setAttribute('fill', vizOn ? activeColor : '#4f4842');
  }

  return true;
}

function setSvgCable(id, active, color, flow = true) {
  const base = document.getElementById(`${id}Base`);
  const pulse = document.getElementById(`${id}Flow`);
  if (base) {
    base.setAttribute('opacity', active ? '0.92' : '0.18');
    base.setAttribute('stroke', active ? color : '#3c3630');
  }
  if (pulse) {
    pulse.setAttribute('opacity', active && flow ? '0.88' : '0');
    pulse.setAttribute('stroke', active ? '#fff3d6' : 'transparent');
    pulse.classList.toggle('pb-cable-active', active && flow);
  }
}

function setSvgNodeState(nodeId, badgeId, active, badgeText, accentColor) {
  const node = document.getElementById(nodeId);
  const badge = document.getElementById(badgeId);
  if (node) {
    node.setAttribute('opacity', active ? '1' : '0.45');
  }
  if (badge) {
    badge.textContent = badgeText;
    badge.setAttribute('fill', accentColor);
  }
}

function updateRearPatchbayDiagram(s) {
  const pbSvg = document.getElementById('patchbaySvg');
  if (!pbSvg) return;

  // Input -> Preamp (always hot)
  setSvgCable('pbInToPre', true, '#e89d3c', true);

  // Preamp -> Jam-Ear DSP (lit when viz active & tap uses input or mix)
  const preToDsp = s.vizOn && (s.vizTap === 'input' || s.vizTap === 'mix');
  setSvgCable('pbPreToDsp', preToDsp, '#45db84', true);

  // Preamp -> Magenta CUDA (lit when magenta on & listening)
  const preToMag = s.magOn && s.listening;
  setSvgCable('pbPreToMag', preToMag, '#e87a3d', !s.booting);

  // Magenta CUDA -> Jam-Ear DSP (lit when viz active & mag on & tap is band or mix)
  const magToDsp = s.vizOn && s.magOn && (s.vizTap === 'band' || s.vizTap === 'mix');
  setSvgCable('pbMagToDsp', magToDsp, '#55cef2', true);

  // Magenta CUDA -> WASAPI Out (lit when mag on & not muted)
  const magToOut = s.magOn && !s.muted;
  setSvgCable('pbMagToOut', magToOut, '#f29d2c', !s.booting);

  // Preamp -> WASAPI Out (Dry Monitor bypass cable)
  setSvgCable('pbDryToOut', s.dryMonitorOn, '#55cef2', true);

  // Node Badges
  setSvgNodeState(
    'pbNodeDsp',
    'pbBadgeDsp',
    s.vizOn,
    s.vizOn ? `TAP: ${String(s.vizTap).toUpperCase()}` : 'STANDBY',
    s.vizOn ? '#71f0a6' : '#8b8071'
  );

  let magBadge = 'STANDBY';
  let magColor = '#8b8071';
  if (s.booting) {
    magBadge = 'BOOTING CUDA...';
    magColor = '#ffc25c';
  } else if (s.magOn) {
    magBadge = s.listening ? 'ACTIVE · LISTEN' : 'ACTIVE · FREE-RUN';
    magColor = s.listening ? '#ffc25c' : '#88e0fb';
  } else {
    magBadge = s.gpuLoaded ? 'STANDBY (WARM)' : 'EJECTED (0 MB)';
    magColor = '#8b8071';
  }
  setSvgNodeState('pbNodeMag', 'pbBadgeMag', s.magOn || s.booting, magBadge, magColor);

  setSvgNodeState(
    'pbNodeOut',
    'pbBadgeOut',
    magToOut || s.dryMonitorOn,
    s.muted && !s.dryMonitorOn ? 'BAND MUTED' : (s.magOn ? 'WET + MIX' : (s.dryMonitorOn ? 'DRY MON' : 'SILENT')),
    s.muted && !s.dryMonitorOn ? '#ff7e70' : '#ffc25c'
  );
}
