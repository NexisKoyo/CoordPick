"""正解データの確定（目視確認の結果を反映）と、試作パイプラインの読み取り精度の測定。"""
import json, io, os, glob, collections
from sokuryo.points import normalize_number, normalize_label, is_null_name

draft = r"D:\proj\SokuryozuToCSV\work\gt_draft"
out = r"D:\proj\SokuryozuToCSV\data\groundtruth\公図等転写図（資料図）"
blocks = r"D:\proj\SokuryozuToCSV\work\out\公図等転写図（資料図）\blocks"
os.makedirs(out, exist_ok=True)
# 目視で読みを直した点番号 (ページ, 行) -> 値
FIX = {(32, 12): "2003", (32, 14): "1515", (33, 5): "2627", (35, 2): "2627", (36, 3): "2633", (40, 14): "2623"}

pages = {}
for f in sorted(glob.glob(draft + r"\p*.json")):
    d = json.load(io.open(f, encoding="utf-8"))
    for b in d["blocks"]:
        for i, row in enumerate(b["rows"], 1):
            for fld in ("no", "name"):
                if row["status"].get(fld) == "review":
                    row["status"][fld] = "visual"
            if (d["page"], i) in FIX:
                row["no"] = FIX[(d["page"], i)]
                row["status"]["no"] = "visual-corrected"
    pages[d["page"]] = d
    json.dump(d, io.open(os.path.join(out, os.path.basename(f)), "w", encoding="utf-8"), ensure_ascii=False, indent=1)

# 整合性: 同じ点番号は同じ座標、同じ座標は同じ点番号
by_no, by_xy = collections.defaultdict(set), collections.defaultdict(set)
for pg, d in pages.items():
    for b in d["blocks"]:
        for row in b["rows"]:
            by_no[row["no"]].add((row["x"], row["y"]))
            by_xy[(row["x"], row["y"])].add(row["no"])
print("点番号→座標が複数:", {k: v for k, v in by_no.items() if len(v) > 1})
print("座標→点番号が複数:", {k: v for k, v in by_xy.items() if len(v) > 1})

# 精度測定: 試作の読み（検算による訂正なし）と正解を項目単位で比べる
tot, ok = collections.Counter(), collections.Counter()
miss = []
st = collections.Counter()
for pg, d in pages.items():
    bj = json.load(io.open(blocks + rf"\p{pg:04d}.json", encoding="utf-8"))
    for b in d["blocks"]:
        ob = bj["blocks"][b["block"] - 1]
        roles = ob["roles"]
        for i, row in enumerate(b["rows"]):
            cells = ob["rows"][i]
            name = normalize_label(cells[roles.index("NAME")])
            got = {"no": normalize_label(cells[roles.index("NO")]),
                   "name": "KOUTEN" if name and is_null_name(name, ["KOUTEN"]) else name,
                   "x": normalize_number(cells[roles.index("X")]), "y": normalize_number(cells[roles.index("Y")])}
            for fld in ("no", "name", "x", "y"):
                tot[fld] += 1
                st[(fld, row["status"][fld])] += 1
                if got[fld] == row[fld]:
                    ok[fld] += 1
                else:
                    miss.append(f"p{pg} r{i+1} {fld}: 読み={got[fld]} 正解={row[fld]}")
print("行数:", tot["x"])
for fld in ("no", "name", "x", "y"):
    print(f"{fld}: {ok[fld]}/{tot[fld]} = {100*ok[fld]/tot[fld]:.1f}%")
print("確定方法:", dict(st))
print("\n".join(miss))
