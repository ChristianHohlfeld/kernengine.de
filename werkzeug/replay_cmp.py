import sys,json,numpy as np
S={l["name"]:l for l in json.load(open("/home/claude/soll/soll.json"))["laeufe"]}
I={l["name"]:l for l in json.load(open(sys.argv[1]))["laeufe"]}
names="Lyaw Lroll Lpit Lknee Lank neckP headP headY headR Ryaw Rroll Rpit Rknee Rank".split()
def R(q):
    w,x,y,z=q; return np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])
def rpy(t):
    r=R(t["q"]); return np.array([np.arctan2(r[2,1],r[2,2]),-np.arcsin(r[2,0]),np.arctan2(r[1,0],r[0,0])])
for n in sys.argv[2:]:
    s,i=S[n]["ticks"],I[n]["ticks"]
    for shift in (-1,0,1):
        m=min(len(s),len(i))-2
        da=max(np.abs(np.array(s[k]["aktion"])-np.array(i[k+shift]["aktion"])).max() for k in range(1,m))
        print(n,"shift",shift,"max action diff",round(float(da),5))
    print("  t[s]   z_S    z_I   | roll_S roll_I | pitch_S pitch_I | yaw_S yaw_I | x_S x_I | joint err max (which)")
    for k in list(range(0,60,4))+list(range(60,200,10)):
        a,b=rpy(s[k]),rpy(i[k]); g=np.array(i[k]["gelenk"])-np.array(s[k]["gelenk"]); j=int(np.abs(g).argmax())
        print("  %.2f  %.4f %.4f | %+.4f %+.4f | %+.4f %+.4f | %+.4f %+.4f | %+.4f %+.4f | %+.4f %s"%(k*0.02,s[k]["p"][2],i[k]["p"][2],a[0],b[0],a[1],b[1],a[2],b[2],s[k]["p"][0],i[k]["p"][0],g[j],names[j]))
