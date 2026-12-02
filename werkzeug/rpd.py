# open-loop distance: Kern replaying the reference's actions, first N ticks
import sys,json,numpy as np
S={l["name"]:l for l in json.load(open("/home/claude/soll/soll.json"))["laeufe"]}
def R(q):
    w,x,y,z=q; return np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])
def rpy(t):
    r=R(t["q"]); return np.array([np.arctan2(r[2,1],r[2,2]),-np.arcsin(r[2,0]),np.arctan2(r[1,0],r[0,0])])
N=int(sys.argv[1])
for f in sys.argv[2:]:
    I={l["name"]:l for l in json.load(open(f))["laeufe"]}
    out=[]
    for n in ("stehen","vor_0.2","vor_0.4","drehen_1.0"):
        s,i=S[n]["ticks"][:N],I[n]["ticks"][:N]
        z=1000*np.array([a["p"][2]-b["p"][2] for a,b in zip(i,s)])
        e=1000*np.array([rpy(a)-rpy(b) for a,b in zip(i,s)])
        g=1000*np.array([np.array(a["gelenk"])-np.array(b["gelenk"]) for a,b in zip(i,s)])
        out.append("%s z %.2f mm rpy %.0f/%.0f/%.0f gel %.0f mrad"%(n[:6],np.sqrt((z**2).mean()),*np.sqrt((e**2).mean(0)),np.sqrt((g**2).mean())))
    print("%-12s"%f.split("/")[-1][:-5]," | ".join(out))
