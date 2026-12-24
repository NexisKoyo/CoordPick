"""実際の帳票の字で追加学習し、別のページで測る。 python ft.py <学習ページ> <評価ページ>"""
import sys,os,json,torch,torch.nn.functional as F
sys.path.insert(0,os.path.dirname(__file__)); sys.path.insert(0,r"D:\proj\SokuryozuToCSV\proto\hw")
import rec
from rec import *
from train_digits import load,augment
W=r"D:\proj\SokuryozuToCSV\work\hw"
def samples(p,net):
    """正解と数字の数が合った項目から、(画像, 正解の数字) を集める。読み取りの途中を横取りする"""
    doc=pdfio.open_pdf(PDF); g,dpi=pdfio.page_gray(doc,p-1); g,a=deskew(g,dpi)
    got=[]; orig=rec.norm28
    def spy(m):
        t=orig(m); got.append(t); return t
    rec.norm28=spy; rows,_=read_page(g,dpi,net); rec.norm28=orig
    truth=[l.split() for l in open(rf"{W}\truth{p}.txt").read().split("\n") if l.strip()]
    X=[];Y=[];i=0
    # read_page は項目ごとに norm28 を順に呼ぶ。数字でないと判定された分もあるので、数が合う項目だけ使う
    it=iter(got)
    for k,row in enumerate(rows):
        for j in range(2):
            n=row[j].get("ncomp",None)
            tiles=[next(it) for _ in range(n)]
            tiles=[t for t in tiles if t is not None]
            a=truth[k][j].replace("-","").replace(".","")
            if len(tiles)==len(a):
                X+=tiles; Y+=[int(c) for c in a]
    return np.array(X,np.float32),np.array(Y)
if __name__=="__main__":
    tr=[int(v) for v in sys.argv[1].split(",")]; te=sys.argv[2]
    net=Net(); net.load_state_dict(torch.load(rf"{W}\digits_v2.pt")); net.eval()
    X=[];Y=[]
    for p in tr:
        x,y=samples(p,net); X.append(x); Y.append(y); print("page",p,"samples",len(y))
    X=np.concatenate(X); Y=np.concatenate(Y)
    rng=np.random.default_rng(2); mx,my=load(r"D:\proj\SokuryozuToCSV\data\public\mnist","train")
    idx=rng.choice(len(mx),12000,replace=False); RX=[];RY=[]
    for i in idx:
        t=augment(mx[i],rng)
        if t is not None: RX.append(t); RY.append(my[i])
    Xt=torch.tensor(np.concatenate([np.array(RX,np.float32)]+[X]*12)).unsqueeze(1); Yt=torch.tensor(np.concatenate([np.array(RY)]+[Y]*12),dtype=torch.long)
    torch.manual_seed(3); opt=torch.optim.Adam(net.parameters(),3e-4)
    for ep in range(4):
        net.train(); perm=torch.randperm(len(Xt))
        for i in range(0,len(Xt),128):
            b=perm[i:i+128]; xb=Xt[b]
            xb=torch.roll(xb,(int(torch.randint(-1,2,(1,))),int(torch.randint(-1,2,(1,)))),(2,3))
            loss=F.cross_entropy(net(xb),Yt[b]); opt.zero_grad(); loss.backward(); opt.step()
    net.eval(); out=rf"{W}\digits_ft_{sys.argv[1].replace(',','_')}.pt"; torch.save(net.state_dict(),out); print("saved",out)
