import sys,os,json,torch
sys.path.insert(0,os.path.dirname(__file__)); sys.path.insert(0,r"D:\proj\SokuryozuToCSV\proto\hw")
from seg import *
from train_digits import Net,norm28
def sign_of(cl,x0,x1,y0,y1):
    """符号欄。短い横線があれば負、それに縦の線が交わっていれば正。何もなければ空"""
    if x1-x0<12 or y1-y0<10: return ""
    sub=cl[y0+3:y1-3,x0+4:x1-4]; H,W=sub.shape
    d=cv2.dilate(sub,np.ones((1,9),np.uint8)); n,lab,st,cen=cv2.connectedComponentsWithStats(d,8)
    hor=any(st[j,2]-8>=W*0.12 and st[j,3]<=H*0.35 and H*0.3<=cen[j][1]<=H*0.8 for j in range(1,n))
    if not hor: return ""
    # 縦の線: 欄の中ほどの列に、縦に続く黒がある（横線の太さより十分長い）
    for x in range(int(W*0.3),int(W*0.85)):
        run=0
        for v in sub[:,x]:
            run=run+1 if v else 0
            if run>=H*0.22: return "+"
    return "-"
def read_page(g,dpi,net):
    ys,xs,narrow,_=layout(g,dpi); gs=groups(xs,narrow,dpi); cl=clean(g,xs,ys,dpi); pitch=(ys[-1]-ys[0])/(len(ys)-1)
    # 数字の上端・下端の高さ（行の上端から）。幅のある数字から求め、細い縦線がそこから外れていたら罫線の残りとみなす
    allc={}
    for k in range(len(ys)-1):
        for fi,q in enumerate(gs[:2]):
            f=q[:8]; allc[(k,fi)]=digits(cl,xs[f[0]],xs[f[-1]+1],ys[k],ys[k+1],pitch)
    wide=[(d[1]-ys[k],d[3]-ys[k]) for (k,fi),ds in allc.items() for d in ds if d[2]-d[0]>=pitch*0.25]
    mt=float(np.median([w[0] for w in wide])) if wide else 0; mb=float(np.median([w[1] for w in wide])) if wide else pitch
    rows=[]
    for k in range(len(ys)-1):
        row=[]
        for fi,q in enumerate(gs[:2]):
            f=q[:8]; xa,xb=xs[f[0]],xs[f[-1]+1]
            ds=[d for d in allc[(k,fi)]
                if d[0]-xa<(xb-xa)*0.895                                  # 右端のチェック印
                and d[3]-d[1]<=pitch*0.75
                and not (d[2]-d[0]<pitch*0.2 and (abs(d[3]-ys[k]-mb)>pitch*0.17 or d[1]-ys[k]<mt-pitch*0.2))]
            tiles=[norm28(d[4].astype(np.float32)) for d in ds]; ok=[t is not None for t in tiles]; ncomp=len(tiles)
            ds=[d for d,o in zip(ds,ok) if o]; tiles=[t for t in tiles if t is not None]
            txt="";conf=[]
            if tiles:
                with torch.no_grad(): pr=torch.softmax(net(torch.tensor(np.array(tiles)).unsqueeze(1)),1)
                c,i=pr.max(1); keep=[int(v)<10 for v in i]      # 10 = 数字でないもの
                txt="".join(str(int(v)) for v,kp in zip(i,keep) if kp); conf=[round(float(v),3) for v,kp in zip(c,keep) if kp]
            s=sign_of(cl,xs[f[0]-1],xs[f[0]],ys[k],ys[k+1])
            val=(("-" if s=="-" else "")+txt[:-2]+"."+txt[-2:]) if len(txt)>=3 else txt
            row.append({"ncomp":ncomp,"text":txt,"sign":s,"value":val,"conf":conf,"box":[xs[f[0]-1],ys[k],xb,ys[k+1]]})
        rows.append(row)
    return rows,(ys,xs,gs)
if __name__=="__main__":
    doc=pdfio.open_pdf(PDF); out=sys.argv[1]; net=Net(); net.load_state_dict(torch.load(sys.argv[2])); net.eval()
    for p in [int(a) for a in sys.argv[3:]]:
        g,dpi=pdfio.page_gray(doc,p-1); g,a=deskew(g,dpi)
        rows,(ys,xs,gs)=read_page(g,dpi,net)
        json.dump(rows,open(f"{out}/read{p}.json","w"))
        tiles=[]
        for k,row in enumerate(rows):
            strip=g[ys[k]-4:ys[k+1]+4, xs[gs[0][0]]-80:xs[gs[1][7]+1]+30]
            strip=cv2.resize(strip,(int(strip.shape[1]*44/strip.shape[0]),44))
            lab=np.full((44,330),255,np.uint8)
            cv2.putText(lab,f"{k+1:2d} {row[0]['value']:>9} {row[1]['value']:>10}",(4,30),cv2.FONT_HERSHEY_SIMPLEX,0.62,0,2)
            tiles.append(np.hstack([lab,strip[:, :560] if strip.shape[1]>=560 else np.pad(strip,((0,0),(0,560-strip.shape[1])),constant_values=255)]))
        half=len(tiles)//2
        cv2.imencode(".png",np.hstack([np.vstack(tiles[:half]),np.full((44*half,10),0,np.uint8),np.vstack(tiles[half:half*2])]))[1].tofile(f"{out}/read{p}.png")
        print(p,[ (r[0]["value"],r[1]["value"]) for r in rows[:3]])







