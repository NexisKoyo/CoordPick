"""セルの文字列から点の一覧を作る（正規化）と、重複チェック。"""
from __future__ import annotations

import re
from dataclasses import dataclass, asdict
from decimal import Decimal, InvalidOperation

from .blocks import Block
from .profile import edit_distance

NO_CONF_MIN = 0.99      # 専用認識器の点番号の読みを、汎用OCRと食い違っても黙って採用する確信度

RE_NUMBER = re.compile(r"^-?\d+\.\d+$")


@dataclass
class Point:
    pdf: str
    page: int
    block: int
    row: int
    no: str = ""
    name_raw: str = ""
    name: str = ""
    x: str = ""
    y: str = ""
    x_raw: str = ""
    y_raw: str = ""
    closing: bool = False        # 表の最終行に始点が繰り返されたもの
    errors: list = None
    warnings: list = None
    x_status: str = "unchecked"   # 検算の結果（verify.py の VERIFIED など）
    y_status: str = "unchecked"
    x_ocr: str = ""               # 検算で訂正する前の読み（訂正したときだけ）
    y_ocr: str = ""
    match: str = ""               # 同一点の照合の結果
    split: bool = False           # 認識器の間で読みが割れた項目がある
    no_conf: float = 1.0          # 専用認識器が点番号を読んだときの確信度（各文字の確率の最小値）

    def ok(self) -> bool:
        return not self.errors

    def key_xy(self) -> tuple[Decimal, Decimal]:
        return (Decimal(self.x), Decimal(self.y))

    def to_json(self) -> dict:
        return asdict(self)


def normalize_number(s: str) -> str | None:
    """'+730.001' '-8,543.937' '967,77' '=6932.07' などを '-8543.937' の形にそろえる。

    最後に現れる区切り記号を小数点とみなし、それより前の区切りは桁区切りとして捨てる。
    読めない場合は None。
    """
    s = s.replace(" ", "")
    if not s:
        return None
    sign = ""
    if s[0] in "-=~":
        sign, s = "-", s[1:]
    elif s[0] == "+":
        s = s[1:]
    while ".." in s:
        s = s.replace("..", ".")
    last = max(s.rfind("."), s.rfind(","))
    if last < 0:
        return None
    intpart = s[:last].replace(".", "").replace(",", "")
    frac = s[last + 1:]
    out = f"{sign}{intpart}.{frac}"
    return out if RE_NUMBER.match(out) else None


def normalize_label(s: str) -> str:
    return s.replace(" ", "").strip()


def is_null_name(s: str, null_names: list[str]) -> bool:
    """KOUTEN など「空欄と同じ」とみなす点名か。かすれによる読み違いを2文字まで許す。"""
    u = s.upper()
    for n in null_names:
        if u == n or (len(n) >= 5 and abs(len(u) - len(n)) <= 1 and edit_distance(u, n) <= 2):
            return True
    return False


def odd_length_rows(block: Block, c: int) -> list[int]:
    """列 c のうち、幅がほぼ同じ他のセルと文字数が違う行の番号を返す。

    数字の幅はほぼ一定なので、同じ幅なら同じ文字数になるはず。
    """
    items = []
    for r, row in enumerate(block.rows):
        cell = row[c]
        if len(cell) != 1:
            continue
        t = cell[0]
        n = len(t.ascii.replace(" ", ""))
        if n:
            items.append((r, t.x1 - t.x0, n))
    odd = []
    for r, w, n in items:
        peers = [m for q, v, m in items if q != r and abs(v - w) <= 0.08 * w]
        if len(peers) < 2:
            continue
        common = max(set(peers), key=peers.count)
        if peers.count(common) >= 2 and peers.count(n) == 0 and common != n:
            odd.append(r)
    return odd


def block_points(block: Block, profile: dict, pdf: str, page: int, block_index: int, ver=None) -> list[Point]:
    from .verify import verify_block, CORRECTED, CONFLICT   # 循環参照を避けるためここで読み込む
    roles = profile["roles"]
    col = {r: roles.index(r) for r in ("NO", "NAME", "X", "Y") if r in roles}
    pts: list[Point] = []
    if "X" not in col or "Y" not in col:
        return pts
    if ver is None:
        ver = verify_block(block, roles)
    for r in range(len(block.rows)):
        p = Point(pdf=pdf, page=page, block=block_index, row=r + 1, errors=[], warnings=[])
        p.x_raw = block.cell_text(r, col["X"])
        p.y_raw = block.cell_text(r, col["Y"])
        if "NO" in col:
            p.no = normalize_label(block.cell_text(r, col["NO"]))
            confs = [t.num_conf for t in block.rows[r][col["NO"]] if t.num]
            if col["NO"] in block.num_cols and confs:
                p.no_conf = min(confs)
        if "NAME" in col:
            p.name_raw = normalize_label(block.cell_text(r, col["NAME"]))
        name = "" if is_null_name(p.name_raw, profile.get("null_names", [])) else p.name_raw
        p.name = name or p.no
        x, y = normalize_number(p.x_raw), normalize_number(p.y_raw)
        if ver is not None:
            p.x_status, p.y_status = ver.x_status[r], ver.y_status[r]
            if p.x_status == CORRECTED:
                p.x_ocr, x = x or p.x_raw, ver.x[r]
            if p.y_status == CORRECTED:
                p.y_ocr, y = y or p.y_raw, ver.y[r]
            for role, st in (("X", p.x_status), ("Y", p.y_status)):
                if st == CONFLICT:
                    p.warnings.append(f"{role}が検算と合わない")
        if x is None:
            p.errors.append("Xを数値として読めない")
        if y is None:
            p.errors.append("Yを数値として読めない")
        p.x, p.y = x or "", y or ""
        if not p.name:
            p.errors.append("点番号も点名もない")
        # 合議: 2つの認識器の読みが食い違うセルを知らせる（検算で決着したX・Yは除く）。
        # 点番号は、専用認識器の確信度が高ければ知らせない。実測では食い違いの大半で専用認識器が正しく、
        # 残りは同一点の照合で拾えるので、全部に警告を出すと確認の手間だけが増える
        for role, st in (("NO", ""), ("X", p.x_status), ("Y", p.y_status)):
            if role not in col or st in ("verified", "corrected"):
                continue
            alt = block.cell_alt(r, col[role])
            cur = block.cell_text(r, col[role])
            if alt is None:
                continue
            same = (normalize_label(alt) == normalize_label(cur)) if role == "NO" else (normalize_number(alt) == normalize_number(cur))
            if not same and not (role == "NO" and p.no_conf >= NO_CONF_MIN):
                p.warnings.append(f"{'点番号' if role == 'NO' else role}の読みが認識器の間で割れている: 専用={cur} 汎用={alt}")
                p.split = True
        pts.append(p)
    # 文字数と幅の食い違い: 同じ列で幅がほぼ同じなのに文字数が違うセルは、
    # 余分な線を数字として読んだ（または文字を落とした）疑いがある
    for role in ("X", "Y"):
        odd = odd_length_rows(block, col[role])
        for r in odd:
            pts[r].warnings.append(f"{role}の文字数が同じ幅の他の行と合わない（余分な線の誤読の疑い）")
    # 点番号の形: 列の大半が同じ桁数の数字なのに、桁数が違う・数字以外が混ざる行は読み誤りの疑い
    if "NO" in col:
        digits = [len(p.no) for p in pts if p.no.isdigit()]
        if len(digits) >= 3:
            common = max(set(digits), key=digits.count)
            if digits.count(common) >= 0.7 * len(pts):
                for p in pts:
                    if p.no and (not p.no.isdigit() or len(p.no) != common):
                        p.warnings.append(f"点番号の形が他の行と違う（他は数字{common}桁）")
    # 閉合行: 最終行が先頭行と同じ点
    if len(pts) >= 3 and pts[0].ok() and pts[-1].ok():
        a, b = pts[0], pts[-1]
        if a.name == b.name and a.key_xy() == b.key_xy():
            b.closing = True
    # 検算列が最終行だけ空の表も、最終行は始点の繰り返し
    if ver is not None and ver.closing and pts:
        pts[-1].closing = True
    return pts


def check_duplicates(points: list[Point]) -> dict:
    """重複チェック。

    点名・点番号は文字列の完全一致、座標はXとYの両方が完全一致（10進数で比較）。
    閉合行は対象から外す。
    """
    pts = [p for p in points if p.ok() and not p.closing]
    by_name: dict[str, list[Point]] = {}
    by_no: dict[str, list[Point]] = {}
    by_xy: dict[tuple, list[Point]] = {}
    for p in pts:
        by_name.setdefault(p.name, []).append(p)
        if p.no:
            by_no.setdefault(p.no, []).append(p)
        by_xy.setdefault(p.key_xy(), []).append(p)

    def where(p: Point) -> str:
        return f"p{p.page}-b{p.block}-r{p.row}"

    exact, name_conflict, no_conflict, xy_dup = [], [], [], []
    for name, group in by_name.items():
        coords: dict[tuple, list[Point]] = {}
        for p in group:
            coords.setdefault(p.key_xy(), []).append(p)
        for xy, g in coords.items():
            if len(g) > 1:
                exact.append({"name": name, "x": str(xy[0]), "y": str(xy[1]), "count": len(g),
                              "where": [where(p) for p in g]})
        if len(coords) > 1:
            name_conflict.append({"name": name, "variants": [
                {"x": str(xy[0]), "y": str(xy[1]), "count": len(g), "where": [where(p) for p in g]}
                for xy, g in coords.items()]})
    for no, group in by_no.items():
        variants: dict[tuple, list[Point]] = {}
        for p in group:
            variants.setdefault((p.name,) + p.key_xy(), []).append(p)
        if len(variants) > 1:
            no_conflict.append({"no": no, "variants": [
                {"name": k[0], "x": str(k[1]), "y": str(k[2]), "count": len(g), "where": [where(p) for p in g]}
                for k, g in variants.items()]})
    for xy, group in by_xy.items():
        names = sorted({p.name for p in group})
        if len(names) > 1:
            xy_dup.append({"x": str(xy[0]), "y": str(xy[1]), "names": names,
                           "where": [where(p) for p in group]})
    return {"exact": exact, "name_conflict": name_conflict, "no_conflict": no_conflict, "xy_duplicate": xy_dup}
