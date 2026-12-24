# 手書き帳票の試作（段階8の途中）

対象: `sample\公図等転写図（資料図）.pdf` の207〜217ページ（基準点抄写簿。1ページ40行、X・Yは記入枠に手書き）。
試作であり、本体（C++）にはまだ入っていない。PDFの場所は `grid.py` の `PDF` に直書きしている。

| ファイル | 内容 |
|---|---|
| `grid.py` | 傾きの補正（長い横線の傾きの中央値で回転） |
| `hw.py` | 記入枠の位置出し（行の境界、縦線、幅の狭いマスの並び） |
| `seg.py` | 罫線の除去と、数字1つずつの切り出し |
| `train_digits.py` | 手書き数字の認識器の学習（MNIST を崩したもの＋数字でないものの合成） |
| `rec.py` | 1ページの読み取り（切り出し→認識→符号→値）と、原稿と並べた確認用の画像 |
| `ev.py` | 正解（`work\hw\truthNNN.txt`）との照合 |
| `ft.py` | 実際の帳票の字での追加学習（学習ページと評価ページを分ける） |

実行例（`proto\.venv` の python で）:

    python proto\hw\train_digits.py data\public\mnist work\hw\digits_v2.pt
    python proto\hw\rec.py <出力フォルダ> work\hw\digits_v2.pt 207 213
    python proto\hw\ev.py <出力フォルダ> 207 213

必要なもの: `torch`（CPU版でよい）、MNIST の4ファイル（`data\public\mnist`）。
正解ファイルは、原稿の画像を見て作ったもので、原本との突き合わせはしていない。
