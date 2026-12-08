#!/usr/bin/env python3
"""Where two runs of the Micro Duck go apart: Kern's (IST) against Pollen's simulator (SOLL), tick by tick.

  python3 -I tools/referenz/auseinander.py ist.json soll.json [--laeufe a,b] [--alle 25]

Meant for an IST that ran open loop (kern_lehrer --referenz ... --aktionen soll.json: the SOLL's
actions, no network), so a difference is the physics alone and not a policy answering its own
difference. For each run, every --alle ticks (default 25, 0.5 s): the trunk's heading, its way in
the plane and its height; the 14 joints (the servo's side), the 14 gear plays, BAM's load (te) and
friction budget (reibung) as root mean squares of IST - SOLL; the load each sole carries (N) and how
many points carry it. Then, per quantity, the first tick at which it went beyond a threshold.
Written for docs/referenzvergleich.md ("Wo zwei Läufe auseinandergehen").
"""
import json
import math
import sys

import numpy as np


def yaw(q):
    w, x, y, z = q
    return math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z))


def unwrap(values):
    out, last, turn = [], None, 0.0
    for v in values:
        if last is not None:
            d = v - last
            if d > math.pi:
                turn -= 2 * math.pi
            elif d < -math.pi:
                turn += 2 * math.pi
        out.append(v + turn)
        last = v
    return out


def rms(a, b):
    a, b = np.asarray(a, dtype=float), np.asarray(b, dtype=float)
    n = min(len(a), len(b))
    return float(np.sqrt(np.mean((a[:n] - b[:n]) ** 2))) if n else float("nan")


def sole(t, side):
    pts = t.get("kontakt", [{"punkte": []}, {"punkte": []}])[side]["punkte"]
    carried = [p for p in pts if len(p) > 3 and p[3] > 1e-6]
    return sum(p[3] for p in carried), len(carried)


def heading(run):
    return unwrap([yaw(t["q"]) for t in run["ticks"]])


# What "apart" is, per quantity (the first tick beyond it is reported)
THRESHOLDS = {"kurs_rad": 0.01, "weg_mm": 2.0, "gelenk_mrad": 5.0, "spiel_mrad": 2.0, "te_Nm": 0.01}


def compare(ist, soll, every):
    n = min(len(ist["ticks"]), len(soll["ticks"]))
    hi, hs = heading(ist), heading(soll)
    p0i, p0s = np.array(ist["ticks"][0]["p"]), np.array(soll["ticks"][0]["p"])
    play = "spiel" in ist["ticks"][0] and "spiel" in soll["ticks"][0]
    rows, first = [], {}
    for k in range(n):
        a, b = ist["ticks"][k], soll["ticks"][k]
        d = {
            "kurs_rad": abs(hi[k] - hs[k]),
            "weg_mm": 1000 * float(np.linalg.norm((np.array(a["p"][:2]) - p0i[:2]) - (np.array(b["p"][:2]) - p0s[:2]))),
            "gelenk_mrad": 1000 * rms(a["gelenk"], b["gelenk"]),
            "spiel_mrad": 1000 * rms(a["spiel"], b["spiel"]) if play else float("nan"),
            "te_Nm": rms(a["servo"]["te"], b["servo"]["te"]) if a.get("servo", {}).get("te") and b.get("servo", {}).get("te") else float("nan"),
        }
        for key, limit in THRESHOLDS.items():
            if key not in first and d[key] == d[key] and d[key] > limit:
                first[key] = k
        if k % every == every - 1 or k == n - 1:
            si = [sole(a, s) for s in (0, 1)]
            ss = [sole(b, s) for s in (0, 1)]
            rows.append((k, hi[k] - hi[0], hs[k] - hs[0], d, si, ss,
                         1000 * (a["p"][2] - b["p"][2]),
                         rms(a["servo"].get("reibung", []), b["servo"].get("reibung", [])) if a.get("servo") and b.get("servo") else float("nan")))
    return rows, first, play


def servos(ist, soll, ticks):
    """Per tick, the servo whose load (BAM's te) differs most: its te, speed, motor torque, budget and play."""
    print(f"   tick | servo | te IST / SOLL N*m | dq IST / SOLL rad/s | tm IST / SOLL N*m | budget IST / SOLL | play IST / SOLL mrad | te rms all")
    for k in range(min(ticks, len(ist["ticks"]), len(soll["ticks"]))):
        a, b = ist["ticks"][k]["servo"], soll["ticks"][k]["servo"]
        if not a.get("te") or not b.get("te"):
            continue
        te_a, te_b = np.array(a["te"]), np.array(b["te"])
        j = int(np.argmax(np.abs(te_a - te_b)))
        pa = ist["ticks"][k].get("spiel")
        pb = soll["ticks"][k].get("spiel")
        play = f"{1000 * pa[j]:+7.3f} / {1000 * pb[j]:+7.3f}" if pa and pb else "      -"
        print(f"   {k + 1:4d} | {j:5d} | {te_a[j]:+.4f} / {te_b[j]:+.4f} | {a['dq'][j]:+.4f} / {b['dq'][j]:+.4f} | {a['tm'][j]:+.4f} / {b['tm'][j]:+.4f} | "
              f"{a['reibung'][j]:.4f} / {b['reibung'][j]:.4f} | {play} | {rms(te_a, te_b):.4f}")


def main():
    args = sys.argv[1:]
    if len(args) < 2:
        print(__doc__)
        return 2
    ist, soll = (json.load(open(p)) for p in args[:2])
    names = None
    every = 25
    if "--laeufe" in args:
        names = args[args.index("--laeufe") + 1].split(",")
    if "--alle" in args:
        every = int(args[args.index("--alle") + 1])
    dt = float(soll.get("kontroll_dt", ist.get("kontroll_dt", 0.02)))
    soll_runs = {r["name"]: r for r in soll["laeufe"]}
    for run in ist["laeufe"]:
        if names and run["name"] not in names:
            continue
        ref = soll_runs.get(run["name"])
        if not ref:
            continue
        same = rms([x for t in run["ticks"][:50] for x in t["aktion"]], [x for t in ref["ticks"][:50] for x in t["aktion"]])
        rows, first, play = compare(run, ref, every)
        print(f"## {run['name']}  (actions IST - SOLL over the first 50 ticks: rms {same:.2e})")
        print("   t s | heading IST / SOLL rad | heading diff | way diff mm | height diff mm | joints mrad | play mrad | te N*m | budget N*m | soles IST (N, points) | soles SOLL")
        for k, ti, ts, d, si, ss, dz, budget in rows:
            print(f"{(k + 1) * dt:6.2f} | {ti:+.4f} / {ts:+.4f} | {d['kurs_rad']:.4f} | {d['weg_mm']:7.2f} | {dz:+6.2f} | {d['gelenk_mrad']:6.2f} | "
                  f"{d['spiel_mrad']:6.2f} | {d['te_Nm']:.4f} | {budget:.4f} | "
                  f"L {si[0][0]:5.2f} ({si[0][1]}) R {si[1][0]:5.2f} ({si[1][1]}) | L {ss[0][0]:5.2f} ({ss[0][1]}) R {ss[1][0]:5.2f} ({ss[1][1]})")
        if "--servos" in args:
            servos(run, ref, int(args[args.index("--servos") + 1]))
        print("   first beyond: " + ", ".join(f"{k} > {THRESHOLDS[k]} at {first[k] * dt:.2f} s" for k in THRESHOLDS if k in first) or "   nothing beyond")
        print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
