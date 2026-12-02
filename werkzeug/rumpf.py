import sys,json,numpy as np
def load(f): return {l["name"]:l for l in json.load(open(f))["laeufe"]}
S=load("/home/claude/soll/soll.json")
def quat_rot_inv(q,v):
    w,x,y,z=q; R=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]]); return R.T@v
def stats(l):
    t=l["ticks"][100:]
    wb=np.array([quat_rot_inv(x["q"],np.array(x["w"])) for x in t])
    g=np.array([x["gelenk"] for x in t]); a=np.array([x["aktion"] for x in t]); sp=np.array([x["tempo"] for x in t])
    # gait frequency from left hip pitch (index?) use dominant FFT of each joint
    f=np.fft.rfftfreq(len(g),0.02); F=np.abs(np.fft.rfft(g-g.mean(0),axis=0)); dom=f[np.argmax(F.sum(1)[1:])+1]
    z=np.array([x["p"][2] for x in t])
    return wb.std(0), np.abs(wb).mean(0), dom, g.std(0), g.mean(0), sp.std(0), z.std()
for n in ("stehen","vor_0.2","vor_0.4","drehen_1.0"):
    print(n)
    for tag,src in [("SOLL",S)]+[(f,load(f)) for f in sys.argv[1:]]:
        w,wa,dom,gs,gm,ss,zs=stats(src[n])
        print("  %-10s w_body rms x/y/z %.3f %.3f %.3f  gait %.2f Hz  z-std %.2f mm"%(tag[:10],*w,dom,zs*1000))
        print("     gelenk std", " ".join("%.3f"%x for x in gs))
        print("     gelenk mean"," ".join("%+.3f"%x for x in gm))
