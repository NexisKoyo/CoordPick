"""数値列の専用認識器（小型のCTCモデル）を学習してONNXに書き出す。

    python tools/train_num.py <学習データのディレクトリ> <出力ONNX> [エポック数] [字形バンクの合成割合]

実行にはPyTorchが要る（試作本体の依存には入れていない）:
    uv run --no-project --python 3.12 --with torch --with numpy --with opencv-python-headless --with onnx ^
        --default-index https://download.pytorch.org/whl/cu128 python tools/train_num.py ...

モデルは畳み込みだけで、前後の文字から推測する層（LSTMや注意機構）を持たない。
座標値には文脈がないので、かすれた桁を「もっともらしい数字」で埋めさせないためである（設計書 6.2）。
"""
from __future__ import annotations

import json
import os
import random
import sys

import cv2
import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

CHARS = "0123456789.-"
HEIGHT = 32
STRIDE = 4          # 横方向の縮小率（入力4画素が出力1コマ）


def load_image(path: str) -> np.ndarray:
    img = cv2.imdecode(np.fromfile(path, np.uint8), cv2.IMREAD_GRAYSCALE)
    return img


def prep(img: np.ndarray) -> np.ndarray:
    """高さをそろえ、インクを1・地を0にする。sokuryo/numrec.py の前処理と同じにしておくこと。"""
    h, w = img.shape
    nw = max(HEIGHT // 2, int(round(w * HEIGHT / h)))
    img = cv2.resize(img, (nw, HEIGHT), interpolation=cv2.INTER_AREA)
    return (255.0 - img.astype(np.float32)) / 255.0


def augment(img: np.ndarray, rng: random.Random) -> np.ndarray:
    """原稿の劣化を模擬する。入力・出力とも 0-255 の濃淡画像（地が白）。"""
    h, w = img.shape
    # 伸縮・傾き・ずれ
    sx, sy = rng.uniform(0.9, 1.1), rng.uniform(0.9, 1.1)
    sh = rng.uniform(-0.12, 0.12)
    ang = rng.uniform(-1.5, 1.5) * np.pi / 180
    m = np.array([[sx * np.cos(ang), sh - np.sin(ang), 0], [np.sin(ang), sy * np.cos(ang), 0]], np.float32)
    nw, nh = int(w * sx + abs(sh) * h + 4), int(h * sy + 4)
    m[0, 2] = (nw - (m[0, 0] * w + m[0, 1] * h)) / 2 + rng.uniform(-2, 2)
    m[1, 2] = (nh - (m[1, 0] * w + m[1, 1] * h)) / 2 + rng.uniform(-2, 2)
    img = cv2.warpAffine(img, m, (nw, nh), flags=cv2.INTER_LINEAR, borderValue=255)
    # 線の太り・やせ
    r = rng.random()
    if r < 0.25:
        img = cv2.erode(img, np.ones((2, 2), np.uint8))       # 白地なので erode で線が太る
    elif r < 0.5:
        img = cv2.dilate(img, np.ones((2, 2), np.uint8))
    # かすれ: インクの画素をまばらに消す。まとまって消える場合も入れる
    npr = np.random.default_rng(rng.getrandbits(32))
    if rng.random() < 0.6:
        drop = npr.random(img.shape) < rng.uniform(0.02, 0.25)
        img = np.where(drop, 255, img).astype(np.uint8)
    if rng.random() < 0.3:
        for _ in range(rng.randint(1, 3)):
            cx, cy = rng.randrange(img.shape[1]), rng.randrange(img.shape[0])
            cv2.circle(img, (cx, cy), rng.randint(2, 5), 255, -1)
    # 地の汚れ（点と横線）
    if rng.random() < 0.4:
        spk = npr.random(img.shape) < rng.uniform(0.001, 0.01)
        img = np.where(spk, 0, img).astype(np.uint8)
    if rng.random() < 0.15:
        y = rng.randrange(img.shape[0])
        x0 = rng.randrange(img.shape[1])
        img[y, x0:x0 + rng.randint(5, 40)] = 0
    if rng.random() < 0.3:
        img = cv2.GaussianBlur(img, (3, 3), rng.uniform(0.3, 0.9))
    return img


class Net(nn.Module):
    def __init__(self, n_out: int):
        super().__init__()

        def block(i, o, pool):
            return nn.Sequential(nn.Conv2d(i, o, 3, padding=1, bias=False), nn.BatchNorm2d(o), nn.ReLU(inplace=True),
                                 nn.Conv2d(o, o, 3, padding=1, bias=False), nn.BatchNorm2d(o), nn.ReLU(inplace=True),
                                 nn.MaxPool2d(pool))
        self.features = nn.Sequential(
            block(1, 32, (2, 2)),      # 高さ16
            block(32, 64, (2, 2)),     # 高さ8、幅1/4
            block(64, 128, (2, 1)),    # 高さ4
            block(128, 160, (2, 1)),   # 高さ2
            nn.Conv2d(160, 192, (2, 3), padding=(0, 1), bias=False), nn.BatchNorm2d(192), nn.ReLU(inplace=True),
        )
        self.head = nn.Sequential(nn.Conv1d(192, 192, 3, padding=1), nn.ReLU(inplace=True), nn.Dropout(0.2),
                                  nn.Conv1d(192, n_out, 1))

    def forward(self, x):                       # x: (N, 1, 32, W)
        f = self.features(x).squeeze(2)         # (N, C, W/4)
        return self.head(f).permute(0, 2, 1)    # (N, W/4, クラス数)。0番がCTCの空白


def collate(items):
    """items: [(画像(H,W) float32, ラベルの番号列)]"""
    maxw = max(im.shape[1] for im, _ in items)
    maxw = (maxw + STRIDE - 1) // STRIDE * STRIDE
    x = np.zeros((len(items), 1, HEIGHT, maxw), np.float32)
    for k, (im, _) in enumerate(items):
        x[k, 0, :, :im.shape[1]] = im
    lens = [max(1, im.shape[1] // STRIDE) for im, _ in items]
    return torch.from_numpy(x), [t for _, t in items], lens


def decode(logits: torch.Tensor, lens: list[int]) -> list[str]:
    idx = logits.argmax(-1).cpu().numpy()
    out = []
    for row, n in zip(idx, lens):
        s, prev = [], 0
        for i in row[:n]:
            if i != 0 and i != prev:
                s.append(CHARS[i - 1])
            prev = i
        out.append("".join(s))
    return out


def cut_glyphs(model, samples, dev) -> dict:
    """学習済みモデルの出力位置から、セル画像を1文字ずつに切り分ける（字形バンク、設計書 6.3）。

    読みがラベルと一致したセルだけを使う。文字の境目は、隣り合う文字の出力位置の中間にする。
    """
    bank: dict[str, list[np.ndarray]] = {c: [] for c in CHARS}
    model.eval()
    with torch.no_grad():
        for img, label in samples:
            im = prep(img)
            x, _, lens = collate([(im, None)])
            idx = model(x.to(dev))[0].argmax(-1).cpu().numpy()[:lens[0]]
            pos, chars, prev = [], [], 0
            for t, i in enumerate(idx):
                if i != 0 and i != prev:
                    pos.append([t, t])
                    chars.append(CHARS[i - 1])
                elif i != 0:
                    pos[-1][1] = t
                prev = i
            if "".join(chars) != label or len(chars) < 2:
                continue
            centers = [(a + b + 1) / 2 * STRIDE for a, b in pos]
            cuts = [0.0] + [(centers[k] + centers[k + 1]) / 2 for k in range(len(centers) - 1)] + [float(im.shape[1])]
            for k, ch in enumerate(chars):
                a, b = int(round(cuts[k])), int(round(cuts[k + 1]))
                # 両端の文字は余白を詰める
                if k == 0:
                    a = max(0, int(centers[0] - (cuts[1] - centers[0])))
                if k == len(chars) - 1:
                    b = min(im.shape[1], int(centers[-1] + (centers[-1] - cuts[-2])))
                if b - a >= 4:
                    bank[ch].append(im[:, a:b].copy())
    return bank


def compose(bank: dict, rng: random.Random) -> tuple[np.ndarray, str]:
    """字形バンクの文字を並べて、新しい数値列の画像を作る。点番号のような整数も作る。"""
    r = rng.random()
    if r < 0.35:
        s = "".join(rng.choice("0123456789") for _ in range(rng.randint(3, 5)))          # 点番号の形
    else:
        ip = str(rng.randint(0, 9999)) if rng.random() < 0.8 else str(rng.randint(10000, 999999))
        fr = "".join(rng.choice("0123456789") for _ in range(rng.choice((2, 2, 2, 5, 3))))
        s = ("-" if rng.random() < 0.45 else "") + ip + "." + fr
    parts = [rng.choice(bank[c]) for c in s if bank[c]]
    if len(parts) != len(s):
        return compose(bank, rng)
    pad = np.zeros((HEIGHT, rng.randint(4, 8)), np.float32)
    im = np.concatenate([pad] + parts + [pad], axis=1)
    return im, s


def main() -> None:
    data, out = sys.argv[1], sys.argv[2]
    epochs = int(sys.argv[3]) if len(sys.argv) > 3 else 60
    mix = float(sys.argv[4]) if len(sys.argv) > 4 else 0.0
    bank_from = sys.argv[5] if len(sys.argv) > 5 else None
    torch.manual_seed(0)
    rng = random.Random(0)
    dev = "cuda" if torch.cuda.is_available() else "cpu"
    rows = [json.loads(x) for x in open(os.path.join(data, "labels.jsonl"), encoding="utf-8")]
    for r in rows:
        r["img"] = load_image(os.path.join(data, "img", r["id"] + ".png"))
    train = [r for r in rows if r["split"] == "train" and all(c in CHARS for c in r["label"])]
    test = [r for r in rows if r["split"] == "test"]
    enc = {c: i + 1 for i, c in enumerate(CHARS)}
    print(f"学習 {len(train)} セル / 評価 {len(test)} セル / {dev}")

    model = Net(len(CHARS) + 1).to(dev)
    bank = None
    if mix > 0 and bank_from:
        prev = Net(len(CHARS) + 1).to(dev)
        prev.load_state_dict(torch.load(bank_from, map_location=dev))
        bank = cut_glyphs(prev, [(r["img"], r["label"]) for r in train], dev)
        print("字形バンク:", {c: len(v) for c, v in bank.items()})

    bs = 64
    steps = epochs * (len(train) // bs + 1)
    opt = torch.optim.AdamW(model.parameters(), lr=2e-3, weight_decay=1e-4)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=3e-3, total_steps=steps)
    ctc = nn.CTCLoss(blank=0, zero_infinity=True)
    step = 0
    for ep in range(epochs):
        model.train()
        order = list(range(len(train)))
        rng.shuffle(order)
        tot = 0.0
        for s in range(0, len(order), bs):
            items = []
            for k in order[s:s + bs]:
                if bank is not None and rng.random() < mix:
                    im, label = compose(bank, rng)
                    g = augment((255 - im * 255).astype(np.uint8), rng)
                    items.append((prep(g), [enc[c] for c in label]))
                else:
                    r = train[k]
                    items.append((prep(augment(r["img"], rng)), [enc[c] for c in r["label"]]))
            x, tg, lens = collate(items)
            logits = model(x.to(dev))
            lp = F.log_softmax(logits, -1).permute(1, 0, 2)
            loss = ctc(lp, torch.tensor([c for t in tg for c in t]), torch.tensor(lens), torch.tensor([len(t) for t in tg]))
            opt.zero_grad()
            loss.backward()
            nn.utils.clip_grad_norm_(model.parameters(), 5.0)
            opt.step()
            if step < steps - 1:
                sched.step()
            step += 1
            tot += loss.item()
        if (ep + 1) % 10 == 0 or ep == epochs - 1:
            print(f"epoch {ep + 1}: loss {tot / (len(order) // bs + 1):.4f}", flush=True)

    # 評価（取り分けたページ）
    model.eval()
    ok = 0
    miss = []
    with torch.no_grad():
        for s in range(0, len(test), 64):
            chunk = test[s:s + 64]
            x, _, lens = collate([(prep(r["img"]), None) for r in chunk])
            for r, pred in zip(chunk, decode(model(x.to(dev)), lens)):
                r["pred"] = pred
                if pred == r["label"]:
                    ok += 1
                else:
                    miss.append(f"  {r['id']}: 読み={pred} 正解={r['label']} 既製OCR={r['ocr']}")
    print(f"評価セルの完全一致: {ok}/{len(test)} = {100 * ok / max(1, len(test)):.2f}%")
    print("\n".join(miss[:40]))

    torch.save(model.state_dict(), os.path.splitext(out)[0] + ".pt")
    model.cpu()
    dummy = torch.zeros(1, 1, HEIGHT, 160)
    torch.onnx.export(model, dummy, out, input_names=["x"], output_names=["logits"], opset_version=17, dynamo=False,
                      dynamic_axes={"x": {0: "n", 3: "w"}, "logits": {0: "n", 1: "t"}})
    import onnx
    m = onnx.load(out)
    for k, v in (("character", CHARS), ("height", str(HEIGHT)), ("stride", str(STRIDE))):
        p = m.metadata_props.add()
        p.key, p.value = k, v
    onnx.save(m, out)
    print("書き出し:", out, f"{os.path.getsize(out) / 1e6:.2f} MB")


if __name__ == "__main__":
    main()
