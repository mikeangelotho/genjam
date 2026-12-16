param(
    [ValidateSet("both", "visualizer", "magenta")]
    [string]$Mode = "both",
    [ValidateSet("input", "band", "mix")]
    [string]$Tap = "input",
    [string]$Preset = "",
    [string]$Style = "",
    [string]$Role = "",
    [int]$Port = 8765,
    [string]$HostAddr = "127.0.0.1",
    [Alias("Input")]
    [string]$InputDevice = "",
    [Alias("Output")]
    [string]$OutputDevice = "",
    [string]$InputChannel = "stereo",
    [string]$Model = "",
    [string]$WeightType = "native",
    [ValidateSet("all", "decoder", "off")]
    [string]$CodecF16Mode = "decoder",
    [int]$GpuThreads = 6,
    [double]$WetGain = 1.4,
    [double]$DryGain = 0.0,
    [Nullable[double]]$InputGain = $null,
    [int]$BufferFrames = 2,
    [switch]$Demo,
    [switch]$NoBrowser,
    [switch]$ListDevices,
    [string[]]$ExtraArgs = @()
)

$ErrorActionPreference = "Stop"

$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path

# Ensure CUDA runtime DLLs (cublas, cudart, cufft) are on PATH
$CudaBinCandidates = @()
if ($env:CUDA_PATH) {
    $CudaBinCandidates += (Join-Path $env:CUDA_PATH "bin")
}
$CudaBinCandidates += "C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v12.8\bin"
$CudaToolkitBase = "C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA"
if (Test-Path $CudaToolkitBase) {
    $FoundCudaBins = Get-ChildItem -Path $CudaToolkitBase -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName "bin" }
    $CudaBinCandidates += $FoundCudaBins
}
$CudaBin = $CudaBinCandidates | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
if ($CudaBin -and ($env:PATH -notlike "*$CudaBin*")) {
    $env:PATH = "$CudaBin;$env:PATH"
}

$EffectiveCodecEnv = switch ($CodecF16Mode) {
    "all"     { "all" }
    "decoder" { "1" }
    "off"     { "0" }
}
$env:GGML_CUDA_GRAPHS_PRE_AMPERE = "1"
$env:GGML_CUDA_FORCE_CUBLAS_COMPUTE_32F = "1"
$env:AUDIOCPP_SPECTROSTREAM_F16 = $EffectiveCodecEnv

$ExeCandidates = @(
    (Join-Path $ProjectRoot "build\Release\genjam.exe"),
    (Join-Path $ProjectRoot "build\genjam.exe")
)
$ExePath = $ExeCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $ExePath) {
    Write-Error "genjam.exe not found. Build GenJam first (cmake -S . -B build -G Ninja; cmake --build build)."
    exit 1
}

if ($ListDevices) {
    & $ExePath --list-devices
    exit $LASTEXITCODE
}

$ArgsList = @(
    "--mode", $Mode,
    "--tap", $Tap,
    "--ui",
    "--ui-host", $HostAddr,
    "--ui-port", "$Port",
    "--weight-type", $WeightType,
    "--codec-f16-mode", $CodecF16Mode,
    "--gpu-threads", "$GpuThreads",
    "--input-channel", $InputChannel,
    "--wet-gain", "$WetGain",
    "--dry-gain", "$DryGain",
    "--buffer-frames", "$BufferFrames"
)

if ($Model) { $ArgsList += @("--model", $Model) }
if ($Preset) { $ArgsList += @("--preset", $Preset) }
if ($Role) { $ArgsList += @("--role", $Role) }
if ($Style) { $ArgsList += @("--style", $Style) }
if ($null -ne $InputGain) { $ArgsList += @("--input-gain", "$InputGain") }
if ($InputDevice) { $ArgsList += @("--input", $InputDevice) }
if ($OutputDevice) { $ArgsList += @("--output", $OutputDevice) }
if ($Demo) { $ArgsList += "--demo" }
if ($NoBrowser) { $ArgsList += "--no-browser" }
if ($ExtraArgs.Count -gt 0) { $ArgsList += $ExtraArgs }

$ModeDesc = if ($Demo) { "mode=$Mode, demo=true" } else { "mode=$Mode" }
Write-Host "[GenJam] Launching $ExePath ($ModeDesc, tap=$Tap, ui=http://${HostAddr}:${Port})" -ForegroundColor DarkYellow
& $ExePath @ArgsList
exit $LASTEXITCODE
