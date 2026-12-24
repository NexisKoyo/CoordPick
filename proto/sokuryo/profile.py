"""見出しと列の役割の対応付け（プロファイル）。

初めて見る見出しは同義語から役割を推定して「未確認」として保存する。
ユーザが確認したものは confirmed=true になり、次回から問い合わせない。
"""
from __future__ import annotations

import json
import os
import unicodedata

from .blocks import Block

ROLES = ("NO", "NAME", "X", "Y", "IGNORE")

SYNONYMS = {
    "NO": {"NO", "NO.", "番号", "点番", "点番号", "測点"},
    "NAME": {"NAME", "点名", "点名称"},
    "X": {"X", "XN", "X座標", "X座標値"},
    "Y": {"Y", "YN", "Y座標", "Y座標値"},
}
# OCRの読み違いを許して照合する役割。X・Yは1文字なので完全一致だけにする
FUZZY_ROLES = ("NO", "NAME")

DEFAULT_NULL_NAMES = ["KOUTEN"]


def norm_header(s: str) -> str:
    s = unicodedata.normalize("NFKC", s).upper()
    s = "".join(ch for ch in s if not ch.isspace())
    if s.startswith("(") and s.endswith(")") and s.count("(") == 1:
        s = s[1:-1]
    return s


def edit_distance(a: str, b: str) -> int:
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def similarity(a: str, b: str) -> float:
    if not a and not b:
        return 1.0
    return 1.0 - edit_distance(a, b) / max(len(a), len(b))


def guess_role(header: str) -> str:
    h = norm_header(header)
    for role, names in SYNONYMS.items():
        if h in names:
            return role
    for role in FUZZY_ROLES:
        for name in SYNONYMS[role]:
            if len(name) >= 2 and len(h) == len(name) and edit_distance(h, name) <= 1:
                return role
    return "IGNORE"


GAP_COST = 0.55       # 見出しの対応付けで、相手のいない列1つあたりの損失
MATCH_MIN = 0.62      # プロファイルを適用する類似度の下限
FORM_MIN = 0.7        # 見出し全体の文字列で同じ様式とみなす類似度の下限


def align(sig: list[str], ref: list[str]) -> tuple[float, list[int]]:
    """2つの見出し列を順序を保って対応付ける。

    戻り値は (類似度, sig の各列に対応する ref の列番号。対応なしは -1)。
    OCRの揺れで列が結合・欠落して列数が変わっても、残りの列を正しく対応付けるためのもの。
    """
    n, m = len(sig), len(ref)
    INF = 1e9
    cost = [[INF] * (m + 1) for _ in range(n + 1)]
    back = [[0] * (m + 1) for _ in range(n + 1)]
    cost[0][0] = 0.0
    for i in range(n + 1):
        for j in range(m + 1):
            c = cost[i][j]
            if c >= INF:
                continue
            if i < n and j < m:
                v = c + 1.0 - similarity(sig[i], ref[j])
                if v < cost[i + 1][j + 1]:
                    cost[i + 1][j + 1], back[i + 1][j + 1] = v, 0
            if i < n and c + GAP_COST < cost[i + 1][j]:
                cost[i + 1][j], back[i + 1][j] = c + GAP_COST, 1
            if j < m and c + GAP_COST < cost[i][j + 1]:
                cost[i][j + 1], back[i][j + 1] = c + GAP_COST, 2
    mapping = [-1] * n
    i, j = n, m
    while i > 0 or j > 0:
        k = back[i][j]
        if k == 0:
            # 似ていない組は対応なしとして扱う
            if similarity(sig[i - 1], ref[j - 1]) >= 0.5:
                mapping[i - 1] = j - 1
            i, j = i - 1, j - 1
        elif k == 1:
            i -= 1
        else:
            j -= 1
    score = 1.0 - cost[n][m] / max(n, m, 1)
    return score, mapping


class ProfileStore:
    def __init__(self, path: str):
        self.path = path
        self.profiles: list[dict] = []
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                self.profiles = json.load(f)

    def save(self) -> None:
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        with open(self.path, "w", encoding="utf-8") as f:
            json.dump(self.profiles, f, ensure_ascii=False, indent=2)

    def match(self, signature: list[str]) -> tuple[dict, list[int]] | None:
        """見出しが十分似ているプロファイルと、列の対応を返す。確認済みのものを優先する。"""
        best = None
        for p in self.profiles:
            score, mapping = align(signature, p["header_signature"])
            if score < MATCH_MIN:
                continue
            key = (bool(p.get("confirmed")), score)
            if best is None or key > best[0]:
                best = (key, p, mapping)
        return (best[1], best[2]) if best else None

    def match_form(self, signature: list[str]) -> dict | None:
        """見出し全体をつなげた文字列が、確認済みのプロファイルと十分似ていればそれを返す。

        かすれた原稿では隣の見出しが1つの領域に連結し（'(NAME) (X)' など）、列ごとの対応付けが
        成り立たなくなる。それでも同じ様式の帳票であることは、見出し全体の文字列から分かる。
        """
        def flat(sig: list[str]) -> str:
            return "".join(sig).replace("(", "").replace(")", "")
        cur = flat(signature)
        best = None
        for p in self.profiles:
            if not p.get("confirmed"):
                continue
            sc = similarity(cur, flat(p["header_signature"]))
            if sc >= FORM_MIN and (best is None or sc > best[0]):
                best = (sc, p)
        return best[1] if best else None

    def resolve(self, block: Block) -> dict:
        """ブロックに適用する列の役割を返す。

        似たプロファイルがあればその対応を当てはめる。なければ見出しから推定し、
        「未確認」のプロファイルとして登録する（ユーザへの確認待ち）。
        """
        signature = [norm_header(c.header) for c in block.columns]
        if any(signature):
            m = self.match(signature)
            form = None if (m and m[0].get("confirmed")) else self.match_form(signature)
            if form is not None:
                # 様式は分かったが列の対応が取れない。役割は見出しと列の中身から決め直す
                roles = [guess_role(c.header) if c.header else "IGNORE" for c in block.columns]
                roles = _fill_xy_by_position(block, roles)
                form["seen"] = form.get("seen", 0) + 1
                return {"id": form["id"], "roles": roles, "null_names": form.get("null_names", []),
                        "confirmed": True, "recognizer": form.get("recognizer", "")}
            if m:
                p, mapping = m
                roles = [p["roles"][j] if j >= 0 else "IGNORE" for j in mapping]
                free = {i for i, j in enumerate(mapping) if j < 0}
                roles = _fill_xy_by_position(block, roles, free)
                p["seen"] = p.get("seen", 0) + 1
                return {"id": p["id"], "roles": roles, "null_names": p.get("null_names", []),
                        "confirmed": p.get("confirmed", False), "recognizer": p.get("recognizer", "")}
        roles = [guess_role(c.header) if c.header else "IGNORE" for c in block.columns]
        roles = _fill_xy_by_position(block, roles)
        p = {
            "id": f"auto-{len(self.profiles) + 1:03d}",
            "header_signature": signature,
            "roles": roles,
            "null_names": list(DEFAULT_NULL_NAMES),
            "confirmed": False,
            "seen": 1,
        }
        if any(signature) and "X" in roles and "Y" in roles:
            self.profiles.append(p)
        else:
            p["id"] = "none"      # 見出しがない、または座標列を特定できない。登録しない
        return p


def _fill_xy_by_position(block: Block, roles: list[str], free: set | None = None) -> list[str]:
    """見出しから役割が決まらない列を、列の中身と位置から推定する。

    - 同じ役割が複数の列に付いた場合は左の列だけ残す。
    - XまたはYが欠けたら、小数桁数が同じで隣り合う小数列の組を X, Y とみなす。
    - 点番号も点名も見出しから決まらないときは、X列より左にある小数でない列を探す。
      点名・点番号が座標値の右側に来ることはないので、左側だけを見る。
      X列にいちばん近い列を採り、整数だけなら点番号、それ以外は点名とする。
    - 点名の列はあるのに点番号の列がないときは、X列より左の整数の列を点番号とする
      （見出し '(NO)' が読めなかった場合）。free を渡したときは、プロファイルの見出しと
      対応が付かなかった列だけを対象にする（ユーザが「無視」と決めた列を勝手に使わない）。
    """
    roles = list(roles)
    for role in ("NO", "NAME", "X", "Y"):
        idx = [i for i, r in enumerate(roles) if r == role]
        for i in idx[1:]:
            roles[i] = "IGNORE"
    cols = block.columns
    has_x, has_y = "X" in roles, "Y" in roles
    if has_x and not has_y:
        i = roles.index("X")
        if i + 1 < len(cols) and cols[i + 1].kind == "decimal" and roles[i + 1] == "IGNORE":
            roles[i + 1] = "Y"
    elif has_y and not has_x:
        i = roles.index("Y")
        if i - 1 >= 0 and cols[i - 1].kind == "decimal" and roles[i - 1] == "IGNORE":
            roles[i - 1] = "X"
    elif not has_x and not has_y:
        for i in range(len(cols) - 1):
            a, b = cols[i], cols[i + 1]
            if a.kind == b.kind == "decimal" and a.frac == b.frac and roles[i] == roles[i + 1] == "IGNORE":
                roles[i], roles[i + 1] = "X", "Y"
                break
    if "X" in roles and "NO" not in roles and "NAME" not in roles:
        for i in range(roles.index("X") - 1, -1, -1):
            c = cols[i]
            if roles[i] == "IGNORE" and c.kind in ("integer", "text") and c.fill >= 0.5:
                roles[i] = "NO" if c.kind == "integer" else "NAME"
                break
    if "X" in roles and "NO" not in roles and "NAME" in roles:
        for i in range(roles.index("X") - 1, -1, -1):
            c = cols[i]
            if roles[i] == "IGNORE" and c.kind == "integer" and c.fill >= 0.5 and (free is None or i in free):
                roles[i] = "NO"
                break
    return roles
