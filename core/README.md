# core（C++のコア）

座標ブロック抽出・OCR・検算・重複チェックの本体。試作 `proto\sokuryo` と同じ出力になる。

## ビルド（Visual Studio 2022）

```
pwsh core\fetch_deps.ps1                               # ライブラリの取得（初回だけ。約1GB）
cmake -S core -B core\build -G "Visual Studio 17 2022" -A x64
cmake --build core\build --config Release               # または core\build\SokuryoCore.sln をVSで開く
```

できるもの（`core\build\Release`）:

- `sokuryo_cli.exe` コマンドライン版
- `sokuryo_core.dll` C#の画面から呼ぶDLL（関数は `src\capi.h`）

## 実行

```
sokuryo_cli run <pdf> --out <出力先> [--pages 32-150] [--cache <OCR結果の保存先>] [--profiles <profiles.json>] [--cpu]
```

出力は試作と同じ（points.csv、points_all.json、duplicates.json、blocks\、report.txt）。
OCR結果の保存形式も試作と同じで、互いに読める。

GPUで動かすには、CUDA 13 と cuDNN 9 のDLLにPATHが通っている必要がある。なければ自動でCPUになる。
開発機では試作のPython環境のものを使える。

```
$env:PATH = "proto\.venv\Lib\site-packages\nvidia\cu13\bin\x86_64;proto\.venv\Lib\site-packages\nvidia\cudnn\bin;" + $env:PATH
```

## 試作との突き合わせ

```
python proto\tools\compare_ocr.py make <pdf> <ページ> <基準>     # 試作（CPU）のOCR結果
python proto\tools\compare_ocr.py diff <基準> <C++の出力>
python proto\tools\compare_out.py <試作の出力> <C++の出力>        # 解析結果
pwsh core\tools\test_dll.ps1 <pdf> <出力先> [<ページ>]            # DLLの呼び出し確認
```

## 学習ツール（trainer）

数値列の専用認識器を学習し直す道具。LibTorch を使うので、コア本体とは別のプロジェクトにしてある（`core\trainer`）。
画面からは別プロセスとして起動する。試作の `proto\tools\train_num.py` に対応する。

```
pwsh core\fetch_deps.ps1 -Trainer                       # LibTorch CPU版（約200MB）。GPU版は -TrainerGpu（約2.8GB）
cmake -G "Visual Studio 17 2022" -A x64 -S core\trainer -B core\build_trainer_cpu -DTORCH_ROOT=core/third_party/libtorch_cpu
cmake --build core\build_trainer_cpu --config Release
# GPU版: -B core\build_trainer_gpu -DTORCH_ROOT=core/third_party/libtorch_cu128 （CUDA Toolkit 12.x が要る）
```

- LibTorch の配布物は Release 用なので、Debug ではビルドしない。
- 使い方は `trainer\main.cpp` の先頭にある。学習データは `sokuryo_cli run ... --train-out <フォルダ>` で作れる。
- 重みの受け渡し: 学習の出発点は `models\lineprinter_num.ckpt`（`proto\tools\export_ckpt.py` で PyTorch の重みから作る）。
  学習後の重みは、`models\lineprinter_num.onnx` の重みの部分だけを書き換えた ONNX として出す。推論は ONNX Runtime のまま。
- 確認: `sokuryo_cli evalnum <ONNX> <学習データ>` で、実際の認識と同じ経路で正解数を数える。