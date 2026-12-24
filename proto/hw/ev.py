import sys,json
def ev(p,d):
    t=[l.split() for l in open(rf"D:\proj\SokuryozuToCSV\work\hw\truth{p}.txt").read().split("\n") if l.strip()]
    r=json.load(open(f"{d}/read{p}.json")); ok=0;n=0;dig=0;dn=0;bad=[]
    for k,(tr,row) in enumerate(zip(t,r)):
        for j in range(2):
            a=tr[j].replace("-","").replace(".",""); b=row[j]["text"]; n+=1
            good=(a==b); ok+=good
            if len(a)==len(b): dn+=len(a); dig+=sum(x==y for x,y in zip(a,b))
            if not good: bad.append(f"{k+1}{'XY'[j]}:{tr[j]}→{row[j]['value']}")
        sg=[row[0]["sign"],row[1]["sign"]]
    print(p,f"field {ok}/{n}  digit(same length) {dig}/{dn}  rows both ok", sum(1 for tr,row in zip(t,r) if all(tr[j].replace('-','').replace('.','')==row[j]['text'] for j in range(2))),"/",len(t))
    print("  "," ".join(bad))
if __name__=="__main__":
    for p in sys.argv[2:]: ev(p,sys.argv[1])
