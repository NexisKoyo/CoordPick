import sys,cv2,numpy as np,json,os
sys.path.insert(0,os.path.dirname(__file__))
from grid import *
def layout(g,dpi):
    """記入枠の位置。戻り値: 行の境界 ys、縦線の位置 xs、狭いマスの番号"""
    mm=dpi/25.4
    b=cv2.GaussianBlur(g,(0,0),3.0); ink=(b<225).astype(np.uint8); L=int(dpi*0.5)
    h=cv2.morphologyEx(ink,cv2.MORPH_OPEN,np.ones((1,L),np.uint8)); v=cv2.morphologyEx(ink,cv2.MORPH_OPEN,np.ones((L,1),np.uint8))
    W=g.shape[1]
    hy=[(a+b)//2 for a,b in runs(h[:,int(W*0.35):int(W*0.9)].sum(1)>W*0.55*0.5)]
    d=[b-a for a,b in zip(hy,hy[1:]) if 4*mm<=b-a<=6.5*mm]
    if len(d)<5: return None
    pitch=float(np.median(d))
    # 表の下端: 行の間隔で並ぶ線のうち最も下
    reg=[hy[i+1] for i in range(len(hy)-1) if abs(hy[i+1]-hy[i]-pitch)<pitch*0.15]
    B=max(reg)
    for _ in range(3):      # 間隔を、下端から格子に乗る線で合わせ直す
        ks=[(round((B-y)/pitch),y) for y in hy if y<B and abs((B-y)/pitch-round((B-y)/pitch))<0.12 and (B-y)/pitch<=30]
        if len(ks)>=5: pitch=float(np.polyfit([k for k,_ in ks],[B-y for _,y in ks],1)[0])
    # 縦線は、行の間隔で並ぶ範囲の下半分で探す（上は薄れていることがある）。上端は狭いマスの縦線の上端
    lo=int(B-15*pitch)
    xs=[(a+b)//2 for a,b in runs(v[lo:B].sum(0)>(B-lo)*0.5)]
    narrow=[i for i in range(len(xs)-1) if 2.5*mm<=xs[i+1]-xs[i]<=4.6*mm]
    # 上端: 行の中ほどの黒さ（狭いマスの縦線が通っている）が急に落ちる所まで
    if not narrow: return None
    xa,xb=xs[narrow[0]],xs[narrow[-1]+1]
    dark=(g[:,xa:xb]<200).mean(1); mids=[]
    for k in range(1,80):
        y=B-k*pitch
        if y<0: break
        mids.append(dark[int(y+pitch*0.3):int(y+pitch*0.7)].mean())
    base=float(np.median(mids[:10])); n=len(mids)
    for k,m in enumerate(mids):
        if m<base*0.35: n=k; break
    T=B-n*pitch
    near=[t for t in hy if abs(t-T)<pitch*0.25]
    if near: T=min(near,key=lambda t:abs(t-T))
    pitch=(B-T)/n
    ys=[]
    for k in range(n+1):
        y=T+k*pitch; near=[t for t in hy if abs(t-y)<pitch*0.2]
        ys.append(int(round(min(near,key=lambda t:abs(t-y)) if near else y)))
    return ys,xs,narrow,(h,v)
def groups(xs,narrow,dpi):
    """狭いマスの並びを、符号欄（広いマス）で区切って項目ごとにまとめる"""
    gs=[];cur=[]
    for i in range(len(xs)-1):
        if i in narrow: cur.append(i)
        else:
            if len(cur)>=5: gs.append(cur)
            cur=[]
    if len(cur)>=5: gs.append(cur)
    return gs
if __name__=="__main__":
    doc=pdfio.open_pdf(PDF); out=sys.argv[1]; os.makedirs(out,exist_ok=True)
    for p in [int(a) for a in sys.argv[2:]]:
        g,dpi=pdfio.page_gray(doc,p-1); g,a=deskew(g,dpi)
        ys,xs,narrow,_=layout(g,dpi); gs=groups(xs,narrow,dpi)
        print(p,"rows",len(ys)-1,"y",ys[0],ys[-1],"groups",[(xs[q[0]],xs[q[-1]+1],len(q)) for q in gs])
        im=cv2.cvtColor(g,cv2.COLOR_GRAY2BGR)
        for y in ys: cv2.line(im,(xs[gs[0][0]]-80,y),(xs[gs[1][-1]+1],y),(0,0,255),1)
        for q in gs[:2]:
            for i in q+[q[-1]+1]: cv2.line(im,(xs[i],ys[0]),(xs[i],ys[-1]),(255,0,0),1)
        c=im[ys[0]-70:ys[-1]+10, xs[gs[0][0]]-90:xs[gs[1][-1]+1]+10]
        half=c.shape[0]//2
        cv2.imencode(".png",np.hstack([c[:half],c[half:half*2]]))[1].tofile(f"{out}/lay{p}.png")







