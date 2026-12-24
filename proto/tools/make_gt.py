"""段階0: ラインプリンタ帳票（座標面積計算書）の正解データを検算で作る。

    python tools/make_gt.py <blocksディレクトリ> <出力ディレクトリ> <ページ指定>

帳票の検算式:
    DX_i   = X_(i-1) - X_(i+1)        （巡回）
    AREA_i = DX_i * Y_i / 2           （小数5桁まで正確に一致する）
    S_i    = 点iから点i+1までの距離    （小数2桁）
最終行は始点の繰り返し（閉合行）。

OCRの読みを出発点に、各セルの1文字を入れ替えた候補の中から、成り立つ検算式が最も多くなる
組み合わせを探す。すべての検算式が成り立ったセルを「検算で確定」とし、
残ったセルは人が画像を見て決める（review.json に出力する）。
"""
from __future__ import annotations

import json
import os
import re
import sys
from decimal import Decimal

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from sokuryo.points import normalize_number, normalize_label, is_null_name  # noqa: E402
from sokuryo.cache import parse_pages  # noqa: E402

S_TOL = Decimal("0.011")
RE_S = re.compile(r"^\s*(\d+\s?[.,]\s?\d\d)")


def variants(s: str | None, frac: int) -> list[str]:
    """読みと、その1文字を別の数字に替えた候補（符号の有無も含む）。"""
    if not s:
        return []
    out = [s]
    for i, ch in enumerate(s):
        if ch.isdigit():
            for d in "0123456789":
                if d != ch:
                    out.append(s[:i] + d + s[i + 1:])
    out.append(s[1:] if s.startswith("-") else "-" + s)
    # 小数桁数が帳票の桁数と違う読みは候補にしない
    return [v for v in dict.fromkeys(out) if len(v.split(".")[-1]) == frac]


class Table:
    def __init__(self, block: dict):
        roles = block["roles"]
        self.c = {r: roles.index(r) for r in ("NO", "NAME", "X", "Y")}
        cy = self.c["Y"]
        rows = block["rows"]
        self.block = block
        self.nrows = len(rows)
        # 閉合行: 最終行にDXがない
        self.closing = self.nrows >= 3 and not rows[-1][cy + 1].strip()
        self.n = self.nrows - 1 if self.closing else self.nrows
        self.val = {}     # (列名, 行) -> 現在の値（文字列）
        self.cand = {}
        self.ocr = {}
        for r in range(self.nrows):
            cells = rows[r]
            last = " ".join(cells[cy + 3:]) if len(cells) > cy + 3 else ""
            m = RE_S.match(last)
            raw = {
                "X": normalize_number(cells[self.c["X"]]), "Y": normalize_number(cells[cy]),
                "DX": normalize_number(cells[cy + 1]) if len(cells) > cy + 1 else None,
                "A": normalize_number(cells[cy + 2]) if len(cells) > cy + 2 else None,
                "S": normalize_number(m.group(1)) if m else None,
            }
            for k, frac in (("X", 2), ("Y", 2), ("DX", 2), ("A", 5), ("S", 2)):
                if r >= self.n and k in ("DX", "A", "S"):
                    continue
                self.ocr[(k, r)] = raw[k]
                cs = variants(raw[k], frac)
                self.cand[(k, r)] = cs
                self.val[(k, r)] = cs[0] if cs else None

    def d(self, k: str, r: int) -> Decimal | None:
        v = self.val.get((k, r))
        return Decimal(v) if v is not None else None

    # 検算式。成り立てば True、判定できなければ None
    def c_area(self, i: int):
        dx, y, a = self.d("DX", i), self.d("Y", i), self.d("A", i)
        if None in (dx, y, a):
            return None
        return dx * y / 2 == a

    def c_dx(self, i: int):
        dx, xp, xn = self.d("DX", i), self.d("X", (i - 1) % self.n), self.d("X", (i + 1) % self.n)
        if None in (dx, xp, xn):
            return None
        return xp - xn == dx

    def c_s(self, i: int):
        j = (i + 1) % self.n
        s = self.d("S", i)
        v = [self.d("X", i), self.d("Y", i), self.d("X", j), self.d("Y", j)]
        if s is None or None in v:
            return None
        dist = ((v[2] - v[0]) ** 2 + (v[3] - v[1]) ** 2).sqrt()
        return abs(dist - s) <= S_TOL

    def c_close(self, k: str):
        if not self.closing:
            return None
        a, b = self.val.get((k, 0)), self.val.get((k, self.n))
        if a is None or b is None:
            return None
        return a == b

    def constraints_of(self, k: str, r: int) -> list:
        n = self.n
        if r >= n:   # 閉合行
            return [lambda: self.c_close(k)]
        cs = []
        if k == "X":
            cs += [lambda: self.c_dx((r - 1) % n), lambda: self.c_dx((r + 1) % n),
                   lambda: self.c_s(r), lambda: self.c_s((r - 1) % n)]
            if r == 0:
                cs.append(lambda: self.c_close("X"))
        elif k == "Y":
            cs += [lambda: self.c_area(r), lambda: self.c_s(r), lambda: self.c_s((r - 1) % n)]
            if r == 0:
                cs.append(lambda: self.c_close("Y"))
        elif k == "DX":
            cs += [lambda: self.c_area(r), lambda: self.c_dx(r)]
        elif k == "A":
            cs += [lambda: self.c_area(r)]
        elif k == "S":
            cs += [lambda: self.c_s(r)]
        return cs

    def score(self, k: str, r: int) -> tuple[int, int]:
        res = [c() for c in self.constraints_of(k, r)]
        return (sum(1 for x in res if x is True), -sum(1 for x in res if x is False))

    def solve(self) -> None:
        # まず面積の式から Y を逆算する（Y = 2*AREA/DX が小数2桁で割り切れるとき）
        for i in range(self.n):
            dx, a = self.d("DX", i), self.d("A", i)
            if dx and a is not None:
                y = a * 2 / dx
                if y == y.quantize(Decimal("0.01")):
                    ys = str(y.quantize(Decimal("0.01")))
                    if ys not in self.cand[("Y", i)]:
                        self.cand[("Y", i)].append(ys)
        for _ in range(6):
            changed = False
            for key, cs in self.cand.items():
                if len(cs) < 2:
                    continue
                keep = self.val[key]
                best, best_score = keep, self.score(*key)
                for v in cs:
                    self.val[key] = v
                    sc = self.score(*key)
                    if sc > best_score:
                        best, best_score = v, sc
                self.val[key] = best
                changed |= best != keep
            if not changed:
                break

    def status(self, k: str, r: int) -> str:
        """checksum: 関係する検算式がすべて成り立つ / review: 人の確認が必要"""
        if self.val.get((k, r)) is None:
            return "review"
        res = [c() for c in self.constraints_of(k, r)]
        ok = sum(1 for x in res if x is True)
        ng = sum(1 for x in res if x is not True)
        need = 2 if k == "X" and r < self.n else 1     # 閉合行は始点との一致だけで確定する
        return "checksum" if ng == 0 and ok >= need else "review"


def main() -> None:
    blocks_dir, out_dir, spec = sys.argv[1], sys.argv[2], sys.argv[3]
    os.makedirs(out_dir, exist_ok=True)
    # 点番号・点名は検算できないので、同じ座標が他のページに出ているときの読みと突き合わせる
    votes_no, votes_name = {}, {}
    pa = os.path.join(os.path.dirname(blocks_dir.rstrip("\\/")), "points_all.json")
    if os.path.exists(pa):
        with open(pa, encoding="utf-8") as f:
            for q in json.load(f):
                if q["x"] and q["y"] and not q["closing"]:
                    key = (q["x"], q["y"])
                    votes_no.setdefault(key, []).append(q["no"])
                    nm = "" if is_null_name(q["name_raw"], ["KOUTEN"]) else q["name_raw"]
                    votes_name.setdefault(key, []).append("KOUTEN" if q["name_raw"] and not nm else nm)
    review = []
    stats = {"cells": 0, "checksum": 0, "review": 0, "changed": 0}
    for p in parse_pages(spec, 9999):
        path = os.path.join(blocks_dir, f"p{p + 1:04d}.json")
        with open(path, encoding="utf-8") as f:
            page = json.load(f)
        out_blocks = []
        for bi, b in enumerate(page["blocks"], 1):
            if not all(r in b["roles"] for r in ("NO", "NAME", "X", "Y")):
                continue
            t = Table(b)
            t.solve()
            rows = []
            for r in range(t.nrows):
                row = {"no": normalize_label(b["rows"][r][t.c["NO"]]),
                       "name": normalize_label(b["rows"][r][t.c["NAME"]]),
                       "closing": t.closing and r == t.nrows - 1, "status": {}}
                for k in ("X", "Y", "DX", "A", "S"):
                    if (k, r) not in t.val:
                        continue
                    row[k.lower()] = t.val[(k, r)]
                    st = t.status(k, r)
                    row["status"][k.lower()] = st
                    if k in ("X", "Y"):
                        stats["cells"] += 1
                        stats[st] += 1
                        if t.val[(k, r)] != t.ocr[(k, r)]:
                            stats["changed"] += 1
                        if st == "review":
                            col = t.c[k]
                            review.append({"page": p + 1, "block": bi, "row": r + 1, "field": k,
                                           "ocr": t.ocr[(k, r)], "value": t.val[(k, r)],
                                           "box": b["cell_boxes"][r][col]})
                # 点番号・点名: 他のページの同じ座標の点と読みが一致すれば確定
                if "x" in row and "y" in row:
                    key = (row["x"], row["y"])
                    nm = row["name"]
                    if nm and is_null_name(nm, ["KOUTEN"]):
                        nm = row["name"] = "KOUTEN"
                    for fld, val, votes in (("no", row["no"], votes_no), ("name", nm, votes_name)):
                        v = votes.get(key, [])
                        agree = sum(1 for x in v if x == val)
                        # このページ自身の1票を除いて、他に2票以上あり、すべて一致
                        st = "cross-page" if agree >= 3 and agree == len(v) else "review"
                        row["status"][fld] = st
                        stats[fld + "_" + st] = stats.get(fld + "_" + st, 0) + 1
                        if st == "review":
                            col = t.c["NO" if fld == "no" else "NAME"]
                            bx = b["cell_boxes"][r][col]
                            if bx is None:   # 空欄: X列の左側の同じ高さを切り出す
                                xb = b["cell_boxes"][r][t.c["X"]]
                                cc = b["columns"][col]
                                bx = [cc["x0"], xb[1], cc["x1"], xb[3]] if xb else None
                            review.append({"page": p + 1, "block": bi, "row": r + 1, "field": fld,
                                           "ocr": val, "value": val, "box": bx,
                                           "votes": sorted(set(v))})
                rows.append(row)
            out_blocks.append({"block": bi, "box": b["box"], "rows": rows})
        with open(os.path.join(out_dir, f"p{p + 1:04d}.json"), "w", encoding="utf-8") as f:
            json.dump({"pdf": page["pdf"], "page": p + 1, "blocks": out_blocks}, f, ensure_ascii=False, indent=1)
    with open(os.path.join(out_dir, "review.json"), "w", encoding="utf-8") as f:
        json.dump(review, f, ensure_ascii=False, indent=1)
    print(json.dumps(stats))
    for rv in review:
        print(f"review p{rv['page']} r{rv['row']} {rv['field']}: ocr={rv['ocr']} value={rv['value']} {rv.get('votes', '')}")


if __name__ == "__main__":
    main()
