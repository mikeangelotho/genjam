# GenJam

Unified real-time guitar DSP visualizer and CUDA **Google Magenta RealTime 3** accompaniment rig inside a weathered, 19-inch studio hardware rack.

![GenJam 19-inch studio rack and CRT Scope](docs/screenshots/rack-scope.webp)

## Screenshots

| Magenta RT-3, 3CH Mixer & Patchbay | Fullscreen ASCII Cascade |
| :---: | :---: |
| ![Magenta RT-3 neural accompaniment, 3-channel mixer with reel-to-reel deck, and Studio Patchbay](docs/screenshots/magenta-mixer.webp) | ![Fullscreen Bayer-dithered harmonic ASCII Cascade with performance HUD](docs/screenshots/ascii-cascade.webp) |

**Bitbend Media Deck** — Audio-reactive Harmonic Bits, Bitplane, and JPEG DQT glitch engine:

![GenJam Bitbend Deck warping media inside the CRT hood](docs/screenshots/bitbend.webp)

## Operating Modes

Switch modes cleanly at launch or live from the top rack router (`Alt+1` / `Alt+2` / `Alt+3`):

- **Visualizer Only (`visualizer`)** — Instant startup (<0.5s), **0 MB GPU VRAM**, zero CUDA inference load. Captures Fender Mustang LT (or any WASAPI input) through the real-time C++17 DSP analyzer (2-pole LPF Schmitt-triggered oscilloscope, SuperFlux onset flux, 12-note chroma, autocorrelation BPM lock, chord/key/pitch/valence) driving **CRT Scope**, **ASCII Cascade**, and **Bitbend Media Deck** (images, GIFs, and looping videos).
- **Magenta Only (`magenta`)** — Full CUDA Magenta RT-3 backing band with CPU MusicCoCa text/audio style encoding, 10 quick presets, 8 target-role combinations, in-memory `.wav` style reference uploads, 3-channel mixer, and O(1) RAM streaming WAV recorder. Pauses the DSP visualizer thread (0% FFT CPU).
- **Both / Full Rig (`both`)** — Single shared 48 kHz WASAPI capture stream feeds both CUDA Magenta RT-3 and the DSP visualizer concurrently, with live front-panel **Signal Tap** patching (`GUITAR IN`, `BAND OUT`, or `MASTER MIX`).

## Demo Mode (No Hardware / No GPU Required)

Launch with `--demo` (or `.\start_genjam.ps1 -Demo`) to run silently with a built-in 48 kHz stereo synthetic musical generator (118 BPM **A min → F maj → C maj → G maj** overdriven guitar + funky bass/drums/Rhodes stems) feeding the real C++ DSP analyzer alongside simulated Magenta RT-3 telemetry. All rack controls, signal taps, presets, styles, mode switches, and VRAM unload/reload flows remain fully interactive without an audio interface, CUDA GPU, or `.gguf` weights.

## Quick Launch

```powershell
# Full GenJam Rig (Visualizer + Magenta RT-3)
.\start_genjam.ps1

# Silent Demo Mode (no audio interface or GPU required)
.\start_genjam.ps1 -Demo

# Visualizer Only (instant boot, 0 MB VRAM)
.\start_genjam.ps1 -Mode visualizer

# Magenta Only with preset
.\start_genjam.ps1 -Mode magenta -Preset lofi
```

## Architecture

- **Audio I/O (`src/wasapi_audio.*`)** — Full-duplex Windows WASAPI shared-mode (`Pro Audio` MMCSS, 48 kHz stereo float32 with `AUTOCONVERTPCM`), strict single-producer/single-consumer lock-free ring buffers (`src/spsc_ring_buffer.h`), and zero-allocation real-time callbacks.
- **DSP Visualizer (`src/dsp_analyzer.*`)** — Precomputed radix-2 Cooley-Tukey FFT plans (1024-pt onset + 8192-pt spectral/chroma), precomputed 32 log-spaced spectrum bins, O(N) prefix-sum autocorrelation BPM tracking, harmonic sum spectrum pitch detection, chord/key template matching, and pre-packed 3,392-byte `"GJV1"` binary snapshots for 60 Hz `GET /api/viz`.
- **Neural Accompaniment (`src/mrt3_engine.*`)** — CUDA Magenta RT-3 decoder & SpectroStream codec paired with CPU MusicCoCa text/audio style conditioning (in-memory WAV decoding via `src/wav_io.*`) and fixed-capacity stack rolling latency statistics.
- **Controller & Server (`src/genjam_controller.*`, `src/web_server.*`, `src/demo_synth.*`)** — Unified mode/lifecycle controller, embedded `cpp-httplib` REST + static server with HTTP keep-alive and cached canonical UI root, serving the vanilla ES-module rack interface under `ui/`.

## Building from Source (Windows x64)

### Prerequisites

- Visual Studio 2022 (MSVC x64 C++17 toolchain) + CMake 3.20+ + Ninja
- CUDA Toolkit (e.g., 12.8; detected via `CUDA_PATH` or `-DCUDA_TOOLKIT_ROOT=...`)
- Built [`audio.cpp`](https://github.com/ggml-org/audio.cpp) CUDA checkout (detected via `AUDIOCPP_ROOT` env var, `-DAUDIOCPP_ROOT=...`, or sibling `../magenta-rt3-guitar/audio.cpp`)
- Magenta RT-3 `.gguf` weights placed in `./models`, `../models`, `../magenta-rt3-guitar/models`, or `GENJAM_MODELS_DIR` (optional for `--mode visualizer` and `--demo`)

### Configure & Build

Run from a Visual Studio 2022 x64 Developer Command Prompt (or after calling `vcvars64.bat`):

```powershell
# Optional overrides if audio.cpp or CUDA live in custom directories:
# $env:AUDIOCPP_ROOT = "D:\src\audio.cpp"
# $env:CUDA_PATH     = "C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v12.8"

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

To build only the standalone CPU unit test suite (no CUDA or `audio.cpp` dependency):

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGENJAM_BUILD_APP=OFF
cmake --build build --target test_genjam_unit
```

### Tests

```powershell
# Standalone C++ unit tests (ring buffer, controls, WAV I/O, WASAPI, DSP, DemoSynth)
.\build\test_genjam_unit.exe

# Live end-to-end integration test (requires audio devices + CUDA + GGUF model)
node .\tests\test_genjam_e2e.mjs
```

## Keyboard Shortcuts

- `Alt+1` / `Alt+2` / `Alt+3`: Switch mode (`Visualizer` / `Both` / `Magenta`)
- `Tab`: Cycle visualizer mode (`CRT Scope` → `ASCII Cascade` → `Bitbend Deck`)
- `F`: Toggle Fullscreen Visualizer Stage (`Esc` to exit)
- `Space`: Freeze visualizer · `H`: Toggle floating HUD in fullscreen
- `L`: Listen / Free-run backing band · `R`: Reset groove · `M`: Mute band
- `1–0`: Quick preset pads · Double-click any knob or fader to reset
