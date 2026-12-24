"""検出結果の確認用プレビュー（ローカルのHTML）を作る。

    python tools/make_preview.py <pdf> <cliの出力ディレクトリ> [ページ指定]

ページ画像に、検出した座標ブロックを赤枠で重ねる。右側にそのブロックのOCR結果を表で出す。
取りこぼし・誤検出・読み誤りを目で確認するためのもの。最終アプリの確認画面の試作を兼ねる。
"""
from __future__ import annotations

import json
import os
import sys

import cv2

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from sokuryo import pdfio  # noqa: E402
from sokuryo.cache import parse_pages  # noqa: E402
from sokuryo.verify import STATUS_LABEL as LABEL  # noqa: E402

IMG_WIDTH = 2000

HTML = r"""<!DOCTYPE html>
<html lang="ja"><head><meta charset="utf-8"><title>座標ブロック確認</title>
<style>
*{box-sizing:border-box}
body{margin:0;font-family:"Yu Gothic UI","Meiryo",sans-serif;font-size:13px;color:#1f2328;background:#f3f4f6;height:100vh;display:grid;grid-template-columns:150px 1fr 560px;grid-template-rows:44px 1fr}
header{grid-column:1/4;display:flex;align-items:center;gap:12px;padding:0 12px;background:#fff;border-bottom:1px solid #d0d7de}
header b{font-size:14px}
header .sp{flex:1}
button{font:inherit;padding:4px 10px;border:1px solid #c5ccd3;background:#fff;border-radius:4px;cursor:pointer}
button:hover{background:#eef1f4}
label{display:flex;align-items:center;gap:4px}
#pages{overflow:auto;background:#fff;border-right:1px solid #d0d7de}
#pages div{padding:4px 10px;cursor:pointer;display:flex;justify-content:space-between;border-bottom:1px solid #f0f2f4}
#pages div.none{color:#9aa4af}
#pages div.cur{background:#dbeafe;font-weight:600}
#pages span.n{background:#c62828;color:#fff;border-radius:9px;padding:0 7px;font-size:11px;line-height:18px}
#pages span.e{background:#b45309}
#view{overflow:auto;position:relative}
#canvas{position:relative;transform-origin:0 0;margin:8px}
#canvas img{display:block;background:#fff;box-shadow:0 0 4px rgba(0,0,0,.25)}
.blk{position:absolute;border:3px solid #e11d1d;cursor:pointer}
.blk:hover,.blk.sel{background:rgba(225,29,29,.07)}
.blk i{position:absolute;left:-3px;top:-22px;background:#e11d1d;color:#fff;font-style:normal;font-weight:600;padding:1px 7px;font-size:13px}
#rowhl{position:absolute;border:2px solid #1d4ed8;background:rgba(29,78,216,.10);pointer-events:none;display:none}
#side{overflow:auto;background:#fff;border-left:1px solid #d0d7de;padding:8px}
.card{border:1px solid #d0d7de;border-radius:6px;margin-bottom:12px;overflow:hidden}
.card.sel{border-color:#e11d1d;box-shadow:0 0 0 2px rgba(225,29,29,.2)}
.card h3{margin:0;padding:6px 10px;font-size:13px;background:#f6f8fa;border-bottom:1px solid #d0d7de;display:flex;gap:8px;align-items:center}
.card h3 em{font-style:normal;background:#e11d1d;color:#fff;padding:0 7px;border-radius:3px}
.tag{font-size:11px;padding:0 6px;border-radius:3px;border:1px solid #c5ccd3;font-weight:400}
.tag.warn{background:#fff4d6;border-color:#e0b050}
.tag.err{background:#ffe1e1;border-color:#e08080}
.tw{overflow:auto}
table{border-collapse:collapse;width:100%;font-family:Consolas,"MS Gothic",monospace;font-size:12px}
th,td{border:1px solid #e3e6ea;padding:2px 6px;white-space:nowrap;text-align:right}
th{background:#f6f8fa;font-weight:400;text-align:center}
th .role{display:block;font-weight:700;color:#1d4ed8}
th .hd{display:block;color:#57606a;font-family:"Yu Gothic UI",sans-serif}
td.l{text-align:left}
td.ig{color:#9aa4af}
tr.err td{background:#ffe9e9}
tr.warn td{background:#fff6d6}
tr.cl td{color:#9aa4af;font-style:italic}
td.s-verified{box-shadow:inset 3px 0 0 #2e9e5b}
td.s-corrected{box-shadow:inset 3px 0 0 #1d4ed8;color:#1d4ed8;font-weight:700}
td.s-consistent{box-shadow:inset 3px 0 0 #9bd0b0}
td.s-matched{box-shadow:inset 3px 0 0 #2e9e5b}
td.s-conflict{box-shadow:inset 3px 0 0 #e11d1d;background:#ffe1e1 !important}
.legend{padding:2px 10px 6px;color:#57606a;font-size:11px}
.legend b{display:inline-block;width:10px;height:10px;margin:0 3px 0 10px;vertical-align:-1px}
tr:hover td{background:#eaf2ff}
.msg{padding:4px 10px;color:#b42318;font-family:"Yu Gothic UI",sans-serif}
.empty{color:#6b7280;padding:16px}
h4{margin:10px 10px 4px;font-size:12px;color:#57606a}
</style></head><body>
<header><b id="title"></b><span id="info"></span><span class="sp"></span>
<label><input type="checkbox" id="only"> ブロックのあるページだけ</label>
<button id="prev">◀ 前</button><button id="next">次 ▶</button>
<button id="zo">−</button><span id="zv"></span><button id="zi">＋</button><button id="fit">幅に合わせる</button></header>
<div id="pages"></div>
<div id="view"><div id="canvas"><img id="img"><div id="rowhl"></div></div></div>
<div id="side"></div>
<script src="data.js"></script>
<script>
const P=DATA.pages;let cur=0,zoom=1,selB=-1;
const $=id=>document.getElementById(id);
$('title').textContent=DATA.pdf;
function esc(s){return String(s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]))}
function list(){const only=$('only').checked;let h='';P.forEach((p,i)=>{if(only&&!p.blocks.length)return;
 const e=p.blocks.reduce((a,b)=>a+b.rows.filter(r=>r.errors.length).length,0);
 h+=`<div data-i="${i}" class="${p.blocks.length?'':'none'} ${i==cur?'cur':''}"><span>p${p.page}</span><span>${e?`<span class="n e" title="エラー行">${e}</span> `:''}${p.blocks.length?`<span class="n" title="ブロック数">${p.blocks.length}</span>`:''}</span></div>`});
 $('pages').innerHTML=h;const c=$('pages').querySelector('.cur');if(c)c.scrollIntoView({block:'nearest'})}
function applyZoom(){const p=P[cur];$('canvas').style.transform=`scale(${zoom})`;$('canvas').style.width=p.w+'px';$('canvas').style.height=p.h+'px';$('zv').textContent=Math.round(zoom*100)+'%'}
function fit(){zoom=($('view').clientWidth-24)/P[cur].w;applyZoom()}
function show(i){cur=i;selB=-1;const p=P[i];$('img').src='img/'+p.img;$('img').width=p.w;$('img').height=p.h;
 document.querySelectorAll('.blk').forEach(e=>e.remove());$('rowhl').style.display='none';
 p.blocks.forEach((b,k)=>{const d=document.createElement('div');d.className='blk';d.dataset.k=k;
  d.style.cssText=`left:${b.box[0]-6}px;top:${b.box[1]-6}px;width:${b.box[2]-b.box[0]+12}px;height:${b.box[3]-b.box[1]+12}px`;
  d.innerHTML=`<i>${k+1}</i>`;d.onclick=()=>sel(k,true);$('canvas').appendChild(d)});
 $('info').textContent=`p${p.page} / 座標ブロック ${p.blocks.length} 個`;side();list();applyZoom();$('view').scrollTo(0,0)}
function side(){const p=P[cur];if(!p.blocks.length){$('side').innerHTML='<div class="empty">このページでは座標ブロックを検出していません。<br>座標表があるのに枠が出ていなければ取りこぼしです。</div>';return}
 let h='';p.blocks.forEach((b,k)=>{const ne=b.rows.filter(r=>r.errors.length).length;
  h+=`<div class="card" id="card${k}"><h3><em>${k+1}</em>${b.rows.length}行 × ${b.headers.length}列<span class="tag ${b.confirmed?'':'warn'}">${b.confirmed?'項目対応: 確認済':'項目対応: 未確認（推定）'}</span>${ne?`<span class="tag err">エラー ${ne}行</span>`:''}${b.noxy?'<span class="tag err">X・Y列を特定できない</span>':''}</h3>`;
  h+='<h4>抽出結果（CSVに出る値）</h4><div class="tw"><table><tr><th>行</th><th>点名</th><th>X</th><th>Y</th><th></th></tr>';
  b.rows.forEach((r,ri)=>{h+=`<tr class="${r.errors.length?'err':(r.warnings.length?'warn':'')} ${r.closing?'cl':''}" data-k="${k}" data-r="${ri}"><td>${ri+1}</td><td class="l">${esc(r.name)}</td><td class="s-${r.xs}" title="${esc(r.xt)}">${esc(r.x)}</td><td class="s-${r.ys}" title="${esc(r.yt)}">${esc(r.y)}</td><td class="l" style="font-family:inherit">${r.closing?'閉合行（出力しない）':esc(r.errors.concat(r.warnings).join(' / '))}</td></tr>`});
  h+='</table></div><div class="legend">検算:<b style="background:#2e9e5b"></b>検算済（他の表の検算済の値と一致を含む）<b style="background:#1d4ed8"></b>検算で訂正（マウスを乗せると元の読み）<b style="background:#9bd0b0"></b>辺長と整合<b style="background:#e11d1d"></b>不一致</div>'+(b.formulas?`<div class="legend">検算式: ${esc(b.formulas)}</div>`:'')+'<h4>OCRの読み（全列）</h4><div class="tw"><table><tr><th>行</th>';
  b.headers.forEach((hd,c)=>{const role=b.roles[c];h+=`<th><span class="role">${role=='IGNORE'?'—':role}</span><span class="hd">${esc(hd||'（見出しなし）')}</span></th>`});
  h+='</tr>';b.cells.forEach((row,ri)=>{h+=`<tr data-k="${k}" data-r="${ri}"><td>${ri+1}</td>`+row.map((v,c)=>`<td class="${b.roles[c]=='IGNORE'?'ig':''} ${b.kinds[c]=='text'?'l':''}">${esc(v)}</td>`).join('')+'</tr>'});
  h+='</table></div>';if(b.footer.length)h+=`<h4>表の下の行</h4><div class="msg" style="color:#57606a">${b.footer.map(esc).join('<br>')}</div>`;h+='</div>'});
 $('side').innerHTML=h;
 $('side').querySelectorAll('tr[data-r]').forEach(tr=>{tr.onmouseenter=()=>{const b=P[cur].blocks[tr.dataset.k],rb=b.rowboxes[tr.dataset.r];if(!rb)return;const e=$('rowhl');e.style.cssText=`display:block;left:${rb[0]-4}px;top:${rb[1]-3}px;width:${rb[2]-rb[0]+8}px;height:${rb[3]-rb[1]+6}px`};
  tr.onclick=()=>{const b=P[cur].blocks[tr.dataset.k],rb=b.rowboxes[tr.dataset.r];if(rb)$('view').scrollTo({top:rb[1]*zoom-200,left:rb[0]*zoom-60,behavior:'smooth'})}})}
function sel(k,scroll){selB=k;document.querySelectorAll('.blk').forEach(e=>e.classList.toggle('sel',e.dataset.k==k));
 document.querySelectorAll('.card').forEach((e,i)=>e.classList.toggle('sel',i==k));if(scroll)$('card'+k).scrollIntoView({behavior:'smooth',block:'start'})}
function step(d){const only=$('only').checked;let i=cur;do{i+=d}while(i>=0&&i<P.length&&only&&!P[i].blocks.length);if(i>=0&&i<P.length)show(i)}
$('pages').onclick=e=>{const d=e.target.closest('div[data-i]');if(d)show(+d.dataset.i)};
$('prev').onclick=()=>step(-1);$('next').onclick=()=>step(1);$('only').onchange=list;
$('zi').onclick=()=>{zoom*=1.25;applyZoom()};$('zo').onclick=()=>{zoom/=1.25;applyZoom()};$('fit').onclick=fit;
document.onkeydown=e=>{if(e.key=='ArrowLeft'||e.key=='PageUp'){step(-1);e.preventDefault()}if(e.key=='ArrowRight'||e.key=='PageDown'){step(1);e.preventDefault()}};
const hm=location.hash.match(/p(\d+)/);const hi=hm?P.findIndex(p=>p.page==+hm[1]):-1;show(hi<0?0:hi);fit();
</script></body></html>
"""


def main() -> None:
    pdf, out = sys.argv[1], sys.argv[2]
    spec = sys.argv[3] if len(sys.argv) > 3 else None
    doc = pdfio.open_pdf(pdf)
    pages = parse_pages(spec, len(doc))
    pv = os.path.join(out, "preview")
    os.makedirs(os.path.join(pv, "img"), exist_ok=True)
    with open(os.path.join(out, "points_all.json"), encoding="utf-8") as f:
        points = json.load(f)
    by_row = {(p["page"], p["block"], p["row"]): p for p in points}
    store_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "data", "profiles.json")
    with open(store_path, encoding="utf-8") as f:
        confirmed = {p["id"]: p.get("confirmed", False) for p in json.load(f)}

    data = []
    for i in pages:
        bpath = os.path.join(out, "blocks", f"p{i + 1:04d}.json")
        if not os.path.exists(bpath):
            continue
        with open(bpath, encoding="utf-8") as f:
            page = json.load(f)
        gray, dpi = pdfio.page_gray(doc, i)
        s = IMG_WIDTH / gray.shape[1]
        small = cv2.resize(gray, (IMG_WIDTH, int(round(gray.shape[0] * s))), interpolation=cv2.INTER_AREA)
        img = f"p{i + 1:04d}.jpg"
        # cv2.imwrite は日本語を含むパスで黙って失敗するので、メモリ上で符号化してから書く
        ok, buf = cv2.imencode(".jpg", small, [cv2.IMWRITE_JPEG_QUALITY, 72])
        if not ok:
            raise RuntimeError(f"画像の符号化に失敗: p{i + 1}")
        buf.tofile(os.path.join(pv, "img", img))

        def sc(box):
            return [int(round(v * s)) for v in box] if box else None

        blocks = []
        for bi, b in enumerate(page["blocks"], 1):
            rows, rowboxes = [], []
            for ri in range(len(b["rows"])):
                p = by_row.get((i + 1, bi, ri + 1))
                rows.append({"name": p["name"], "x": p["x"] or p["x_raw"], "y": p["y"] or p["y_raw"],
                             "errors": p["errors"], "warnings": p.get("warnings") or [], "closing": p["closing"],
                             "xs": p["x_status"], "ys": p["y_status"],
                             "xt": ("OCRの読み: " + p["x_ocr"]) if p["x_ocr"] else LABEL.get(p["x_status"], ""),
                             "yt": ("OCRの読み: " + p["y_ocr"]) if p["y_ocr"] else LABEL.get(p["y_status"], "")} if p else
                            {"name": "", "x": "", "y": "", "errors": [], "warnings": [], "closing": False, "xs": "", "ys": "", "xt": "", "yt": ""})
                bx = [c for c in b["cell_boxes"][ri] if c]
                rowboxes.append(sc([min(c[0] for c in bx), min(c[1] for c in bx),
                                    max(c[2] for c in bx), max(c[3] for c in bx)]) if bx else None)
            blocks.append({
                "box": sc(b["box"]), "headers": [c["header"] for c in b["columns"]],
                "kinds": [c["kind"] for c in b["columns"]], "roles": b["roles"],
                "confirmed": confirmed.get(b["profile"], False),
                "noxy": not ("X" in b["roles"] and "Y" in b["roles"]),
                "formulas": "、".join(f"{b['columns'][int(c)]['header'] or '列' + str(int(c) + 1)} = {f}" for c, f in b.get("formulas", {}).items()),
                "cells": b["rows_raw"], "rows": rows, "rowboxes": rowboxes, "footer": b["footer"],
            })
        data.append({"page": i + 1, "img": img, "w": small.shape[1], "h": small.shape[0], "blocks": blocks})

    with open(os.path.join(pv, "data.js"), "w", encoding="utf-8") as f:
        f.write("const DATA=" + json.dumps({"pdf": os.path.basename(pdf), "pages": data}, ensure_ascii=False) + ";")
    with open(os.path.join(pv, "index.html"), "w", encoding="utf-8") as f:
        f.write(HTML)
    print(os.path.join(pv, "index.html"), len(data), "pages")


if __name__ == "__main__":
    main()
