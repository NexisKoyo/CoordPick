"""C++版と試作の出力フォルダを突き合わせる。

    python tools/compare_out.py <試作の出力> <C++の出力> [<試作のprofiles.json> <C++のprofiles.json>]

比べるもの: blocks/pNNNN.json、points_all.json、duplicates.json、points.csv、report.txt、プロファイル。
小数（充填率、確信度）は 0.011 までの差を許す。それ以外は完全一致を求める。
"""
from __future__ import annotations

import glob
import json
import os
import sys


def diff(a, b, path="") -> list[str]:
    """違いのある場所の一覧。"""
    if isinstance(a, float) or isinstance(b, float):
        if isinstance(a, (int, float)) and isinstance(b, (int, float)) and abs(a - b) <= 0.011:
            return []
        return [f"{path}: {a!r} / {b!r}"]
    if type(a) is not type(b):
        return [f"{path}: {a!r} / {b!r}"]
    if isinstance(a, dict):
        out = []
        for k in sorted(set(a) | set(b)):
            if k in ("excluded", "confirmed", "manual", "corrections") and k not in a:
                continue        # C++版にだけある項目（人の修正）
            if k not in a or k not in b:
                out.append(f"{path}.{k}: 片方にしかない")
            else:
                out += diff(a[k], b[k], f"{path}.{k}")
        return out
    if isinstance(a, list):
        if len(a) != len(b):
            return [f"{path}: 長さ {len(a)} / {len(b)}"]
        out = []
        for i, (x, y) in enumerate(zip(a, b)):
            out += diff(x, y, f"{path}[{i}]")
        return out
    return [] if a == b else [f"{path}: {a!r} / {b!r}"]


def load(p):
    with open(p, encoding="utf-8-sig") as f:
        return json.load(f)


def main() -> None:
    ref, new = sys.argv[1], sys.argv[2]
    total = 0
    files = sorted(glob.glob(os.path.join(ref, "blocks", "p*.json")))
    nblocks = nbad = 0
    for f in files:
        g = os.path.join(new, "blocks", os.path.basename(f))
        if not os.path.exists(g):
            print("C++側にない:", os.path.basename(f))
            nbad += 1
            continue
        a, b = load(f), load(g)
        nblocks += len(a["blocks"])
        d = diff(a, b)
        if d:
            nbad += 1
            print(os.path.basename(f), len(d), "か所:", " | ".join(d[:4]))
    print(f"blocks: {len(files)}ページ {nblocks}ブロック  違いのあるページ {nbad}")
    total += nbad
    for name in ("points_all.json", "duplicates.json"):
        a, b = load(os.path.join(ref, name)), load(os.path.join(new, name))
        d = diff(a, b)
        size = len(a) if isinstance(a, list) else sum(len(v) for v in a.values())
        print(f"{name}: {size}件  違い {len(d)}")
        for line in d[:8]:
            print("   ", line)
        total += len(d)
    for name in ("points.csv", "report.txt"):
        with open(os.path.join(ref, name), "rb") as f:
            a = f.read().replace(b"\r\n", b"\n").split(b"\n")
        with open(os.path.join(new, name), "rb") as f:
            b = f.read().replace(b"\r\n", b"\n").split(b"\n")
        bad = [i for i in range(max(len(a), len(b))) if i >= len(a) or i >= len(b) or a[i] != b[i]]
        print(f"{name}: {len(a)}行  違い {len(bad)}")
        for i in bad[:6]:
            print("   ", i + 1, (a[i].decode("utf-8", "replace") if i < len(a) else None), "/",
                  (b[i].decode("utf-8", "replace") if i < len(b) else None))
        total += len(bad)
    if len(sys.argv) >= 5:
        d = diff(load(sys.argv[3]), load(sys.argv[4]))
        print(f"profiles: 違い {len(d)}")
        for line in d[:8]:
            print("   ", line)
        total += len(d)
    print("結果:", "完全一致" if total == 0 else f"違い {total} 件")


if __name__ == "__main__":
    main()
