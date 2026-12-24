import sys,os,json,torch
sys.path.insert(0,r"D:\proj\SokuryozuToCSV\proto\hw")
from rec import *
out=sys.argv[1]; doc=pdfio.open_pdf(PDF); net=Net(); net.load_state_dict(torch.load(r"D:\proj\SokuryozuToCSV\work\hw\digits_v2.pt")); net.eval()
for p in [int(a) for a in sys.argv[2:]]:
    g,dpi=pdfio.page_gray(doc,p-1); g,a=deskew(g,dpi); rows,(ys,xs,gs)=read_page(g,dpi,net)
    json.dump(rows,open(f"{out}/read{p}.json","w"))
    x0=xs[gs[0][0]-1]-6; x1=xs[gs[1][7]+1]+30; tiles=[]
    for k,row in enumerate(rows):
        strip=g[ys[k]-8:ys[k+1]+8,x0:x1]; strip=cv2.resize(strip,(1040,66),interpolation=cv2.INTER_AREA)
        lab=np.full((66,330),255,np.uint8); cv2.putText(lab,f"{k+1:2d} {row[0]['value']:>8} {row[1]['value']:>9}",(4,44),cv2.FONT_HERSHEY_SIMPLEX,0.62,0,2)
        tiles.append(np.hstack([lab,strip]))
    for h in (0,1):
        cv2.imencode(".png",np.vstack(tiles[h*20:h*20+20]))[1].tofile(f"{out}/chk{p}_{h+1}.png")
    print(p,len(rows),sum(1 for r in rows if r[0]['value'] or r[1]['value']))

