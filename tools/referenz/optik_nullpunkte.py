#!/usr/bin/env python3
"""Can a phone find every joint's zero? (kern/docs/selbstkalibrierung.md "Der optische Weg")

The duck lies limp on its back, a 12 mm tag sits on each part that shows a flat spot, a phone takes four slanted
pictures from around it. One solver finds all fourteen joint offsets at once, with the cameras' places, the focal
length, the lens distortion and where each tag really sits. It is given pictures whose truth it does not know: made
with printed parts that are off, tags off their seats, gear play, the servo's steps, a distorting lens and noise.
Prints, per kind of error, how far the found zeros are from the true ones.

  pip install mujoco numpy scipy
  tools/referenz/optik_nullpunkte.py <microduck_rl>/src/mjlab_microduck/robot/microduck/robot_allcollisions.xml
"""
import sys

import mujoco
import numpy as np
from scipy.optimize import least_squares

rng=np.random.default_rng(3)
m=mujoco.MjModel.from_xml_path(sys.argv[1]);d=mujoco.MjData(m)
J=[m.joint(i) for i in range(m.njnt) if m.jnt_type[i]==3]
names=[j.name for j in J];adr=[m.jnt_qposadr[j.id] for j in J];n=len(J)
back=np.array([np.cos(-np.pi/4),0,np.sin(-np.pi/4),0])
def pose(q,trunk=np.zeros(6)):
    mujoco.mj_resetData(m,d);d.qpos[:3]=[0,0,.05]+trunk[:3];r=np.zeros(4);mujoco.mju_axisAngle2Quat(r,trunk[3:]/(np.linalg.norm(trunk[3:])+1e-15),np.linalg.norm(trunk[3:]));b=np.zeros(4);mujoco.mju_mulQuat(b,r,back);d.qpos[3:7]=b
    for a,v in zip(adr,q): d.qpos[a]=v
    mujoco.mj_forward(m,d)
rest=np.zeros(n)
for k,v in {"left_hip_pitch":-26,"left_knee":0,"left_ankle":26,"right_hip_pitch":26,"right_ankle":-26,"left_hip_roll":-8,"right_hip_roll":8,"neck_pitch":5}.items(): rest[names.index(k)]=np.radians(v)
pose(rest)
vis=[g for g in range(m.ngeom) if m.geom_dataid[g]>=0 and m.geom_contype[g]==0 and m.geom_conaffinity[g]==0]
grp=np.ones(6,np.uint8)
def cams(kind):
    c=d.xpos[1].copy()+[-.03,0,0]
    if kind=="one": A=[(0,90)]
    elif kind=="holder+turn": A=[(a,55) for a in range(0,360,90)]
    else: A=[(a,e) for e in(35,65) for a in range(0,360,45)]
    out=[]
    for az,el in A:
        az,el=np.radians(az),np.radians(el);p=c+.40*np.array([np.cos(el)*np.cos(az),np.cos(el)*np.sin(az),np.sin(el)])
        z=(c-p)/np.linalg.norm(c-p);x=np.cross(z,[0,0,1.]);x=x/np.linalg.norm(x) if np.linalg.norm(x)>1e-3 else np.array([1.,0,0]);out.append((p,np.array([x,np.cross(z,x),z])))
    return out
SIDE=.012
def tags(views):
    """The best flat, visible spot of every body: a 12 mm square whose corners all see the camera, in most views."""
    T={}
    for b in range(1,m.nbody):
        best=None
        for g in vis:
            if m.geom_bodyid[g]!=b: continue
            k=m.geom_dataid[g];f=m.mesh_face[m.mesh_faceadr[k]:m.mesh_faceadr[k]+m.mesh_facenum[k]];v=m.mesh_vert[m.mesh_vertadr[k]:m.mesh_vertadr[k]+m.mesh_vertnum[k]]
            R=d.geom_xmat[g].reshape(3,3);w=v@R.T+d.geom_xpos[g]
            t=w[f];nr=np.cross(t[:,1]-t[:,0],t[:,2]-t[:,0]);ar=np.linalg.norm(nr,axis=1);ok=ar>1e-9
            t,nr,ar=t[ok],nr[ok]/ar[ok,None],ar[ok]
            for i in rng.choice(len(t),min(150,len(t)),p=ar/ar.sum()):
                u=rng.dirichlet([1,1,1]);c=u@t[i];N=nr[i];a=np.cross(N,[0,0,1.]);a=a if np.linalg.norm(a)>.1 else np.cross(N,[1.,0,0]);a/=np.linalg.norm(a);e=np.cross(N,a)
                cor=np.array([c+N*.0008+SIDE/2*(s*a+q*e) for s,q in((-1,-1),(1,-1),(1,1),(-1,1))])
                gi=np.zeros(1,np.int32)
                # flat: straight behind every corner lies the part itself, close
                if any(not(0<=mujoco.mj_ray(m,d,x,-N,grp,1,-1,gi)<.003 and m.geom_bodyid[gi[0]]==b) for x in cor): continue
                seen=[]
                for vi,(p,Rc) in enumerate(views):
                    cs=[(p-x)@N/np.linalg.norm(p-x) for x in cor]
                    if min(cs)<.35: continue
                    if all(mujoco.mj_ray(m,d,x+N*.0005,(p-x)/np.linalg.norm(p-x),grp,1,-1,gi)<0 for x in cor): seen.append((vi,min(cs)))
                s=sum(x[1] for x in seen)
                if s>0 and (best is None or s>best[0]): best=(s,cor,[x[0] for x in seen])
        T[b]=best
    return T
def rot(v):
    a=np.linalg.norm(v)
    if a<1e-12: return np.eye(3)
    k=v/a;K=np.array([[0,-k[2],k[1]],[k[2],0,-k[0]],[-k[1],k[0],0]]);return np.eye(3)+np.sin(a)*K+(1-np.cos(a))*K@K
# a plain chain, taken from the model: every body's place in its parent and its joint's axis (so parts can be made wrong)
mujoco.mj_resetData(m,d);mujoco.mj_forward(m,d)
par=m.body_parentid.copy();BP=m.body_pos.copy();BQ=np.zeros((m.nbody,3,3))
for b in range(m.nbody): r=np.zeros(9);mujoco.mju_quat2Mat(r,m.body_quat[b]);BQ[b]=r.reshape(3,3)
JB={j.bodyid[0]:(i,m.jnt_axis[j.id].copy(),m.jnt_pos[j.id].copy()) for i,j in enumerate(J)}
def chain(q,dp=None,dr=None):
    R=[np.eye(3)]*m.nbody;p=[np.zeros(3)]*m.nbody
    for b in range(2,m.nbody):
        P=par[b];pb=BP[b]+(dp[b] if dp is not None else 0);Rb=BQ[b]@(rot(dr[b]) if dr is not None else np.eye(3))
        p[b]=p[P]+R[P]@pb;R[b]=R[P]@Rb
        if b in JB:
            i,ax,jp=JB[b];r=rot(ax*q[i]);p[b]=p[b]+R[b]@(jp-r@jp);R[b]=R[b]@r
    return R,p
def session(views_kind,seed,seat_mm,seat_deg,print_mm,print_deg,px=.3,play_deg=1.5,k1=.03,off_deg=12):
    g=np.random.default_rng(seed)
    pose(rest);W=cams(views_kind);T=tags(W);B=[(b,t) for b,t in T.items() if t]
    R1=d.xmat[1].reshape(3,3).copy();p1=d.xpos[1].copy()
    loc=[((t[1]-d.xpos[b])@d.xmat[b].reshape(3,3)) for b,t in B]
    cam=[(R1.T@(p-p1),Rc@R1) for p,Rc in W]           # cameras in the trunk's frame
    # --- the truth
    e=np.radians(g.uniform(-off_deg,off_deg,n))        # the joints' zeros: what is looked for
    # limp in its play: the part stands anywhere in +-play/2 of what the servo reads
    reading=rest+e+np.radians(g.uniform(-play_deg/2,play_deg/2,n))*1.0;reading=np.round(reading/(2*np.pi/4096))*(2*np.pi/4096)
    dp=g.normal(0,print_mm*1e-3,(m.nbody,3));dr=np.radians(g.normal(0,print_deg,(m.nbody,3)))
    R,p=chain(rest,dp,dr);F=2900*(1+g.normal(0,.03));K1=g.normal(0,k1)
    ob=[];ix=[]
    for i,(b,t) in enumerate(B):
        L=loc[i];c=L.mean(0);S=(L-c)@rot(np.radians(g.normal(0,seat_deg,3))).T+c+g.normal(0,seat_mm*1e-3,3)
        X=S@R[b].T+p[b]
        for v in t[2]:
            cp,cR=cam[v];cp=cp+0;Y=(X-cp)@cR.T;u=Y[:,:2]/Y[:,2:];r2=(u**2).sum(1,keepdims=True)
            ob.append(F*u*(1+K1*r2)+g.normal(0,px,(4,2)));ix.append((i,b,v))
    ob=np.array(ob)
    # --- the solver: knows the model, the tags' seats, the readings; not e, cameras, focal length, distortion, seats' errors
    nb=len(B);nv=len(cam);iseat=n;icam=n+6*nb;il=icam+6*nv
    ss=np.r_[np.full(3,max(seat_mm,.05)*1e-3),np.full(3,np.radians(max(seat_deg,.05)))]
    x0=np.zeros(il+2);g2=np.random.default_rng(seed+99)
    cam0=[(cp+g2.normal(0,.02,3),rot(g2.normal(0,.05,3))@cR) for cp,cR in cam]   # (a tag's own picture gives a start this good)
    def res(x):
        R,p=chain(reading-x[:n]);out=np.empty((len(ix),4,2));f=2900*(1+x[il]*.03)
        Xw={}
        for i,(b,t) in enumerate(B):
            o=x[iseat+6*i:iseat+6*i+6]*ss;L=loc[i];c=L.mean(0);Xw[i]=((L-c)@rot(o[3:]).T+c+o[:3])@R[b].T+p[b]
        C=[(cam0[v][0]+x[icam+6*v:icam+6*v+3]*.02,rot(x[icam+6*v+3:icam+6*v+6]*.05)@cam0[v][1]) for v in range(nv)]
        for a,(i,b,v) in enumerate(ix):
            Y=(Xw[i]-C[v][0])@C[v][1].T;u=Y[:,:2]/Y[:,2:];out[a]=(f*u*(1+x[il+1]*.03*(u**2).sum(1,keepdims=True))-ob[a])/px
        # (soft: beyond 3 px of the errors above something else is wrong - a robust loss keeps one bad tag from pulling)
        return np.r_[out.ravel(),x[iseat:icam],x[il:],x[:n]/np.radians(20)]
    sol=least_squares(res,x0,method="trf",x_scale="jac",max_nfev=60)
    err=np.degrees(sol.x[:n]-e)
    H=sol.jac.T@sol.jac;sd=np.degrees(np.sqrt(np.diag(np.linalg.inv(H)))[:n])
    chi=float((sol.fun**2).sum()/max(1,len(sol.fun)-len(sol.x)))
    return err,sd,chi,[m.body(b).name for b in T if not T[b]]
if __name__=="__main__":
    for title,a in (("only what the camera does",("holder+turn",0,0,0,0,.3,0,.03)),("+ gear play 1.5 deg",("holder+turn",0,0,0,0,.3,1.5,.03)),
                    ("+ printed parts 0.1 mm/0.1 deg",("holder+turn",0,0,.1,.1,.3,1.5,.03)),("+ tags in printed seats 0.1 mm/0.2 deg",("holder+turn",.1,.2,.1,.1,.3,1.5,.03)),
                    ("+ tags stuck by hand 0.5 mm/1 deg",("holder+turn",.5,1.,.1,.1,.3,1.5,.03))):
        E=[];C=[]
        for s in range(4):
            er,sd,chi,no=session(a[0],s,*a[1:]);E.append(er);C.append(chi)
        E=np.abs(np.array(E));print(f"{title:42s} mean {E.mean():.2f}  95% {np.percentile(E,95):.2f}  worst {E.max():.2f} deg ({names[int(E.max(0).argmax())]})  chi2 {np.mean(C):.2f}",flush=True)
