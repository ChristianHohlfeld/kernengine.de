import sys,json,importlib.util,numpy as np,glob
spec=importlib.util.spec_from_file_location("v","/home/claude/kernengine.de/tools/referenz/vergleich.py"); v=importlib.util.module_from_spec(spec); spec.loader.exec_module(v)
K=dict(stehen=["hoehe","gelenk_rms","tempo_rms","aktion_rms","rumpf_drehung_rms"],**{n:["hoehe","tempo_vor","gelenk_rms","tempo_rms","aktion_rms","rumpf_drehung_rms"] for n in ("vor_0.2","vor_0.4")},**{"drehen_1.0":["hoehe","drehrate","gelenk_rms","tempo_rms","aktion_rms","rumpf_drehung_rms"]})
def table(runs_by_name,title):
    print(title)
    for n,ks in K.items():
        ms=[v.run_metrics(r,0.02) for r in runs_by_name[n]]
        print("  %-10s"%n," | ".join("%s %.4f ±%.4f [%.4f..%.4f]"%(k.replace("_rms","").replace("rumpf_drehung","rumpf"),np.mean([m[k] for m in ms]),np.std([m[k] for m in ms]),min(m[k] for m in ms),max(m[k] for m in ms)) for k in ks))
for a in sys.argv[1:]:
    if a.endswith(".json"):   # SOLL with streuung
        d=json.load(open(a)); rb={n:[next(l for l in d["laeufe"] if l["name"]==n)]+d["streuung"][n] for n in K}
        table(rb,"SOLL "+a)
    else:
        fs=sorted(glob.glob("/home/claude/build/%s_[0-9].json"%a)); ds=[json.load(open(f)) for f in fs]
        table({n:[next(l for l in d["laeufe"] if l["name"]==n) for d in ds] for n in K},"IST %s (%d)"%(a,len(fs)))
