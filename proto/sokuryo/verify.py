"""検算による検証と訂正（設計書 6.5）、同一点の照合（6.6）。

座標表には、座標から計算した列（座標差、倍面積、辺長など）が付いていることが多い。
どの列がどの式かは帳票ごとに違うので、式の候補を実データに当てはめて、
多くの行で成り立つものをその列の式として採用する。

採用した式を使って、
  - 式が成り立つ値を「検算済」とする
  - 成り立たないときは、1文字違いの候補や式から逆算した値の中から、式が成り立つものを探す
  - 見つからない、または1つに決まらないときは「検算不一致」として人の確認に回す
"""
from __future__ import annotations

import re
from collections import Counter
from dataclasses import dataclass, field
from decimal import Decimal, InvalidOperation

from .blocks import Block
from .points import normalize_number

RE_LEADING = re.compile(r"^\s*([+\-=~]?\d+(?:\s?[.,]\s?\d+)+)")

VERIFIED = "verified"        # 検算済: 厳密な式が成り立つ
CORRECTED = "corrected"      # 検算で訂正: OCRの読みを直したら式が成り立った
CONSISTENT = "consistent"    # 辺長など、許容差つきの式とだけ合う
CONFLICT = "conflict"        # 検算不一致
UNCHECKED = "unchecked"      # 検算できる列がない
MATCHED = "matched"          # この表では検算できないが、他の表で検算済の同じ点と座標が一致する

STATUS_LABEL = {VERIFIED: "検算済", CORRECTED: "検算で訂正", CONSISTENT: "辺長と整合",
                CONFLICT: "検算不一致", UNCHECKED: "検算なし", MATCHED: "他の表の検算済の値と一致"}


def dec(s: str | None) -> Decimal | None:
    if s is None:
        return None
    try:
        return Decimal(s)
    except InvalidOperation:
        return None


def fmt(v: Decimal, frac: int) -> str:
    return str(v.quantize(Decimal(1).scaleb(-frac)))


def variants(s: str | None, frac: int, edits: bool) -> list[str]:
    """読みと、その1文字を替えた候補。edits が真なら1文字の脱落・挿入も候補にする。"""
    if not s:
        return []
    out = [s]
    for i, ch in enumerate(s):
        if ch.isdigit():
            for d in "0123456789":
                if d != ch:
                    out.append(s[:i] + d + s[i + 1:])
    out.append(s[1:] if s.startswith("-") else "-" + s)
    if edits:
        body = s.lstrip("-")
        sign = s[:len(s) - len(body)]
        for i, ch in enumerate(body):
            if ch.isdigit():
                out.append(sign + body[:i] + body[i + 1:])        # 余分な1文字（線を数字と読んだ）
        for i in range(len(body) + 1):
            for d in "0123456789":
                out.append(sign + body[:i] + d + body[i:])        # 落とした1文字
    res = []
    for v in dict.fromkeys(out):
        m = re.match(r"^-?(\d+)\.(\d+)$", v)
        if m and len(m.group(2)) == frac and (len(m.group(1)) == 1 or m.group(1)[0] != "0"):
            res.append(v)
    return res


@dataclass
class Formula:
    """検算列の式。kind ごとに意味が違う。

    diff: 列 = sign * (V[i+a] - V[i+b])
    prod: 列 = sign * V[i] * (W[i-1] - W[i+1]) / div      （V, W は X, Y のどちらか）
    dist: 列 = 点 i+a と点 i+b の距離
    """
    kind: str
    v: str = ""
    w: str = ""
    sign: int = 1
    a: int = 0
    b: int = 0
    div: int = 1

    def name(self) -> str:
        sg = "" if self.sign > 0 else "-"

        def ix(o: int) -> str:
            return "i" if o == 0 else f"i{o:+d}"
        if self.kind == "diff":
            return f"{sg}({self.v}[{ix(self.a)}]-{self.v}[{ix(self.b)}])"
        if self.kind == "prod":
            return f"{sg}{self.v}[i]*({self.w}[i-1]-{self.w}[i+1])" + (f"/{self.div}" if self.div != 1 else "")
        return f"dist({ix(self.a)},{ix(self.b)})"

    def offsets(self) -> list[tuple[str, int]]:
        """この式が行 i で使う (列名, 行のずれ)。"""
        if self.kind == "diff":
            return [(self.v, self.a), (self.v, self.b)]
        if self.kind == "prod":
            return [(self.v, 0), (self.w, -1), (self.w, 1)]
        return [("X", self.a), ("Y", self.a), ("X", self.b), ("Y", self.b)]


def formula_library() -> list[Formula]:
    lib = []
    for v in "XY":
        for a, b in ((-1, 1), (1, 0), (0, -1)):
            for s in (1, -1):
                lib.append(Formula("diff", v=v, sign=s, a=a, b=b))
    for v, w in (("X", "Y"), ("Y", "X")):
        for s in (1, -1):
            for div in (1, 2):
                lib.append(Formula("prod", v=v, w=w, sign=s, div=div))
    lib.append(Formula("dist", a=0, b=1))
    lib.append(Formula("dist", a=-1, b=0))
    return lib


@dataclass
class Check:
    cells: list                 # 関係するセルのキー
    fn: object                  # 成り立てば True、成り立たなければ False、判定できなければ None
    exact: bool                 # 厳密な等式か（辺長は許容差つきなので False）
    aux: tuple | None = None    # 検算列のセル
    close: bool = False         # 閉合行と始点の一致


@dataclass
class Result:
    x: list = field(default_factory=list)          # 行ごとの値（訂正後）。読めなければ None
    y: list = field(default_factory=list)
    x_status: list = field(default_factory=list)
    y_status: list = field(default_factory=list)
    closing: bool = False                          # 最終行が始点の繰り返し
    formulas: dict = field(default_factory=dict)   # 列番号 -> 式の名前
    offsets: dict = field(default_factory=dict)    # X列からの列のずれ -> 式の名前
    cyclic: bool = False


class Table:
    """1つの座標ブロックの検算。"""

    def __init__(self, block: Block, roles: list[str], prefer: dict | None = None):
        self.block = block
        self.prefer = prefer or {}     # X列からの列のずれ -> 式の名前
        self.cx, self.cy = roles.index("X"), roles.index("Y")
        self.nrows = len(block.rows)
        self.frac = {"X": max(0, block.columns[self.cx].frac), "Y": max(0, block.columns[self.cy].frac)}
        self.ocr: dict = {}
        self.val: dict = {}
        self.cand: dict = {}
        self.alt: dict = {}
        for k, c in (("X", self.cx), ("Y", self.cy)):
            for r in range(self.nrows):
                v = normalize_number(block.cell_text(r, c))
                self.ocr[(k, r)] = v
                cs = variants(v, self.frac[k], edits=True)
                alt = block.cell_alt(r, c)
                alt = normalize_number(alt) if alt else None
                self.alt[(k, r)] = alt
                if alt is not None and alt not in cs and len(alt.split(".")[1]) == self.frac[k]:
                    cs.append(alt)          # もう一方の認識器の読みも候補にする
                self.cand[(k, r)] = cs
                # 小数桁数が列と合わない読みは、そのままでは使わない
                self.val[(k, r)] = v if (v is not None and v in cs) else None
        # 検算列の候補: X・Y以外で、先頭が小数として読めるセルが半分以上ある列
        self.aux_cols: list[int] = []
        self.aux_frac: dict[int, int] = {}
        for c in range(len(block.columns)):
            if c in (self.cx, self.cy):
                continue
            vals = [self._aux_read(r, c) for r in range(self.nrows)]
            got = [v for v in vals if v is not None]
            if len(got) < max(2, 0.5 * (self.nrows - 1)):
                continue
            fr = Counter(len(v.split(".")[1]) for v in got).most_common(1)[0][0]
            self.aux_cols.append(c)
            self.aux_frac[c] = fr
            for r, v in enumerate(vals):
                ok = v is not None and len(v.split(".")[1]) == fr
                self.ocr[(c, r)] = v if ok else None
                self.val[(c, r)] = v if ok else None
                self.cand[(c, r)] = variants(v, fr, edits=False) if ok else []
        # 閉合行: 最終行だけ検算列がすべて空で、座標が始点と同じ（1文字の読み違いまでは許す）。
        # 検算列が空でも始点と違う座標なら、次のページへ続く表の最終行（次の点の先出し）である
        self.closing = (self.nrows >= 3 and bool(self.aux_cols)
                        and all(not block.cell_text(self.nrows - 1, c) for c in self.aux_cols)
                        and all(self._same_or_near(k) for k in "XY"))
        self.n = self.nrows - 1 if self.closing else self.nrows
        self.cyclic = True
        self.formulas: dict[int, Formula] = {}
        self.checks: list[Check] = []
        self.by_cell: dict = {}

    def _same_or_near(self, k: str) -> bool:
        a, b = self.ocr[(k, 0)], self.ocr[(k, self.nrows - 1)]
        if a is None or b is None:
            return False
        return a == b or b in self.cand[(k, 0)] or a in self.cand[(k, self.nrows - 1)]

    def _aux_at(self, r: int, c: int, nf: int) -> str | None:
        """検算列のセルを、小数 nf 桁の数として読む。

        かすれた原稿では、隣の列（倍面積と辺長など）が1つの領域に連結することがある
        （'-153424.04290127.18 119 1 18' など）。式から決まる桁数で先頭を切り出す。
        """
        v = self._aux_read(r, c)
        if v is not None and len(v.split(".")[1]) == nf:
            return v
        t = self.block.cell_text(r, c).replace(" ", "").replace(",", ".")
        if t[:1] in "=~":
            t = "-" + t[1:]
        m = re.match(r"^-?\d+\.\d{%d}" % nf, t) if nf > 0 else None
        return m.group(0) if m else v

    def natural_frac(self, f: Formula, c: int) -> int:
        """式から決まる小数桁数。辺長は決まらないので列の桁数を使う。"""
        if f.kind == "diff":
            return self.frac[f.v]
        if f.kind == "prod":
            return self.frac[f.v] + self.frac[f.w] + (1 if f.div == 2 else 0)
        return self.aux_frac[c]

    def _aux_read(self, r: int, c: int) -> str | None:
        m = RE_LEADING.match(self.block.cell_text(r, c))
        return normalize_number(m.group(1)) if m else None

    def d(self, k, r: int) -> Decimal | None:
        return dec(self.val.get((k, r)))

    # ---- 式の評価 ----
    def _row(self, i: int, off: int) -> int | None:
        j = i + off
        if 0 <= j < self.n:
            return j
        return j % self.n if self.cyclic else None

    def compute(self, f: Formula, i: int) -> Decimal | None:
        """式の値を X・Y から計算する。必要な値が欠けていれば None。"""
        def g(k: str, off: int) -> Decimal | None:
            j = self._row(i, off)
            return None if j is None else self.d(k, j)
        if f.kind == "diff":
            p, q = g(f.v, f.a), g(f.v, f.b)
            return None if p is None or q is None else f.sign * (p - q)
        if f.kind == "prod":
            v, p, q = g(f.v, 0), g(f.w, -1), g(f.w, 1)
            return None if None in (v, p, q) else f.sign * v * (p - q) / f.div
        vals = [g("X", f.a), g("Y", f.a), g("X", f.b), g("Y", f.b)]
        if None in vals:
            return None
        return ((vals[2] - vals[0]) ** 2 + (vals[3] - vals[1]) ** 2).sqrt()

    def holds(self, f: Formula, c: int, i: int, probe: bool = False) -> bool | None:
        # probe: 式を選んでいる途中。式から決まる桁数でセルを読み直して確かめる
        aux = dec(self._aux_at(i, c, self.natural_frac(f, c))) if probe else self.d(c, i)
        v = self.compute(f, i)
        if aux is None or v is None:
            return None
        ulp = Decimal(1).scaleb(aux.as_tuple().exponent)
        if f.kind == "dist":
            return abs(v - aux) <= ulp * Decimal("1.1")
        if v == v.quantize(ulp):
            return v == aux
        return abs(v - aux) <= ulp          # 表示桁で丸められている列

    def is_exact(self, f: Formula, c: int) -> bool:
        if f.kind == "dist":
            return False
        full = self.frac[f.v] + (self.frac[f.w] + (1 if f.div == 2 else 0) if f.kind == "prod" else 0)
        return self.aux_frac[c] >= full

    # ---- 式の選択 ----
    def choose_formulas(self) -> None:
        lib = formula_library()
        best: dict[int, tuple[int, Formula]] = {}
        wrap_hit = False
        for c in self.aux_cols:
            for f in lib:
                hits = inner = 0
                for i in range(self.n):
                    if self.holds(f, c, i, probe=True):
                        hits += 1
                        wraps = any(not (0 <= i + o < self.n) for _, o in f.offsets())
                        inner += 0 if wraps else 1
                if hits > best.get(c, (0, None))[0]:
                    best[c] = (hits, f, inner)
        # 同じ様式の他の表で使われていた式は、かすれた表でも1行成り立てば採用する
        for c in self.aux_cols:
            want = self.prefer.get(c - self.cx)
            for f in lib:
                if f.name() != want:
                    continue
                hits = inner = 0
                for i in range(self.n):
                    if self.holds(f, c, i, probe=True):
                        hits += 1
                        inner += 0 if any(not (0 <= i + o < self.n) for _, o in f.offsets()) else 1
                need = max(2, int(0.4 * self.n + 0.999))
                if hits >= 1 and best.get(c, (0, None, 0))[0] < need:
                    best[c] = (need + hits, f, need + inner)
        for c, (hits, f, inner) in best.items():
            if hits >= max(2, int(0.4 * self.n + 0.999)):
                self.formulas[c] = f
                wrap_hit |= hits > inner
        # 採用した式の桁数でセルを読み直す（連結した領域から先頭の数を切り出す）
        for c, f in self.formulas.items():
            nf = self.natural_frac(f, c)
            vals = [self._aux_at(r, c, nf) for r in range(self.nrows)]
            got = [v for v in vals if v is not None]
            if not got:
                continue
            fr = Counter(len(v.split(".")[1]) for v in got).most_common(1)[0][0]
            self.aux_frac[c] = fr
            for r, v in enumerate(vals):
                ok = v is not None and len(v.split(".")[1]) == fr
                self.ocr[(c, r)] = self.val[(c, r)] = v if ok else None
                self.cand[(c, r)] = variants(v, fr, edits=False) if ok else []
        # 端の行で巡回させた式が1つも成り立たなければ、閉じた図形の表ではない
        self.cyclic = wrap_hit
        for c, f in self.formulas.items():
            ex = self.is_exact(f, c)
            for i in range(self.n):
                cells = [(c, i)]
                skip = False
                for k, o in f.offsets():
                    j = self._row(i, o)
                    if j is None:
                        skip = True
                        break
                    cells.append((k, j))
                if not skip:
                    self.checks.append(Check(cells, (lambda f=f, c=c, i=i: self.holds(f, c, i)), ex, (c, i)))
        if self.closing:
            for k in "XY":
                self.checks.append(Check([(k, 0), (k, self.n)], (lambda k=k: self._close(k)), True, close=True))
        for ch in self.checks:
            for key in ch.cells:
                self.by_cell.setdefault(key, []).append(ch)

    def _close(self, k: str) -> bool | None:
        a, b = self.val.get((k, 0)), self.val.get((k, self.n))
        return None if a is None or b is None else a == b

    # ---- 逆算による候補 ----
    def derive(self) -> None:
        """式を X・Y について解いた値を候補に加える（2文字以上の誤りや読めなかった値のため）。"""
        for c, f in self.formulas.items():
            for i in range(self.n):
                aux = self.d(c, i)
                if aux is None:
                    continue
                rows = {(k, o): self._row(i, o) for k, o in f.offsets()}
                if None in rows.values():
                    continue
                if f.kind == "diff":
                    p, q = self.d(f.v, rows[(f.v, f.a)]), self.d(f.v, rows[(f.v, f.b)])
                    if q is not None:
                        self._add(f.v, rows[(f.v, f.a)], aux * f.sign + q)
                    if p is not None:
                        self._add(f.v, rows[(f.v, f.b)], p - aux * f.sign)
                elif f.kind == "prod":
                    v = self.d(f.v, i)
                    p, q = self.d(f.w, rows[(f.w, -1)]), self.d(f.w, rows[(f.w, 1)])
                    if p is not None and q is not None and p != q:
                        self._add(f.v, i, aux * f.div * f.sign / (p - q))
                    if v:
                        dw = aux * f.div * f.sign / v
                        if q is not None:
                            self._add(f.w, rows[(f.w, -1)], dw + q)
                        if p is not None:
                            self._add(f.w, rows[(f.w, 1)], p - dw)

    def _add(self, k: str, r: int, v: Decimal) -> None:
        q = Decimal(1).scaleb(-self.frac[k])
        if v != v.quantize(q):
            return
        s = fmt(v, self.frac[k])
        if s not in self.cand[(k, r)]:
            self.cand[(k, r)].append(s)

    # ---- 探索 ----
    def results(self, key) -> list:
        return [ch.fn() for ch in self.by_cell.get(key, [])]

    def solve(self) -> None:
        """式が成り立たないセルを、候補の中から直す。

        受け入れるのは、いま成り立っている式を1つも壊さず、成り立つ式を増やす候補だけにする。
        「成り立つ式が増える」だけで受け入れると、誤りのあるセルの隣のセルを書き換えてしまう
        （4点の表では X[0] と X[2] が同じ式にしか現れないので、どちらを直しても座標差の式は合う。
        正しい方のセルを書き換えると、それまで合っていた辺長の式が壊れるので区別できる）。
        """
        if not self.checks:
            return
        for _ in range(6):
            self.derive()
            changed = False
            for key, cs in self.cand.items():
                if not cs or key not in self.by_cell:
                    continue
                keep = self.val[key]
                base = self.results(key) if keep is not None else [None] * len(self.by_cell[key])
                if keep is not None and not any(x is False for x in base):
                    continue
                t0 = sum(1 for x in base if x is True)
                best, best_t = keep, t0
                for v in cs:
                    if v == keep:
                        continue
                    self.val[key] = v
                    res = self.results(key)
                    if any(b is True and x is not True for b, x in zip(base, res)):
                        continue
                    t = sum(1 for x in res if x is True)
                    if t > best_t:
                        best, best_t = v, t
                self.val[key] = best
                changed |= best != keep
            if not changed:
                break
        # OCRの読みを変えた X・Y は、検算済の条件を満たし、かつ候補が1つに決まるときだけ採用する
        for key in list(self.val):
            if key[0] not in ("X", "Y") or self.val[key] == self.ocr[key]:
                continue
            if self._support(key) and self._unique(key) and self._modest(key) and not self._sign_outlier(key):
                continue
            self.val[key] = self.ocr[key] if self.ocr[key] in self.cand[key] else None

    def _sign_outlier(self, key) -> bool:
        """符号だけが他の行と食い違っているか。

        倍面積の式は、座標と検算列の両方で符号を読み落とすと成り立ってしまうので、符号の検証にならない。
        符号を反転すれば同じ列の他の値の範囲に入り、そのままでは外れる値を、符号の誤りの疑いとする。
        """
        k, r = key
        v = self.d(k, r)
        others = [self.d(k, i) for i in range(self.nrows) if i != r]
        others = [o for o in others if o is not None]
        if v is None or len(others) < 2 or v == 0:
            return False
        # 符号を読み落とした行が複数あっても範囲が広がらないよう、多数派の符号の値だけで範囲を決める
        neg = [o for o in others if o < 0]
        pos = [o for o in others if o >= 0]
        if len(neg) >= 0.7 * len(others) and len(neg) >= 2:
            others = neg
        elif len(pos) >= 0.7 * len(others) and len(pos) >= 2:
            others = pos
        lo, hi = min(others), max(others)
        m = max((hi - lo) / 5, Decimal(1))
        return not (lo - m <= v <= hi + m) and (lo - m <= -v <= hi + m)

    def _modest(self, key) -> bool:
        """読めていた値を大きく書き換えない。

        式から逆算した値は、読めなかったセルの穴埋めと、2文字までの読み違いの訂正にだけ使う。
        読みとまったく違う値になるときは、表の構造の取り違えを疑って人の確認に回す。
        """
        o, v = self.ocr[key], self.val[key]
        if v == self.alt.get(key):
            return True             # もう一方の認識器がそう読んでいる
        if o is None:
            return sum(1 for x in self.results(key) if x is True) >= 2
        if abs(len(o) - len(v)) > 1:
            return False
        if len(o) != len(v):
            return v in variants(o, self.frac[key[0]], edits=True)
        return sum(1 for a, b in zip(o, v) if a != b) <= 2

    def _support(self, key, use_close: bool = True) -> bool:
        """このセルの値を裏付ける式があるか。

        数えるのは、検算列をOCRの読みのまま使った厳密な式だけにする。
        検算列を読み替えて合わせた式は数えない。符号を落とした読みが隣り合うと、検算列の符号を
        読み替えるだけで式が合ってしまうためである（実測で起きた）。辺長の式も、符号の誤りや
        末尾の桁の誤りを見逃すので数えない。
        閉合行と始点の一致は、相手のセルが他の式で裏付けられているときだけ数える
        （同じ読み誤りをした2つのセルが互いを保証しないように）。
        """
        for ch in self.by_cell.get(key, []):
            if ch.fn() is not True:
                continue
            if ch.close:
                other = ch.cells[1] if ch.cells[0] == key else ch.cells[0]
                if use_close and self._support(other, use_close=False):
                    return True
                continue
            if ch.exact and (ch.aux is None or self.val[ch.aux] == self.ocr[ch.aux]):
                return True
        return False

    def _unique(self, key) -> bool:
        """同じだけ式が成り立つ候補が他にないか。"""
        keep = self.val[key]
        target = sum(1 for x in self.results(key) if x is True)
        n = 0
        for v in self.cand[key]:
            self.val[key] = v
            if sum(1 for x in self.results(key) if x is True) >= target:
                n += 1
        self.val[key] = keep
        return n == 1

    def status(self, key) -> str:
        chs = self.by_cell.get(key, [])
        if self.val.get(key) is None:
            return CONFLICT if chs else UNCHECKED
        if not chs and self._sign_outlier(key):
            return CONFLICT
        res = [ch.fn() for ch in chs]
        if not any(x is not None for x in res):
            return UNCHECKED
        if self._sign_outlier(key):
            return CONFLICT
        if self._support(key):
            return CORRECTED if self.val[key] != self.ocr[key] else VERIFIED
        if any(x is False for x in res):
            return CONFLICT
        return CONSISTENT

    def trusted_cells(self) -> list[tuple[int, int, str]]:
        """検算で値が確かめられたセルを (行, 列, 値) で返す。専用認識器の学習データに使う（設計書 6.3）。

        X・Y は検算済または訂正済のもの。検算列は、厳密な式が成り立ったもの。
        辺長の列は、許容差の中で末尾の桁を読み違えても式が成り立つので、
        計算値を丸めた結果と一致するものだけにする。
        """
        out = []
        for k, c in (("X", self.cx), ("Y", self.cy)):
            for r in range(self.nrows):
                if self.status((k, r)) in (VERIFIED, CORRECTED):
                    out.append((r, c, self.val[(k, r)]))
        for ch in self.checks:
            if ch.aux is None or ch.fn() is not True:
                continue
            c, i = ch.aux
            v = self.val[ch.aux]
            f = self.formulas[c]
            if f.kind == "dist":
                if v != self.ocr[ch.aux] or fmt(self.compute(f, i), self.aux_frac[c]) != v:
                    continue
            elif not ch.exact:
                continue
            # 式に出てくる X・Y がすべて裏付けられていること
            if all(self._support(key) for key in ch.cells if key[0] in ("X", "Y")):
                out.append((i, c, v))
        return out

    def result(self) -> Result:
        res = Result(closing=self.closing, cyclic=self.cyclic,
                     formulas={c: f.name() for c, f in self.formulas.items()},
                     offsets={c - self.cx: f.name() for c, f in self.formulas.items()})
        for r in range(self.nrows):
            res.x.append(self.val[("X", r)])
            res.y.append(self.val[("Y", r)])
            res.x_status.append(self.status(("X", r)))
            res.y_status.append(self.status(("Y", r)))
        return res


def solve_block(block: Block, roles: list[str], prefer: dict | None = None) -> Table | None:
    if "X" not in roles or "Y" not in roles or len(block.rows) < 3:
        return None
    t = Table(block, roles, prefer)
    t.choose_formulas()
    t.solve()
    return t


def verify_block(block: Block, roles: list[str], prefer: dict | None = None) -> Result | None:
    t = solve_block(block, roles, prefer)
    return t.result() if t else None


# ---------- 同一点の照合 ----------

def _near(a: str, b: str) -> bool:
    """1文字の読み違いで説明できるほど近い文字列か。"""
    if len(a) != len(b) or a == b:
        return False
    return sum(1 for p, q in zip(a, b) if p != q) == 1


def cross_check(points: list) -> dict:
    """同じ点が複数の場所に出ているときの食い違いを調べる。

    - 同じ点名なのに座標が違う: 多数派と違う読みに警告を付ける。
      検算済の値は検算していない値より信用する。
    - 同じ座標なのに点名・点番号が1文字だけ違う: 該当する行すべてに警告を付ける。
    値は書き換えない。戻り値は件数の集計。
    """
    pts = [p for p in points if p.ok() and not p.closing]
    stat = {"coord_outlier": 0, "label_split": 0, "agree": 0, "matched": 0}
    strong = (VERIFIED, CORRECTED)

    by_name: dict[str, list] = {}
    for p in pts:
        by_name.setdefault(p.name, []).append(p)
    # 検算列のない表の点でも、同じ点名の点が他の表で検算済で、座標が数値として等しければ確かめられたとみなす
    # （座標一覧は小数3桁、面積計算書は2桁、のように桁数が違っても比べられる）
    for name, g in by_name.items():
        proven = {p.key_xy() for p in g if p.x_status in strong and p.y_status in strong}
        for p in g:
            if p.key_xy() in proven:
                for attr in ("x_status", "y_status"):
                    if getattr(p, attr) in (UNCHECKED, CONSISTENT):
                        setattr(p, attr, MATCHED)
                        stat["matched"] += 1
    for name, g in by_name.items():
        if len(g) < 2:
            continue
        votes: Counter = Counter()
        for p in g:
            w = 3 if p.x_status in strong and p.y_status in strong else 1
            votes[(p.x, p.y)] += w
        if len(votes) == 1:
            for p in g:
                p.match = "agree"
            stat["agree"] += len(g)
            continue
        (top, n1), (_, n2) = votes.most_common(2)
        if n1 == n2:
            continue                    # 多数派が決まらない。重複チェックの報告に任せる
        for p in g:
            if (p.x, p.y) == top:
                p.match = "agree"
            elif _near(p.x, top[0]) and p.y == top[1] or _near(p.y, top[1]) and p.x == top[0]:
                # 1文字違いだけを読み誤りの疑いとする。まったく違う座標は、同名の別の点かもしれない
                p.match = "coord_outlier"
                p.warnings.append(f"同じ点名の他の箇所では X={top[0]} Y={top[1]}（読み誤りの疑い）")
                stat["coord_outlier"] += 1

    # 点名・点番号は検算できず、同じ読み誤りが繰り返されることもある（実測で、3か所のうち2か所が
    # 同じ誤りだった）。多数決で正解を決めず、読みが割れている箇所をすべて知らせる。
    by_xy: dict[tuple, list] = {}
    for p in pts:
        by_xy.setdefault((p.x, p.y), []).append(p)
    for xy, g in by_xy.items():
        if len(g) < 2:
            continue
        for fld, what in (("no", "点番号"), ("name_raw", "点名")):
            # 空欄扱いの点名（KOUTEN とその読み違い）は比べない
            votes = Counter(getattr(p, fld) for p in g if getattr(p, fld) and (fld == "no" or p.name == p.name_raw))
            near = {v for v in votes for u in votes if _near(u, v)}
            if not near:
                continue
            summary = "、".join(f"{v}（{n}か所）" for v, n in votes.most_common() if v in near)
            for p in g:
                if getattr(p, fld) in near and (fld == "no" or p.name == p.name_raw):
                    p.match = "label_split"
                    p.warnings.append(f"同じ座標の点で{what}の読みが割れている: {summary}")
                    stat["label_split"] += 1
    return stat
