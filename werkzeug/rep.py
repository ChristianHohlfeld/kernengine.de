import sys,json,importlib.util,numpy as np
spec=importlib.util.spec_from_file_location("v","/home/claude/kernengine.de/tools/referenz/vergleich.py"); v=importlib.util.module_from_spec(spec); spec.loader.exec_module(v)
S={"stehen":dict(hoehe=.1156,gelenk_rms=.0447,tempo_rms=.0060,aktion_rms=.0634,rumpf_drehung_rms=.0413),
   "vor_0.2":dict(hoehe=.1186,tempo_vor=.0701,gelenk_rms=.1092,tempo_rms=1.2103,aktion_rms=.2106,rumpf_drehung_rms=.9220),
   "vor_0.4":dict(hoehe=.1198,tempo_vor=.1701,gelenk_rms=.1407,tempo_rms=1.5963,aktion_rms=.2594,rumpf_drehung_rms=.9507),
   "drehen_1.0":dict(hoehe=.1207,drehrate=1.2917,gelenk_rms=.1366,tempo_rms=1.4351,aktion_rms=.2361,rumpf_drehung_rms=1.5772)}
G=dict(hoehe=.003,tempo_vor=.1,drehrate=.1,gelenk_rms=.15,tempo_rms=.2,aktion_rms=.2,rumpf_drehung_rms=.25)
for f in sys.argv[1:]:
    d=json.load(open(f)); print(f.split('/')[-1])
    for l in d["laeufe"]:
        m=v.run_metrics(l,0.02)
        if l["name"] in S:
            out=[]
            for k,sv in S[l["name"]].items():
                dev=abs(m[k]-sv) if k=="hoehe" else abs(m[k]-sv)/sv
                out.append("%s %.4f/%.4f %s"%(k.replace("_rms","").replace("rumpf_drehung","rumpf"),m[k],sv,"ok" if dev<=G[k] else "X%.2f"%dev))
            c=v.foot_contact_metrics(l,0.02)
            print("  %-10s"%l["name"]," | ".join(out)," | pts %.1f/%.1f tiefe %.2f/%.2f mm hebel %.1f/%.1f"%(c[0]["punkte"],c[1]["punkte"],1000*c[0].get("tiefe",0),1000*c[1].get("tiefe",0),1000*c[0].get("hebel",0),1000*c[1].get("hebel",0)))
        elif l["name"].startswith("rollen"):
            p=np.array([t["p"] for t in l["ticks"]]); print("  rollen     Weg 4s %.3f (SOLL 0.468) 8s %.3f (SOLL 1.053) tempo_rms %.3f (0.877)"%(np.hypot(*(p[199,:2]-p[0,:2])),np.hypot(*(p[399,:2]-p[0,:2])),m["tempo_rms"]))
    if "sohle" in d:
        b=v.sole_bench_metrics(d["sohle"]); print("  Prüfstand: Tiefe %.3f mm (SOLL 0.167) Hebel %.1f (15.9) Moment 0,01/0,1/1 rad: %s (SOLL 0.0073/0.0232/0.0397)"%(1000*b.get("tiefe",0),1000*b.get("hebel",0),"/".join("-" if b[k] is None else "%.4f"%b[k] for k in ("moment_001","moment_01","moment_1"))))
