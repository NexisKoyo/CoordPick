"""コマンドライン。

    python -m sokuryo.cli <pdf> [--pages 32-150] [--out 出力先] [--force-ocr]

出力:
    points.csv        点名,X,Y
    points_all.json   全行（出所・生の読み・エラーつき）
    blocks/pNNNN.json ページごとのブロック（C++版の回帰テストの正解にする中間結果）
    report.txt        検出結果・エラー・重複・未確認プロファイルの一覧
"""
from __future__ import annotations

import argparse
import csv
import json
import os
from collections import Counter

from . import blocks as blk
from . import cache
from .points import Point, block_points, check_duplicates
from .profile import ProfileStore
from .verify import STATUS_LABEL, cross_check, verify_block


def analyze(pdf: str, pages: list[int], cache_dir: str, store: ProfileStore, use_num: bool = True) -> tuple[list, dict]:
    """ブロックと項目対応を決め、様式ごとの検算式を集める。

    戻り値は ([(ページ番号, ページのOCR結果, ブロックの一覧, プロファイルの一覧)], 様式ごとの式)。
    """
    found = []
    votes: dict = {}          # プロファイル -> X列からの列のずれ -> 式の名前の票
    for i in pages:
        d = cache.load_page(cache_dir, pdf, i)
        bs = blk.find_blocks(d["tokens"])
        profs = [store.resolve(b) for b in bs]
        for b, prof in zip(bs, profs):
            if use_num and prof.get("recognizer"):
                b.use_recognizer(prof["roles"])
            ver = verify_block(b, prof["roles"])
            if ver:
                for off, fname in ver.offsets.items():
                    votes.setdefault(prof["id"], {}).setdefault(off, Counter())[fname] += 1
        found.append((i, d, bs, profs))
    # 同じ様式で2つ以上の表が採用した式を、その様式の式とする。かすれて式を選べなかった表に使う
    prefer = {pid: {off: c.most_common(1)[0][0] for off, c in offs.items() if c.most_common(1)[0][1] >= 2}
              for pid, offs in votes.items() if pid != "none"}
    return found, prefer


def run(pdf: str, pages_spec: str | None, out: str, cache_dir: str, profiles_path: str,
        force_ocr: bool = False, log=print, use_num: bool = True) -> dict:
    import pypdfium2 as pdfium
    n = len(pdfium.PdfDocument(pdf))
    pages = cache.parse_pages(pages_spec, n)
    cache.ocr_pages(pdf, pages, cache_dir, force=force_ocr, log=log)
    cache.num_pages(pdf, pages, cache_dir, log=log)

    store = ProfileStore(profiles_path)
    os.makedirs(os.path.join(out, "blocks"), exist_ok=True)
    name = os.path.basename(pdf)
    all_points: list[Point] = []
    page_summary = []
    found, prefer = analyze(pdf, pages, cache_dir, store, use_num)
    # 2回目: 検算して点の一覧を作る
    for i, d, bs, profs in found:
        entries = []
        for bi, (b, prof) in enumerate(zip(bs, profs), 1):
            ver = verify_block(b, prof["roles"], prefer.get(prof["id"]))
            pts = block_points(b, prof, name, i + 1, bi, ver)
            all_points.extend(pts)
            j = blk.block_to_json(b)
            j["profile"] = prof["id"]
            j["roles"] = prof["roles"]
            j["formulas"] = {str(c): f for c, f in ver.formulas.items()} if ver else {}
            entries.append(j)
            page_summary.append({
                "page": i + 1, "block": bi, "rows": len(b.rows), "cols": len(b.columns),
                "profile": prof["id"], "confirmed": prof.get("confirmed", False),
                "headers": [c.header for c in b.columns], "roles": prof["roles"],
                "points": len(pts), "errors": sum(1 for p in pts if not p.ok()),
            })
        with open(os.path.join(out, "blocks", f"p{i + 1:04d}.json"), "w", encoding="utf-8") as f:
            json.dump({"pdf": name, "page": i + 1, "dpi": d["dpi"], "blocks": entries}, f, ensure_ascii=False)
        if not bs:
            page_summary.append({"page": i + 1, "block": 0})
    store.save()

    xstat = cross_check(all_points)
    good = [p for p in all_points if p.ok() and not p.closing]
    with open(os.path.join(out, "points.csv"), "w", encoding="utf-8-sig", newline="") as f:
        w = csv.writer(f)
        for p in good:
            w.writerow([p.name, p.x, p.y])
    with open(os.path.join(out, "points_all.json"), "w", encoding="utf-8") as f:
        json.dump([p.to_json() for p in all_points], f, ensure_ascii=False, indent=1)
    dups = check_duplicates(all_points)
    with open(os.path.join(out, "duplicates.json"), "w", encoding="utf-8") as f:
        json.dump(dups, f, ensure_ascii=False, indent=1)

    write_report(os.path.join(out, "report.txt"), name, pages, page_summary, all_points, dups, store, xstat)
    return {"pages": len(pages), "blocks": sum(1 for s in page_summary if s["block"]),
            "points": len(all_points), "good": len(good), "verify": status_counts(good), "cross": xstat, "dups": {k: len(v) for k, v in dups.items()}}


def status_counts(points) -> dict:
    """CSVに出る行の X・Y を検算の状態ごとに数える。"""
    c: dict = {}
    for p in points:
        for st in (p.x_status, p.y_status):
            c[st] = c.get(st, 0) + 1
    return c


def write_report(path, name, pages, summary, points, dups, store, xstat) -> None:
    L = []
    with_block = sorted({s["page"] for s in summary if s["block"]})
    L.append(f"資料: {name}")
    L.append(f"対象ページ数: {len(pages)}  ブロックのあるページ: {len(with_block)}  ブロック数: {sum(1 for s in summary if s['block'])}")
    err = [p for p in points if not p.ok()]
    closing = [p for p in points if p.closing]
    L.append(f"行数: {len(points)}  うちエラー: {len(err)}  閉合行: {len(closing)}  CSV出力: {len(points) - len(err) - len(closing)}")
    L.append("")
    L.append("== 検算（CSVに出る行の X・Y の個数） ==")
    sc = status_counts([p for p in points if p.ok() and not p.closing])
    for k, label in STATUS_LABEL.items():
        L.append(f"{label}: {sc.get(k, 0)}")
    L.append("")
    L.append("== 同一点の照合 ==")
    L.append(f"座標の読み誤りの疑い: {xstat['coord_outlier']}  点名・点番号の読みが割れている行: {xstat['label_split']}")
    L.append("")
    L.append("== 検算で訂正した値 ==")
    for p in points:
        if p.x_ocr:
            L.append(f"p{p.page}-b{p.block}-r{p.row} X: {p.x_ocr} → {p.x}")
        if p.y_ocr:
            L.append(f"p{p.page}-b{p.block}-r{p.row} Y: {p.y_ocr} → {p.y}")
    L.append("")
    L.append("== 警告行 ==")
    for p in points:
        if p.ok() and p.warnings:
            L.append(f"p{p.page}-b{p.block}-r{p.row}: {' / '.join(p.warnings)}  [点名={p.name} X={p.x} Y={p.y}]")
    L.append("")
    L.append("== 重複チェック ==")
    L.append(f"完全重複（点名も座標も一致）: {len(dups['exact'])} 点")
    L.append(f"点名の重複（座標が不一致）: {len(dups['name_conflict'])} 件")
    L.append(f"点番号の重複（点名または座標が不一致）: {len(dups['no_conflict'])} 件")
    L.append(f"座標の重複（点名が不一致）: {len(dups['xy_duplicate'])} 件")
    L.append("")
    L.append("== 未確認のプロファイル（項目名の対応を確認してください） ==")
    for p in store.profiles:
        if not p.get("confirmed"):
            pairs = ", ".join(f"{h or '（なし）'}→{r}" for h, r in zip(p["header_signature"], p["roles"]) if r != "IGNORE")
            L.append(f"{p['id']} ({p.get('seen', 0)}ブロック): {' | '.join(p['header_signature'])}")
            L.append(f"    推定: {pairs or '座標列を特定できない'}")
    L.append("")
    L.append("== エラー行 ==")
    for p in err:
        L.append(f"p{p.page}-b{p.block}-r{p.row}: {' / '.join(p.errors)}  [NO={p.no} NAME={p.name_raw} X={p.x_raw} Y={p.y_raw}]")
    L.append("")
    L.append("== ページごとのブロック ==")
    for s in summary:
        if s["block"]:
            L.append(f"p{s['page']}-b{s['block']}: {s['rows']}行x{s['cols']}列 {s['profile']} 点{s['points']} エラー{s['errors']}")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(L) + "\n")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("pdf")
    ap.add_argument("--pages")
    ap.add_argument("--out", default=None)
    ap.add_argument("--cache", default=os.path.join(cache.ROOT, "work", "ocr"))
    ap.add_argument("--profiles", default=os.path.join(cache.ROOT, "data", "profiles.json"))
    ap.add_argument("--force-ocr", action="store_true")
    ap.add_argument("--no-num", action="store_true", help="専用認識器を使わない（比較用）")
    a = ap.parse_args()
    out = a.out or os.path.join(cache.ROOT, "work", "out", os.path.splitext(os.path.basename(a.pdf))[0])
    res = run(a.pdf, a.pages, out, a.cache, a.profiles, a.force_ocr, use_num=not a.no_num)
    print(json.dumps(res, ensure_ascii=False))
    print("出力先:", out)


if __name__ == "__main__":
    main()
