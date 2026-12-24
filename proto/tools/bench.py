"""OCRの処理時間をCPUとGPUで比べる。読みが一致するかも確かめる。

    python tools/bench.py <pdf> <ページ指定>
"""
from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from sokuryo import cache, ocr, pdfio  # noqa: E402


def run(pdf: str, pages: list[int], use_gpu: bool) -> tuple[dict, list]:
    eng = ocr.OcrEngine(cache.DET_MODEL, cache.REC_MODEL, use_gpu=use_gpu)
    doc = pdfio.open_pdf(pdf)
    t = {"render": 0.0, "clean": 0.0, "det": 0.0, "rec": 0.0}
    out = []
    # 1ページ目は初期化の時間が混ざるので、計測前に1回空回しする
    g, d = pdfio.page_gray(doc, pages[0])
    eng.run(g, d)
    for i in pages:
        t0 = time.perf_counter()
        gray, dpi = pdfio.page_gray(doc, i)
        t1 = time.perf_counter()
        clean, ink, vert = ocr.clean_page(gray, dpi)
        t2 = time.perf_counter()
        scale = min(1.0, ocr.DET_TEXT_HEIGHT / (dpi * 2.5 / 25.4))
        boxes = eng.det.detect(clean, scale)
        t3 = time.perf_counter()
        toks = []
        for x0, y0, x1, y1, sc in boxes:
            for pc in ocr.split_box(ink, (x0, y0, x1, y1), vert):
                toks.append(ocr.Token(*pc, det=sc))
        eng.rec.recognize(clean, toks)
        t4 = time.perf_counter()
        t["render"] += t1 - t0
        t["clean"] += t2 - t1
        t["det"] += t3 - t2
        t["rec"] += t4 - t3
        out.append(sorted((k.x0, k.y0, k.ascii, k.text) for k in toks))
    prov = eng.det.sess.get_providers()[0]
    return {"provider": prov, **{k: v / len(pages) for k, v in t.items()}}, out


def main() -> None:
    pdf = sys.argv[1]
    pages = cache.parse_pages(sys.argv[2], 9999)
    res = {}
    for gpu in (False, True):
        r, toks = run(pdf, pages, gpu)
        total = r["render"] + r["clean"] + r["det"] + r["rec"]
        print(f"{r['provider']}: 1ページ平均 {total:.2f}秒 "
              f"(描画 {r['render']:.2f} / 線の除去 {r['clean']:.2f} / 文字検出 {r['det']:.2f} / 文字認識 {r['rec']:.2f})")
        res[gpu] = toks
    n = sum(len(p) for p in res[False])
    diff = 0
    for a, b in zip(res[False], res[True]):
        sa, sb = set(a), set(b)
        diff += len(sa ^ sb) // 2 + (len(sa ^ sb) % 2)
    print(f"読みの違い: {n}領域中 {diff}")


if __name__ == "__main__":
    main()
