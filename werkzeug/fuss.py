import sys,json,numpy as np
def load(f): return {l["name"]:l for l in json.load(open(f))["laeufe"]}
S=load("/home/claude/soll/soll.json")
def stats(l):
    out=[]
    for side in (0,1):
        n=np.array([len(t["kontakt"][side]["punkte"]) for t in l["ticks"][100:]])
        pts=np.array([p[:5] for t in l["ticks"][100:] for p in t["kontakt"][side]["punkte"]])
        single=np.array([t["kontakt"][side]["punkte"][0][:5] for t in l["ticks"][100:] if len(t["kontakt"][side]["punkte"])==1])
        F=np.array([sum(p[3] for p in t["kontakt"][side]["punkte"]) for t in l["ticks"][100:]])
        # stance durations
        on=(n>0).astype(int); edges=np.flatnonzero(np.diff(on)); dur=np.diff(edges)*0.02
        s="frac 0/1/2/3+ pts %.2f %.2f %.2f %.2f | F mean %.2f max %.2f | single x %.1f±%.1f y %.1f±%.1f mm F %.2f depth %.2f mm | switches %d"%(
            (n==0).mean(),(n==1).mean(),(n==2).mean(),(n>=3).mean(),F.mean(),F.max(),
            *(1000*np.array([single[:,0].mean(),single[:,0].std(),single[:,1].mean(),single[:,1].std()]) if len(single) else [0,0,0,0]),
            single[:,3].mean() if len(single) else 0, -1000*single[:,4].mean() if len(single) else 0, len(edges))
        out.append(s)
    return out
for n in sys.argv[2:]:
    print(n)
    for tag,src in [("SOLL",S),("IST",load(sys.argv[1]))]:
        for side,s in enumerate(stats(src[n])): print("  %-4s %s %s"%(tag,"LR"[side],s))
