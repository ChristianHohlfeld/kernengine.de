import json,numpy as np
s=json.load(open('/home/claude/soll/soll2.json'))
def load(side):
    g=[x for x in s['kontaktmodell']['geome'] if x.get('netz')][side]; n=g['netz']
    P=np.array(n['punkte']); H=np.array(g['punkte'])[n['globalid']]   # body frame, home frame (world axes)
    # rotation body -> home: H = P @ R.T
    R,res,rk,sv=np.linalg.lstsq(P,H,rcond=None); R=R.T
    es=n['kanten_start']; e=n['kanten']
    nb=[]
    for i in range(len(P)):
        j=es[i]; l=[]
        while e[j]>=0: l.append(e[j]); j+=1
        nb.append(l)
    return P,H,R,nb,n['rbound']
if __name__=='__main__':
    for side in (0,1):
        P,H,R,nb,rb=load(side)
        print('side',side,'fit residual',np.abs(P@R.T-H).max(),'det',np.linalg.det(R))
        for name in ('stehen','vor_0.4','drehen_1.0'):
            r=next(l for l in s['laeufe'] if l['name']==name)
            n1=n=adj=far=nomatch=0; first_rank=[]
            for t in r['ticks'][100:]:
                pts=t['kontakt'][side]['punkte']
                if not pts: continue
                ids=[]
                for q in pts:
                    d=np.linalg.norm(H[:,:2]-np.array(q[:2]),axis=1); i=int(d.argmin())
                    if d[i]>3e-4: nomatch+=1
                    ids.append(i)
                n+=1; n1+=len(pts)==1
                for k,i in enumerate(ids[1:]):
                    adj+= i in nb[ids[0]]; far+= np.linalg.norm(H[i]-H[ids[0]])>=0.3*rb-1e-4
                    first_rank.append(nb[ids[0]].index(i) if i in nb[ids[0]] else -1)
            print('  %-10s ticks with contact %d, single point %d, extras adjacent to first %d, extras far enough %d, of %d extras; unmatched pts %d'%(name,n,n1,adj,far,len(first_rank),nomatch))
