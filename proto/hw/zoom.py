import sys
sys.path.insert(0,r"D:\proj\SokuryozuToCSV\proto\hw")
from hw import *
doc=pdfio.open_pdf(PDF); p=int(sys.argv[2]); a0,a1=int(sys.argv[3]),int(sys.argv[4])
g,dpi=pdfio.page_gray(doc,p-1); g,a=deskew(g,dpi); ys,xs,narrow,_=layout(g,dpi); gs=groups(xs,narrow,dpi)
c=g[ys[a0-1]-6:ys[a1]+6, xs[gs[0][0]-1]-6:xs[gs[1][7]+1]+30]
c=cv2.resize(c,None,fx=1.6,fy=1.6,interpolation=cv2.INTER_CUBIC); cv2.imencode(".png",c)[1].tofile(sys.argv[1])
