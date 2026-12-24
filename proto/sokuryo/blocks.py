"""座標ブロック抽出（数値整列方式）。

OCRで得た文字列領域の並び方から、座標表の塊を見つけて行・列に分解する。
入力はトークンの一覧だけで、画像は使わない。
"""
from __future__ import annotations

import re
from dataclasses import dataclass, field
from statistics import median

from .ocr import Token

MIN_ROWS = 3            # ブロックとみなす最小の行数
MIN_DECIMAL_COLS = 2    # 小数の列がこの数以上あること
ROW_GAP = 2.6           # 行間がふつうの行間のこの倍率を超えたらブロックを切る
COL_GAP_MIN = 0.6       # 列の区切りとみなす空白の最小幅（文字高さに対する倍率）
COL_FILL = 0.5          # 列として認める充填率（その列に値がある行の割合）の目安
SPLIT_GAP_COLS = 10.0   # 列の間がこの倍率（文字高さ比）以上空いていたら、別の表か無関係な文字
HEADER_SEARCH = 4.0     # 見出しを探す範囲（行間に対する倍率）

# 小数らしい文字列: 符号、数字、区切り、数字。かすれで符号が '=' や '~' に化けることがある
RE_DECIMAL = re.compile(r"^[+\-=~]?\d{1,3}(?:[.,]?\d{3})*[.,]\d{1,8}$|^[+\-=~]?\d+[.,]\d{1,8}$")
RE_INTEGER = re.compile(r"^[+\-]?\d+$")


@dataclass
class Line:
    y: float
    tokens: list[Token]


@dataclass
class Column:
    x0: int
    x1: int
    kind: str = ""          # decimal / integer / text
    frac: int = -1          # 小数の桁数（最頻値）
    header: str = ""
    fill: float = 0.0


@dataclass
class Block:
    x0: int
    y0: int
    x1: int
    y1: int
    columns: list[Column] = field(default_factory=list)
    rows: list[list[list[Token]]] = field(default_factory=list)   # rows[r][c] はそのセルのトークン列
    row_y: list[float] = field(default_factory=list)
    header_tokens: list[Token] = field(default_factory=list)
    footer: list[str] = field(default_factory=list)
    num_cols: set = field(default_factory=set)    # 専用認識器の読みを使う列

    def cell_text(self, r: int, c: int, restricted: bool = True) -> str:
        toks = self.rows[r][c]
        if c in self.num_cols and restricted:
            return " ".join((t.num or t.ascii) for t in toks).strip()
        return " ".join((t.ascii if restricted else t.text) for t in toks).strip()

    def cell_alt(self, r: int, c: int) -> str | None:
        """もう一方の認識器（汎用）の読み。専用認識器を使っていないセルでは None。"""
        toks = self.rows[r][c]
        if c not in self.num_cols or not any(t.num for t in toks):
            return None
        return " ".join(t.ascii for t in toks).strip()

    def use_recognizer(self, roles: list[str]) -> None:
        """数値の列（点番号、X、Y、小数の検算列）に専用認識器の読みを使う。"""
        self.num_cols = {c for c, role in enumerate(roles)
                         if role in ("NO", "X", "Y") or (role == "IGNORE" and self.columns[c].kind == "decimal")}


def is_decimal(s: str) -> bool:
    return bool(RE_DECIMAL.match(s.replace(" ", "")))


def frac_digits(s: str) -> int:
    s = s.replace(" ", "")
    m = max(s.rfind("."), s.rfind(","))
    return len(s) - m - 1 if m >= 0 else 0


def token_height(tokens: list[Token]) -> float:
    return median([t.y1 - t.y0 for t in tokens]) if tokens else 0.0


def make_lines(tokens: list[Token]) -> list[Line]:
    """トークンを縦位置でまとめて行にする。"""
    if not tokens:
        return []
    h = token_height(tokens)
    toks = sorted(tokens, key=lambda t: (t.y0 + t.y1) / 2)
    lines: list[Line] = []
    for t in toks:
        cy = (t.y0 + t.y1) / 2
        if lines and abs(cy - lines[-1].y) < 0.45 * h:
            ln = lines[-1]
            ln.tokens.append(t)
            ln.y = sum((u.y0 + u.y1) / 2 for u in ln.tokens) / len(ln.tokens)
        else:
            lines.append(Line(cy, [t]))
    for ln in lines:
        ln.tokens.sort(key=lambda t: t.x0)
    return lines


def _n_decimal(tokens: list[Token]) -> int:
    return sum(1 for t in tokens if is_decimal(t.ascii))


def _find_columns(rows: list[list[Token]], h: float) -> list[Column]:
    """すべての行で空いている縦の帯を列の区切りとして、列の範囲を求める。"""
    xs0 = min(t.x0 for r in rows for t in r)
    xs1 = max(t.x1 for r in rows for t in r)
    width = xs1 - xs0 + 1
    cover = [0] * width
    for r in rows:
        for t in r:
            for x in range(t.x0 - xs0, t.x1 - xs0):
                cover[x] += 1
    # 少数の行だけがはみ出している帯は空きとみなす（結合したトークンや見出しの影響を抑える）
    limit = 1 if len(rows) < 4 else max(2, int(0.15 * len(rows) + 0.999))
    cols, start, x = [], None, 0
    gap_min = COL_GAP_MIN * h
    run_empty = 0
    for x in range(width):
        occupied = cover[x] >= limit
        if occupied:
            if start is None:
                start = x
            run_empty = 0
        else:
            run_empty += 1
            if start is not None and run_empty >= gap_min:
                cols.append(Column(xs0 + start, xs0 + x - run_empty + 1))
                start = None
    if start is not None:
        cols.append(Column(xs0 + start, xs0 + width - run_empty))
    return cols


def _assign(rows: list[list[Token]], cols: list[Column]) -> list[list[list[Token]]]:
    grid = []
    for r in rows:
        cells: list[list[Token]] = [[] for _ in cols]
        for t in r:
            best, best_ov = -1, 0
            for ci, c in enumerate(cols):
                ov = min(t.x1, c.x1) - max(t.x0, c.x0)
                if ov > best_ov:
                    best, best_ov = ci, ov
            if best >= 0:
                cells[best].append(t)
        grid.append(cells)
    return grid


def _type_columns(block: Block) -> None:
    n = len(block.rows)
    for ci, col in enumerate(block.columns):
        texts = [block.cell_text(r, ci) for r in range(n)]
        filled = [s for s in texts if s]
        col.fill = len(filled) / n if n else 0.0
        if not filled:
            col.kind = "text"
            continue
        dec = [s for s in filled if is_decimal(s)]
        integer = [s for s in filled if RE_INTEGER.match(s.replace(" ", ""))]
        if len(dec) >= 0.6 * len(filled):
            col.kind = "decimal"
            fr = [frac_digits(s) for s in dec]
            col.frac = max(set(fr), key=fr.count)
        elif len(integer) >= 0.6 * len(filled):
            col.kind = "integer"
        else:
            col.kind = "text"


def _split_x(b: Block, h: float) -> float | None:
    """左右に並んだ2つの表がつながっている場合、分ける位置のX座標を返す。

    広い空白の両側にそれぞれ小数の列が2本以上あるときだけ分ける。
    点名が空欄で点番号とXの間が広く空いているだけの場合は、左側に小数列がないので分けない。
    """
    cols = b.columns

    def is_dec(c: Column) -> bool:
        return c.kind == "decimal" and c.fill >= 0.25

    for i in range(len(cols) - 1):
        gap = cols[i + 1].x0 - cols[i].x1
        if gap < SPLIT_GAP_COLS * h:
            continue
        left = sum(1 for c in cols[:i + 1] if is_dec(c))
        right = sum(1 for c in cols[i + 1:] if is_dec(c))
        if left >= MIN_DECIMAL_COLS and right >= MIN_DECIMAL_COLS:
            return (cols[i].x1 + cols[i + 1].x0) / 2
    return None


def _build(g: list[tuple[float, list[Token]]], h: float) -> Block | None:
    """データ行のまとまりからブロックを作る。

    端の列のうち、表の本体から遠く離れていて中身の少ないもの（図面内の文字など）は取り除く。
    """
    rows = [s for _, s in g]
    cols = _find_columns(rows, h)
    b = Block(0, 0, 0, 0, columns=cols, rows=_assign(rows, cols), row_y=[y for y, _ in g])
    _type_columns(b)
    # 端の列の除去
    changed = True
    while changed and len(b.columns) > 2:
        changed = False
        for end, nb in ((len(b.columns) - 1, len(b.columns) - 2), (0, 1)):
            c, n = b.columns[end], b.columns[nb]
            gap = c.x0 - n.x1 if end else n.x0 - c.x1
            if gap >= SPLIT_GAP_COLS * h and c.fill < COL_FILL:
                b.columns.pop(end)
                for r in b.rows:
                    r.pop(end)
                changed = True
                break
    cells = [t for r in b.rows for c in r for t in c]
    if not cells:
        return None
    b.x0, b.x1 = min(c.x0 for c in b.columns), max(c.x1 for c in b.columns)
    b.y0, b.y1 = min(t.y0 for t in cells), max(t.y1 for t in cells)
    return b


def _header_has_xy(b: Block) -> bool:
    from .profile import guess_role
    roles = {guess_role(c.header) for c in b.columns if c.header}
    return "X" in roles and "Y" in roles


def find_blocks(tokens: list[Token], h: float | None = None, depth: int = 0) -> list[Block]:
    lines = make_lines(tokens)
    if not lines:
        return []
    if h is None:
        h = token_height(tokens)

    # 1. 小数が2個以上ある行を「データ行」とする
    data: list[tuple[float, list[Token]]] = []
    for ln in lines:
        if _n_decimal(ln.tokens) >= MIN_DECIMAL_COLS:
            data.append((ln.y, ln.tokens))

    # 2. 横方向に重なり、縦に連続するデータ行をまとめる
    groups: list[list[tuple[float, list[Token]]]] = []
    for y, seg in sorted(data, key=lambda d: d[0]):
        dec = [t for t in seg if is_decimal(t.ascii)]
        sx0, sx1 = dec[0].x0, dec[-1].x1
        placed = False
        for g in groups:
            gy = g[-1][0]
            gd = [t for _, s in g for t in s if is_decimal(t.ascii)]
            gx0, gx1 = min(t.x0 for t in gd), max(t.x1 for t in gd)
            if len(g) >= 2:
                pitch = median([g[i + 1][0] - g[i][0] for i in range(len(g) - 1)])
            else:
                pitch = 2.2 * h
            overlap = min(sx1, gx1) - max(sx0, gx0)
            # 間に文字だけの行（別の表の見出しなど）が挟まっていたら、別のブロックとする
            between = any(
                gy + 0.5 * h < ln.y < y - 0.5 * h
                and sum(1 for t in ln.tokens if t.x1 > gx0 and t.x0 < gx1) >= 2
                for ln in lines)
            if (not between and 0 < y - gy <= ROW_GAP * max(pitch, 1.2 * h)
                    and overlap > 0.5 * min(sx1 - sx0, gx1 - gx0)):
                g.append((y, seg))
                placed = True
                break
        if not placed:
            groups.append([(y, seg)])

    blocks: list[Block] = []
    for g in groups:
        b = _build(g, h)
        if b is None:
            continue
        sx = _split_x(b, h) if depth < 3 else None
        if sx is not None:
            # 左右に並んだ表: 周辺（見出し・合計行を含む範囲）のトークンを左右に分けてやり直す
            ya, yb = b.y0 - HEADER_SEARCH * 3 * h, b.y1 + 12 * h
            near = [t for t in tokens if ya <= (t.y0 + t.y1) / 2 <= yb]
            blocks += find_blocks([t for t in near if (t.x0 + t.x1) / 2 < sx], h, depth + 1)
            blocks += find_blocks([t for t in near if (t.x0 + t.x1) / 2 >= sx], h, depth + 1)
            continue
        ndec = sum(1 for c in b.columns if c.kind == "decimal" and c.fill >= COL_FILL)
        if ndec < MIN_DECIMAL_COLS:
            continue
        _attach_header(b, lines, h)
        _attach_footer(b, lines, h)
        # 行数の少ない表は、見出しにXとYがあるときだけ採用する（1行だけの成果簿など）
        if len(b.rows) < MIN_ROWS and not _header_has_xy(b):
            continue
        blocks.append(b)
    blocks.sort(key=lambda b: (b.y0, b.x0))
    return _drop_overlaps(blocks) if depth == 0 else blocks


def _drop_overlaps(blocks: list[Block]) -> list[Block]:
    """同じ場所を指すブロックが複数できたら、1つだけ残す。

    左右に並んだ表を分け直す処理で、同じ表が範囲違いで2回見つかることがある。
    重なりが小さい方の面積の半分を超えたら同じ表とみなし、
    見出しのある方、次に行数の多い方を残す。
    """
    def rank(b: Block) -> tuple:
        return (any(c.header for c in b.columns), len(b.rows), (b.x1 - b.x0) * (b.y1 - b.y0))

    keep: list[Block] = []
    for b in sorted(blocks, key=rank, reverse=True):
        dup = False
        for k in keep:
            iw = min(b.x1, k.x1) - max(b.x0, k.x0)
            ih = min(b.y1, k.y1) - max(b.y0, k.y0)
            if iw <= 0 or ih <= 0:
                continue
            small = min((b.x1 - b.x0) * (b.y1 - b.y0), (k.x1 - k.x0) * (k.y1 - k.y0))
            if iw * ih > 0.5 * small:
                dup = True
                break
        if not dup:
            keep.append(b)
    keep.sort(key=lambda b: (b.y0, b.x0))
    return keep


def _attach_header(b: Block, lines: list[Line], h: float) -> None:
    """ブロックのすぐ上にあり、列と横位置が対応する行を見出しとする。"""
    pitch = median([b.row_y[i + 1] - b.row_y[i] for i in range(len(b.row_y) - 1)]) if len(b.row_y) > 1 else 2 * h
    top = b.row_y[0]
    margin = 1.5 * h
    best: list[Token] = []
    for ln in reversed(lines):
        if ln.y >= top - 0.5 * h:
            continue
        if top - ln.y > HEADER_SEARCH * max(pitch, 1.5 * h):
            break
        cand = [t for t in ln.tokens if t.x1 > b.x0 - margin and t.x0 < b.x1 + margin]
        if not cand:
            continue
        # 見出しは小数ではない。小数が多い行は別の表のデータ行
        if _n_decimal(cand) >= max(2, len(cand) // 2):
            break
        hit = 0
        for c in b.columns:
            if any(min(t.x1, c.x1 + margin) - max(t.x0, c.x0 - margin) > 0 for t in cand):
                hit += 1
        if hit >= 2 and len(cand) >= 2:
            # 見出しらしさ: XとYの両方を含む行を最優先、次にブロックに近い行
            from .profile import guess_role
            roles = {guess_role(t.text) for t in cand}
            has_xy = "X" in roles and "Y" in roles
            if has_xy:
                best = cand
                break
            if not best and hit >= max(2, len(b.columns) // 2):
                best = cand
    b.header_tokens = best
    for t in best:
        # 横方向の重なりが最大の列。重ならなければ中心が最も近い列
        def score(i: int) -> tuple[float, float]:
            c = b.columns[i]
            ov = min(t.x1, c.x1) - max(t.x0, c.x0)
            dist = abs((c.x0 + c.x1) / 2 - (t.x0 + t.x1) / 2)
            return (max(ov, 0), -dist)
        ci = max(range(len(b.columns)), key=score)
        col = b.columns[ci]
        col.header = (col.header + " " + t.text).strip()


def _attach_footer(b: Block, lines: list[Line], h: float) -> None:
    """ブロックのすぐ下の数行（合計・面積など）を文字列として残す。検算で使う。"""
    bottom = b.row_y[-1]
    out = []
    for ln in lines:
        if ln.y <= bottom + 0.5 * h:
            continue
        if ln.y - bottom > 12 * h or len(out) >= 4:
            break
        cand = [t for t in ln.tokens if t.x1 > b.x0 - 6 * h and t.x0 < b.x1 + 6 * h]
        if cand:
            out.append(" ".join(t.text for t in cand))
    b.footer = out


def block_to_json(b: Block) -> dict:
    return {
        "box": [b.x0, b.y0, b.x1, b.y1],
        "columns": [{"x0": c.x0, "x1": c.x1, "kind": c.kind, "frac": c.frac, "header": c.header,
                     "fill": round(c.fill, 2)} for c in b.columns],
        "rows": [[b.cell_text(r, c) for c in range(len(b.columns))] for r in range(len(b.rows))],
        "rows_raw": [[b.cell_text(r, c, restricted=False) for c in range(len(b.columns))] for r in range(len(b.rows))],
        "cell_boxes": [[[min(t.x0 for t in cell), min(t.y0 for t in cell), max(t.x1 for t in cell), max(t.y1 for t in cell)]
                        if cell else None for cell in row] for row in b.rows],
        "cell_cands": [[[t.cands for t in cell] for cell in row] for row in b.rows],
        "footer": b.footer,
    }
