# installer（インストーラ）

Inno Setup 6 で作る。`pwsh installer\build.ps1`（GPU追加パックも作るときは `-Gpu`）。
出力は `installer\output`。

| ファイル | 中身 | 大きさ |
|---|---|---|
| `CoordPick_Setup_<版>.exe` | 本体。画面、コア、OCRのモデル、数値の認識器とその学習データ、VC++ランタイム、項目対応の初期値。CPUで動く | 約65 MB（入れると約160 MB） |
| `CoordPick_GPU_<版>.exe` | GPU追加パック。ONNX Runtime のCUDA用DLLと CUDA 13 / cuDNN 9 のDLL。本体のあとに入れる | 約1.1 GB（入れると約1.8 GB） |
| `CoordPick_Train_<版>.exe` | 学習パック。数値の認識器を学習し直す道具（LibTorch CPU版）。本体のあとに入れる。`-Train` で作る | 約77 MB（入れると約400 MB） |
| `CoordPick_TrainGPU_<版>.exe` と `.bin` | 学習パック（GPU版）。LibTorch と CUDA 12 / cuDNN 9 のDLL。大きいので setup本体と `.bin` に分かれる（同じフォルダに置いて実行する）。`-TrainGpu` で作る | 約1.9 GB（入れると約4 GB） |

- 既定は「このユーザーだけ」に入れる（管理者権限が要らない。場所は `%LOCALAPPDATA%\Programs\CoordPick`）。最初の画面で「すべてのユーザー」も選べる。
- .NET Framework 4.8 がなければ、知らせて中止する（Windows 10 1903 以降・Windows 11 には標準で入っている）。
- 版を上げたものを実行すると上書きインストールになる。版は `app\CoordPick.csproj` の `Version`。
- アンインストールしても、利用者のデータ（`%LOCALAPPDATA%\CoordPick` の項目対応・OCR結果・修正）は残す。
- GPU追加パックは NVIDIA のGPUとドライバがあるPC向け。入れてもGPUが使えなければCPUで動く。
  本体のインストールの最後の画面で、NVIDIAのドライバ（`nvcuda.dll`）があるのに追加パックが入っていなければ、入れるよう知らせる。
- 項目対応の初期値は `profiles_default.json`（確認済みの様式だけ）。同梱する様式を増やすときはこれを差し替える。
- 無人インストール: `CoordPick_Setup_<版>.exe /VERYSILENT /CURRENTUSER`
- 学習パックは任意。なくても解析はできる。両方入っているときはGPU版を使い、GPUが使えなければCPUで学習する。先に core\trainer をビルドしておく（core\README.md）。
