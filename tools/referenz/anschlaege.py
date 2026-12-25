#!/usr/bin/env python3
"""Where the Micro Duck's own parts end a joint's travel (docs/selbstkalibrierung.md "Gesperrt").

The model's joint limits (robot_allcollisions.xml, range=) are not made by anything on the duck. This turns each joint
from 0 with the others at 0 and says the angle at which its moving side first touches the rest, by the parts' triangle
meshes, to a quarter degree - to 30 degrees past the model's limit. Pairs that touch at 0 already do not count, nor does
the battery (built ducks carry another).

  pip install mujoco trimesh python-fcl
  tools/referenz/anschlaege.py <microduck_rl>/src/mjlab_microduck/robot/microduck/robot_allcollisions.xml
"""
import sys

import mujoco
import numpy as np
import trimesh

m=mujoco.MjModel.from_xml_path(sys.argv[1]);d=mujoco.MjData(m)
def sub(b):
    s={b}
    for i in range(b+1,m.nbody):
        if m.body_parentid[i] in s: s.add(i)
    return s
def geoms(bodies):
    out=[]
    for g in range(m.ngeom):
        if m.geom_bodyid[g] in bodies and m.geom_dataid[g]>=0 and m.geom_contype[g]==0 and m.geom_conaffinity[g]==0:
            k=m.geom_dataid[g];n=m.mesh(k).name
            if n=="np_f970": continue
            v=m.mesh_vert[m.mesh_vertadr[k]:m.mesh_vertadr[k]+m.mesh_vertnum[k]];f=m.mesh_face[m.mesh_faceadr[k]:m.mesh_faceadr[k]+m.mesh_facenum[k]]
            out.append((g,n,trimesh.Trimesh(v,f,process=False)))
    return out
for name in "left_hip_yaw left_hip_roll left_hip_pitch left_knee left_ankle neck_pitch head_pitch head_yaw head_roll right_hip_yaw right_hip_roll right_knee right_ankle".split():
    j=m.joint(name);b=j.bodyid[0];mov=sub(b);fix=set(range(1,m.nbody))-mov
    A,B=trimesh.collision.CollisionManager(),trimesh.collision.CollisionManager();ga,gb=geoms(fix),geoms(mov)
    for M,G in((A,ga),(B,gb)):
        for g,n,t in G: M.add_object(f"{n}#{g}",t)
    def touch(deg):
        mujoco.mj_resetData(m,d);d.qpos[m.jnt_qposadr[j.id]]=np.radians(deg);mujoco.mj_forward(m,d)
        for M,G in((A,ga),(B,gb)):
            for g,n,t in G:
                T=np.eye(4);T[:3,:3]=d.geom_xmat[g].reshape(3,3);T[:3,3]=d.geom_xpos[g];M.set_transform(f"{n}#{g}",T)
        _,p=A.in_collision_other(B,return_names=True);return set(p)
    base=touch(0)|touch(1)|touch(-1);lo,hi=np.degrees(j.range);r=[]
    for way,lim in((-1,lo),(1,hi)):
        deg=0;hit=None
        while abs(deg)<abs(lim)+30:
            deg+=way*2;n=touch(deg)-base
            if n:
                x=deg-way*2
                while not (touch(x)-base): x+=way*0.25
                hit=(round(x,2),sorted({tuple(q.split('#')[0] for q in p) for p in touch(x)-base})[:2]);break
        r.append(hit)
    print(f"{name:16s} model {lo:6.0f}..{hi:4.0f}  parts low {r[0]}  high {r[1]}",flush=True)
