"""試作パイプラインの読みを正解データと比べ、項目単位の正解率を出す。

    python tools/eval_gt.py <cliの出力ディレクトリ> <正解データのディレクトリ>

行は座標ブロック内の行番号で対応付ける。行数が合わないページは「行数不一致」として報告する。
"""
from __future__ import annotations

import collections
import glob
import io
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from sokuryo.points import is_null_name  # noqa: E402


def main() -> None:
    out, gt_dir = sys.argv[1], sys.argv[2]
    pts = json.load(io.open(os.path.join(out, "points_all.json"), encoding="utf-8"))
    by = collections.defaultdict(list)
    for p in pts:
        by[(p["page"], p["block"])].append(p)
    tot, ok = collections.Counter(), collections.Counter()
    miss = []
    by_status = collections.Counter()
    for f in sorted(glob.glob(os.path.join(gt_dir, "p*.json"))):
        d = json.load(io.open(f, encoding="utf-8"))
        for b in d["blocks"]:
            got_rows = by.get((d["page"], b["block"]), [])
            if len(got_rows) != len(b["rows"]):
                miss.append(f"p{d['page']}: 行数不一致 読み={len(got_rows)} 正解={len(b['rows'])}")
                tot["rows_mismatch"] += 1
                continue
            for i, (g, row) in enumerate(zip(got_rows, b["rows"]), 1):
                name = g["name_raw"]
                got = {"no": g["no"], "name": "KOUTEN" if name and is_null_name(name, ["KOUTEN"]) else name,
                       "x": g["x"], "y": g["y"]}
                for fld in ("no", "name", "x", "y"):
                    tot[fld] += 1
                    if fld in ("x", "y"):
                        by_status[(g[fld + "_status"], got[fld] == row[fld])] += 1
                    if fld in ("no", "name") and got[fld] != row[fld]:
                        flagged = any("割れている" in w for w in g["warnings"])
                        by_status[("点名・点番号の誤り", flagged)] += 1
                    if got[fld] == row[fld]:
                        ok[fld] += 1
                    else:
                        miss.append(f"p{d['page']} r{i} {fld}: 読み={got[fld]} 正解={row[fld]}")
    for fld in ("no", "name", "x", "y"):
        if tot[fld]:
            print(f"{fld}: {ok[fld]}/{tot[fld]} = {100 * ok[fld] / tot[fld]:.1f}%")
    print("\n".join(miss))
    print("検算の状態ごとの X・Y（状態, 正解と一致したか）:")
    for (st, okv), n in sorted(by_status.items(), key=str):
        print(f"  {st} {'一致/警告あり' if okv else '不一致/警告なし'}: {n}")


if __name__ == "__main__":
    main()
