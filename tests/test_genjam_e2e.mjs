/**
 * End-to-end live integration test for GenJam:
 * - Instant Visualizer-Only boot (0 VRAM, live WASAPI -> C++ DSP binary /api/viz)
 * - Static Rack UI assets (HTML, CSS, JS ES modules)
 * - Runtime mode switching: visualizer -> both (async CUDA boot) -> magenta -> engine/unload -> visualizer
 * - Signal tap switching (input / band / mix) + Magenta presets, styles, params, sampling, reset
 */

import { spawn } from 'node:child_process';
import { existsSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const PROJECT_ROOT = path.resolve(__dirname, '..');
const EXE_CANDIDATES = [
  path.join(PROJECT_ROOT, 'build', 'genjam.exe'),
  path.join(PROJECT_ROOT, 'build', 'Release', 'genjam.exe'),
];
const EXE_PATH = EXE_CANDIDATES.find((p) => existsSync(p));
if (!EXE_PATH) {
  console.error('genjam.exe not found in build/. Compile first.');
  process.exit(1);
}

const PORT = 8767;
const BASE = `http://127.0.0.1:${PORT}`;
const CUDA_BIN_CANDIDATES = [
  process.env.CUDA_PATH ? path.join(process.env.CUDA_PATH, 'bin') : null,
  'C:\\Program Files\\NVIDIA GPU Computing Toolkit\\CUDA\\v12.8\\bin',
].filter(Boolean);
const CUDA_BIN = CUDA_BIN_CANDIDATES.find((p) => existsSync(p)) || '';

const results = [];
function record(name, passed, detail) {
  results.push({ name, passed, detail });
  console.log(`[${passed ? 'PASS' : 'FAIL'}] ${name}: ${detail}`);
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function reqJson(method, route, body = undefined) {
  const init = { method, headers: {} };
  if (body !== undefined) {
    init.headers['Content-Type'] = 'application/json';
    init.body = JSON.stringify(body);
  }
  const t0 = performance.now();
  const res = await fetch(BASE + route, init);
  const dt = performance.now() - t0;
  const text = await res.text();
  let data = null;
  try { data = JSON.parse(text); } catch {}
  return { status: res.status, data, text, dt };
}

async function waitForServer(proc, timeoutMs = 15000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (proc.exitCode !== null) {
      throw new Error(`genjam.exe exited early with code ${proc.exitCode}`);
    }
    try {
      const r = await reqJson('GET', '/api/state');
      if (r.status === 200 && r.data?.ok && r.data?.running) {
        return r.data;
      }
    } catch {}
    await sleep(150);
  }
  throw new Error('Timed out waiting for GenJam server');
}

async function waitForEngineLoaded(timeoutMs = 60000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    const r = await reqJson('GET', '/api/state');
    if (r.status === 200 && r.data) {
      if (r.data.error && !r.data.booting_engine && !r.data.engine_loaded) {
        throw new Error(`Engine boot failed: ${r.data.error}`);
      }
      if (r.data.engine_loaded && !r.data.booting_engine) {
        return r.data;
      }
    }
    await sleep(250);
  }
  throw new Error('Timed out waiting for CUDA MRT3 engine to boot');
}

function parseVizBinary(buf) {
  const dv = new DataView(buf);
  return {
    byteLength: buf.byteLength,
    magic: dv.getUint32(0, true),
    version: dv.getUint32(4, true),
    seq: dv.getUint32(8, true),
    sampleRate: dv.getUint32(12, true),
    tapSource: dv.getInt32(16, true),
    flags: dv.getUint32(20, true),
    chordCode: dv.getInt32(24, true),
    keyCode: dv.getInt32(28, true),
    db: dv.getFloat32(32, true),
    peak: dv.getFloat32(36, true),
  };
}

async function main() {
  const env = { ...process.env };
  if (CUDA_BIN && existsSync(CUDA_BIN) && !(env.PATH || '').toLowerCase().includes(CUDA_BIN.toLowerCase())) {
    env.PATH = `${CUDA_BIN};${env.PATH || ''}`;
  }

  const args = [
    '--mode', 'visualizer',
    '--ui-port', String(PORT),
    '--no-browser',
    '--wet-gain', '0.0',
    '--dry-gain', '0.0',
  ];
  console.log(`Launching: ${EXE_PATH} ${args.join(' ')}`);
  const proc = spawn(EXE_PATH, args, {
    cwd: PROJECT_ROOT,
    env,
    stdio: ['pipe', 'pipe', 'pipe'],
  });

  const logs = [];
  proc.stdout.on('data', (d) => logs.push(d.toString('utf8')));
  proc.stderr.on('data', (d) => logs.push('[ERR] ' + d.toString('utf8')));

  try {
    // 1. Fast Visualizer-Only boot (0 VRAM)
    const tBoot0 = performance.now();
    const s0 = await waitForServer(proc, 10000);
    const bootMs = performance.now() - tBoot0;
    const bootOk = s0.mode === 'visualizer' && s0.engine_loaded === false &&
                   s0.viz_active === true && s0.vram?.available === false;
    record('1. Visualizer-Only instant boot (0 VRAM)', bootOk,
      `boot=${bootMs.toFixed(0)} ms, mode=${s0.mode}, engine_loaded=${s0.engine_loaded}, vram_avail=${s0.vram?.available}, input="${s0.audio?.input_name}"`);

    // 2. All static Rack UI assets
    const assets = [
      ['/', 'text/html'],
      ['/css/rack-theme.css', 'text/css'],
      ['/css/controls.css', 'text/css'],
      ['/css/layout.css', 'text/css'],
      ['/js/api.js', 'text/javascript'],
      ['/js/rack-controls.js', 'text/javascript'],
      ['/js/viz-scope.js', 'text/javascript'],
      ['/js/viz-cascade.js', 'text/javascript'],
      ['/js/viz-bitbend.js', 'text/javascript'],
      ['/js/app.js', 'text/javascript'],
    ];
    let assetErrs = [];
    for (const [route, expectedCt] of assets) {
      const res = await fetch(BASE + route);
      const ct = res.headers.get('content-type') || '';
      const txt = await res.text();
      if (res.status !== 200 || !ct.includes(expectedCt) || txt.length < 50) {
        assetErrs.push(`${route}(status=${res.status},ct=${ct},len=${txt.length})`);
      }
    }
    record('2. Static Rack UI assets', assetErrs.length === 0,
      assetErrs.length === 0 ? `All ${assets.length} HTML/CSS/JS modules 200 OK` : assetErrs.join(', '));

    // 3. Binary GET /api/viz streaming & advancing seq
    const vRes1 = await fetch(BASE + '/api/viz');
    const v1 = parseVizBinary(await vRes1.arrayBuffer());
    await sleep(350);
    const vRes2 = await fetch(BASE + '/api/viz');
    const v2 = parseVizBinary(await vRes2.arrayBuffer());
    const vizOk = v1.byteLength === 3392 && v1.magic === 0x474A5631 && v1.version === 1 &&
                  v1.sampleRate === 48000 && (v2.flags & 2) !== 0 && v2.seq > v1.seq;
    record('3. Binary /api/viz live DSP stream', vizOk,
      `bytes=${v1.byteLength}, magic=0x${v1.magic.toString(16)}, seq ${v1.seq}->${v2.seq}, db=${v2.db.toFixed(1)}`);

    // 4. JSON /api/viz/json + /api/devices + /api/models + /api/presets
    const [vj, dev, mod, pre] = await Promise.all([
      reqJson('GET', '/api/viz/json'),
      reqJson('GET', '/api/devices'),
      reqJson('GET', '/api/models'),
      reqJson('GET', '/api/presets'),
    ]);
    const metaOk = vj.data?.ok && vj.data.bands?.length === 8 && vj.data.spectrum?.length === 32 &&
                   dev.data?.ok && dev.data.capture?.length > 0 &&
                   mod.data?.ok && mod.data.models?.length > 0 &&
                   pre.data?.ok && pre.data.presets?.length === 10;
    record('4. Metadata & Viz JSON APIs', metaOk,
      `capture=${dev.data?.capture?.length}, render=${dev.data?.render?.length}, models=${mod.data?.models?.length}, presets=${pre.data?.presets?.length}`);

    // 5. Params adjustment while Magenta is unloaded
    const pUnloaded = await reqJson('POST', '/api/params', { input_gain: 3.2, dry_gain: 0.0 });
    const stUnloaded = await reqJson('GET', '/api/state');
    const unloadedParamOk = pUnloaded.status === 200 && Math.abs((stUnloaded.data?.params?.input_gain ?? 0) - 3.2) < 0.05;
    record('5. Mixer params work in Visualizer-Only mode', unloadedParamOk,
      `input_gain=${stUnloaded.data?.params?.input_gain}`);

    // 6. Runtime Mode Switch: visualizer -> both (async CUDA boot)
    const tMag0 = performance.now();
    const mBoth = await reqJson('POST', '/api/mode', { mode: 'both' });
    const sBoth = await waitForEngineLoaded(60000);
    const magBootMs = performance.now() - tMag0;
    await sleep(600);
    const sBoth2 = (await reqJson('GET', '/api/state')).data;
    const vBoth1 = parseVizBinary(await (await fetch(BASE + '/api/viz')).arrayBuffer());
    await sleep(250);
    const vBoth2 = parseVizBinary(await (await fetch(BASE + '/api/viz')).arrayBuffer());
    const bothOk = mBoth.status === 200 && sBoth2.mode === 'both' && sBoth2.engine_loaded === true &&
                   sBoth2.viz_active === true && sBoth2.timing.total_frames > sBoth.timing.total_frames &&
                   sBoth2.timing.rtf < 1.0 && vBoth2.seq > vBoth1.seq;
    record('6. Mode Switch visualizer -> both (CUDA + DSP)', bothOk,
      `cuda_boot=${magBootMs.toFixed(0)} ms, frames=${sBoth.timing.total_frames}->${sBoth2.timing.total_frames}, rtf=${sBoth2.timing.rtf}, vram=${sBoth2.vram.used_mb} MB, viz_seq=${vBoth1.seq}->${vBoth2.seq}`);

    // 7. Signal Tap Switching (band -> mix -> input) + Preset & Style
    const tapBand = await reqJson('POST', '/api/viz/tap', { source: 'band' });
    const tapMix = await reqJson('POST', '/api/viz/tap', { source: 'mix' });
    const tapIn = await reqJson('POST', '/api/viz/tap', { source: 'input' });
    const presetRes = await reqJson('POST', '/api/preset', { name: 'lofi' });
    const styleRes = await reqJson('POST', '/api/style', { text: 'funk groove bass and drums' });
    const resetRes = await reqJson('POST', '/api/reset', {});
    const controlsOk = tapBand.data?.viz_tap === 'band' && tapMix.data?.viz_tap === 'mix' &&
                       tapIn.data?.viz_tap === 'input' && presetRes.data?.ok && styleRes.data?.ok && resetRes.data?.ok;
    record('7. Tap routing + Preset + Style + Reset', controlsOk,
      `preset_enc=${presetRes.data?.encode_ms} ms, style_enc=${styleRes.data?.encode_ms} ms`);

    // 8. Runtime Mode Switch: both -> magenta (DSP paused, CUDA keeps running)
    const mMag = await reqJson('POST', '/api/mode', { mode: 'magenta' });
    await sleep(400);
    const sMag1 = (await reqJson('GET', '/api/state')).data;
    const vMag1 = parseVizBinary(await (await fetch(BASE + '/api/viz')).arrayBuffer());
    await sleep(400);
    const sMag2 = (await reqJson('GET', '/api/state')).data;
    const vMag2 = parseVizBinary(await (await fetch(BASE + '/api/viz')).arrayBuffer());
    const magOnlyOk = mMag.status === 200 && sMag2.mode === 'magenta' && sMag2.viz_active === false &&
                      sMag2.timing.total_frames > sMag1.timing.total_frames && vMag2.seq === vMag1.seq;
    record('8. Mode Switch both -> magenta (DSP paused, CUDA active)', magOnlyOk,
      `frames=${sMag1.timing.total_frames}->${sMag2.timing.total_frames}, viz_seq_frozen=${vMag1.seq}==${vMag2.seq}`);

    // 9. Eject CUDA Engine (free VRAM -> visualizer mode resumes)
    const unRes = await reqJson('POST', '/api/engine/unload', {});
    await sleep(300);
    const sAfterUn = (await reqJson('GET', '/api/state')).data;
    const vUn1 = parseVizBinary(await (await fetch(BASE + '/api/viz')).arrayBuffer());
    await sleep(300);
    const vUn2 = parseVizBinary(await (await fetch(BASE + '/api/viz')).arrayBuffer());
    const unloadOk = unRes.status === 200 && sAfterUn.engine_loaded === false &&
                     sAfterUn.mode === 'visualizer' && sAfterUn.vram?.available === false &&
                     vUn2.seq > vUn1.seq;
    record('9. Engine Unload frees VRAM & resumes Visualizer', unloadOk,
      `mode=${sAfterUn.mode}, engine_loaded=${sAfterUn.engine_loaded}, vram_avail=${sAfterUn.vram?.available}, viz_seq=${vUn1.seq}->${vUn2.seq}`);

  } finally {
    try { proc.stdin.write('quit\n'); } catch {}
    await Promise.race([
      new Promise((r) => proc.once('exit', r)),
      sleep(4000).then(() => { try { proc.kill(); } catch {} }),
    ]);
  }

  const failed = results.filter((r) => !r.passed);
  console.log(`\nSummary: ${results.length - failed.length}/${results.length} E2E checks passed.`);
  if (failed.length > 0) {
    console.log('\n--- GenJam Process Logs ---\n' + logs.join(''));
    process.exit(1);
  }
}

main().catch((err) => {
  console.error('E2E Fatal:', err);
  process.exit(1);
});
