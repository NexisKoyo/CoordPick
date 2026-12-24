# インストーラを作る。  pwsh installer\build.ps1 [-Gpu] [-Train] [-TrainGpu] [-SkipBuild]
#   -Train      学習パック（CPU版、約400MB）も作る。先に core\trainer をビルドしておく（core\README.md）
#   -TrainGpu   学習パック（GPU版、約4GB。setup本体と .bin に分かれる。作るのに十数分かかる）も作る
#   -Gpu        GPU追加パックも作る（1GBを超える。数分かかる）
#   -SkipBuild  core と app のビルドを省く（ビルド済みのものをそのまま詰める）
# 出力: installer\output\CoordPick_Setup_<版>.exe（と CoordPick_GPU_<版>.exe）
param([switch]$Gpu, [switch]$Train, [switch]$TrainGpu, [switch]$SkipBuild)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent

$iscc = (Get-Command iscc -ErrorAction SilentlyContinue).Source
if (-not $iscc) { $iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" }
if (-not (Test-Path $iscc)) { throw "Inno Setup 6 が見つかりません（https://jrsoftware.org/isinfo.php）" }

# VC++ランタイムのDLL（Visual Studio に付属の再頒布用フォルダ）
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
$crt = Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT" -Directory | Sort-Object FullName | Select-Object -Last 1
if (-not $crt) { throw "VC++ランタイムの再頒布用フォルダが見つかりません: $vs\VC\Redist\MSVC" }

if (-not $SkipBuild) {
    cmake --build "$root\core\build" --config Release -- /v:m /nologo
    if ($LASTEXITCODE) { throw "core のビルドに失敗しました" }
    dotnet build "$root\CoordPick.sln" -c Release --nologo -v q
    if ($LASTEXITCODE) { throw "app のビルドに失敗しました" }
}

# 版は画面のプロジェクトファイルから取る
$ver = ([xml](Get-Content "$root\app\CoordPick.csproj" -Raw)).Project.PropertyGroup.Version | Where-Object { $_ } | Select-Object -First 1

& $iscc /Qp "/DAppVersion=$ver" "/DCrtDir=$($crt.FullName)" "$PSScriptRoot\CoordPick.iss"
if ($LASTEXITCODE) { throw "本体のインストーラの作成に失敗しました" }
if ($Gpu) {
    & $iscc /Qp "/DAppVersion=$ver" "$PSScriptRoot\CoordPick_GPU.iss"
    if ($LASTEXITCODE) { throw "GPU追加パックの作成に失敗しました" }
}
if ($Train) {
    if (-not (Test-Path "$root\core\build_trainer_cpu\Release\sokuryo_trainer.exe")) { throw "学習ツール（CPU版）がビルドされていません" }
    & $iscc /Qp "/DAppVersion=$ver" "/DCrtDir=$($crt.FullName)" "$PSScriptRoot\CoordPick_Train.iss"
    if ($LASTEXITCODE) { throw "学習パックの作成に失敗しました" }
}
if ($TrainGpu) {
    if (-not (Test-Path "$root\core\build_trainer_gpu\Release\sokuryo_trainer.exe")) { throw "学習ツール（GPU版）がビルドされていません" }
    & $iscc /Qp /DGpu "/DAppVersion=$ver" "/DCrtDir=$($crt.FullName)" "$PSScriptRoot\CoordPick_Train.iss"
    if ($LASTEXITCODE) { throw "学習パック（GPU版）の作成に失敗しました" }
}
Get-ChildItem "$PSScriptRoot\output\*_$ver.exe" | ForEach-Object { "{0}  {1:N0} MB" -f $_.FullName, ($_.Length / 1MB) }
