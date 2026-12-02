import sys,json,numpy as np
S={l["name"]:l for l in json.load(open("/home/claude/soll/soll.json"))["laeufe"]}
I={l["name"]:l for l in json.load(open(sys.argv[1]))["laeufe"]}
n=sys.argv[2]; a,b=int(sys.argv[3]),int(sys.argv[4])
names="Lyaw Lroll Lpit Lknee Lank neckP headP headY headR Ryaw Rroll Rpit Rknee Rank".split()
def R(q):
    w,x,y,z=q; return np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])
def rpy(t):
    r=R(t["q"]); return np.array([np.arctan2(r[2,1],r[2,2]),-np.arcsin(r[2,0]),np.arctan2(r[1,0],r[0,0])])
def con(t,flt):
    out=[]
    for s in (0,1):
        P=[p for p in t["kontakt"][s]["punkte"] if (p[3]>1e-6 or not flt)]
        out.append("%d:%5.2fN"%(len(P),sum(p[3] for p in P)))
    return " ".join(out)
print("tick  z_S     z_I    | roll_S  roll_I | pitch_S pitch_I | yaw_S   yaw_I  | contact S (L R)     | contact I (L R)")
for k in range(a,b):
    s,i=S[n]["ticks"][k],I[n]["ticks"][k]; x,y=rpy(s),rpy(i)
    print("%3d  %.4f %.4f | %+.4f %+.4f | %+.4f %+.4f | %+.4f %+.4f | %s | %s"%(k,s["p"][2],i["p"][2],x[0],y[0],x[1],y[1],x[2],y[2],con(s,False),con(i,True)))
print("joint angle I-S per tick (mrad):"); print("     "+" ".join("%5s"%x for x in names))
for k in range(a,b):
    g=1000*(np.array(I[n]["ticks"][k]["gelenk"])-np.array(S[n]["ticks"][k]["gelenk"])); print("%3d  "%k+" ".join("%+5.0f"%x for x in g))
print("joint angle S (mrad):")
for k in range(a,b,2):
    g=1000*np.array(S[n]["ticks"][k]["gelenk"]); print("%3d  "%k+" ".join("%+5.0f"%x for x in g))
