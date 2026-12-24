import json,sys
tot=[0,0,0,0]
for pg in [int(a) for a in sys.argv[2:]]:
    T=[l.split() for l in open(rf"D:\proj\SokuryozuToCSV\work\hw\truth{pg}.txt").read().split("\n") if l.strip()]
    P=json.load(open(sys.argv[1]+f"/read{pg}.json")); assert len(T)==40,(pg,len(T))
    ok=n=fp=blank=0; bad=[]
    for k,(r,t) in enumerate(zip(P,T)):
        for j in (0,1):
            v=r[j]["value"]
            if t[j]=="?": continue
            if t[j]=="-":
                blank+=1; fp+=(v!=""); continue
            n+=1; ok+=(v==t[j])
            if v!=t[j]: bad.append(f"{k+1}{'XY'[j]}:{t[j]}>{v}")
    print(pg,f"{ok}/{n} ({100*ok//max(n,1)}%)  blank fields with a reading {fp}/{blank}")
    print("   "," ".join(bad))
    tot[0]+=ok;tot[1]+=n;tot[2]+=fp;tot[3]+=blank
print("total",tot)
