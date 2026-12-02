import json,sys,numpy as np
soll=json.load(open('/home/claude/soll/soll.json')); ist=json.load(open(sys.argv[1])); name=sys.argv[2] if len(sys.argv)>2 else 'stehen'
np.set_printoptions(precision=4,suppress=True,linewidth=220)
for tag,d in (('SOLL',soll),('IST',ist)):
    r=next(l for l in d['laeufe'] if l['name']==name); t=r['ticks'][100:]
    g=np.array([x['gelenk'] for x in t]); v=np.array([x['tempo'] for x in t]); a=np.array([x['aktion'] for x in t]); w=np.array([x['w'] for x in t]); p=np.array([x['p'] for x in t])
    print(tag, name, 'ticks', len(t))
    print('  gelenk mean', g.mean(0)); print('  gelenk std ', g.std(0)); print('  tempo  std ', v.std(0)); print('  aktion mean', a.mean(0)); print('  aktion std ', a.std(0))
    print('  w std', w.std(0), 'p mean', p.mean(0), 'p std', p.std(0))
    # dominant frequency of w
    for k,ax in enumerate('xyz'):
        s=np.abs(np.fft.rfft(w[:,k]-w[:,k].mean())); f=np.fft.rfftfreq(len(w),0.02); i=s.argmax(); print('  w%s peak %.2f Hz amp %.4f'%(ax,f[i],2*s[i]/len(w)),end='')
    print()
    if 'kontakt' in t[0]:
        for side in (0,1):
            n=[len([q for q in x['kontakt'][side]['punkte'] if q[3]>1e-6]) for x in t]; F=[sum(q[3] for q in x['kontakt'][side]['punkte']) for x in t]
            cop=np.array([np.sum([[q[0]*q[3],q[1]*q[3]] for q in x['kontakt'][side]['punkte']],axis=0)/max(sum(q[3] for q in x['kontakt'][side]['punkte']),1e-9) for x in t if x['kontakt'][side]['punkte']])
            print('  Fuss %d: Punkte %.2f  Kraft %.3f +- %.3f  Druckpunkt mm %s +- %s'%(side,np.mean(n),np.mean(F),np.std(F),1000*cop.mean(0),1000*cop.std(0)))
