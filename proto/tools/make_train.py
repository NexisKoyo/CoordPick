"""専用認識器の学習データを、検算で確かめられたセルから作る（設計書 6.3 の自動ラベル付け）。

    python tools/make_train.py <pdf> <ページ指定> <プロファイルID> <出力ディレクトリ>

人手のラベル付けはしない。検算（verify.py）が成り立ったセルの画像と値の組をそのまま正解にする。
出力:
    img/<id>.png     セル画像（罫線と手書き線を消した画像から切り出したもの。認識時と同じ）
    labels.jsonl     1行1セル: id, label, page, role（X/Y/AUX）, ocr（既製OCRの読み）, split（train/test）
    unlabeled.jsonl  値を確かめられなかった数値セル（点番号など）。評価と目視用
"""
from __future__ import annotations

import json
import os
import sys

import cv2

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from sokuryo import cache, ocr, pdfio  # noqa: E402
from sokuryo.cli import analyze  # noqa: E402
from sokuryo.points import normalize_number  # noqa: E402
from sokuryo.profile import ProfileStore  # noqa: E402
from sokuryo.verify import solve_block  # noqa: E402


def is_test(page: int, gt_pages: set[int]) -> bool:
    """評価用に取り分けるページ。正解データのあるページと、6ページごとに1ページ。"""
    return page in gt_pages or page % 6 == 0


def main() -> None:
    pdf, spec, pid, out = sys.argv[1:5]
    gt_pages = set(range(32, 42))
    os.makedirs(os.path.join(out, "img"), exist_ok=True)
    doc = pdfio.open_pdf(pdf)
    pages = cache.parse_pages(spec, len(doc))
    store = ProfileStore(os.path.join(cache.ROOT, "data", "profiles.json"))
    found, prefer = analyze(pdf, pages, os.path.join(cache.ROOT, "work", "ocr"), store)
    labeled, unlabeled = [], []
    for i, d, bs, profs in found:
        if not any(p["id"] == pid for p in profs):
            continue
        gray, dpi = pdfio.page_gray(doc, i)
        clean, _, _ = ocr.clean_page(gray, dpi)
        page = i + 1
        split = "test" if is_test(page, gt_pages) else "train"

        def save(tok, name: str) -> None:
            ok, buf = cv2.imencode(".png", clean[tok.y0:tok.y1, tok.x0:tok.x1])
            if ok:
                buf.tofile(os.path.join(out, "img", name + ".png"))

        for bi, (b, prof) in enumerate(zip(bs, profs), 1):
            if prof["id"] != pid:
                continue
            t = solve_block(b, prof["roles"], prefer.get(pid))
            if t is None:
                continue
            roles = prof["roles"]
            done = set()
            for r, c, label in t.trusted_cells():
                cell = b.rows[r][c]
                if len(cell) != 1 or (r, c) in done:
                    continue
                tok = cell[0]
                role = roles[c] if roles[c] in ("X", "Y") else "AUX"
                # 検算列は、領域に数値だけが入っているものに限る（角度などと連結した領域は使わない）
                if role == "AUX" and normalize_number(tok.ascii) != label:
                    continue
                done.add((r, c))
                name = f"p{page:04d}_b{bi}_r{r + 1:02d}_c{c}"
                save(tok, name)
                labeled.append({"id": name, "label": label, "page": page, "role": role,
                                "ocr": tok.ascii, "split": split})
            # 値を確かめられなかった X・Y と、点番号の列
            for r in range(len(b.rows)):
                for c, role in enumerate(roles):
                    if role not in ("NO", "X", "Y") or (r, c) in done:
                        continue
                    cell = b.rows[r][c]
                    if len(cell) != 1:
                        continue
                    name = f"p{page:04d}_b{bi}_r{r + 1:02d}_c{c}"
                    save(cell[0], name)
                    unlabeled.append({"id": name, "page": page, "block": bi, "row": r + 1, "role": role,
                                      "ocr": cell[0].ascii, "split": split})
    for fn, rows in (("labels.jsonl", labeled), ("unlabeled.jsonl", unlabeled)):
        with open(os.path.join(out, fn), "w", encoding="utf-8") as f:
            for row in rows:
                f.write(json.dumps(row, ensure_ascii=False) + "\n")
    n_tr = sum(1 for x in labeled if x["split"] == "train")
    chars = sum(len(x["label"]) for x in labeled)
    by_role = {}
    for x in labeled:
        by_role[x["role"]] = by_role.get(x["role"], 0) + 1
    wrong = sum(1 for x in labeled if normalize_number(x["ocr"]) != x["label"])
    print(f"ラベル付き {len(labeled)} セル（学習 {n_tr} / 評価 {len(labeled) - n_tr}）、{chars} 文字、内訳 {by_role}")
    print(f"うち既製OCRの読みがラベルと違うもの {wrong}")
    print(f"ラベルなし {len(unlabeled)} セル")


if __name__ == "__main__":
    main()
