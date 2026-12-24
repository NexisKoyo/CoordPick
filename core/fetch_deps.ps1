# C++コアが使うライブラリの配布バイナリを third_party に取得する。
# 版は Python 試作（proto）と合わせてある。試作との出力一致を確かめるためである。
#   OpenCV 5.1.0 / ONNX Runtime 1.32.0 (CUDA 13) / PDFium chromium/8218 / nlohmann json
# 実行: pwsh core\fetch_deps.ps1 [-Trainer] [-TrainerGpu]
#   -Trainer     学習ツール（core\trainer）用の LibTorch 2.16.0 CPU版も取得する（約200MB）
#   -TrainerGpu  同じく LibTorch 2.11.0 CUDA 12.8版も取得する（約2.8GB。ビルドには CUDA Toolkit 12.x が要る）
param([switch]$Trainer, [switch]$TrainerGpu)
$ErrorActionPreference = "Stop"
$tp = Join-Path $PSScriptRoot "third_party"
$dl = Join-Path $tp "_download"
New-Item -ItemType Directory -Force $dl | Out-Null

function Get-File($url, $name) {
    $dst = Join-Path $dl $name
    if (-not (Test-Path $dst)) {
        Write-Host "取得: $name"
        curl.exe -L --fail --silent --show-error -o $dst $url
        if ($LASTEXITCODE -ne 0) { throw "取得に失敗: $url" }
    }
    return $dst
}

# ONNX Runtime（CUDA 13 版。試作の Python 環境の onnxruntime-gpu と同じ系統。CUDAがなければCPUで動く）
if (-not (Test-Path "$tp\onnxruntime\include")) {
    $z = Get-File "https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-win-x64-gpu_cuda13-1.32.0.zip" "onnxruntime_cuda13.zip"
    Expand-Archive $z "$tp\_ort" -Force
    Move-Item (Get-ChildItem "$tp\_ort" -Directory | Select-Object -First 1).FullName "$tp\onnxruntime"
    Remove-Item "$tp\_ort" -Recurse -Force
}

# OpenCV（公式の配布物は自己展開形式）
if (-not (Test-Path "$tp\opencv\build")) {
    $e = Get-File "https://github.com/opencv/opencv/releases/download/5.1.0/opencv-5.1.0-windows.exe" "opencv.exe"
    & $e "-o$tp" -y | Out-Null
    if (-not (Test-Path "$tp\opencv\build")) { throw "OpenCVの展開に失敗" }
}

# PDFium
if (-not (Test-Path "$tp\pdfium\include")) {
    $t = Get-File "https://github.com/bblanchon/pdfium-binaries/releases/download/chromium%2F8218/pdfium-win-x64.tgz" "pdfium.tgz"
    New-Item -ItemType Directory -Force "$tp\pdfium" | Out-Null
    tar -xzf $t -C "$tp\pdfium"
}

# nlohmann json（ヘッダ1つ）
if (-not (Test-Path "$tp\json\nlohmann\json.hpp")) {
    New-Item -ItemType Directory -Force "$tp\json\nlohmann" | Out-Null
    $j = Get-File "https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp" "json.hpp"
    Copy-Item $j "$tp\json\nlohmann\json.hpp"
}
# LibTorch（学習ツール用。コア本体は使わない）
function Get-LibTorch($url, $zip, $dir) {
    if (Test-Path "$tp\$dir\share\cmake\Torch") { return }
    $z = Get-File $url $zip
    Expand-Archive $z "$tp\_lt" -Force
    Move-Item "$tp\_lt\libtorch" "$tp\$dir"
    Remove-Item "$tp\_lt" -Recurse -Force
}
if ($Trainer) { Get-LibTorch "https://download.pytorch.org/libtorch/cpu/libtorch-win-shared-with-deps-2.16.0%2Bcpu.zip" "libtorch_cpu_2.16.0.zip" "libtorch_cpu" }
if ($TrainerGpu) { Get-LibTorch "https://download.pytorch.org/libtorch/cu128/libtorch-win-shared-with-deps-2.11.0%2Bcu128.zip" "libtorch_cu128_2.11.0.zip" "libtorch_cu128" }
Write-Host "完了: $tp"
