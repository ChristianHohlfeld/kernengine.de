import json,sys
def diff(x,y,path,out):
    if isinstance(x,dict):
        for k in x:
            if k not in y: out.append((path+'/'+k,'missing')); continue
            diff(x[k],y[k],path+'/'+k,out)
    elif isinstance(x,list):
        if len(x)!=len(y): out.append((path,'len %d %d'%(len(x),len(y)))); return
        for i,(p,q) in enumerate(zip(x,y)): diff(p,q,path+'[%d]'%i,out)
    else:
        if x!=y: out.append((path,x,y))
a=json.load(open(sys.argv[1])); b=json.load(open(sys.argv[2]))
for k in a:
    if k in('skala','schritt_hz'): continue
    if k=='laeufe':
        for la,lb in zip(a[k],b[k]):
            first=None
            for i,(ta,tb) in enumerate(zip(la['ticks'],lb['ticks'])):
                o=[]; diff(ta,tb,'',o)
                if o: first=(i,o[:2]); break
            print(' lauf %-11s %s'%(la['name'],'gleich (%d Ticks)'%len(la['ticks']) if first is None else 'erste Abweichung Tick %d: %s'%first))
    else:
        o=[]; diff(a[k],b[k],k,o)
        if o: print(' %s: %d Abweichungen, erste %s'%(k,len(o),o[0]))
