"""ページごとのOCR結果をJSONに保存する。ブロック検出の試行錯誤でOCRをやり直さないため。"""
from __future__ import annotations

import json
import os
import time

from . import pdfio
from .ocr import OcrEngine, Token

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
MODEL_DIR = os.path.join(ROOT, "models")
DET_MODEL = os.path.join(MODEL_DIR, "PP-OCRv6_det_small.onnx")
REC_MODEL = os.path.join(MODEL_DIR, "PP-OCRv6_rec_small.onnx")

NUM_MODEL = os.path.join(MODEL_DIR, "lineprinter_num.onnx")     # 数値列の専用認識器（様式: ラインプリンタ帳票）

_engine: OcrEngine | None = None
_numrec = None


def engine() -> OcrEngine:
    global _engine
    if _engine is None:
        _engine = OcrEngine(DET_MODEL, REC_MODEL)
    return _engine


def num_pages(pdf_path: str, pages: list[int], cache_dir: str, log=print) -> None:
    """保存済みのOCR結果に、専用認識器の読みを書き足す。

    数字が半分以上を占める領域すべてにかける。どの読みを使うかは、表のプロファイルが決める。
    モデルを差し替えたら（ファイルの更新時刻が変わったら）やり直す。
    """
    global _numrec
    if not os.path.exists(NUM_MODEL):
        return
    from .numrec import NumRecognizer, looks_numeric
    from .ocr import clean_page
    tag = f"{os.path.basename(NUM_MODEL)}:{int(os.path.getmtime(NUM_MODEL))}"
    doc = None
    n = 0
    for i in pages:
        p = cache_path(cache_dir, pdf_path, i)
        with open(p, encoding="utf-8") as f:
            d = json.load(f)
        if d.get("num_model") == tag:
            continue
        if doc is None:
            doc = pdfio.open_pdf(pdf_path)
            if _numrec is None:
                _numrec = NumRecognizer(NUM_MODEL)
        toks = [Token.from_json(t) for t in d["tokens"]]
        for t in toks:
            t.num, t.num_conf = "", 0.0
        target = [t for t in toks if looks_numeric(t.ascii)]
        if target:
            gray, dpi = pdfio.page_gray(doc, i)
            clean, _, _ = clean_page(gray, dpi)
            _numrec.recognize(clean, target)
        d["tokens"] = [t.to_json() for t in toks]
        d["num_model"] = tag
        with open(p, "w", encoding="utf-8") as f:
            json.dump(d, f, ensure_ascii=False)
        n += 1
    if n:
        log(f"専用認識器: {n}ページ")


def parse_pages(spec: str | None, n: int) -> list[int]:
    """'32-150,153' のような指定を0始まりの番号の列にする。"""
    if not spec:
        return list(range(n))
    out = []
    for part in spec.split(","):
        if "-" in part:
            a, b = part.split("-")
            out.extend(range(int(a) - 1, min(n, int(b))))
        else:
            out.append(int(part) - 1)
    return [p for p in out if 0 <= p < n]


def cache_path(cache_dir: str, pdf_path: str, index: int) -> str:
    stem = os.path.splitext(os.path.basename(pdf_path))[0]
    return os.path.join(cache_dir, stem, f"p{index + 1:04d}.json")


def load_page(cache_dir: str, pdf_path: str, index: int) -> dict | None:
    p = cache_path(cache_dir, pdf_path, index)
    if not os.path.exists(p):
        return None
    with open(p, encoding="utf-8") as f:
        d = json.load(f)
    d["tokens"] = [Token.from_json(t) for t in d["tokens"]]
    return d


def ocr_pages(pdf_path: str, pages: list[int], cache_dir: str, force: bool = False, log=print) -> None:
    doc = pdfio.open_pdf(pdf_path)
    for i in pages:
        p = cache_path(cache_dir, pdf_path, i)
        if os.path.exists(p) and not force:
            continue
        os.makedirs(os.path.dirname(p), exist_ok=True)
        t0 = time.time()
        gray, dpi = pdfio.page_gray(doc, i)
        tokens = engine().run(gray, dpi)
        d = {
            "pdf": os.path.basename(pdf_path), "page": i + 1, "dpi": dpi,
            "width": int(gray.shape[1]), "height": int(gray.shape[0]),
            "tokens": [t.to_json() for t in tokens],
        }
        with open(p, "w", encoding="utf-8") as f:
            json.dump(d, f, ensure_ascii=False)
        log(f"p{i + 1}: {len(tokens)} tokens, dpi {dpi:.0f}, {time.time() - t0:.1f}s")
