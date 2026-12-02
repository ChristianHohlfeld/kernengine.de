import json,sys,numpy as np
d=json.load(open(sys.argv[1]))
names=None
for l in d["laeufe"]:
    t=l["ticks"]; n=len(t); s=n//4
    sp=np.array([x["tempo"] for x in t[s:]]); ac=np.array([x["aktion"] for x in t[s:]]); g=np.array([x["gelenk"] for x in t[s:]])
    p=np.array([x["p"] for x in t]); w=np.array([x["w"] for x in t[s:]])
    dur=(n-s)*0.02
    print(l["name"], "tempo_rms %.4f"%np.sqrt((sp**2).mean()), "aktion_std %.4f"%ac.std(0).mean(), "v=(%.3f,%.3f)"%tuple((p[-1,:2]-p[s,:2])/dur), "z %.4f"%p[s:,2].mean(), "gyro_rms %.3f"%np.sqrt((w**2).mean()), "fuss", np.mean([x["fuss"] for x in t[s:]],0))
    print("   per joint tempo rms:", np.round(np.sqrt((sp**2).mean(0)),3))
