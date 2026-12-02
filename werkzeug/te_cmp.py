import json,numpy as np,sys
d=json.load(open("/home/claude/soll/servo/soll.json")); S={l["name"]:l for l in d["laeufe"]}
runs={}; cur=None
for line in open(sys.argv[1]):
    if line.startswith("RUN"): cur=line.split()[1]; runs[cur]=[]; continue
    runs[cur].append([float(x) for x in line.split()])
names="Lyaw Lroll Lpit Lknee Lank neckP headP headY headR Ryaw Rroll Rpit Rknee Rank".split()
for run in ("vor_0.4","drehen_1.0"):
    a=np.array(runs[run]); ids=[]
    for x in a[:,0]:
        if x not in ids: ids.append(x)
    N=int(sys.argv[2])
    te_s=np.array([S[run]["ticks"][k]["servo"]["te"] for k in range(2,N)]); fl_s=np.array([S[run]["ticks"][k]["servo"]["reibung"] for k in range(2,N)]); tm_s=np.array([S[run]["ticks"][k]["servo"]["tm"] for k in range(2,N)])
    te_k=np.array([[a[a[:,0]==ids[j]][4*k+3][5] for j in range(14)] for k in range(2,N)]); fl_k=np.array([[a[a[:,0]==ids[j]][4*k+3][6] for j in range(14)] for k in range(2,N)]); tm_k=np.array([[a[a[:,0]==ids[j]][4*k+3][4] for j in range(14)] for k in range(2,N)])
    print(run,"ticks 2..%d: rms te S %.1f K %.1f diff %.1f | budget mean S %.1f K %.1f diff rms %.1f | tm rms S %.1f K %.1f diff %.1f (N*mm)"%(N,1000*np.sqrt((te_s**2).mean()),1000*np.sqrt((te_k**2).mean()),1000*np.sqrt(((te_s-te_k)**2).mean()),1000*fl_s.mean(),1000*fl_k.mean(),1000*np.sqrt(((fl_s-fl_k)**2).mean()),1000*np.sqrt((tm_s**2).mean()),1000*np.sqrt((tm_k**2).mean()),1000*np.sqrt(((tm_s-tm_k)**2).mean())))
    print("   per joint te diff rms:"," ".join("%s %.0f"%(n,1000*x) for n,x in zip(names,np.sqrt(((te_s-te_k)**2).mean(0)))))
