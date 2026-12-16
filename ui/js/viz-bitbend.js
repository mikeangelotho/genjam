// GenJam — Real-Time Audio-Driven Media Container Bitbend Visualizer
// Faithful 1:1 port of jam-ear's bitbend.rs:
//   Mode 1 ('harmonic'): Harmonic Bits (radial bass/valence lens, 32-band relief, RGB split, Bayer LSB, 8x8 PCM f32 XOR)
//   Mode 2 ('bitplane'): Bitplane Sculpture (anchored geometry, pure 0..6 bitplane Bayer carving + grit wave XOR)
//   Mode 3 ('dqt'):      Codec DQT (real JPEG 0xFF 0xDB DQT & 0xFF 0xDA SOS marker parser + live audio mutation + off-thread decode)
// Supports static images (PNG/JPG/WebP/BMP), animated GIF (ImageDecoder), and looping videos (MP4/MOV/M4V/WebM/MKV/OGV).

const MAX_IMAGE_W = 640;
const MAX_IMAGE_H = 400;
const MAX_VIDEO_W = 640;
const MAX_VIDEO_H = 360;
const MAX_GIF_FRAMES = 180;
const JPEG_QUALITY = 0.86;

const VIDEO_EXTS = new Set(['mp4', 'mov', 'm4v', 'webm', 'mkv', 'ogv']);

// 4x4 signed Bayer dither matrix (flattened Int32Array for unboxed inner-loop reads)
const BAYER4_FLAT = new Int32Array([
  -8,  0, -6,  2,
   4, -4,  6, -2,
  -5,  3, -7,  1,
   7, -1,  5, -3,
]);

// Detect host endianness once so RGBA pixel reads/writes can use 32-bit packed Uint32Array views
const IS_LITTLE_ENDIAN = new Uint8Array(new Uint32Array([0x01020304]).buffer)[0] === 0x04;

// Pre-computed 256-entry popcount lookup table for DQT bit-diff depth measurement
const POPCOUNT_U8 = new Uint8Array(256);
for (let i = 0; i < 256; i++) {
  let n = i;
  let c = 0;
  while (n) {
    c += n & 1;
    n >>= 1;
  }
  POPCOUNT_U8[i] = c;
}

const DEFAULT_ART_W = 640;
const DEFAULT_ART_H = 360;

/**
 * Generates a high-contrast retro-studio Oscilloscope-Prism & Solar Horizon
 * procedural composition crafted to warp vividly in Harmonic Bits, Bitplane, and Codec DQT modes.
 */
function renderDefaultStudioArtwork(canvas, ctx, w, h) {
  canvas.width = w;
  canvas.height = h;

  const cx = w * 0.5;
  const horizonY = Math.round(h * 0.60);

  // 1. Deep nocturnal studio sky -> molten copper horizon gradient
  const skyGrad = ctx.createLinearGradient(0, 0, 0, horizonY);
  skyGrad.addColorStop(0.0, '#070913');
  skyGrad.addColorStop(0.38, '#130c24');
  skyGrad.addColorStop(0.70, '#3a142d');
  skyGrad.addColorStop(0.90, '#9e3824');
  skyGrad.addColorStop(1.0, '#eb9534');
  ctx.fillStyle = skyGrad;
  ctx.fillRect(0, 0, w, horizonY + 1);

  // 2. Subtle high-contrast geometric reticle grid & orbital arcs in upper sky
  ctx.save();
  ctx.strokeStyle = 'rgba(136, 224, 251, 0.12)';
  ctx.lineWidth = 1;
  for (let r = 88; r <= 240; r += 38) {
    ctx.beginPath();
    ctx.arc(cx, horizonY - 26, r, Math.PI * 1.06, Math.PI * 1.94);
    ctx.stroke();
  }
  // Calibration crosshair ticks
  ctx.strokeStyle = 'rgba(255, 214, 148, 0.22)';
  ctx.beginPath();
  for (let i = 1; i < 16; i++) {
    const x = Math.round((w * i) / 16) + 0.5;
    const tickH = i % 4 === 0 ? 10 : 5;
    ctx.moveTo(x, 12);
    ctx.lineTo(x, 12 + tickH);
  }
  ctx.stroke();
  ctx.restore();

  // 3. Radiant Venetian-Sliced Analog Solar Disc on horizon
  const sunCy = horizonY - 24;
  const sunR = 96;
  ctx.save();
  ctx.beginPath();
  ctx.arc(cx, sunCy, sunR, 0, Math.PI * 2);
  ctx.clip();

  const sunGrad = ctx.createLinearGradient(cx, sunCy - sunR, cx, sunCy + sunR);
  sunGrad.addColorStop(0.0, '#fff3bf');
  sunGrad.addColorStop(0.32, '#ffb63d');
  sunGrad.addColorStop(0.64, '#e84c3d');
  sunGrad.addColorStop(1.0, '#6a1246');
  ctx.fillStyle = sunGrad;
  ctx.fillRect(cx - sunR, sunCy - sunR, sunR * 2, sunR * 2);

  // Crisp Venetian scanline cutouts across lower half of sun (dramatic Harmonic/DQT edges)
  ctx.fillStyle = '#140b1f';
  const bandOffsets = [10, 24, 38, 52, 66, 80];
  const bandHeights = [2.5, 4.0, 5.5, 7.0, 9.0, 11.5];
  for (let i = 0; i < bandOffsets.length; i++) {
    ctx.fillRect(cx - sunR - 2, sunCy + bandOffsets[i], sunR * 2 + 4, bandHeights[i]);
  }
  ctx.restore();

  // Warm solar atmosphere halo
  const haloGrad = ctx.createRadialGradient(cx, sunCy, sunR * 0.72, cx, sunCy, sunR * 1.9);
  haloGrad.addColorStop(0, 'rgba(255, 178, 68, 0.28)');
  haloGrad.addColorStop(0.5, 'rgba(232, 76, 61, 0.12)');
  haloGrad.addColorStop(1, 'rgba(0, 0, 0, 0)');
  ctx.fillStyle = haloGrad;
  ctx.fillRect(0, 0, w, horizonY + 20);

  // 4. Angular Twin Horizon Ridges (faceted studio silhouettes)
  ctx.save();
  ctx.beginPath();
  ctx.moveTo(0, horizonY);
  ctx.lineTo(0, horizonY - 46);
  ctx.lineTo(74, horizonY - 82);
  ctx.lineTo(132, horizonY - 38);
  ctx.lineTo(192, horizonY - 64);
  ctx.lineTo(254, horizonY);
  ctx.closePath();
  const ridgeL = ctx.createLinearGradient(0, horizonY - 82, 0, horizonY);
  ridgeL.addColorStop(0, '#2a1632');
  ridgeL.addColorStop(1, '#0c0814');
  ctx.fillStyle = ridgeL;
  ctx.fill();
  ctx.strokeStyle = 'rgba(242, 157, 44, 0.55)';
  ctx.lineWidth = 1.5;
  ctx.stroke();

  ctx.beginPath();
  ctx.moveTo(w, horizonY);
  ctx.lineTo(w, horizonY - 54);
  ctx.lineTo(w - 68, horizonY - 92);
  ctx.lineTo(w - 134, horizonY - 42);
  ctx.lineTo(w - 196, horizonY - 70);
  ctx.lineTo(w - 252, horizonY);
  ctx.closePath();
  const ridgeR = ctx.createLinearGradient(0, horizonY - 92, 0, horizonY);
  ridgeR.addColorStop(0, '#241838');
  ridgeR.addColorStop(1, '#0b0813');
  ctx.fillStyle = ridgeR;
  ctx.fill();
  ctx.strokeStyle = 'rgba(76, 201, 240, 0.52)';
  ctx.lineWidth = 1.5;
  ctx.stroke();
  ctx.restore();

  // 5. Perspective Studio Floor Grid
  const floorH = h - horizonY;
  const floorGrad = ctx.createLinearGradient(0, horizonY, 0, h);
  floorGrad.addColorStop(0, '#130b1c');
  floorGrad.addColorStop(0.45, '#090e14');
  floorGrad.addColorStop(1, '#050809');
  ctx.fillStyle = floorGrad;
  ctx.fillRect(0, horizonY, w, floorH);

  // Horizon plasma seam
  const seamGrad = ctx.createLinearGradient(0, horizonY, w, horizonY);
  seamGrad.addColorStop(0, 'rgba(76, 201, 240, 0.25)');
  seamGrad.addColorStop(0.5, '#ffcf6e');
  seamGrad.addColorStop(1, 'rgba(76, 201, 240, 0.25)');
  ctx.fillStyle = seamGrad;
  ctx.fillRect(0, horizonY - 1, w, 2.5);

  ctx.save();
  ctx.beginPath();
  ctx.rect(0, horizonY, w, floorH);
  ctx.clip();

  // Converging radial grid rays
  ctx.strokeStyle = 'rgba(76, 201, 240, 0.34)';
  ctx.lineWidth = 1.1;
  ctx.beginPath();
  for (let i = -10; i <= 10; i++) {
    const botX = cx + i * 76;
    ctx.moveTo(cx + i * 10, horizonY);
    ctx.lineTo(botX, h + 6);
  }
  ctx.stroke();

  // Exponentially spaced perspective depth lines
  for (let k = 1; k <= 9; k++) {
    const t = Math.pow(k / 9, 2.05);
    const gy = Math.round(horizonY + t * floorH) + 0.5;
    ctx.strokeStyle = k <= 3
      ? 'rgba(242, 157, 44, 0.36)'
      : 'rgba(76, 201, 240, 0.30)';
    ctx.beginPath();
    ctx.moveTo(0, gy);
    ctx.lineTo(w, gy);
    ctx.stroke();
  }
  ctx.restore();

  // 6. Centerpiece Luminous Oscilloscope Prism & Spectral Dispersion Ribbons
  const py = horizonY - 38;
  const pRx = 58;
  const pRy = 74;

  // Incident tungsten-white beam from left into prism
  ctx.save();
  const inBeam = ctx.createLinearGradient(0, py + 24, cx - 22, py - 4);
  inBeam.addColorStop(0, 'rgba(255, 226, 168, 0.08)');
  inBeam.addColorStop(0.7, 'rgba(255, 244, 214, 0.72)');
  inBeam.addColorStop(1, '#ffffff');
  ctx.strokeStyle = inBeam;
  ctx.lineWidth = 4.5;
  ctx.beginPath();
  ctx.moveTo(0, py + 28);
  ctx.lineTo(cx - 24, py - 2);
  ctx.stroke();

  // Refracted 5-band chromatic fan exiting right face of prism
  const spectrumCols = ['#ff595e', '#f29d2c', '#5be8a8', '#4cc9f0', '#b68df5'];
  for (let i = 0; i < spectrumCols.length; i++) {
    const spread = (i - 2) * 18;
    ctx.fillStyle = spectrumCols[i];
    ctx.globalAlpha = 0.72;
    ctx.beginPath();
    ctx.moveTo(cx + 22, py - 6 + (i - 2) * 3.5);
    ctx.lineTo(w, py - 24 + spread * 2.1);
    ctx.lineTo(w, py - 8 + spread * 2.1);
    ctx.lineTo(cx + 22, py + 2 + (i - 2) * 3.5);
    ctx.closePath();
    ctx.fill();
  }
  ctx.globalAlpha = 1.0;

  // Faceted Diamond Prism Monolith
  // Left dark facet
  ctx.beginPath();
  ctx.moveTo(cx, py - pRy);
  ctx.lineTo(cx - pRx, py + 6);
  ctx.lineTo(cx, py + pRy * 0.72);
  ctx.closePath();
  const leftFacet = ctx.createLinearGradient(cx - pRx, py - pRy, cx, py + pRy);
  leftFacet.addColorStop(0, '#2a3742');
  leftFacet.addColorStop(0.55, '#121920');
  leftFacet.addColorStop(1, '#080b0f');
  ctx.fillStyle = leftFacet;
  ctx.fill();

  // Right luminous facet
  ctx.beginPath();
  ctx.moveTo(cx, py - pRy);
  ctx.lineTo(cx + pRx, py + 6);
  ctx.lineTo(cx, py + pRy * 0.72);
  ctx.closePath();
  const rightFacet = ctx.createLinearGradient(cx, py - pRy, cx + pRx, py + pRy);
  rightFacet.addColorStop(0, 'rgba(136, 224, 251, 0.55)');
  rightFacet.addColorStop(0.45, 'rgba(42, 74, 68, 0.72)');
  rightFacet.addColorStop(1, 'rgba(20, 26, 28, 0.92)');
  ctx.fillStyle = rightFacet;
  ctx.fill();

  // Internal P31 phosphor oscilloscope sine wave etched through prism core
  ctx.beginPath();
  for (let i = -44; i <= 44; i++) {
    const t = i / 44;
    const env = 1 - t * t;
    const x = cx + i;
    const y = py + 2 + Math.sin(t * Math.PI * 4.0) * 18 * env;
    if (i === -44) ctx.moveTo(x, y);
    else ctx.lineTo(x, y);
  }
  ctx.strokeStyle = 'rgba(91, 232, 168, 0.38)';
  ctx.lineWidth = 5;
  ctx.stroke();
  ctx.strokeStyle = '#9effd1';
  ctx.lineWidth = 1.6;
  ctx.stroke();

  // Crisp machined specular diamond edges + center spine
  ctx.strokeStyle = '#e8f7ff';
  ctx.lineWidth = 1.8;
  ctx.beginPath();
  ctx.moveTo(cx, py - pRy);
  ctx.lineTo(cx - pRx, py + 6);
  ctx.lineTo(cx, py + pRy * 0.72);
  ctx.lineTo(cx + pRx, py + 6);
  ctx.closePath();
  ctx.stroke();

  ctx.strokeStyle = 'rgba(255, 228, 178, 0.65)';
  ctx.lineWidth = 1.1;
  ctx.beginPath();
  ctx.moveTo(cx, py - pRy);
  ctx.lineTo(cx, py + pRy * 0.72);
  ctx.moveTo(cx - pRx, py + 6);
  ctx.lineTo(cx + pRx, py + 6);
  ctx.stroke();
  ctx.restore();

  // 7. Subtle High-Contrast Studio Calibration Swatches (lower corners)
  const swatches = ['#f29d2c', '#5be8a8', '#4cc9f0', '#b68df5', '#e84c3d', '#eee6da'];
  const swW = 14;
  const swH = 8;
  for (let i = 0; i < swatches.length; i++) {
    ctx.fillStyle = swatches[i];
    ctx.fillRect(14 + i * (swW + 2), h - 22, swW, swH);
  }
  // Monochrome luminance step wedge on lower-right
  for (let i = 0; i < 6; i++) {
    const v = Math.round(32 + i * 42);
    ctx.fillStyle = `rgb(${v},${v},${v})`;
    ctx.fillRect(w - 14 - (6 - i) * (swW + 2), h - 22, swW, swH);
  }
}

function clamp(v, lo, hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

function getFileExt(name) {
  if (!name) return '';
  const dot = name.lastIndexOf('.');
  return dot >= 0 ? name.slice(dot + 1).toLowerCase() : '';
}

function fitDimensions(w, h, maxW, maxH) {
  const sw = Math.max(1, w | 0);
  const sh = Math.max(1, h | 0);
  if (sw <= maxW && sh <= maxH) {
    return [Math.max(16, sw & ~7), Math.max(16, sh & ~7)];
  }
  const scale = Math.min(maxW / sw, maxH / sh);
  const nw = Math.max(16, Math.floor(sw * scale) & ~7);
  const nh = Math.max(16, Math.floor(sh * scale) & ~7);
  return [nw, nh];
}

function sampleLutF32(src, len, startFrac, spanFrac, out) {
  if (!src || src.length < 2 || len === 0) {
    out.fill(0);
    return;
  }
  const srcLen = src.length;
  const maxIdx = srcLen - 2;
  const start = startFrac * srcLen;
  const span = Math.max(spanFrac * srcLen, 1.0);
  const inv = 1.0 / Math.max(len - 1, 1);
  for (let i = 0; i < len; i++) {
    let pos = start + i * inv * span;
    if (pos < 0.0) pos = 0.0;
    else if (pos > maxIdx) pos = maxIdx;
    const idx = pos | 0;
    const frac = pos - idx;
    out[i] = src[idx] * (1.0 - frac) + src[idx + 1] * frac;
  }
}

/**
 * Exact port of jam-ear's parse_jpeg_markers (bitbend.rs lines 900-984).
 * Finds all 8-bit 0xFF 0xDB (DQT) 64-byte table ranges, pads 64 zero bytes before 0xFF 0xD9 (EOI),
 * and builds an Int32Array of safe SOS entropy scan byte offsets.
 * @param {Uint8Array} raw
 */
function parseJpegMarkers(raw) {
  const dqtRanges = [];
  let scanStart = -1;
  let eoiPos = -1;

  if (raw.length < 4 || raw[0] !== 0xFF || raw[1] !== 0xD8) {
    return { jpegBytes: raw, dqtRanges, scanOffsets: new Int32Array(0) };
  }

  let i = 2;
  while (i + 1 < raw.length) {
    if (raw[i] !== 0xFF) {
      i++;
      continue;
    }
    while (i + 1 < raw.length && raw[i + 1] === 0xFF) {
      i++;
    }
    if (i + 1 >= raw.length) break;

    const marker = raw[i + 1];
    i += 2;

    if (marker === 0xD9) {
      eoiPos = i - 2;
      break;
    }
    if (marker === 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
      continue;
    }
    if (i + 2 > raw.length) break;

    const segLen = (raw[i] << 8) | raw[i + 1];
    if (segLen < 2 || i + segLen > raw.length) break;

    if (marker === 0xDB) {
      // Define Quantization Table (DQT)
      let p = i + 2;
      const segEnd = i + segLen;
      while (p < segEnd) {
        const pqTq = raw[p];
        p++;
        const precision = pqTq >> 4;
        const tableBytes = precision === 0 ? 64 : 128;
        if (p + tableBytes <= segEnd) {
          if (precision === 0) {
            dqtRanges.push({ start: p, end: p + 64 });
          }
          p += tableBytes;
        } else {
          break;
        }
      }
    } else if (marker === 0xDA) {
      // Start Of Scan (SOS)
      scanStart = i + segLen;
      let j = scanStart;
      while (j + 1 < raw.length) {
        if (raw[j] === 0xFF && raw[j + 1] === 0xD9) {
          eoiPos = j;
          break;
        }
        j++;
      }
      break;
    }

    i += segLen;
  }

  if (scanStart < 0) {
    return { jpegBytes: raw, dqtRanges, scanOffsets: new Int32Array(0) };
  }

  const eoi = eoiPos >= 0 ? eoiPos : raw.length;
  const padded = new Uint8Array(raw.length + 64);
  padded.set(raw.subarray(0, eoi), 0);
  // [eoi .. eoi + 64) stays 0x00 (padding guard before EOI, identical to jam-ear)
  if (eoi < raw.length) {
    padded.set(raw.subarray(eoi), eoi + 64);
  }

  const safeStart = Math.min(scanStart + 24, eoi);
  let safeCount = 0;
  for (let pos = safeStart; pos < eoi; pos++) {
    if (padded[pos] !== 0xFF && padded[pos - 1] !== 0xFF) {
      safeCount++;
    }
  }
  const scanOffsets = new Int32Array(safeCount);
  let k = 0;
  for (let pos = safeStart; pos < eoi; pos++) {
    if (padded[pos] !== 0xFF && padded[pos - 1] !== 0xFF) {
      scanOffsets[k++] = pos;
    }
  }

  return { jpegBytes: padded, dqtRanges, scanOffsets };
}

function canvasToJpegBytes(canvas, quality = JPEG_QUALITY) {
  return new Promise((resolve, reject) => {
    canvas.toBlob(
      (blob) => {
        if (!blob) {
          reject(new Error('JPEG encode returned empty blob'));
          return;
        }
        blob.arrayBuffer().then(
          (buf) => resolve(new Uint8Array(buf)),
          (err) => reject(err)
        );
      },
      'image/jpeg',
      quality
    );
  });
}

function createSmoothFeat() {
  return {
    db: -120.0,
    peak: 0.0,
    flux: 0.0,
    pitchHz: 0.0,
    pitchNorm: 0.35,
    centroid: 0.3,
    grit: 0.0,
    polyphony: 0.0,
    valence: 0.0,
    crestFactor: 0.0,
    beatPhase: 0.0,
    bands: new Float32Array(8),
    spectrum: new Float32Array(32),
    fastChroma: new Float32Array(12),
  };
}

// ============================================================================
// Mode 1: Harmonic Bits (exact port of bitbend.rs warp_harmonic_bits)
// ============================================================================
function warpHarmonicBits(
  clean,
  clean32,
  w,
  h,
  pcm,
  feat,
  amount,
  colWave,
  colWaveBits,
  rowWave,
  colSpec,
  rowSpec,
  colDxLens,
  colAbsWx,
  colSplitScale,
  outRgba,
  out32
) {
  const total = w * h * 4;
  if (!clean || clean.length !== total || outRgba.length !== total) {
    return 0;
  }

  sampleLutF32(pcm, w, 0.0, 0.75, colWave);
  sampleLutF32(pcm, h, 0.25, 0.75, rowWave);
  sampleLutF32(feat.spectrum, w, 0.0, 1.0, colSpec);
  sampleLutF32(feat.spectrum, h, 0.0, 1.0, rowSpec);

  const bands = feat.bands;
  const bass = (bands[0] + bands[1]) * 0.5;
  const treble = (bands[5] + bands[6] + bands[7]) / 3.0;
  const bpInv = 1.0 - clamp(feat.beatPhase, 0.0, 1.0);
  const beatPulse = bpInv * bpInv * bpInv;

  const halfW = w * 0.5;
  const halfH = h * 0.5;
  const cx = w * (0.35 + feat.pitchNorm * 0.30);
  const cy = h * (0.62 - feat.pitchNorm * 0.24);
  const invW = 1.0 / Math.max(halfW, 1.0);
  const invH = 1.0 / Math.max(halfH, 1.0);

  const radialSign = feat.valence >= -0.05 ? -1.0 : 1.0;
  const lensStrength = radialSign * amount * (0.045 + bass * 0.14 + beatPulse * bass * 0.05);
  const lensInvW2 = lensStrength * invW * invW;
  const lensInvH2 = lensStrength * invH * invH;

  const minDim = w < h ? w : h;
  const reliefAmp = amount * minDim * (0.012 + feat.polyphony * 0.028);

  const maxBitsF = clamp(amount * (1.8 + feat.grit * 3.0 + treble * 1.4), 0.0, 5.0);
  const maxBits = Math.round(maxBitsF);

  const contrast = 1.0 + amount * (0.12 + feat.centroid * 0.45 + feat.crestFactor * 0.20);
  const contrastDelta = contrast - 1.0;
  const warmShift = amount * feat.valence * 26.0;
  const brightLift = amount * (feat.centroid - 0.35) * 28.0;
  const midBase = 128.0 + brightLift;

  const splitAngle = feat.pitchNorm * (Math.PI * 2.0) + feat.valence * 0.6;
  const fluxSplit = Math.min(feat.flux * 0.05, 0.65);
  const splitMag =
    amount * minDim * 0.014 * (0.55 + feat.crestFactor * 0.65 + fluxSplit);
  const splitCos = Math.cos(splitAngle);
  const splitSin = Math.sin(splitAngle);

  const gritEtch = clamp(amount * feat.grit * 1.4, 0.0, 1.0);
  const hasGritEtch = gritEtch > 0.25;
  const fluxCorrupt = Math.min(feat.flux * 0.06, 0.75);
  const corruptDrive = clamp(amount * (0.35 + feat.grit * 0.85 + fluxCorrupt), 0.0, 1.8);
  const corruptBitDepth = clamp(Math.round(1.5 + corruptDrive * 2.2), 1, 5);
  const corruptMask = (1 << corruptBitDepth) - 1;
  const pitchPhase = ((feat.pitchNorm * 12.0) | 0) & 3;

  // Precompute x-only terms once per frame (O(w) instead of O(w*h))
  for (let x = 0; x < w; x++) {
    const dxPx = x - cx;
    colDxLens[x] = dxPx * dxPx * lensInvW2;
    const wx = colWave[x];
    colAbsWx[x] = wx < 0.0 ? -wx : wx;
    colSplitScale[x] = splitMag * (0.45 + 0.55 * colSpec[x]);
  }

  const maxX = w - 1;
  const maxY = h - 1;

  if (IS_LITTLE_ENDIAN && clean32 !== null && out32 !== null) {
    for (let y = 0; y < h; y++) {
      const dyPx = y - cy;
      const lensDy2 = dyPx * dyPx * lensInvH2;
      const wy = rowWave[y];
      const absWy = wy < 0.0 ? -wy : wy;
      const sySpec = rowSpec[h - 1 - y];
      const rowPix = y * w;
      const bayerYOff = (y & 3) << 2;
      const by = y >> 3;
      const wy35 = wy * 0.35;
      const sy35 = sySpec * 0.35;
      const syRelief = sySpec * reliefAmp;
      const wyRelief = wy * reliefAmp;
      const absWy45 = absWy * 0.45;

      for (let x = 0; x < w; x++) {
        const dxPx = x - cx;
        const lensR2 = colDxLens[x] + lensDy2;

        const wx = colWave[x];
        const absWx = colAbsWx[x];
        const sxSpec = colSpec[x];

        const relief = wx * syRelief + sxSpec * wyRelief;
        const baseX = x + dxPx * lensR2 + relief;
        const baseY = y + dyPx * lensR2 - relief * 0.7;

        const wavePush = (wx * 0.65 + wy35) * colSplitScale[x];
        const cdx = splitCos * wavePush;
        const cdy = splitSin * wavePush;

        const rxF = baseX + cdx;
        const rx = rxF <= 0.0 ? 0 : rxF >= maxX ? maxX : (rxF + 0.5) | 0;
        const ryF = baseY + cdy;
        const ry = ryF <= 0.0 ? 0 : ryF >= maxY ? maxY : (ryF + 0.5) | 0;

        const gx = baseX <= 0.0 ? 0 : baseX >= maxX ? maxX : (baseX + 0.5) | 0;
        const gy = baseY <= 0.0 ? 0 : baseY >= maxY ? maxY : (baseY + 0.5) | 0;

        const bxF = baseX - cdx;
        const bxS = bxF <= 0.0 ? 0 : bxF >= maxX ? maxX : (bxF + 0.5) | 0;
        const byF = baseY - cdy;
        const byS = byF <= 0.0 ? 0 : byF >= maxY ? maxY : (byF + 0.5) | 0;

        const r0 = clean32[ry * w + rx] & 0xFF;
        const g0 = (clean32[gy * w + gx] >> 8) & 0xFF;
        const b0 = (clean32[byS * w + bxS] >> 16) & 0xFF;

        let localSpec = sxSpec * 0.65 + sy35 + absWx * absWy45;
        if (localSpec > 1.0) localSpec = 1.0;

        const localC = 1.0 + contrastDelta * (0.35 + 0.65 * localSpec);
        const warmLoc = warmShift * localSpec;

        let rf = (r0 - 128.0) * localC + midBase + warmLoc;
        if (rf < 0.0) rf = 0.0; else if (rf > 255.0) rf = 255.0;

        let gf = (g0 - 128.0) * localC + midBase + warmLoc * 0.25;
        if (gf < 0.0) gf = 0.0; else if (gf > 255.0) gf = 255.0;

        let bf = (b0 - 128.0) * localC + midBase - warmLoc;
        if (bf < 0.0) bf = 0.0; else if (bf > 255.0) bf = 255.0;

        const bits = (localSpec * maxBitsF) | 0;
        let ro;
        let go;
        let bo;

        if (bits === 0) {
          ro = rf | 0;
          go = gf | 0;
          bo = bf | 0;
        } else {
          const step = 1 << bits;
          const lowMask = step - 1;
          const mask = ~lowMask;
          const bayer = (BAYER4_FLAT[bayerYOff + (x & 3)] * step) >> 4;

          let qr = (rf | 0) + bayer;
          if (qr < 0) qr = 0; else if (qr > 255) qr = 255;
          ro = qr & mask;

          let qg = (gf | 0) + bayer;
          if (qg < 0) qg = 0; else if (qg > 255) qg = 255;
          go = qg & mask;

          let qb = (bf | 0) + bayer;
          if (qb < 0) qb = 0; else if (qb > 255) qb = 255;
          bo = qb & mask;

          if (hasGritEtch) {
            const lsb = (((wx * 0.5 + 0.5) * lowMask) | 0) & lowMask;
            const mixMask = (lowMask * gritEtch) | 0;
            const etchBits = lsb & mixMask;
            ro |= etchBits;
            go |= etchBits;
            bo |= etchBits;
          }
        }

        // Deterministic 8x8-block raw PCM f32 bit-XOR corruption on strong crests/grit
        if ((((x >> 3) ^ by) & 3) === pitchPhase) {
          if (localSpec * corruptDrive * (absWx + absWy) > 0.72) {
            const pcmBits = ((colWaveBits[x] >>> 13) & 0xFF) & corruptMask;
            ro ^= pcmBits;
            go ^= pcmBits >>> 1;
            bo ^= (((pcmBits << 1) | (pcmBits >>> 7)) & 0xFF) & corruptMask;
          }
        }

        out32[rowPix + x] = -16777216 | (bo << 16) | (go << 8) | ro;
      }
    }
    return maxBits;
  }

  // Big-endian portable fallback
  for (let y = 0; y < h; y++) {
    const dyPx = y - cy;
    const lensDy2 = dyPx * dyPx * lensInvH2;
    const wy = rowWave[y];
    const absWy = wy < 0.0 ? -wy : wy;
    const sySpec = rowSpec[h - 1 - y];
    const rowPix = y * w;
    const bayerYOff = (y & 3) << 2;
    const by = y >> 3;
    const wy35 = wy * 0.35;
    const sy35 = sySpec * 0.35;
    const syRelief = sySpec * reliefAmp;
    const wyRelief = wy * reliefAmp;

    for (let x = 0; x < w; x++) {
      const dxPx = x - cx;
      const lensR2 = colDxLens[x] + lensDy2;
      const wx = colWave[x];
      const absWx = colAbsWx[x];
      const sxSpec = colSpec[x];
      const relief = wx * syRelief + sxSpec * wyRelief;
      const baseX = x + dxPx * lensR2 + relief;
      const baseY = y + dyPx * lensR2 - relief * 0.7;
      const wavePush = (wx * 0.65 + wy35) * colSplitScale[x];
      const cdx = splitCos * wavePush;
      const cdy = splitSin * wavePush;

      const rxF = baseX + cdx;
      const rx = rxF <= 0.0 ? 0 : rxF >= maxX ? maxX : (rxF + 0.5) | 0;
      const ryF = baseY + cdy;
      const ry = ryF <= 0.0 ? 0 : ryF >= maxY ? maxY : (ryF + 0.5) | 0;
      const gx = baseX <= 0.0 ? 0 : baseX >= maxX ? maxX : (baseX + 0.5) | 0;
      const gy = baseY <= 0.0 ? 0 : baseY >= maxY ? maxY : (baseY + 0.5) | 0;
      const bxF = baseX - cdx;
      const bxS = bxF <= 0.0 ? 0 : bxF >= maxX ? maxX : (bxF + 0.5) | 0;
      const byF = baseY - cdy;
      const byS = byF <= 0.0 ? 0 : byF >= maxY ? maxY : (byF + 0.5) | 0;

      const r0 = clean[(ry * w + rx) * 4];
      const g0 = clean[(gy * w + gx) * 4 + 1];
      const b0 = clean[(byS * w + bxS) * 4 + 2];

      let localSpec = sxSpec * 0.65 + sy35 + absWx * absWy * 0.45;
      if (localSpec > 1.0) localSpec = 1.0;
      const localC = 1.0 + contrastDelta * (0.35 + 0.65 * localSpec);
      const warmLoc = warmShift * localSpec;

      let rf = clamp((r0 - 128.0) * localC + midBase + warmLoc, 0.0, 255.0);
      let gf = clamp((g0 - 128.0) * localC + midBase + warmLoc * 0.25, 0.0, 255.0);
      let bf = clamp((b0 - 128.0) * localC + midBase - warmLoc, 0.0, 255.0);

      const bits = (localSpec * maxBitsF) | 0;
      let ro = rf | 0;
      let go = gf | 0;
      let bo = bf | 0;
      if (bits > 0) {
        const step = 1 << bits;
        const lowMask = step - 1;
        const mask = ~lowMask;
        const bayer = (BAYER4_FLAT[bayerYOff + (x & 3)] * step) >> 4;
        ro = clamp((rf | 0) + bayer, 0, 255) & mask;
        go = clamp((gf | 0) + bayer, 0, 255) & mask;
        bo = clamp((bf | 0) + bayer, 0, 255) & mask;
        if (hasGritEtch) {
          const etchBits = ((((wx * 0.5 + 0.5) * lowMask) | 0) & lowMask) & ((lowMask * gritEtch) | 0);
          ro |= etchBits;
          go |= etchBits;
          bo |= etchBits;
        }
      }
      if ((((x >> 3) ^ by) & 3) === pitchPhase && localSpec * corruptDrive * (absWx + absWy) > 0.72) {
        const pcmBits = ((colWaveBits[x] >>> 13) & 0xFF) & corruptMask;
        ro ^= pcmBits;
        go ^= pcmBits >>> 1;
        bo ^= (((pcmBits << 1) | (pcmBits >>> 7)) & 0xFF) & corruptMask;
      }

      const d = (rowPix + x) * 4;
      outRgba[d] = ro;
      outRgba[d + 1] = go;
      outRgba[d + 2] = bo;
      outRgba[d + 3] = 255;
    }
  }

  return maxBits;
}

// ============================================================================
// Mode 2: Bitplane Sculpture (exact port of bitbend.rs warp_bitplane_sculpt)
// ============================================================================
function warpBitplaneSculpt(
  clean,
  clean32,
  w,
  h,
  pcm,
  feat,
  amount,
  colWave,
  rowWave,
  colSpec,
  rowSpec,
  outRgba,
  out32
) {
  const total = w * h * 4;
  if (!clean || clean.length !== total || outRgba.length !== total) {
    return 0;
  }

  sampleLutF32(pcm, w, 0.0, 0.75, colWave);
  sampleLutF32(pcm, h, 0.25, 0.75, rowWave);
  sampleLutF32(feat.spectrum, w, 0.0, 1.0, colSpec);
  sampleLutF32(feat.spectrum, h, 0.0, 1.0, rowSpec);

  const rBias = clamp(0.75 + feat.valence * 0.35 + feat.bands[0] * 0.4, 0.4, 1.4);
  const gBias = clamp(0.75 + feat.centroid * 0.50, 0.4, 1.4);
  const bBias = clamp(0.75 - feat.valence * 0.35 + feat.pitchNorm * 0.45, 0.4, 1.4);

  const maxBitsF = clamp(amount * (2.6 + feat.grit * 2.8 + feat.polyphony * 1.2), 0.0, 6.0);
  const maxBits = Math.round(maxBitsF);
  const gritActive = feat.grit > 0.18;
  const gritClamped = feat.grit < 1.0 ? feat.grit : 1.0;

  const rScale = maxBitsF * rBias;
  const gScale = maxBitsF * gBias;
  const bScale = maxBitsF * bBias;

  if (IS_LITTLE_ENDIAN && clean32 !== null && out32 !== null) {
    for (let y = 0; y < h; y++) {
      const wy = rowWave[y];
      const wy55 = wy * 0.55;
      const wyNorm = wy * 0.5 + 0.5;
      const sy35 = rowSpec[h - 1 - y] * 0.35;
      const rowPix = y * w;
      const bayerYOff = (y & 3) << 2;

      for (let x = 0; x < w; x++) {
        const wx = colWave[x];
        const sx = colSpec[x];
        const p = rowPix + x;

        const px = clean32[p];
        const r0 = px & 0xFF;
        const g0 = (px >> 8) & 0xFF;
        const b0 = (px >> 16) & 0xFF;

        let specField = sx * 0.65 + sy35;
        if (specField < 0.0) specField = 0.0;
        else if (specField > 1.0) specField = 1.0;

        let waveField = wx * 0.55 + wy55;
        if (waveField < -1.0) waveField = -1.0;
        else if (waveField > 1.0) waveField = 1.0;

        const absWf = waveField < 0.0 ? -waveField : waveField;
        let drive = specField * 0.75 + absWf * 0.45;
        if (drive < 0.0) drive = 0.0;
        else if (drive > 1.0) drive = 1.0;

        let rb = (drive * rScale) | 0;
        if (rb > 6) rb = 6;
        let gb = (drive * gScale) | 0;
        if (gb > 6) gb = 6;
        let bb = (drive * bScale) | 0;
        if (bb > 6) bb = 6;

        const bayer = BAYER4_FLAT[bayerYOff + (x & 3)];

        let ro = r0;
        if (rb > 0) {
          const step = 1 << rb;
          const lowMask = step - 1;
          let dith = r0 + ((bayer * step) >> 4);
          if (dith < 0) dith = 0; else if (dith > 255) dith = 255;
          const high = dith & (~lowMask & 0xFF);
          if (gritActive) {
            const waveBits = (((waveField * 0.5 + 0.5) * lowMask) | 0) & lowMask;
            const gritMask = (lowMask * gritClamped) | 0;
            ro = high | ((r0 & lowMask) ^ (waveBits & gritMask));
          } else {
            ro = high;
          }
        }

        let go = g0;
        if (gb > 0) {
          const step = 1 << gb;
          const lowMask = step - 1;
          let dith = g0 + ((bayer * step) >> 4);
          if (dith < 0) dith = 0; else if (dith > 255) dith = 255;
          const high = dith & (~lowMask & 0xFF);
          if (gritActive) {
            const waveBits = (((wx * 0.5 + 0.5) * lowMask) | 0) & lowMask;
            const gritMask = (lowMask * gritClamped) | 0;
            go = high | ((g0 & lowMask) ^ (waveBits & gritMask));
          } else {
            go = high;
          }
        }

        let bo = b0;
        if (bb > 0) {
          const step = 1 << bb;
          const lowMask = step - 1;
          let dith = b0 + ((bayer * step) >> 4);
          if (dith < 0) dith = 0; else if (dith > 255) dith = 255;
          const high = dith & (~lowMask & 0xFF);
          if (gritActive) {
            const waveBits = ((wyNorm * lowMask) | 0) & lowMask;
            const gritMask = (lowMask * gritClamped) | 0;
            bo = high | ((b0 & lowMask) ^ (waveBits & gritMask));
          } else {
            bo = high;
          }
        }

        out32[p] = -16777216 | (bo << 16) | (go << 8) | ro;
      }
    }
    return maxBits;
  }

  for (let y = 0; y < h; y++) {
    const wy = rowWave[y];
    const wy55 = wy * 0.55;
    const wyNorm = wy * 0.5 + 0.5;
    const sy35 = rowSpec[h - 1 - y] * 0.35;
    const rowPix = y * w;
    const bayerYOff = (y & 3) << 2;

    for (let x = 0; x < w; x++) {
      const wx = colWave[x];
      const sx = colSpec[x];
      const d = (rowPix + x) * 4;
      const r0 = clean[d];
      const g0 = clean[d + 1];
      const b0 = clean[d + 2];

      const specField = clamp(sx * 0.65 + sy35, 0.0, 1.0);
      const waveField = clamp(wx * 0.55 + wy55, -1.0, 1.0);
      const drive = clamp(specField * 0.75 + Math.abs(waveField) * 0.45, 0.0, 1.0);

      const rb = Math.min((drive * rScale) | 0, 6);
      const gb = Math.min((drive * gScale) | 0, 6);
      const bb = Math.min((drive * bScale) | 0, 6);
      const bayer = BAYER4_FLAT[bayerYOff + (x & 3)];

      let ro = r0;
      if (rb > 0) {
        const step = 1 << rb;
        const lowMask = step - 1;
        const high = clamp(r0 + ((bayer * step) >> 4), 0, 255) & (~lowMask & 0xFF);
        ro = gritActive
          ? high | ((r0 & lowMask) ^ ((((waveField * 0.5 + 0.5) * lowMask) | 0) & lowMask & ((lowMask * gritClamped) | 0)))
          : high;
      }
      let go = g0;
      if (gb > 0) {
        const step = 1 << gb;
        const lowMask = step - 1;
        const high = clamp(g0 + ((bayer * step) >> 4), 0, 255) & (~lowMask & 0xFF);
        go = gritActive
          ? high | ((g0 & lowMask) ^ ((((wx * 0.5 + 0.5) * lowMask) | 0) & lowMask & ((lowMask * gritClamped) | 0)))
          : high;
      }
      let bo = b0;
      if (bb > 0) {
        const step = 1 << bb;
        const lowMask = step - 1;
        const high = clamp(b0 + ((bayer * step) >> 4), 0, 255) & (~lowMask & 0xFF);
        bo = gritActive
          ? high | ((b0 & lowMask) ^ (((wyNorm * lowMask) | 0) & lowMask & ((lowMask * gritClamped) | 0)))
          : high;
      }

      outRgba[d] = ro;
      outRgba[d + 1] = go;
      outRgba[d + 2] = bo;
      outRgba[d + 3] = 255;
    }
  }

  return maxBits;
}

// ============================================================================
// Mode 3: Codec DQT Mutator (exact port of bitbend.rs warp_jpeg_dqt_precision)
// ============================================================================
function mutateJpegDqtAndSos(
  jpegMeta,
  feat,
  amount,
  scratchJpeg,
  touchedPos,
  touchedOrig
) {
  scratchJpeg.set(jpegMeta.jpegBytes);

  const bands = feat.bands;
  const chroma = feat.fastChroma;
  const dqtRanges = jpegMeta.dqtRanges;
  const chromaMood = 1.0 + Math.abs(feat.valence) * 0.65 + feat.polyphony * 0.55;
  const lumaGritMul = 0.65 + feat.grit * 1.15 + feat.centroid * 0.45;

  let maxBits = 0;

  for (let tblIdx = 0; tblIdx < dqtRanges.length; tblIdx++) {
    const range = dqtRanges[tblIdx];
    const len = Math.max(0, range.end - range.start);
    const isChromaTbl = tblIdx > 0;
    for (let j = 1; j < len; j++) {
      const idx = range.start + j;
      const orig = scratchJpeg[idx];
      let bandIdx = (((j - 1) * 8) / 63) | 0;
      if (bandIdx > 7) bandIdx = 7;
      const bandE = bands[bandIdx];
      const chromaE = chroma[j % 12];

      const boost = isChromaTbl
        ? amount * (22.0 + bandE * 115.0 + chromaE * 85.0) * chromaMood
        : amount * (14.0 + bandE * 125.0) * lumaGritMul;

      let bent = (orig + boost) | 0;
      if (bent < 1) bent = 1;
      else if (bent > 245) bent = 245;

      const diffBits = POPCOUNT_U8[orig ^ bent];
      if (diffBits > maxBits) maxBits = diffBits;
      scratchJpeg[idx] = bent;
    }
  }

  // Deterministic 1..3 byte SOS bitstream bit-nudge anchored by pitchNorm
  let touchedCount = 0;
  const scanOffsets = jpegMeta.scanOffsets;
  if (
    scanOffsets &&
    scanOffsets.length > 0 &&
    amount > 0.30 &&
    (feat.flux > 1.8 || feat.grit > 0.24)
  ) {
    const safeLen = scanOffsets.length;
    const hits = Math.min(3, 1 + ((amount * 1.4 + feat.grit * 1.6) | 0));
    const bitMask = amount > 1.0 ? 0x07 : 0x03;
    const base = (((1.0 - feat.pitchNorm) * 0.72 + 0.14) * safeLen) | 0;
    const stride = (safeLen / 5) | 0;
    for (let h = 0; h < hits; h++) {
      const offIdx = (base + h * stride) % safeLen;
      const pos = scanOffsets[offIdx < 0 ? offIdx + safeLen : offIdx];
      const orig = scratchJpeg[pos];
      const delta = ((((bands[h & 7] * 15.0) | 0) | 1) & bitMask);
      let bent = orig ^ delta;
      if (bent === 0xFF) bent = 0xFE;
      touchedPos[touchedCount] = pos;
      touchedOrig[touchedCount] = orig;
      touchedCount++;
      scratchJpeg[pos] = bent;
    }
  }

  return { maxBits: Math.min(maxBits, 7), touchedCount };
}

export class BitbendVisualizer {
  /**
   * @param {HTMLElement} containerEl
   * @param {{ onStatusChange?: (state: object) => void }} [callbacks]
   */
  constructor(containerEl, callbacks = {}) {
    this._container = containerEl;
    this._onStatusChange = callbacks && typeof callbacks.onStatusChange === 'function'
      ? callbacks.onStatusChange
      : null;

    this._canvas = document.createElement('canvas');
    this._canvas.style.width = '100%';
    this._canvas.style.height = '100%';
    this._canvas.style.display = 'block';
    this._container.appendChild(this._canvas);

    this._ctx =
      this._canvas.getContext('2d', { alpha: false, desynchronized: true }) ||
      this._canvas.getContext('2d', { alpha: false });

    this._cssW = 0;
    this._cssH = 0;
    this._dpr = 1;

    // Public configuration & telemetry state
    this._mode = 'harmonic'; // 'harmonic' | 'bitplane' | 'dqt'
    this._intensity = 1.0;
    this._fillScreen = false;
    this._loading = false;
    this._statusMsg = 'Studio Prism · Drop image, GIF, or video';
    this._warpEnv = 0.0;
    this._lastBitsDepth = 0;

    // Active media state
    this._media = null; // { kind: 'frames'|'video', name, isDefault?, width, height, ... }
    this._frameIdx = 0;
    this._lastFrameStepMs = performance.now();
    this._loadGen = 0;

    // Change-tracking to skip redundant CPU pixel loops & 60 FPS redraws
    this._lastSeq = -1;
    this._dirty = true;
    this._dqtDirty = false;
    this._lastFrozen = false;

    // Smooth continuous audio tracking (zero per-frame GC)
    this._smoothPcm = new Float32Array(512);
    this._smoothFeat = createSmoothFeat();

    // Offscreen working canvases & pre-allocated CPU pixel buffers (allocated once per media dimensions)
    this._readCanvas = document.createElement('canvas');
    this._readCtx = this._readCanvas.getContext('2d', { willReadFrequently: true });

    this._outCanvas = document.createElement('canvas');
    this._outCtx = this._outCanvas.getContext('2d');
    this._outImageData = null;
    this._outRgba = null;
    this._out32 = null;

    this._colWave = new Float32Array(0);
    this._colWaveBits = new Uint32Array(0);
    this._rowWave = new Float32Array(0);
    this._colSpec = new Float32Array(0);
    this._rowSpec = new Float32Array(0);
    this._colDxLens = new Float32Array(0);
    this._colAbsWx = new Float32Array(0);
    this._colSplitScale = new Float32Array(0);

    // Non-overlapping async Codec DQT pipeline state
    this._dqtBusy = false;
    this._dqtGen = 0;
    this._dqtBitmap = null;
    this._scratchJpeg = new Uint8Array(0);
    this._touchedSosPos = new Int32Array(4);
    this._touchedSosOrig = new Uint8Array(4);
    this._videoJpegMeta = null;
    this._videoJpegTime = -1;
    this._lastVideoCleanRgba = null;
    this._lastVideoClean32 = null;

    // Track whether clean frame needs upload to _outCanvas
    this._lastRenderedCleanKey = '';

    this._resizeObserver = new ResizeObserver(() => {
      if (this.resize()) {
        this._dirty = false;
        this._redrawCurrent();
      }
    });
    this._resizeObserver.observe(this._container);

    this.resize();
    this._initDefaultArtwork();
  }

  _initDefaultArtwork() {
    const gen = ++this._loadGen;
    const w = DEFAULT_ART_W;
    const h = DEFAULT_ART_H;

    this._releaseMediaResources();
    this._allocateScratchBuffers(w, h);

    renderDefaultStudioArtwork(this._readCanvas, this._readCtx, w, h);
    const imgData = this._readCtx.getImageData(0, 0, w, h);
    const cleanRgba = new Uint8ClampedArray(imgData.data);
    for (let i = 3; i < cleanRgba.length; i += 4) cleanRgba[i] = 255;
    const clean32 = new Int32Array(
      cleanRgba.buffer,
      cleanRgba.byteOffset,
      cleanRgba.byteLength >>> 2
    );

    const frameObj = {
      durationMs: 33,
      cleanRgba,
      clean32,
      jpegMeta: null,
    };

    this._media = {
      kind: 'frames',
      name: 'Studio Prism',
      isDefault: true,
      width: w,
      height: h,
      frames: [frameObj],
    };
    this._frameIdx = 0;
    this._lastFrameStepMs = performance.now();
    this._lastBitsDepth = 0;
    this._statusMsg = 'Studio Prism · Drop image, GIF, or video';
    this._dirty = true;
    this._emitStatus();
    this._redrawCurrent();

    // Asynchronously bake JPEG DQT markers once so Codec DQT mode works immediately on default art
    canvasToJpegBytes(this._readCanvas, JPEG_QUALITY)
      .then((rawJpeg) => {
        if (gen !== this._loadGen || !this._media || !this._media.isDefault) return;
        frameObj.jpegMeta = parseJpegMarkers(rawJpeg);
        this._dirty = true;
      })
      .catch(() => {});
  }

  _emitStatus() {
    if (this._onStatusChange) {
      this._onStatusChange(this.getState());
    }
  }

  _allocateScratchBuffers(w, h) {
    this._readCanvas.width = w;
    this._readCanvas.height = h;
    this._outCanvas.width = w;
    this._outCanvas.height = h;

    this._outImageData = this._outCtx.createImageData(w, h);
    this._outRgba = this._outImageData.data;
    this._out32 = new Int32Array(
      this._outRgba.buffer,
      this._outRgba.byteOffset,
      this._outRgba.byteLength >>> 2
    );

    // Persistent video readback pixel buffer (allocated once per media dimensions)
    this._lastVideoCleanRgba = new Uint8ClampedArray(w * h * 4);
    this._lastVideoClean32 = new Int32Array(
      this._lastVideoCleanRgba.buffer,
      this._lastVideoCleanRgba.byteOffset,
      this._lastVideoCleanRgba.byteLength >>> 2
    );

    // Shared ArrayBuffer view: _colWaveBits[x] gives exact IEEE-754 f32 bits of _colWave[x] with zero overhead
    const colWaveBuf = new ArrayBuffer(w * 4);
    this._colWave = new Float32Array(colWaveBuf);
    this._colWaveBits = new Uint32Array(colWaveBuf);
    this._rowWave = new Float32Array(h);
    this._colSpec = new Float32Array(w);
    this._rowSpec = new Float32Array(h);
    this._colDxLens = new Float32Array(w);
    this._colAbsWx = new Float32Array(w);
    this._colSplitScale = new Float32Array(w);
    this._lastRenderedCleanKey = '';
  }

  _releaseMediaResources() {
    this._dqtGen++;
    this._dqtBusy = false;
    if (this._dqtBitmap) {
      try { this._dqtBitmap.close(); } catch (_) {}
      this._dqtBitmap = null;
    }
    this._videoJpegMeta = null;
    this._videoJpegTime = -1;
    this._lastVideoCleanRgba = null;
    this._lastVideoClean32 = null;
    this._lastRenderedCleanKey = '';

    const m = this._media;
    if (m) {
      if (m.kind === 'video') {
        try {
          m.video.pause();
          m.video.removeAttribute('src');
          m.video.load();
        } catch (_) {}
        if (m.objectUrl) {
          URL.revokeObjectURL(m.objectUrl);
        }
      }
      this._media = null;
    }
  }

  /**
   * Load any supported image, animated GIF, or looping video File/Blob.
   * @param {File} file
   */
  async loadFile(file) {
    if (!file) return;
    const gen = ++this._loadGen;
    const name = file.name || 'media';
    const ext = getFileExt(name);
    const mime = (file.type || '').toLowerCase();

    this._loading = true;
    this._statusMsg = `Loading '${name}'...`;
    this._emitStatus();
    this._redrawCurrent();

    try {
      let loaded = null;
      const isVideo = mime.startsWith('video/') || VIDEO_EXTS.has(ext);
      const isGif = mime === 'image/gif' || ext === 'gif';

      if (isVideo) {
        loaded = await this._loadVideoFile(file, name, gen);
      } else if (isGif) {
        loaded = await this._loadGifFile(file, name, gen);
        if (!loaded && gen === this._loadGen) {
          loaded = await this._loadStaticImageFile(file, name, gen);
        }
      } else {
        loaded = await this._loadStaticImageFile(file, name, gen);
      }

      if (gen !== this._loadGen || !loaded) {
        // Superseded by a newer loadFile() or clearMedia()/destroy()
        if (loaded && loaded.kind === 'video') {
          try {
            loaded.video.pause();
            loaded.video.removeAttribute('src');
            loaded.video.load();
          } catch (_) {}
          if (loaded.objectUrl) URL.revokeObjectURL(loaded.objectUrl);
        }
        return;
      }

      this._releaseMediaResources();
      this._media = loaded;
      this._frameIdx = 0;
      this._lastFrameStepMs = performance.now();
      this._allocateScratchBuffers(loaded.width, loaded.height);

      if (loaded.kind === 'video') {
        this._lastVideoCleanRgba.set(loaded.initialRgba);
        loaded.initialRgba = null;
        this._statusMsg = `${loaded.name} (${loaded.width}x${loaded.height}, video looping)`;
      } else if (loaded.frames.length > 1) {
        this._statusMsg = `${loaded.name} (${loaded.width}x${loaded.height}, ${loaded.frames.length} frames looping)`;
      } else {
        this._statusMsg = `${loaded.name} (${loaded.width}x${loaded.height})`;
      }

      this._loading = false;
      this._lastBitsDepth = 0;
      this._dirty = true;
      this._emitStatus();
      this._redrawCurrent();
    } catch (err) {
      if (gen !== this._loadGen) return;
      this._loading = false;
      const msg = err && err.message ? err.message : String(err);
      this._statusMsg = `Load failed: ${msg}`;
      this._emitStatus();
      this._redrawCurrent();
      throw err;
    }
  }

  async _loadStaticImageFile(file, name, gen) {
    const bmp = await createImageBitmap(file);
    try {
      if (gen !== this._loadGen) return null;
      const [w, h] = fitDimensions(bmp.width, bmp.height, MAX_IMAGE_W, MAX_IMAGE_H);

      const tmpCanvas = document.createElement('canvas');
      tmpCanvas.width = w;
      tmpCanvas.height = h;
      const tmpCtx = tmpCanvas.getContext('2d', { willReadFrequently: true });
      tmpCtx.fillStyle = '#090a08';
      tmpCtx.fillRect(0, 0, w, h);
      tmpCtx.drawImage(bmp, 0, 0, w, h);

      const imgData = tmpCtx.getImageData(0, 0, w, h);
      const cleanRgba = new Uint8ClampedArray(imgData.data);
      for (let i = 3; i < cleanRgba.length; i += 4) cleanRgba[i] = 255;
      const clean32 = new Int32Array(cleanRgba.buffer, cleanRgba.byteOffset, cleanRgba.byteLength >>> 2);

      const rawJpeg = await canvasToJpegBytes(tmpCanvas, JPEG_QUALITY);
      if (gen !== this._loadGen) return null;
      const jpegMeta = parseJpegMarkers(rawJpeg);

      return {
        kind: 'frames',
        name,
        width: w,
        height: h,
        frames: [
          {
            durationMs: 33,
            cleanRgba,
            clean32,
            jpegMeta,
          },
        ],
      };
    } finally {
      try { bmp.close(); } catch (_) {}
    }
  }

  async _loadGifFile(file, name, gen) {
    if (typeof window === 'undefined' || !('ImageDecoder' in window)) {
      return null;
    }
    try {
      const supported = await window.ImageDecoder.isTypeSupported('image/gif');
      if (!supported || gen !== this._loadGen) return null;

      const buf = await file.arrayBuffer();
      if (gen !== this._loadGen) return null;

      const decoder = new window.ImageDecoder({ data: buf, type: 'image/gif' });
      try {
        await decoder.tracks.ready;
        if (gen !== this._loadGen) return null;

        const track = decoder.tracks.selectedTrack;
        const rawCount = track && track.frameCount ? track.frameCount : 1;
        const count = Math.min(rawCount, MAX_GIF_FRAMES);
        if (count <= 1) {
          return null; // Fall back to static image loader for single-frame GIF
        }

        const frames = [];
        let w = 0;
        let h = 0;
        const tmpCanvas = document.createElement('canvas');
        let tmpCtx = null;

        for (let idx = 0; idx < count; idx++) {
          if (gen !== this._loadGen) return null;
          const res = await decoder.decode({ frameIndex: idx });
          const vf = res.image;
          try {
            if (idx === 0) {
              [w, h] = fitDimensions(
                vf.displayWidth || vf.codedWidth || 320,
                vf.displayHeight || vf.codedHeight || 240,
                MAX_VIDEO_W,
                MAX_VIDEO_H
              );
              tmpCanvas.width = w;
              tmpCanvas.height = h;
              tmpCtx = tmpCanvas.getContext('2d', { willReadFrequently: true });
            }

            tmpCtx.fillStyle = '#090a08';
            tmpCtx.fillRect(0, 0, w, h);
            tmpCtx.drawImage(vf, 0, 0, w, h);

            const imgData = tmpCtx.getImageData(0, 0, w, h);
            const cleanRgba = new Uint8ClampedArray(imgData.data);
            for (let i = 3; i < cleanRgba.length; i += 4) cleanRgba[i] = 255;
            const clean32 = new Int32Array(cleanRgba.buffer, cleanRgba.byteOffset, cleanRgba.byteLength >>> 2);

            const durUs = vf.duration || 0;
            const durationMs = durUs > 0 ? Math.max(20, Math.round(durUs / 1000)) : 40;

            // Pre-encode frame 0 JPEG immediately; frames 1..N-1 encode & cache lazily on first DQT pass
            let jpegMeta = null;
            if (idx === 0) {
              const rawJpeg = await canvasToJpegBytes(tmpCanvas, JPEG_QUALITY);
              if (gen !== this._loadGen) return null;
              jpegMeta = parseJpegMarkers(rawJpeg);
            }

            frames.push({ durationMs, cleanRgba, clean32, jpegMeta });
          } finally {
            try { vf.close(); } catch (_) {}
          }
        }

        if (frames.length === 0) return null;
        return {
          kind: 'frames',
          name,
          width: w,
          height: h,
          frames,
        };
      } finally {
        try { decoder.close(); } catch (_) {}
      }
    } catch (_) {
      // Graceful fallback to static image decoder
      return null;
    }
  }

  async _loadVideoFile(file, name, gen) {
    const objectUrl = URL.createObjectURL(file);
    const video = document.createElement('video');
    video.muted = true;
    video.loop = true;
    video.playsInline = true;
    video.preload = 'auto';
    video.crossOrigin = 'anonymous';
    video.src = objectUrl;

    try {
      await new Promise((resolve, reject) => {
        let settled = false;
        const done = (fn, arg) => {
          if (settled) return;
          settled = true;
          video.removeEventListener('loadeddata', onReady);
          video.removeEventListener('canplay', onReady);
          video.removeEventListener('error', onErr);
          clearTimeout(timer);
          fn(arg);
        };
        const onReady = () => {
          if (video.videoWidth > 0 && video.videoHeight > 0) {
            done(resolve);
          }
        };
        const onErr = () => {
          const code = video.error ? video.error.code : 0;
          done(reject, new Error(`Video decode error (code ${code})`));
        };
        const timer = setTimeout(() => {
          done(reject, new Error('Timed out loading video'));
        }, 12000);

        video.addEventListener('loadeddata', onReady);
        video.addEventListener('canplay', onReady);
        video.addEventListener('error', onErr);
        video.load();
      });

      if (gen !== this._loadGen) {
        URL.revokeObjectURL(objectUrl);
        return null;
      }

      const [w, h] = fitDimensions(
        video.videoWidth,
        video.videoHeight,
        MAX_VIDEO_W,
        MAX_VIDEO_H
      );

      // Start looping playback (muted autoplay is always permitted)
      try {
        await video.play();
      } catch (_) {
        // Video still renders frames if user gestures later
      }

      const tmpCanvas = document.createElement('canvas');
      tmpCanvas.width = w;
      tmpCanvas.height = h;
      const tmpCtx = tmpCanvas.getContext('2d', { willReadFrequently: true });
      tmpCtx.drawImage(video, 0, 0, w, h);
      const initialRgba = new Uint8ClampedArray(tmpCtx.getImageData(0, 0, w, h).data);
      for (let i = 3; i < initialRgba.length; i += 4) initialRgba[i] = 255;

      const estFrames =
        video.duration && Number.isFinite(video.duration) && video.duration > 0
          ? Math.max(2, Math.round(video.duration * 30))
          : 2;

      return {
        kind: 'video',
        name,
        width: w,
        height: h,
        video,
        objectUrl,
        lastVideoTime: video.currentTime,
        lastReadVideoTime: video.currentTime,
        initialRgba,
        estFrames,
      };
    } catch (err) {
      try {
        video.pause();
        video.removeAttribute('src');
        video.load();
      } catch (_) {}
      URL.revokeObjectURL(objectUrl);
      throw err;
    }
  }

  clearMedia() {
    this._loading = false;
    this._initDefaultArtwork();
  }

  reset() {
    this._warpEnv = 0.0;
    this._lastBitsDepth = 0;
    this._lastSeq = -1;
    this._smoothPcm.fill(0);
    this._dqtGen++;
    this._dqtBusy = false;
    if (this._dqtBitmap) {
      try { this._dqtBitmap.close(); } catch (_) {}
      this._dqtBitmap = null;
    }
    this._lastRenderedCleanKey = '';
    this._dirty = true;
    this._emitStatus();
    this._redrawCurrent();
  }

  setMode(mode) {
    if (mode !== 'harmonic' && mode !== 'bitplane' && mode !== 'dqt') return;
    if (this._mode === mode) return;
    this._mode = mode;
    this._dqtGen++;
    this._dqtBusy = false;
    this._lastRenderedCleanKey = '';
    this._dirty = true;
    this._emitStatus();
  }

  setIntensity(val) {
    const n = Number(val);
    if (!Number.isFinite(n)) return;
    this._intensity = clamp(n, 0.2, 2.5);
    this._dirty = true;
    this._emitStatus();
  }

  setFillScreen(fill) {
    this._fillScreen = Boolean(fill);
    this._dirty = true;
    this._emitStatus();
    this._redrawCurrent();
  }

  getState() {
    const m = this._media;
    return {
      loaded: Boolean(m),
      hasUserMedia: Boolean(m && !m.isDefault),
      isDefault: Boolean(m && m.isDefault),
      loading: this._loading,
      name: m ? m.name : '',
      width: m ? m.width : 0,
      height: m ? m.height : 0,
      frameCount: m ? (m.kind === 'video' ? m.estFrames : m.frames.length) : 0,
      mode: this._mode,
      intensity: this._intensity,
      fillScreen: this._fillScreen,
      warpEnv: this._warpEnv,
      lastBitsDepth: this._lastBitsDepth,
      statusMsg: this._statusMsg,
    };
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

    this._canvas.width = Math.max(1, Math.round(cssW * dpr));
    this._canvas.height = Math.max(1, Math.round(cssH * dpr));
    return true;
  }

  _updateAudioSmoothing(vf) {
    const db = Number.isFinite(vf.db) ? vf.db : -120.0;
    const peak = Number.isFinite(vf.peak) ? vf.peak : 0.0;
    const flux = Number.isFinite(vf.flux) ? vf.flux : 0.0;

    // Continuous proportional envelope (zero binary cliffs, exact jam-ear coefficients)
    const dbNorm = clamp((db + 52.0) / 36.0, 0.0, 1.0);
    const attackLift = Math.min(flux * 0.025, 0.25) * dbNorm;
    const targetEnv = clamp(dbNorm * Math.sqrt(dbNorm) + attackLift, 0.0, 1.0);
    if (targetEnv > this._warpEnv) {
      this._warpEnv = this._warpEnv * 0.30 + targetEnv * 0.70;
    } else {
      this._warpEnv = this._warpEnv * 0.84 + targetEnv * 0.16;
      if (this._warpEnv < 0.008) {
        this._warpEnv = 0.0;
      }
    }

    const pcm = vf.pcmScope;
    if (pcm && pcm.length > 0) {
      const n = pcm.length;
      if (this._smoothPcm.length !== n) {
        this._smoothPcm = new Float32Array(n);
      }
      const gain = peak > 0.004 ? Math.min(this._warpEnv / Math.max(peak, 0.04), 6.0) : 0.0;
      const sp = this._smoothPcm;
      for (let i = 0; i < n; i++) {
        const s = clamp(pcm[i] * gain, -1.0, 1.0);
        sp[i] = sp[i] * 0.45 + s * 0.55;
      }
    }

    const sf = this._smoothFeat;
    sf.db = db;
    sf.peak = peak;
    sf.flux = sf.flux * 0.65 + flux * 0.35;
    sf.beatPhase = Number.isFinite(vf.beatPhase) ? vf.beatPhase : 0.0;

    const pitchHz = Number.isFinite(vf.pitchHz) ? vf.pitchHz : 0.0;
    const pitchNorm = Number.isFinite(vf.pitchNorm) ? vf.pitchNorm : 0.35;
    if (pitchHz > 40.0) {
      sf.pitchHz = sf.pitchHz * 0.55 + pitchHz * 0.45;
      sf.pitchNorm = sf.pitchNorm * 0.55 + pitchNorm * 0.45;
    }

    sf.centroid = sf.centroid * 0.65 + (Number.isFinite(vf.centroid) ? vf.centroid : 0.3) * 0.35;
    sf.grit = sf.grit * 0.60 + (Number.isFinite(vf.grit) ? vf.grit : 0.0) * 0.40;
    sf.polyphony = sf.polyphony * 0.70 + (Number.isFinite(vf.polyphony) ? vf.polyphony : 0.0) * 0.30;
    sf.valence = sf.valence * 0.75 + (Number.isFinite(vf.valence) ? vf.valence : 0.0) * 0.25;
    sf.crestFactor =
      sf.crestFactor * 0.65 + (Number.isFinite(vf.crestFactor) ? vf.crestFactor : 0.0) * 0.35;

    if (vf.bands && vf.bands.length >= 8) {
      for (let i = 0; i < 8; i++) {
        sf.bands[i] = sf.bands[i] * 0.55 + vf.bands[i] * 0.45;
      }
    }
    if (vf.spectrum && vf.spectrum.length >= 32) {
      for (let i = 0; i < 32; i++) {
        sf.spectrum[i] = sf.spectrum[i] * 0.55 + vf.spectrum[i] * 0.45;
      }
    }
    if (vf.fastChroma && vf.fastChroma.length >= 12) {
      for (let i = 0; i < 12; i++) {
        sf.fastChroma[i] = sf.fastChroma[i] * 0.70 + vf.fastChroma[i] * 0.30;
      }
    }
  }

  /**
   * @param {object|null} vizFrame
   * @param {{ frozen?: boolean }} [opts]
   */
  render(vizFrame, opts = { frozen: false }) {
    const frozen = Boolean(opts && opts.frozen);
    const m = this._media;

    if (frozen) {
      this._lastFrozen = true;
      if (m && m.kind === 'video' && !m.video.paused) {
        m.video.pause();
      }
      if (this._dirty && this._cssW > 1 && this._cssH > 1) {
        this._dirty = false;
        this._redrawCurrent();
      }
      return;
    }

    const wasFrozen = this._lastFrozen;
    this._lastFrozen = false;

    const seq = vizFrame ? (vizFrame.seq | 0) : -1;
    const seqChanged = Boolean(vizFrame && seq !== this._lastSeq);
    if (seqChanged) {
      this._lastSeq = seq;
      this._updateAudioSmoothing(vizFrame);
    }

    if (this._cssW <= 1 || this._cssH <= 1 || !m) return;

    const w = m.width;
    const h = m.height;

    const isActive = this._warpEnv > 0.0 && this._intensity > 0.01;
    const amount = clamp(this._warpEnv * this._intensity, 0.0, 2.5);

    // 1. Advance GIF frame timer or synchronize looping <video> playback
    let cleanRgba = null;
    let clean32 = null;
    let activeFrameObj = null;
    let cleanKey = '';
    let mediaFrameChanged = false;

    if (m.kind === 'frames') {
      if (m.frames.length > 1) {
        const now = performance.now();
        const dur = Math.max(16, m.frames[this._frameIdx].durationMs);
        if (now - this._lastFrameStepMs >= dur) {
          this._frameIdx = (this._frameIdx + 1) % m.frames.length;
          this._lastFrameStepMs = now;
          mediaFrameChanged = true;
        }
      }
      activeFrameObj = m.frames[this._frameIdx];
      cleanRgba = activeFrameObj.cleanRgba;
      clean32 = activeFrameObj.clean32;
      cleanKey = `f:${this._frameIdx}`;
    } else if (m.kind === 'video') {
      const video = m.video;
      if (video.paused && video.readyState >= 2) {
        video.play().catch(() => {});
      }
      if (video.readyState >= 2 && video.currentTime !== m.lastVideoTime) {
        mediaFrameChanged = true;
        m.lastVideoTime = video.currentTime;
      }
      // Only perform CPU pixel readback when actively warping in Harmonic or Bitplane modes
      if (
        isActive &&
        this._mode !== 'dqt' &&
        video.readyState >= 2 &&
        m.lastReadVideoTime !== video.currentTime
      ) {
        this._readCtx.drawImage(video, 0, 0, w, h);
        const data = this._readCtx.getImageData(0, 0, w, h).data;
        this._lastVideoCleanRgba.set(data);
        m.lastReadVideoTime = video.currentTime;
      }
      cleanRgba = this._lastVideoCleanRgba;
      clean32 = this._lastVideoClean32;
      cleanKey = `v:${m.lastVideoTime.toFixed(4)}`;
    }

    // Skip redundant CPU pixel loops & canvas blits if neither audio, media, settings, nor DQT changed
    if (!seqChanged && !mediaFrameChanged && !this._dirty && !this._dqtDirty && !wasFrozen) {
      return;
    }

    const hadDqtUpdate = this._dqtDirty;
    this._dirty = false;
    this._dqtDirty = false;

    // 2. When silent (warpEnv === 0), draw untouched clean original media
    if (!isActive) {
      this._lastBitsDepth = 0;
      if (m.kind === 'video' && m.video.readyState >= 2) {
        this._drawSourceToCanvas(m.video, w, h);
      } else if (cleanRgba) {
        if (this._lastRenderedCleanKey !== cleanKey) {
          this._outRgba.set(cleanRgba);
          this._outCtx.putImageData(this._outImageData, 0, 0);
          this._lastRenderedCleanKey = cleanKey;
        }
        this._drawSourceToCanvas(this._outCanvas, w, h);
      }
      return;
    }

    // 3. Active bitbending
    if (this._mode === 'harmonic' && cleanRgba) {
      this._lastBitsDepth = warpHarmonicBits(
        cleanRgba,
        clean32,
        w,
        h,
        this._smoothPcm,
        this._smoothFeat,
        amount,
        this._colWave,
        this._colWaveBits,
        this._rowWave,
        this._colSpec,
        this._rowSpec,
        this._colDxLens,
        this._colAbsWx,
        this._colSplitScale,
        this._outRgba,
        this._out32
      );
      this._outCtx.putImageData(this._outImageData, 0, 0);
      this._lastRenderedCleanKey = '';
    } else if (this._mode === 'bitplane' && cleanRgba) {
      this._lastBitsDepth = warpBitplaneSculpt(
        cleanRgba,
        clean32,
        w,
        h,
        this._smoothPcm,
        this._smoothFeat,
        amount,
        this._colWave,
        this._rowWave,
        this._colSpec,
        this._rowSpec,
        this._outRgba,
        this._out32
      );
      this._outCtx.putImageData(this._outImageData, 0, 0);
      this._lastRenderedCleanKey = '';
    } else if (this._mode === 'dqt' && (seqChanged || mediaFrameChanged || !hadDqtUpdate)) {
      this._kickDqtPipeline(m, activeFrameObj, cleanRgba, amount);
    }

    // 4. Present output source to display canvas
    if (this._mode === 'dqt') {
      if (this._dqtBitmap) {
        this._drawSourceToCanvas(this._dqtBitmap, w, h);
      } else if (m.kind === 'video' && m.video.readyState >= 2) {
        this._drawSourceToCanvas(m.video, w, h);
      } else if (cleanRgba) {
        if (this._lastRenderedCleanKey !== cleanKey) {
          this._outRgba.set(cleanRgba);
          this._outCtx.putImageData(this._outImageData, 0, 0);
          this._lastRenderedCleanKey = cleanKey;
        }
        this._drawSourceToCanvas(this._outCanvas, w, h);
      }
    } else {
      this._drawSourceToCanvas(this._outCanvas, w, h);
    }
  }

  /**
   * Non-overlapping async Codec DQT pipeline (max 1 in-flight encode/decode so 60 FPS UI never stalls).
   */
  _kickDqtPipeline(media, activeFrameObj, cleanRgba, amount) {
    if (this._dqtBusy) return;
    this._dqtBusy = true;

    const dqtGen = this._dqtGen;
    const w = media.width;
    const h = media.height;

    // Snapshot scalar/array features into a lightweight non-mutated capture for async job
    const featSnap = {
      flux: this._smoothFeat.flux,
      pitchNorm: this._smoothFeat.pitchNorm,
      centroid: this._smoothFeat.centroid,
      grit: this._smoothFeat.grit,
      polyphony: this._smoothFeat.polyphony,
      valence: this._smoothFeat.valence,
      bands: Float32Array.from(this._smoothFeat.bands),
      fastChroma: Float32Array.from(this._smoothFeat.fastChroma),
    };

    const run = async () => {
      try {
        let jpegMeta = null;

        if (media.kind === 'frames' && activeFrameObj) {
          if (!activeFrameObj.jpegMeta && cleanRgba) {
            // Lazy JPEG encode & cache for animated GIF frames 1..N-1
            this._outRgba.set(cleanRgba);
            this._outCtx.putImageData(this._outImageData, 0, 0);
            const rawJpeg = await canvasToJpegBytes(this._outCanvas, JPEG_QUALITY);
            if (dqtGen !== this._dqtGen) return;
            activeFrameObj.jpegMeta = parseJpegMarkers(rawJpeg);
          }
          jpegMeta = activeFrameObj.jpegMeta;
        } else if (media.kind === 'video') {
          const curTime = media.lastVideoTime;
          if (!this._videoJpegMeta || this._videoJpegTime !== curTime) {
            // Re-encode current downscaled video frame to JPEG asynchronously
            this._readCtx.drawImage(media.video, 0, 0, w, h);
            const rawJpeg = await canvasToJpegBytes(this._readCanvas, JPEG_QUALITY);
            if (dqtGen !== this._dqtGen) return;
            this._videoJpegMeta = parseJpegMarkers(rawJpeg);
            this._videoJpegTime = curTime;
          }
          jpegMeta = this._videoJpegMeta;
        }

        if (!jpegMeta || !jpegMeta.jpegBytes || jpegMeta.jpegBytes.length === 0) {
          return;
        }

        if (this._scratchJpeg.length !== jpegMeta.jpegBytes.length) {
          this._scratchJpeg = new Uint8Array(jpegMeta.jpegBytes.length);
        }

        const { maxBits, touchedCount } = mutateJpegDqtAndSos(
          jpegMeta,
          featSnap,
          amount,
          this._scratchJpeg,
          this._touchedSosPos,
          this._touchedSosOrig
        );

        let bmp = null;
        try {
          const blob = new Blob([this._scratchJpeg], { type: 'image/jpeg' });
          bmp = await createImageBitmap(blob);
        } catch (_) {
          bmp = null;
        }

        // Exact jam-ear fallback: undo 1..3 SOS byte nudges and decode DQT-only cleanly
        if ((!bmp || bmp.width !== w || bmp.height !== h) && touchedCount > 0) {
          if (bmp) {
            try { bmp.close(); } catch (_) {}
            bmp = null;
          }
          for (let k = 0; k < touchedCount; k++) {
            this._scratchJpeg[this._touchedSosPos[k]] = this._touchedSosOrig[k];
          }
          try {
            const fallbackBlob = new Blob([this._scratchJpeg], { type: 'image/jpeg' });
            bmp = await createImageBitmap(fallbackBlob);
          } catch (_) {
            bmp = null;
          }
        }

        if (dqtGen !== this._dqtGen) {
          if (bmp) {
            try { bmp.close(); } catch (_) {}
          }
          return;
        }

        if (bmp && bmp.width === w && bmp.height === h) {
          if (this._dqtBitmap) {
            try { this._dqtBitmap.close(); } catch (_) {}
          }
          this._dqtBitmap = bmp;
          this._lastBitsDepth = maxBits;
          this._dqtDirty = true;
        } else if (bmp) {
          try { bmp.close(); } catch (_) {}
        }
      } finally {
        this._dqtBusy = false;
      }
    };

    run();
  }

  _drawSourceToCanvas(source, imgW, imgH) {
    const ctx = this._ctx;
    if (!ctx) return;
    const vpW = this._cssW;
    const vpH = this._cssH;

    ctx.setTransform(this._dpr, 0, 0, this._dpr, 0, 0);
    ctx.fillStyle = '#090a08';
    ctx.fillRect(0, 0, vpW, vpH);

    ctx.imageSmoothingEnabled = true;
    ctx.imageSmoothingQuality = 'medium';

    if (this._fillScreen) {
      // Cover crop (exact port of jam-ear compute_cover_uv)
      const vpAspect = vpW / Math.max(vpH, 1);
      const imgAspect = imgW / Math.max(imgH, 1);
      if (vpAspect > imgAspect) {
        const visibleH = imgH * (imgAspect / vpAspect);
        const sy = (imgH - visibleH) * 0.5;
        ctx.drawImage(source, 0, sy, imgW, visibleH, 0, 0, vpW, vpH);
      } else {
        const visibleW = imgW * (vpAspect / imgAspect);
        const sx = (imgW - visibleW) * 0.5;
        ctx.drawImage(source, sx, 0, visibleW, imgH, 0, 0, vpW, vpH);
      }
    } else {
      // Letterbox / pillarbox fit (exact port of jam-ear compute_draw_rect)
      const scale = Math.min(vpW / Math.max(imgW, 1), vpH / Math.max(imgH, 1));
      const dw = imgW * scale;
      const dh = imgH * scale;
      const dx = (vpW - dw) * 0.5;
      const dy = (vpH - dh) * 0.5;
      ctx.drawImage(source, 0, 0, imgW, imgH, dx, dy, dw, dh);
    }
  }

  _redrawCurrent() {
    if (!this._media || this._cssW <= 1 || this._cssH <= 1) {
      return;
    }
    const m = this._media;
    const w = m.width;
    const h = m.height;
    if (this._mode === 'dqt' && this._dqtBitmap && this._warpEnv > 0.0) {
      this._drawSourceToCanvas(this._dqtBitmap, w, h);
    } else if (this._warpEnv > 0.0 && this._mode !== 'dqt') {
      this._drawSourceToCanvas(this._outCanvas, w, h);
    } else if (m.kind === 'video' && m.video.readyState >= 2) {
      this._drawSourceToCanvas(m.video, w, h);
    } else if (m.kind === 'frames' && m.frames[this._frameIdx]) {
      this._outRgba.set(m.frames[this._frameIdx].cleanRgba);
      this._outCtx.putImageData(this._outImageData, 0, 0);
      this._lastRenderedCleanKey = `f:${this._frameIdx}`;
      this._drawSourceToCanvas(this._outCanvas, w, h);
    }
  }

  destroy() {
    this._loadGen++;
    this._releaseMediaResources();

    if (this._resizeObserver) {
      this._resizeObserver.disconnect();
      this._resizeObserver = null;
    }
    if (this._canvas && this._canvas.parentNode) {
      this._canvas.parentNode.removeChild(this._canvas);
    }
    this._canvas = null;
    this._ctx = null;
    this._readCanvas = null;
    this._readCtx = null;
    this._outCanvas = null;
    this._outCtx = null;
    this._outImageData = null;
    this._outRgba = null;
    this._out32 = null;
    this._container = null;
  }
}
