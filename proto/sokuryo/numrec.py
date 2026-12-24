"""数値列の専用認識器（設計書 6.2 の「専用・行単位」）。

tools/train_num.py で学習した小型のCTCモデルをONNX Runtimeで実行する。
帳票の様式ごとに1つのモデルを持ち、プロファイルの `recognizer` で指定された表の数値列に使う。
"""
from __future__ import annotations

import cv2
import numpy as np

from .ocr import Token, make_session

BATCH = 64


class NumRecognizer:
    def __init__(self, model_path: str, use_gpu: bool = True):
        self.sess = make_session(model_path, use_gpu)
        meta = self.sess.get_modelmeta().custom_metadata_map
        self.chars = meta["character"]
        self.height = int(meta["height"])
        self.stride = int(meta["stride"])
        self.inp = self.sess.get_inputs()[0].name

    def _prep(self, crop: np.ndarray) -> np.ndarray:
        """tools/train_num.py の prep と同じ処理。"""
        h, w = crop.shape
        nw = max(self.height // 2, int(round(w * self.height / h)))
        img = cv2.resize(crop, (nw, self.height), interpolation=cv2.INTER_AREA)
        return (255.0 - img.astype(np.float32)) / 255.0

    def recognize(self, gray: np.ndarray, tokens: list[Token]) -> None:
        """tokens の num / num_conf を埋める。num_conf は各文字の確率の最小値。"""
        order = sorted(range(len(tokens)), key=lambda i: (tokens[i].x1 - tokens[i].x0) / max(1, tokens[i].y1 - tokens[i].y0))
        for s in range(0, len(order), BATCH):
            ids = order[s:s + BATCH]
            imgs = [self._prep(gray[tokens[i].y0:tokens[i].y1, tokens[i].x0:tokens[i].x1]) for i in ids]
            maxw = max(im.shape[1] for im in imgs)
            maxw = (maxw + self.stride - 1) // self.stride * self.stride
            x = np.zeros((len(ids), 1, self.height, maxw), np.float32)
            for k, im in enumerate(imgs):
                x[k, 0, :, :im.shape[1]] = im
            logits = self.sess.run(None, {self.inp: x})[0]
            e = np.exp(logits - logits.max(axis=2, keepdims=True))
            prob = e / e.sum(axis=2, keepdims=True)
            for k, i in enumerate(ids):
                n = max(1, imgs[k].shape[1] // self.stride)
                p = prob[k, :n]
                idx = p.argmax(axis=1)
                chars, confs, prev = [], [], 0
                for t, j in enumerate(idx):
                    if j != 0 and j != prev:
                        chars.append(self.chars[j - 1])
                        confs.append(float(p[t, j]))
                    elif j != 0 and confs:
                        confs[-1] = max(confs[-1], float(p[t, j]))
                    prev = j
                tokens[i].num = "".join(chars)
                tokens[i].num_conf = round(min(confs), 4) if confs else 0.0


def looks_numeric(s: str) -> bool:
    """専用認識器にかける領域か。既製OCRの読みの半分以上が数字のもの。"""
    t = s.replace(" ", "")
    return 0 < len(t) <= 16 and sum(ch.isdigit() for ch in t) * 2 >= len(t)
