"""PDFのページをグレースケール画像として取り出す。

C++版では PDFium のC APIに置き換える。ここで使う機能はすべてPDFiumにある。
"""
from __future__ import annotations

import numpy as np
import pypdfium2 as pdfium
import pypdfium2.raw as pdfium_c

MIN_DPI = 200
MAX_DPI = 400
DEFAULT_DPI = 300


def open_pdf(path: str) -> pdfium.PdfDocument:
    return pdfium.PdfDocument(path)


def native_dpi(page: pdfium.PdfPage) -> float:
    """ページの大半を覆う埋め込み画像があれば、その解像度を返す。なければ既定値。

    スキャンPDFは1ページ1画像なので、その画像の解像度で描画すれば
    再サンプリングによる劣化をほぼ避けられる。
    """
    pw, ph = page.get_size()
    best = None
    for obj in page.get_objects(filter=[pdfium_c.FPDF_PAGEOBJ_IMAGE], max_depth=1):
        try:
            l, b, r, t = obj.get_bounds()
            meta = obj.get_metadata()
        except Exception:
            continue
        cover = ((r - l) * (t - b)) / (pw * ph)
        if cover < 0.6 or meta.width == 0:
            continue
        dpi = meta.width / ((r - l) / 72.0)
        if best is None or cover > best[0]:
            best = (cover, dpi)
    if best is None:
        return DEFAULT_DPI
    return float(min(MAX_DPI, max(MIN_DPI, round(best[1]))))


def page_gray(doc: pdfium.PdfDocument, index: int) -> tuple[np.ndarray, float]:
    """index は0始まり。戻り値は (高さ×幅のuint8画像, dpi)。"""
    page = doc[index]
    dpi = native_dpi(page)
    bitmap = page.render(scale=dpi / 72.0, grayscale=True)
    arr = bitmap.to_numpy()
    if arr.ndim == 3:
        arr = arr[:, :, 0]
    return np.ascontiguousarray(arr), dpi
