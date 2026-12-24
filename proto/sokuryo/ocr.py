"""汎用OCR（PP-OCR系のONNXモデル）。前処理と後処理はすべて自前で書く。

C++版で同じ結果を再現できるよう、OpenCVとONNX Runtimeの機能だけを使う。
"""
from __future__ import annotations

from dataclasses import dataclass, field

import cv2
import numpy as np
import onnxruntime as ort

# 検出器の設定
DET_TEXT_HEIGHT = 16      # 検出器に入れるときの文字高さの目安（画素）
DET_THRESH = 0.3          # 確率マップの2値化しきい値
DET_BOX_THRESH = 0.45     # 領域の平均確率の下限
DET_UNCLIP = 1.6          # 検出領域の拡張率
DET_MAX_SIDE = 3200

# 認識器の設定
REC_HEIGHT = 48
REC_BATCH = 32
REC_MAX_WIDTH = 1600

ASCII_SET = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz+-.,/()=*: "

SPLIT_GAP = 1.8       # 文字高さのこの倍率以上の空白で領域を分ける（等幅印字で2文字分以上の空き）
PAD = 0.3             # 切り出すときに文字高さのこの割合だけ余白を付ける
STROKE_TOL = 7        # 傾いた線を追うときに許す横ずれ（画素）
STROKE_MAX_W = 6      # 線とみなす太さの上限（画素）
STROKE_BRIDGE = 5     # 線の切れ目をつなぐ長さ（画素）


@dataclass
class Token:
    x0: int
    y0: int
    x1: int
    y1: int
    text: str = ""           # 文字種を制限しない読み
    conf: float = 0.0
    ascii: str = ""          # 英数字と記号だけに制限した読み
    cands: list = field(default_factory=list)  # asciiの各文字の上位候補 [[文字, 確率], ...]
    det: float = 0.0
    num: str = ""            # 数値列の専用認識器の読み（かけた領域だけ）
    num_conf: float = 0.0

    def to_json(self) -> dict:
        return {
            "box": [self.x0, self.y0, self.x1, self.y1],
            "text": self.text, "conf": round(self.conf, 4),
            "ascii": self.ascii, "cands": self.cands, "det": round(self.det, 3),
            "num": self.num, "num_conf": self.num_conf,
        }

    @staticmethod
    def from_json(d: dict) -> "Token":
        b = d["box"]
        return Token(b[0], b[1], b[2], b[3], d["text"], d["conf"], d["ascii"], d["cands"], d.get("det", 0.0), d.get("num", ""), d.get("num_conf", 0.0))


_cuda_ready: bool | None = None


def cuda_available() -> bool:
    """CUDAで推論できる状態か。GPU版のONNX RuntimeとCUDA・cuDNNのDLLがそろっているときだけ True。"""
    global _cuda_ready
    if _cuda_ready is None:
        _cuda_ready = False
        if "CUDAExecutionProvider" in ort.get_available_providers():
            try:
                if hasattr(ort, "preload_dlls"):
                    ort.preload_dlls()      # pipで入れたCUDA・cuDNNのDLLを読み込む
                _cuda_ready = True
            except Exception:
                _cuda_ready = False
    return _cuda_ready


def make_session(path: str, use_gpu: bool = True) -> ort.InferenceSession:
    """推論セッションを作る。GPUが使えなければCPUで動く（結果は同じで時間だけが変わる）。"""
    opts = ort.SessionOptions()
    opts.log_severity_level = 3
    if use_gpu and cuda_available():
        try:
            sess = ort.InferenceSession(path, sess_options=opts,
                                        providers=["CUDAExecutionProvider", "CPUExecutionProvider"])
            if "CUDAExecutionProvider" in sess.get_providers():
                return sess
        except Exception:
            pass
    return ort.InferenceSession(path, sess_options=opts, providers=["CPUExecutionProvider"])


class Detector:
    def __init__(self, model_path: str, use_gpu: bool = True):
        self.sess = make_session(model_path, use_gpu)
        self.inp = self.sess.get_inputs()[0].name

    def detect(self, gray: np.ndarray, scale: float) -> list[tuple[int, int, int, int, float]]:
        """文字列領域の外接矩形 (x0, y0, x1, y1, 確率) を元画像の座標で返す。"""
        h, w = gray.shape
        s = min(scale, DET_MAX_SIDE / max(h, w))
        nw = max(32, int(round(w * s / 32)) * 32)
        nh = max(32, int(round(h * s / 32)) * 32)
        small = cv2.resize(gray, (nw, nh), interpolation=cv2.INTER_AREA)
        x = small.astype(np.float32) / 255.0
        mean = np.array([0.485, 0.456, 0.406], np.float32)
        std = np.array([0.229, 0.224, 0.225], np.float32)
        x = np.stack([(x - mean[c]) / std[c] for c in range(3)], axis=0)[None]
        prob = self.sess.run(None, {self.inp: x})[0][0, 0]

        mask = (prob > DET_THRESH).astype(np.uint8)
        mask = cv2.dilate(mask, np.ones((2, 2), np.uint8))
        contours, _ = cv2.findContours(mask, cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)
        sx, sy = w / nw, h / nh
        boxes = []
        for c in contours:
            bx, by, bw, bh = cv2.boundingRect(c)
            if bw < 3 or bh < 3:
                continue
            roi = prob[by:by + bh, bx:bx + bw]
            m = np.zeros((bh, bw), np.uint8)
            cv2.drawContours(m, [c], -1, 1, -1, offset=(-bx, -by))
            score = float(cv2.mean(roi, m)[0])
            if score < DET_BOX_THRESH:
                continue
            d = (bw * bh) * DET_UNCLIP / (2.0 * (bw + bh))
            x0 = max(0, int(np.floor((bx - d) * sx)))
            y0 = max(0, int(np.floor((by - d) * sy)))
            x1 = min(w, int(np.ceil((bx + bw + d) * sx)))
            y1 = min(h, int(np.ceil((by + bh + d) * sy)))
            boxes.append((x0, y0, x1, y1, score))
        return boxes


class Recognizer:
    def __init__(self, model_path: str, use_gpu: bool = True):
        self.sess = make_session(model_path, use_gpu)
        self.inp = self.sess.get_inputs()[0].name
        chars = self.sess.get_modelmeta().custom_metadata_map["character"].split("\n")
        self.chars = [""] + chars + [" "]          # 0番はCTCの空白記号
        index = {c: i for i, c in enumerate(self.chars)}
        self.ascii_idx = np.array([0] + [index[c] for c in ASCII_SET if c in index], np.int64)
        self.ascii_chars = [""] + [c for c in ASCII_SET if c in index]

    def _prep(self, crop: np.ndarray) -> np.ndarray:
        h, w = crop.shape
        nw = int(min(REC_MAX_WIDTH, max(REC_HEIGHT // 2, round(w * REC_HEIGHT / h))))
        img = cv2.resize(crop, (nw, REC_HEIGHT), interpolation=cv2.INTER_LINEAR)
        return (img.astype(np.float32) / 255.0 - 0.5) / 0.5

    def recognize(self, gray: np.ndarray, tokens: list[Token]) -> None:
        """tokens の text / conf / ascii / cands を埋める。"""
        order = sorted(range(len(tokens)), key=lambda i: (tokens[i].x1 - tokens[i].x0) / max(1, tokens[i].y1 - tokens[i].y0))
        for s in range(0, len(order), REC_BATCH):
            ids = order[s:s + REC_BATCH]
            imgs = [self._prep(gray[tokens[i].y0:tokens[i].y1, tokens[i].x0:tokens[i].x1]) for i in ids]
            maxw = max(im.shape[1] for im in imgs)
            batch = np.ones((len(ids), 3, REC_HEIGHT, maxw), np.float32)   # 余白は白
            for k, im in enumerate(imgs):
                batch[k, :, :, :im.shape[1]] = im[None]
            out = self.sess.run(None, {self.inp: batch})[0]
            for k, i in enumerate(ids):
                # 余白部分の出力は使わない
                steps = max(1, int(np.ceil(out.shape[1] * imgs[k].shape[1] / maxw)))
                self._decode(out[k, :steps], tokens[i])

    def _decode(self, p: np.ndarray, tok: Token) -> None:
        # 制限なしの貪欲復号
        idx = p.argmax(axis=1)
        text, confs, prev = [], [], 0
        for t, i in enumerate(idx):
            if i != 0 and i != prev:
                text.append(self.chars[i])
                confs.append(float(p[t, i]))
            prev = i
        tok.text = "".join(text)
        tok.conf = float(np.mean(confs)) if confs else 0.0

        # 英数字・記号に制限した復号。各文字の上位3候補を残す（検算での桁の入れ替えに使う）
        q = p[:, self.ascii_idx]
        q = q / np.maximum(q.sum(axis=1, keepdims=True), 1e-9)
        aidx = q.argmax(axis=1)
        chars, cands, prev = [], [], 0
        for t, i in enumerate(aidx):
            if i != 0 and i != prev:
                top = np.argsort(q[t])[::-1][:4]
                alts = [[self.ascii_chars[j], round(float(q[t, j]), 3)] for j in top if j != 0][:3]
                chars.append(self.ascii_chars[i])
                cands.append(alts)
            prev = i
        tok.ascii = "".join(chars)
        tok.cands = cands


def find_rules(ink: np.ndarray, dpi: float) -> tuple[np.ndarray, np.ndarray]:
    """罫線（長い縦線・横線）のマスクを返す。戻り値は (縦線, 横線)。

    文字の縦棒より十分長い連続線だけを罫線とみなす。かすれて途切れた点線は対象外。
    """
    length = max(20, int(round(dpi * 0.25)))
    vert = cv2.morphologyEx(ink, cv2.MORPH_OPEN, np.ones((length, 1), np.uint8))
    horiz = cv2.morphologyEx(ink, cv2.MORPH_OPEN, np.ones((1, length), np.uint8))
    return vert, horiz


def find_slanted_strokes(ink: np.ndarray, dpi: float) -> np.ndarray:
    """少し傾いた細長い縦線（手書きの線など）のマスクを返す。

    find_rules は真っすぐな線しか拾えない。数字の列を貫く手書きの縦線が残ると、
    数字の間の線が「1」として読まれる（'356.40' が '3156.40' になる）。
    横方向に少し太らせてから縦の連続性を調べ、線の中心を直線で当てはめて、
    線の太さの分だけを消す。線に接している数字はできるだけ残す。
    """
    length = max(20, int(round(dpi * 0.25)))
    # 縦にも少し太らせる。手書きの線はかすれて途切れているので、数画素の切れ目をつなぐ
    wide = cv2.dilate(ink, np.ones((STROKE_BRIDGE, STROKE_TOL), np.uint8))
    band = cv2.morphologyEx(wide, cv2.MORPH_OPEN, np.ones((length, 1), np.uint8))
    n, lab, stats, _ = cv2.connectedComponentsWithStats(band, 8)
    mask = np.zeros_like(ink)
    for i in range(1, n):
        x, y, w, h = int(stats[i, 0]), int(stats[i, 1]), int(stats[i, 2]), int(stats[i, 3])
        if h < length or w > 8 * STROKE_TOL:
            continue
        sub = ink[y:y + h, x:x + w] & (lab[y:y + h, x:x + w] == i).astype(np.uint8)
        cnt = sub.sum(axis=1).astype(np.float64)
        thin = (cnt > 0) & (cnt <= STROKE_MAX_W)
        if thin.sum() < 0.5 * h:
            continue            # 細い線ではない（塗りつぶしや太い文字）
        cols = np.arange(w, dtype=np.float64)
        centers = (sub * cols[None, :]).sum(axis=1)[thin] / cnt[thin]
        ys = np.flatnonzero(thin).astype(np.float64)
        a, b = np.polyfit(ys, centers, 1)
        if np.median(np.abs(centers - (a * ys + b))) > 2.0:
            continue            # 直線に乗らない
        wl = float(np.median(cnt[thin]))
        c = a * np.arange(h) + b
        lo = np.round(c - wl / 2 - 1)[:, None]
        hi = np.round(c + wl / 2 + 1)[:, None]
        mask[y:y + h, x:x + w] |= ((cols[None, :] >= lo) & (cols[None, :] <= hi)).astype(np.uint8)
    return mask


def split_box(ink: np.ndarray, box: tuple[int, int, int, int],
              vert: np.ndarray | None = None) -> list[tuple[int, int, int, int]]:
    """検出領域を、広い空白のところで左右に分ける。各片は文字の外接矩形に詰める。

    検出器は隣り合う列をひとつながりにすることがある（'967.22-6857.70' など）。
    1文字ぶんの空きでは分けない。かすれて文字が1つ消えた場合に数値を割らないため。
    """
    x0, y0, x1, y1 = box
    sub = ink[y0:y1, x0:x1]
    rows = np.flatnonzero(sub.sum(axis=1) > 0)
    if rows.size == 0:
        return []
    # 文字の高さ: 行方向の黒画素分布の主要部分（上下の飛び点を除く）
    rs = sub.sum(axis=1).astype(np.float64)
    c = np.cumsum(rs) / rs.sum()
    top = int(np.searchsorted(c, 0.03))
    bot = int(np.searchsorted(c, 0.97)) + 1
    gh = max(4, bot - top)
    cols = sub[top:bot].sum(axis=0) > 0
    xs = np.flatnonzero(cols)
    if xs.size == 0:
        return []
    gap_min = SPLIT_GAP * gh
    # 縦罫線が領域を貫いている位置では、空白の幅によらず必ず分ける
    if vert is not None:
        vcols = vert[y0:y1, x0:x1].sum(axis=0) >= 0.7 * (y1 - y0)
        rule_before = np.concatenate([[0], np.cumsum(vcols)])
    else:
        rule_before = None
    pieces, start, prev = [], xs[0], xs[0]
    for x in xs[1:]:
        crossed = rule_before is not None and rule_before[x] - rule_before[prev] > 0
        if x - prev > gap_min or (crossed and x - prev > 1):
            pieces.append((start, prev + 1))
            start = x
        prev = x
    pieces.append((start, prev + 1))
    pad = int(round(PAD * gh))
    h, w = ink.shape
    out = []
    for a, b in pieces:
        if b - a < 2:
            continue
        out.append((int(max(0, x0 + a - pad)), int(max(0, y0 + top - pad)),
                    int(min(w, x0 + b + pad)), int(min(h, y0 + bot + pad))))
    return out


def split_tall(ink: np.ndarray, box: tuple[int, int, int, int], gh_ref: float) -> list[tuple[int, int, int, int]]:
    """縦に並んだ複数行が1つの領域になっているとき、行ごとに分ける。

    点番号のような1文字だけの列は、検出器が縦書きの1行とみなしてまとめてしまう。
    """
    x0, y0, x1, y1 = box
    sub = ink[y0:y1, x0:x1]
    ys = np.flatnonzero(sub.sum(axis=1) > 0)
    if ys.size == 0:
        return [box]
    gap_min = max(3.0, 0.2 * gh_ref)
    segs, start, prev = [], ys[0], ys[0]
    for yy in ys[1:]:
        if yy - prev > gap_min:
            segs.append((start, prev + 1))
            start = yy
        prev = yy
    segs.append((start, prev + 1))
    segs = [(a, b) for a, b in segs if b - a >= 0.4 * gh_ref]
    if len(segs) < 2:
        return [box]
    h, w = ink.shape
    out = []
    for a, b in segs:
        xs = np.flatnonzero(sub[a:b].sum(axis=0) > 0)
        pad = int(round(PAD * (b - a)))
        out.append((int(max(0, x0 + xs[0] - pad)), int(max(0, y0 + a - pad)),
                    int(min(w, x0 + xs[-1] + 1 + pad)), int(min(h, y0 + b + pad))))
    return out


def clean_page(gray: np.ndarray, dpi: float) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """罫線と手書きの縦線を消した画像を返す。戻り値は (消去後の画像, 黒画素マスク, 縦罫線マスク)。

    文字と線がつながると、領域の分割も認識も乱れる。
    """
    ink = (gray < 128).astype(np.uint8)
    vert, horiz = find_rules(ink, dpi)
    rules = cv2.dilate(vert | horiz, np.ones((3, 3), np.uint8))
    clean = gray.copy()
    clean[rules > 0] = 255
    ink[rules > 0] = 0
    strokes = find_slanted_strokes(ink, dpi)
    clean[strokes > 0] = 255
    ink[strokes > 0] = 0
    return clean, ink, vert


class OcrEngine:
    def __init__(self, det_path: str, rec_path: str, use_gpu: bool = True):
        self.det = Detector(det_path, use_gpu)
        self.rec = Recognizer(rec_path, use_gpu)

    def run(self, gray: np.ndarray, dpi: float) -> list[Token]:
        # 帳票の文字高さは約2.5mm。検出器に入れるときに DET_TEXT_HEIGHT 画素程度になる倍率にする
        text_h = dpi * 2.5 / 25.4
        scale = min(1.0, DET_TEXT_HEIGHT / text_h)
        clean, ink, vert = clean_page(gray, dpi)
        boxes = self.det.detect(clean, scale)
        pieces = []
        for x0, y0, x1, y1, sc in boxes:
            for pc in split_box(ink, (x0, y0, x1, y1), vert):
                pieces.append((pc, sc))
        # 文字高さの中央値より明らかに背の高い領域は、縦に並んだ複数行の可能性がある
        tokens = []
        if pieces:
            ghs = sorted((pc[3] - pc[1]) / (1 + 2 * PAD) for pc, _ in pieces)
            gh_ref = ghs[len(ghs) // 2]
            for pc, sc in pieces:
                gh = (pc[3] - pc[1]) / (1 + 2 * PAD)
                parts = split_tall(ink, pc, gh_ref) if gh > 1.8 * gh_ref else [pc]
                for px0, py0, px1, py1 in parts:
                    tokens.append(Token(px0, py0, px1, py1, det=sc))
        self.rec.recognize(clean, tokens)
        return [t for t in tokens if t.text or t.ascii]

    def reread(self, gray: np.ndarray, tokens: list[Token]) -> None:
        self.rec.recognize(gray, tokens)
