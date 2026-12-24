import json,sys
pts=json.load(open(sys.argv[1],encoding="utf8")); tot=[0,0]
for pg in [int(a) for a in sys.argv[2:]]:
    T=[l.split() for l in open(rf"D:\proj\SokuryozuToCSV\work\hw\truth{pg}.txt").read().split("\n") if l.strip()]
    R={p["row"]:p for p in pts if p["page"]==pg}; ok=n=0
    # 行は上から詰めて出るので、値のある行だけを順に対応させる
    rows=[R[k] for k in sorted(R)]; tr=[t for t in T if t!=["-","-"]]
    for p,t in zip(rows,tr):
        for j,key in ((0,"x_raw"),(1,"y_raw")):
            if t[j] in "?-": continue
            n+=1; ok+=(p[key]==t[j])
    print(pg,"rows",len(rows),"truth rows",len(tr),f"{ok}/{n}"); tot[0]+=ok; tot[1]+=n
print(tot)
