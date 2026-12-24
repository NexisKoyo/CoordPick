# 試作（Python）

手法を確かめるための試作。製品には含めない（製品は C# WinForms + C++ DLL。`docs/設計書.md` の9章）。
C++に移しやすいよう、OpenCV・ONNX Runtime・PDFium にある機能だけを使っている。

## 実行

```
cd proto
uv sync

# 全ページを処理（OCR結果は work/ocr に保存され、2回目以降は再利用される）
uv run python -m sokuryo.cli "..\sample\公図等転写図（資料図）.pdf"
uv run python -m sokuryo.cli "..\sample\公図等転写図（資料図）.pdf" --pages 32-150

# 確認用プレビュー（赤枠 + OCR結果）を作る
uv run python tools\make_preview.py "..\sample\公図等転写図（資料図）.pdf" "..\work\out\公図等転写図（資料図）"
```

OCRは NVIDIA GPU があればCUDAで動き、なければCPUで動く（`sokuryo/ocr.py` の `make_session`）。
CPUとGPUの時間の比較は `uv run python tools\bench.py <pdf> <ページ指定>`。

出力は `work/out/<PDF名>/` に出る。

| ファイル | 内容 |
|---|---|
| `points.csv` | 点名,X,Y（エラー行と閉合行を除く） |
| `points_all.json` | 全行。出所（ページ・ブロック・行）、生の読み、エラー |
| `duplicates.json` | 重複チェックの結果 |
| `report.txt` | 概要、未確認のプロファイル、エラー行の一覧 |
| `blocks/pNNNN.json` | ページごとのブロック。C++版の回帰テストの正解にする |
| `preview/index.html` | ブラウザで開く確認画面 |

項目名の対応（プロファイル）は `data/profiles.json`。`confirmed` を `true` にしたものは確認済みとして扱う。

## 構成

| ファイル | 役割 |
|---|---|
| `sokuryo/pdfio.py` | PDFのページを画像にする |
| `sokuryo/ocr.py` | 罫線除去、文字領域の検出・分割、文字認識（前後処理は自前） |
| `sokuryo/blocks.py` | 座標ブロック抽出（数値整列方式） |
| `sokuryo/profile.py` | 見出しと列の役割の対応付け |
| `sokuryo/points.py` | 正規化、点名の決定、重複チェック |
| `sokuryo/cli.py` | 一括処理 |
| `tools/make_preview.py` | 確認用プレビューの生成 |
| `tools/make_gt.py` | 検算による正解データ作り（ラインプリンタ帳票用） |
| `tools/finalize_gt.py` | 目視確認の反映と精度測定 |

## 正解データ

`data/groundtruth/公図等転写図（資料図）/p0032.json` 〜 `p0041.json`（10ページ、85行）。
各値に確定方法が付いている。

| 確定方法 | 意味 |
|---|---|
| `checksum` | 帳票の検算式（DX、DX×Y÷2、辺長、閉合）がすべて成り立った |
| `cross-page` | 同じ座標の点が他のページに2回以上あり、読みがすべて一致した |
| `visual` | 画像の切り抜きを見て確認した |
| `visual-corrected` | 画像の切り抜きを見て、OCRの読みを直した |

## 検算と照合（段階2）

`sokuryo/verify.py`。表ごとに検算列の式を自動で選び、X・Yを検証・訂正する。規則は設計書の 6.5.1 と 6.6。

- `points_all.json` の `x_status` / `y_status`: `verified`（検算済）, `corrected`（検算で訂正。元の読みは `x_ocr` / `y_ocr`）, `consistent`（辺長と整合）, `conflict`（検算不一致）, `unchecked`（検算なし）
- `blocks/pNNNN.json` の `formulas`: 列番号と採用した式
- `report.txt`: 状態ごとの個数、訂正した値の一覧、警告行
- 正解データとの比較: `uv run python tools\eval_gt.py <cliの出力> <正解データ>`
- プレビューは `index.html#p54` のようにページを指定して開ける

## 専用認識器（段階3）

数値列（点番号、X、Y、検算列）を読む小型モデル。プロファイルに `"recognizer": "lineprinter_num"` がある様式の表で使う。
モデルは `models/lineprinter_num.onnx`。`--no-num` を付けると使わない（比較用）。

学習し直す手順（PyTorchは試作本体の依存に入れていないので、その場で環境を作る）:

```
uv run python tools\make_train.py <pdf> 32-151 lineprinter-menseki ..\data\train\lineprinter_num
uv run --no-project --python 3.12 --with "torch==2.11.0+cu128" --with numpy --with opencv-python-headless --with onnx ^
    --index https://download.pytorch.org/whl/cu128 --index-strategy unsafe-best-match ^
    python tools\train_num.py ..\data\train\lineprinter_num ..\models\lineprinter_num.onnx 60
```

- `--default-index` でPyTorchの索引を指定し `--index` でPyPIを足すと、CPU版のPyTorchが入る（学習が数十倍遅くなる）。上の書き方にすること。
- 第4・第5引数（合成の割合、前の版の `.pt`）を付けると、字形バンクの合成データを混ぜる。
- 学習データは検算済のセルから自動で作る。評価用ページ（32〜41ページと6の倍数のページ）は学習に使わない。
