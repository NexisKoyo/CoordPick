import sys,cv2,numpy as np
sys.path.insert(0,r"D:\proj\SokuryozuToCSV\proto")
from sokuryo import pdfio
PDF=r"D:\proj\SokuryozuToCSV\sample\公図等転写図（資料図）.pdf"
def runs(mask,minlen=1):
    out=[];s=None
    for i,v in enumerate(list(mask)+[False]):
        if v and s is None: s=i
        if not v and s is not None:
            if i-s>=minlen: out.append((s,i))
            s=None
    return out
def lines(g,dpi):
    # ディザの点線を埋めてから、長い横線・縦線を取り出す
    b=cv2.GaussianBlur(g,(0,0),1.2)
    ink=(b<170).astype(np.uint8)
    L=int(dpi*0.5)
    h=cv2.morphologyEx(cv2.dilate(ink,np.ones((1,9),np.uint8)),cv2.MORPH_OPEN,np.ones((1,L),np.uint8))
    v=cv2.morphologyEx(cv2.dilate(ink,np.ones((9,1),np.uint8)),cv2.MORPH_OPEN,np.ones((L,1),np.uint8))
    return ink,h,v
def skew(h):
    n,lab,st,_=cv2.connectedComponentsWithStats(h,8)
    angs=[]
    for i in range(1,n):
        x,y,w,hh,a=st[i]
        if w<h.shape[1]*0.25: continue
        ys,xs=np.where(lab[y:y+hh,x:x+w]==i)
        k=np.polyfit(xs,ys,1)[0]; angs.append(np.degrees(np.arctan(k)))
    return float(np.median(angs)) if angs else 0.0
def deskew(g,dpi):
    ink,h,v=lines(g,dpi); a=skew(h)
    M=cv2.getRotationMatrix2D((g.shape[1]/2,g.shape[0]/2),a,1.0)
    return cv2.warpAffine(g,M,(g.shape[1],g.shape[0]),flags=cv2.INTER_LINEAR,borderValue=255),a
if __name__=="__main__":
    doc=pdfio.open_pdf(PDF)
    for p in [int(a) for a in sys.argv[1:]]:
        g,dpi=pdfio.page_gray(doc,p-1)
        g,a=deskew(g,dpi); print("skew",round(a,3))
        ink,h,v=lines(g,dpi)
        hp=h.sum(1); ys=[(a+b)//2 for a,b in runs(hp>g.shape[1]*0.3)]
        vp=v.sum(0); xs=[(a+b)//2 for a,b in runs(vp>g.shape[0]*0.2)]
        print(p,g.shape,"h",len(ys),ys[:6],"...",np.diff(ys)[:45].tolist())
        print(" v",len(xs),xs)

