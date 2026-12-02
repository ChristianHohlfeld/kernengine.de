import sys,json,importlib.util
spec=importlib.util.spec_from_file_location("v","/home/claude/kernengine.de/tools/referenz/vergleich.py"); v=importlib.util.module_from_spec(spec); spec.loader.exec_module(v)
for f in sys.argv[1:]:
    d=json.load(open(f)); print(f.split('/')[-1])
    for l in d["laeufe"]:
        m=v.run_metrics(l,0.02)
        print("  %-10s vor %.4f dreh %.3f hoehe %.4f gelenk %.4f tempo %.4f aktion %.4f rumpf %.4f min_auf %.3f drift %.3f"%(l["name"],m["tempo_vor"],m["drehrate"],m["hoehe"],m["gelenk_rms"],m["tempo_rms"],m["aktion_rms"],m["rumpf_drehung_rms"],m["min_auf"],m["drift"]))
