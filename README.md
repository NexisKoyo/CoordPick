# CoordPick

PDF・画像の測量図や座標の帳票から、点名・点番号・X・Y を拾って CSV にする Windows のアプリ。

| フォルダ | 中身 | 説明 |
|---|---|---|
| `app\` | 画面（C# WinForms、.NET Framework 4.8） | [app\README.md](app/README.md) |
| `core\` | 読み取りのコア（C++ の DLL と CLI）、学習ツール | [core\README.md](core/README.md) |
| `installer\` | インストーラのスクリプト（Inno Setup） | [installer\README.md](installer/README.md) |
| `proto\` | 試作と、モデルの学習・評価用の Python スクリプト | [proto\README.md](proto/README.md) |
| `models\` | 読み取りに使うモデルと、同梱する学習データ | この文書 |
| `docs\` | 設計書 | [docs\設計書.md](docs/設計書.md) |

ビルドの手順は `core\README.md`、`app\README.md`、`installer\README.md` にある。

## モデルの作り方

`models\` には、インストーラに入れるものだけを置いている。

| ファイル | 役割 | 作り方 |
|---|---|---|
| `PP-OCRv6_det_small.onnx` | 文字のある場所を探す（汎用） | 既製品。学習していない |
| `PP-OCRv6_rec_small.onnx` | 文字を読む（汎用） | 既製品。学習していない |
| `lineprinter_num.onnx` | かすれた印字の数値を読む | 下の「帳票の数値モデル」 |
| `lineprinter_num.ckpt` | 上のモデルの重み。アプリでの学習の出発点 | 同上 |
| `lineprinter_num_base\` | 上のモデルを学習したときのデータ | 同上 |
| `handwritten_digit.onnx` | 手書きの数字を1文字ずつ読む | 下の「手書きの数字モデル」 |

モデルを作り直すのは開発者の作業で、Python を使う。配ったあとに利用者が自分の資料でモデルを鍛えるのは、アプリの画面から行う（最後の節）。

### 汎用OCRのモデル（PP-OCRv6）

PaddleOCR の PP-OCRv6 の検出・認識モデル（small）を、ONNX 形式に変換したもの（Apache License 2.0）。このリポジトリでは学習も変換もしていない。

- どこから取得したファイルかの記録が残っていない。差し替えるときは、PaddleOCR の配布物から同じ名前のモデルを取り、ONNX に変換する。
- 認識モデルは、読める文字の一覧を ONNX のメタデータ `character`（改行区切り）に持っている必要がある。コアはそこから文字の表を読む。
- 差し替えたら、差し替える前と後で同じPDFを `sokuryo_cli run` で読み、結果（`points_all.json`）を比べて確かめる。

### 帳票の数値モデル（lineprinter_num）

数値の列（点番号、X、Y、検算の列）を読む小さなモデル。学習データは、検算で値を確かめられたセルから自動で作るので、人がラベルを付ける作業はない。

**必要なもの**

- 元になるPDF。検算の列（座標差、倍面積、辺長など）がある表が、まとまった量で入っていること。同梱の版は、座標面積計算書120ページ分（数値のセル3,960枚）で学習した。
- その表の様式のプロファイル（同梱の版は `lineprinter-menseki`）。
- [uv](https://docs.astral.sh/uv/)。PyTorch は学習のときだけ、その場で入れる。

**手順**（`proto\` で実行する）

1. 学習データを作る。引数は、PDF、ページ、プロファイルのID、出力先。

   ```
   uv run python tools\make_train.py <pdf> 32-151 lineprinter-menseki ..\data\train\lineprinter_num
   ```

   出力先に `img\`（セルの画像）と `labels.jsonl`（セルごとの値と、学習用・評価用の区別）ができる。

2. 学習して ONNX に書き出す。最後の `60` はエポック数。

   ```
   uv run --no-project --python 3.12 --with "torch==2.11.0+cu128" --with numpy --with opencv-python-headless --with onnx ^
       --index https://download.pytorch.org/whl/cu128 --index-strategy unsafe-best-match ^
       python tools\train_num.py ..\data\train\lineprinter_num ..\models\lineprinter_num.onnx 60
   ```

   `lineprinter_num.onnx` と、同じ場所に PyTorch の重み `lineprinter_num.pt` ができる。

3. アプリでの学習の出発点（`.ckpt`）を作る。第3引数に ONNX を渡すと、重みが同じかを照合する。

   ```
   uv run --no-project --python 3.12 --with torch --with numpy --with onnx ^
       python tools\export_ckpt.py ..\models\lineprinter_num.pt ..\models\lineprinter_num.ckpt ..\models\lineprinter_num.onnx
   ```

4. 同梱する学習データを置き換える。手順1でできた `img\` と `labels.jsonl` を `models\lineprinter_num_base\` に写す。

**注意**

- 上の書き方だと GPU 版の PyTorch が入る。`--default-index` で PyTorch の索引を指定すると CPU 版が入り、学習が数十倍遅くなる。
- 評価用に回すページは `make_train.py` に決め打ちで書いてある（32〜41ページと、6の倍数のページ）。別のPDFで作るときは見直す。
- 別の資料だけで学習し直すと、元の帳票の読みが少しずつ悪くなる。元のデータ（`models\lineprinter_num_base\`）を混ぜると悪くならなかった（設計書 6.3）。
- 元のPDFがなくても、`models\lineprinter_num_base\` は手順1の出力と同じ形式なので、手順2から始められるはずである（試していない）。
- 別のPDFでこの手順を通したことはない。

### 手書きの数字モデル（handwritten_digit）

28×28 の画像1枚を、数字10種と「数字でない」の11種に分ける。MNIST を帳票から切り出した数字に似せて崩したものと、合成した線（数字でないもの）で学習する。

**必要なもの**

- MNIST の4ファイル（`train-images-idx3-ubyte.gz`、`train-labels-idx1-ubyte.gz`、`t10k-images-idx3-ubyte.gz`、`t10k-labels-idx1-ubyte.gz`）。`data\public\mnist` に置く。リポジトリには入れていない。
- `torch`（CPU版でよい）、`numpy`、`opencv-python-headless`、`onnx`。

**手順**（リポジトリの直下で実行する）

```
python proto\hw\train_digits.py data\public\mnist work\hw\digits_v2.pt
python proto\hw\export_onnx.py work\hw\digits_v2.pt models\handwritten_digit.onnx
```

精度の測り方と結果は、`proto\hw\README.md` と設計書 6.7.1 にある。

### 配ったあとの学習し直し（利用者の資料で鍛える）

数値モデルは、利用者が自分の資料で鍛え直せる。Python は使わず、「学習パック」を追加でインストールして、アプリのツールバーの「学習…」から行う（`app\README.md` の「数値の認識器の学習し直し」）。

- 学習データになるのは、検算で確かめられた値と、人が確認・修正した行。
- 出発点は `lineprinter_num.ckpt`。同梱のデータ（`lineprinter_num_base\`）を混ぜて学習する。
- 学習のあと、評価用のセルで今のモデルと読み比べ、悪くなっていないときだけ差し替える。
- 学習ツールは `core\trainer`（`proto\tools\train_num.py` を C++ で書き直したもの）。

手書きの数字モデルと汎用OCRのモデルは、アプリからは学習し直せない。

## 外に出さないもの

原稿のPDF（`sample\`）と、原稿から作った作業用のデータ（`data\`、`work\`）は、リポジトリに入れていない。`models\lineprinter_num_base\` は原稿の数値のセルを切り抜いた画像で、座標値と点番号が読める（点名・地番は含まない）。
