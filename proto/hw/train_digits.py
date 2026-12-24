"""手書き数字の認識器（1文字ずつ）の学習。MNIST を、帳票から切り出した数字に似せて崩してから学習する。
使い方: python train_digits.py <mnistのフォルダ> <出力.pt>"""
import sys, gzip, numpy as np, cv2, torch, torch.nn as nn, torch.nn.functional as F

def load(d, kind):
    with gzip.open(f"{d}/{kind}-images-idx3-ubyte.gz") as f: x = np.frombuffer(f.read(), np.uint8, offset=16).reshape(-1, 28, 28)
    with gzip.open(f"{d}/{kind}-labels-idx1-ubyte.gz") as f: y = np.frombuffer(f.read(), np.uint8, offset=8)
    return x, y

def norm28(m):
    """帳票側の切り出しと同じ置き方（20x20に収めて重心を中央へ）"""
    ys, xs = np.where(m > 0.3)
    if len(ys) < 6: return None
    c = m[ys.min():ys.max() + 1, xs.min():xs.max() + 1].astype(np.float32)
    h, w = c.shape; s = 20.0 / max(h, w)
    c = cv2.resize(c, (max(1, round(w * s)), max(1, round(h * s))), interpolation=cv2.INTER_AREA)
    M = cv2.moments(c)
    if M["m00"] <= 0: return None
    out = np.zeros((28, 28), np.float32)
    ox = int(round(14 - M["m10"] / M["m00"])); oy = int(round(14 - M["m01"] / M["m00"]))
    ox = max(0, min(28 - c.shape[1], ox)); oy = max(0, min(28 - c.shape[0], oy))
    out[oy:oy + c.shape[0], ox:ox + c.shape[1]] = c
    return out / max(out.max(), 1e-6)

def augment(img, rng):
    """大きく描き直してから、傾き・太さ・罫線を消した跡（細い欠け）・罫線の残りを加える"""
    big = cv2.resize(img.astype(np.float32) / 255, (56, 56), interpolation=cv2.INTER_CUBIC)
    big = cv2.copyMakeBorder(big, 12, 12, 12, 12, cv2.BORDER_CONSTANT, value=0)
    a = rng.uniform(-12, 12); sh = rng.uniform(-0.35, 0.25); sx = rng.uniform(0.75, 1.15); sy = rng.uniform(0.9, 1.1)
    M = cv2.getRotationMatrix2D((40, 40), a, 1.0); M[0, 1] += sh; M[0, 0] *= sx; M[1, 1] *= sy
    big = cv2.warpAffine(big, M, (80, 80), flags=cv2.INTER_LINEAR)
    b = (big > rng.uniform(0.35, 0.6)).astype(np.uint8)
    k = rng.integers(0, 4)
    if k == 1: b = cv2.erode(b, np.ones((2, 2), np.uint8))
    elif k == 2: b = cv2.erode(b, np.ones((3, 3), np.uint8))
    elif k == 3: b = cv2.dilate(b, np.ones((2, 2), np.uint8))
    if rng.random() < 0.5:      # 縦の罫線を消した跡
        x = rng.integers(14, 66); b[:, x:x + rng.integers(1, 4)] = 0
    if rng.random() < 0.3:      # 横の罫線を消した跡
        y = rng.integers(14, 66); b[y:y + rng.integers(1, 4), :] = 0
    if rng.random() < 0.15:     # 罫線の残り（短い縦線）
        x = rng.integers(10, 70); y = rng.integers(10, 60); b[y:y + rng.integers(5, 14), x:x + 2] = 1
    if rng.random() < 0.3:      # ごま塩
        n = rng.random((80, 80)); b[n > 0.995] = 1; b[n < 0.01] = 0
    return norm28(b.astype(np.float32))

def junk(rng):
    """数字でないもの（クラス10）: チェック印、斜めの線、罫線のかけら、横線"""
    b = np.zeros((80, 80), np.uint8); k = rng.integers(0, 5); t = int(rng.integers(2, 5))
    if k == 0:      # チェック印
        x = rng.integers(20, 35); y = rng.integers(35, 50)
        cv2.line(b, (int(x), int(y)), (int(x + rng.integers(5, 12)), int(y + rng.integers(8, 16))), 1, t)
        cv2.line(b, (int(x + 8), int(y + 12)), (int(x + rng.integers(20, 38)), int(y - rng.integers(15, 35))), 1, t)
    elif k == 1:    # 斜めの線
        cv2.line(b, (int(rng.integers(20, 35)), int(rng.integers(50, 65))), (int(rng.integers(40, 60)), int(rng.integers(12, 30))), 1, t)
    elif k == 2:    # 罫線のかけら（点々の縦線）
        x = int(rng.integers(30, 50))
        for y in range(int(rng.integers(8, 20)), int(rng.integers(55, 75)), 1):
            if rng.random() < 0.7: b[y, x:x + int(rng.integers(1, 3))] = 1
    elif k == 3:    # 横線
        cv2.line(b, (int(rng.integers(15, 30)), 40), (int(rng.integers(45, 65)), int(40 + rng.integers(-4, 5))), 1, t)
    else:           # かけらの集まり
        for _ in range(int(rng.integers(3, 9))):
            cv2.circle(b, (int(rng.integers(25, 55)), int(rng.integers(20, 60))), int(rng.integers(1, 4)), 1, -1)
    return norm28(b.astype(np.float32))

class Net(nn.Module):
    def __init__(self):
        super().__init__()
        self.c1 = nn.Conv2d(1, 32, 3, padding=1); self.c2 = nn.Conv2d(32, 64, 3, padding=1); self.c3 = nn.Conv2d(64, 96, 3, padding=1)
        self.f1 = nn.Linear(96 * 3 * 3, 128); self.f2 = nn.Linear(128, 11); self.dp = nn.Dropout(0.3)
    def forward(self, x):
        x = F.max_pool2d(F.relu(self.c1(x)), 2); x = F.max_pool2d(F.relu(self.c2(x)), 2); x = F.max_pool2d(F.relu(self.c3(x)), 2)
        return self.f2(self.dp(F.relu(self.f1(x.flatten(1)))))

if __name__ == "__main__":
    d, out = sys.argv[1], sys.argv[2]
    rng = np.random.default_rng(1)
    xtr, ytr = load(d, "train"); xte, yte = load(d, "t10k")
    def build(x, y, copies):
        X = []; Y = []
        for c in range(copies):
            for i in range(len(x)):
                t = augment(x[i], rng)
                if t is not None: X.append(t); Y.append(y[i])
            for i in range(len(x) // 8):
                t = junk(rng)
                if t is not None: X.append(t); Y.append(10)
        return torch.tensor(np.array(X)).unsqueeze(1), torch.tensor(np.array(Y), dtype=torch.long)
    Xtr, Ytr = build(xtr, ytr, 3); Xte, Yte = build(xte, yte, 1)
    print("train", Xtr.shape, "test", Xte.shape, flush=True)
    torch.manual_seed(1); net = Net(); opt = torch.optim.Adam(net.parameters(), 1e-3)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, 3e-3, total_steps=6 * (len(Xtr) // 256 + 1))
    for ep in range(6):
        net.train(); perm = torch.randperm(len(Xtr))
        for i in range(0, len(Xtr), 256):
            idx = perm[i:i + 256]; loss = F.cross_entropy(net(Xtr[idx]), Ytr[idx])
            opt.zero_grad(); loss.backward(); opt.step(); sched.step()
        net.eval()
        with torch.no_grad(): acc = sum((net(Xte[i:i + 2000]).argmax(1) == Yte[i:i + 2000]).sum().item() for i in range(0, len(Xte), 2000)) / len(Xte)
        print("epoch", ep + 1, "test acc", round(acc, 4), flush=True)
    torch.save(net.state_dict(), out)
