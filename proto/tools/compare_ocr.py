"""C++版と試作のOCR結果（ページごとのJSON）を突き合わせる。

    python tools/compare_ocr.py make <pdf> <ページ指定> <出力ディレクトリ>     試作（CPU）で基準を作る
    python tools/compare_ocr.py diff <基準ディレクトリ> <C++の出力ディレクトリ>

領域は外接矩形の完全一致で対応付ける。
"""
from __future__ import annotations

import glob
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))


def make(pdf: str, spec: str, out: str) -> None:
    from sokuryo import cache, ocr, pdfio
    from sokuryo.numrec import NumRecognizer, looks_numeric
    os.makedirs(out, exist_ok=True)
    doc = pdfio.open_pdf(pdf)
    eng = ocr.OcrEngine(cache.DET_MODEL, cache.REC_MODEL, use_gpu=False)
    num = NumRecognizer(cache.NUM_MODEL, use_gpu=False)
    for i in cache.parse_pages(spec, len(doc)):
        gray, dpi = pdfio.page_gray(doc, i)
        toks = eng.run(gray, dpi)
        clean, _, _ = ocr.clean_page(gray, dpi)
        target = [t for t in toks if looks_numeric(t.ascii)]
        if target:
            num.recognize(clean, target)
        d = {"page": i + 1, "dpi": dpi, "width": int(gray.shape[1]), "height": int(gray.shape[0]),
             "tokens": [t.to_json() for t in toks]}
        with open(os.path.join(out, f"p{i + 1:04d}.json"), "w", encoding="utf-8") as f:
            json.dump(d, f, ensure_ascii=False)


def diff(ref_dir: str, new_dir: str) -> None:
    tot = {"pages": 0, "ref": 0, "new": 0, "box": 0, "text": 0, "ascii": 0, "num": 0, "cands": 0}
    max_conf = 0.0
    for f in sorted(glob.glob(os.path.join(ref_dir, "p*.json"))):
        g = os.path.join(new_dir, os.path.basename(f))
        if not os.path.exists(g):
            print("C++側にない:", os.path.basename(f))
            continue
        a = json.load(open(f, encoding="utf-8"))
        b = json.load(open(g, encoding="utf-8"))
        tot["pages"] += 1
        if (a["dpi"], a["width"], a["height"]) != (b["dpi"], b["width"], b["height"]):
            print(f"p{a['page']}: 画像の大きさが違う {a['dpi']},{a['width']}x{a['height']} / {b['dpi']},{b['width']}x{b['height']}")
        ta = {tuple(t["box"]): t for t in a["tokens"]}
        tb = {tuple(t["box"]): t for t in b["tokens"]}
        tot["ref"] += len(ta)
        tot["new"] += len(tb)
        only = len(set(ta) ^ set(tb))
        tot["box"] += only
        msgs = []
        for k in set(ta) & set(tb):
            x, y = ta[k], tb[k]
            for fld in ("text", "ascii", "num"):
                if x.get(fld, "") != y.get(fld, ""):
                    tot[fld] += 1
                    msgs.append(f"{fld}: {x.get(fld)!r} / {y.get(fld)!r}")
            if [[c for c, _ in alts] for alts in x["cands"]] != [[c for c, _ in alts] for alts in y["cands"]]:
                tot["cands"] += 1
            max_conf = max(max_conf, abs(x["conf"] - y["conf"]), abs(x.get("num_conf", 0) - y.get("num_conf", 0)))
        if only or msgs:
            print(f"p{a['page']}: 領域の不一致 {only}  " + " | ".join(msgs[:6]))
    print(f"{tot['pages']}ページ  領域: 基準 {tot['ref']} / C++ {tot['new']} / 片方にしかない {tot['box']}")
    print(f"読みの違い: text {tot['text']}  ascii {tot['ascii']}  num {tot['num']}  候補の順序 {tot['cands']}  確信度の最大差 {max_conf:.4f}")


if __name__ == "__main__":
    if sys.argv[1] == "make":
        make(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        diff(sys.argv[2], sys.argv[3])
