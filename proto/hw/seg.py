import sys,os
sys.path.insert(0,os.path.dirname(__file__))
from hw import *
def runlen(b,axis):
    """各画素が属する黒の連なりの長さ（axis=1: 横方向）"""
    if axis==0: return runlen(b.T,1).T
    out=np.zeros(b.shape,np.int32)
    for y in range(b.shape[0]):
        r=b[y]; 
        if not r.any(): continue
        d=np.diff(np.concatenate([[0],r,[0]])); s=np.where(d==1)[0]; e=np.where(d==-1)[0]
        for a,c in zip(s,e): out[y,a:c]=c-a
    return out
def clean(g,xs,ys,dpi,wline=3):
    """罫線を消した2値画像。罫線の位置の近くで、線の太さ以下の連なりだけを消す（線をまたぐ筆跡は残る）"""
    b=cv2.GaussianBlur(g,(0,0),0.8); ink=(b<140).astype(np.uint8)
    T,B=ys[0],ys[-1]; pitch=(B-T)/(len(ys)-1)
    y0=max(0,int(T-pitch)); y1=min(g.shape[0],int(B+pitch)); sub=ink[y0:y1].copy()
    rh=runlen(sub,1); rv=runlen(sub,0)
    out=sub.copy()
    step=int(pitch)
    for x in xs:
        # 線の位置を高さごとに追い、その線のふつうの太さ（中央値）以下の連なりだけ消す。
        # 線の真上に書かれた「1」は、線が1〜2画素太くなった部分として残る
        segs=[]
        for a in range(0,sub.shape[0],step):
            blk=sub[a:a+step, x-5:x+6]
            if blk.shape[1]<11: continue
            cx=x-5+int(np.argmax(np.convolve(blk.sum(0),np.ones(3),"same")))
            segs.append((a,cx))
        ws=np.concatenate([rh[a:a+step,cx] for a,cx in segs]) if segs else np.array([wline])
        solid=float((ws>0).mean()) if len(ws) else 0
        ws=ws[ws>0]; med=int(np.median(ws)) if len(ws) else wline
        # 点々にしか写っていない薄い線は消さない（小さいかけらとして後で捨てる）。
        # 消すと、線の上に重ねて書かれた縦の筆跡まで欠ける
        if solid<0.8: med=min(med,2)      # 薄い線は、1〜2画素の点だけ消す
        for a,cx in segs:
            sl=(slice(a,a+step),slice(cx-2,cx+3))
            out[sl][rh[sl]<=med]=0
    for y in ys:
        yy=y-y0
        for a in range(0,sub.shape[1],60):
            blk=sub[yy-5:yy+6, a:a+60]
            if blk.shape[0]<11: continue
            cy=yy-5+int(np.argmax(np.convolve(blk.sum(1),np.ones(3),"same")))
            sl=(slice(cy-2,cy+3),slice(a,a+60))
            if (sub[cy-1:cy+2,a:a+60].max(0)>0).mean()<0.8: continue
            out[sl][rv[sl]<=wline+1]=0
    full=np.zeros_like(ink); full[y0:y1]=out
    return full
def digits(cl,xa,xb,ya,yb,pitch):
    """項目の範囲にある数字の候補（左から）。戻り値: [(x0,y0,x1,y1,mask)]"""
    my=int(pitch*0.3); X0,X1,Y0,Y1=xa-12,xb+14,ya-my,yb+my
    sub=cl[Y0:Y1,X0:X1]
    n,lab,st,cen=cv2.connectedComponentsWithStats(sub,8)
    parts=[]
    for j in range(1,n):
        x,y,w,h,a=st[j]; cx=cen[j][0]+X0; cy=cen[j][1]+Y0
        if a<14 or h<pitch*0.25 or not (ya-2<=cy<=yb+2) or cx<xa-4 or cx>xb+4: continue
        if h>pitch*0.75: continue                       # 行をまたぐ線（チェックの跳ね、罫線の残り）
        if h<pitch*0.3 and w<pitch*0.17: continue       # 小さいかけら（印刷の区切り点、罫線の残り）
        if x+X0>=xb-(xb-xa)*0.065: continue             # 右端のチェック印
        parts.append([x,y,x+w,y+h,[j]])
    parts.sort(key=lambda t:t[0])
    merged=[]
    for p in parts:      # 横に重なるかけらは1文字にまとめる
        if merged:
            q=merged[-1]; ov=min(q[2],p[2])-max(q[0],p[0])
            if ov>0.5*min(q[2]-q[0],p[2]-p[0]): q[0]=min(q[0],p[0]);q[1]=min(q[1],p[1]);q[2]=max(q[2],p[2]);q[3]=max(q[3],p[3]);q[4]+=p[4]; continue
        merged.append(p)
    return [(p[0]+X0,p[1]+Y0,p[2]+X0,p[3]+Y0,np.isin(lab[p[1]:p[3],p[0]:p[2]],p[4]).astype(np.uint8)) for p in merged]
if __name__=="__main__":
    doc=pdfio.open_pdf(PDF); out=sys.argv[1]
    for p in [int(a) for a in sys.argv[2:]]:
        g,dpi=pdfio.page_gray(doc,p-1); g,a=deskew(g,dpi)
        ys,xs,narrow,_=layout(g,dpi); gs=groups(xs,narrow,dpi); cl=clean(g,xs,ys,dpi); pitch=(ys[-1]-ys[0])/(len(ys)-1)
        im=cv2.cvtColor(255-cl*255,cv2.COLOR_GRAY2BGR); cnt=[]
        for k in range(len(ys)-1):
            for f in [q[:8] for q in gs[:2]]:
                ds=digits(cl,xs[f[0]],xs[f[-1]+1],ys[k],ys[k+1],pitch); cnt.append(len(ds))
                for d in ds: cv2.rectangle(im,(d[0]-1,d[1]-1),(d[2],d[3]),(0,0,255),1)
        print(p,"digit counts",np.bincount(cnt))
        c=im[ys[0]-10:ys[14], xs[gs[0][0]]-90:xs[gs[1][7]+1]+40]; r=g[ys[0]-10:ys[14], xs[gs[0][0]]-90:xs[gs[1][7]+1]+40]
        cv2.imencode(".png",np.hstack([c,cv2.cvtColor(r,cv2.COLOR_GRAY2BGR)]))[1].tofile(f"{out}/seg{p}.png")


