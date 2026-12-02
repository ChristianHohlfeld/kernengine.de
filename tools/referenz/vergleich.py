#!/usr/bin/env python3
"""IST against SOLL: Kern's Micro Duck against Pollen Robotics' simulator.

    python3 -I tools/referenz/vergleich.py IST.json SOLL.json [--policy velstand.onnx]
                                           [--bericht bericht.md] [--werte werte.json]

IST.json   from `kern_lehrer --referenz` (Kern, Box3D).
SOLL.json  from tools/referenz/pollen_soll.py (Pollen's code, MuJoCo + BAM).
--policy   the ONNX file: onnxruntime answers Kern's test observations.

Every check has a limit in tools/referenz/toleranzen.json:
  grenze  what the release needs. A value within it is "ok".
  stand   optional: how far off Kern is today, where it is not yet within `grenze`. A value beyond
          `grenze` but within `stand` is a known, open deviation: reported, and the release is not
          given. A value beyond `stand` fails the run - nothing may get worse unnoticed.
Exit status: 0 when nothing is beyond its limit, 1 otherwise. docs/referenzvergleich.md explains.
"""
import json
import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


def full(t):
    xx, yy, zz, xy, xz, yz = t
    return np.array([[xx, xy, xz], [xy, yy, yz], [xz, yz, zz]], dtype=float)


def shifted(mass, inertia, d):
    """The tensor about a point d away from the centre of mass (parallel axes)."""
    return inertia + mass * (d @ d * np.eye(3) - np.outer(d, d))


class Report:
    def __init__(self, limits):
        self.limits = limits
        self.rows = []      # (group, name, value, grenze, stand, state, note)
        self.used = set()

    def check(self, group, key, name, value, note="", lauf=None):
        own = f"{key}@{lauf}"
        if lauf is not None and own in self.limits[group]:
            key = own   # this run's own limit
        limit = self.limits[group][key]
        self.used.add((group, key))
        self.used.add((group, key.split("@")[0]))   # (the general limit stands behind a run's own)
        grenze, stand = limit["grenze"], limit.get("stand")
        value = float(value)
        if not math.isfinite(value):
            state = "FEHLER"
        elif value <= grenze:
            state = "ok"
        elif stand is not None and value <= stand:
            state = "offen"
        else:
            state = "FEHLER"
        self.rows.append((group, name, value, grenze, stand, state, note or limit.get("was", "")))

    def info(self, group, name, text):
        self.rows.append((group, name, None, None, None, "info", text))

    def worst(self):
        states = {r[5] for r in self.rows}
        return "FEHLER" if "FEHLER" in states else "offen" if "offen" in states else "ok"


def up_of(q):
    w, x, y, z = q
    return 1 - 2 * (x * x + y * y)


def yaw_of(q):
    w, x, y, z = q
    return math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z))


def fall_tick(run):
    """The first tick at which the trunk is more than 60 degrees from upright; None if it stays up."""
    for i, t in enumerate(run["ticks"]):
        if up_of(t["q"]) < 0.5:
            return i
    return None


def run_metrics(run, dt, settle_s=2.0):
    ticks = run["ticks"]
    n = len(ticks)
    settle = min(n - 1, int(round(settle_s / dt)))   # the first 2 s are the start, not the gait
    p = np.array([t["p"] for t in ticks])
    q = [t["q"] for t in ticks]
    yaw = np.unwrap([yaw_of(x) for x in q])
    span = (n - 1 - settle) * dt
    heading = yaw[settle]
    d = p[-1] - p[settle]
    forward = (d[0] * math.cos(heading) + d[1] * math.sin(heading))
    # Speed along the trunk's own heading, tick by tick (a turning robot walks a curve).
    step = np.diff(p[settle:], axis=0)
    along = sum(s[0] * math.cos(h) + s[1] * math.sin(h) for s, h in zip(step, yaw[settle:-1]))
    joints = np.array([t["gelenk"] for t in ticks[settle:]])
    speeds = np.array([t["tempo"] for t in ticks[settle:]])
    actions = np.array([t["aktion"] for t in ticks[settle:]])
    spin = np.array([t["w"] for t in ticks[settle:]])
    return {"tempo_vor": along / span, "weg_gerade": forward, "drehrate": (yaw[-1] - yaw[settle]) / span,
            "min_auf": min(up_of(x) for x in q), "hoehe": float(np.mean(p[settle:, 2])),
            "hoehe_start": float(p[0][2]), "drift": float(np.hypot(d[0], d[1])),
            "gelenk_rms": float(np.sqrt(np.mean(joints ** 2))), "tempo_rms": float(np.sqrt(np.mean(speeds ** 2))),
            "aktion_rms": float(np.sqrt(np.mean(actions ** 2))), "rumpf_drehung_rms": float(np.sqrt(np.mean(np.sum(spin ** 2, axis=1))))}


def main():
    args = sys.argv[1:]
    opt = {}
    for flag in ("--policy", "--bericht", "--werte", "--toleranzen"):
        if flag in args:
            i = args.index(flag)
            opt[flag] = args[i + 1]
            del args[i:i + 2]
    if len(args) != 2:
        raise SystemExit(__doc__)
    ist = json.load(open(args[0]))
    soll = json.load(open(args[1]))
    limits = json.load(open(opt.get("--toleranzen", os.path.join(HERE, "toleranzen.json"))))
    rep = Report(limits)
    values = {}

    # ---------------------------------------------------------------- 1. the model at rest
    soll_body = {b["name"]: b for b in soll["koerper"]}
    servo = [j for j in soll["gelenke"] if j["servo"]]
    soll_joint = {j["name"]: j for j in soll["gelenke"]}
    names = {b["name"] for b in ist["koerper"]}
    missing = [j["name"] for j in servo if j["name"] not in names]
    rep.check("modell", "gelenke_fehlen", "Servo-Gelenke, die Kern nicht hat", len(missing), ", ".join(missing))
    # Kern names a link after the joint that moves it; the trunk is link 0. A link of Kern's that
    # the robot does not have (the game's jaw) is part of the body it hangs on, as in the MJCF.
    by_id = {b["id"]: b for b in ist["koerper"]}
    link_of = {0: "trunk_base"}
    for b in ist["koerper"]:
        if b["name"] in soll_joint:
            link_of[b["id"]] = soll_joint[b["name"]]["koerper"]
    merged = {}
    extra = []
    for b in ist["koerper"]:
        if not b.get("koerper"):
            continue
        host = b
        hops = 0
        while host["id"] not in link_of and hops < 8:
            target = host.get("gelenk", {}).get("ziel", host.get("eltern", 0))
            host = by_id[target]
            hops += 1
        if host is not b:
            extra.append(b["name"])
        m = merged.setdefault(host["id"], {"teile": []})
        m["teile"].append((b["masse"], np.array(b["position"]) + np.array(b["schwerpunkt"]), full(b["traegheit"])))
    rep.info("modell", "Zusatzglieder in Kern", (", ".join(extra) + ": mit ihrem Träger verglichen") if extra else "keine")
    worst = {"masse": 0, "schwerpunkt": 0, "position": 0, "traegheit": 0}
    kern_total = 0.0
    kern_com = np.zeros(3)
    kern_parts = []
    for ident, m in sorted(merged.items()):
        sb = soll_body[link_of[ident]]
        mass = sum(p[0] for p in m["teile"])
        com = sum(p[0] * p[1] for p in m["teile"]) / mass
        inertia = sum(shifted(p[0], p[2], p[1] - com) for p in m["teile"])
        kern_total += mass
        kern_com += mass * com
        kern_parts.append((mass, com, inertia))
        s_com = np.array(sb["position"]) + np.array(sb["schwerpunkt"])
        s_inertia = full(sb["traegheit"])
        worst["masse"] = max(worst["masse"], abs(mass - sb["masse"]) / sb["masse"])
        worst["schwerpunkt"] = max(worst["schwerpunkt"], float(np.linalg.norm(com - s_com)))
        worst["position"] = max(worst["position"], float(np.linalg.norm(np.array(by_id[ident]["position"]) - np.array(sb["position"]))))
        worst["traegheit"] = max(worst["traegheit"], float(np.linalg.norm(inertia - s_inertia)) / float(np.linalg.norm(s_inertia)))
    kern_com /= kern_total
    kern_whole = sum(shifted(m, i, c - kern_com) for m, c, i in kern_parts)
    rep.check("modell", "masse", "Masse je Glied (relativ)", worst["masse"])
    rep.check("modell", "schwerpunkt", "Schwerpunkt je Glied (m)", worst["schwerpunkt"])
    rep.check("modell", "position", "Lage der Glieder in der Home-Pose (m)", worst["position"])
    rep.check("modell", "traegheit", "Trägheitstensor je Glied, wie Box3D ihn hält (relativ)", worst["traegheit"])
    g = soll["gesamt"]
    rep.check("modell", "gesamtmasse", "Gesamtmasse (relativ)", abs(kern_total - g["masse"]) / g["masse"])
    rep.check("modell", "gesamtschwerpunkt", "Gesamtschwerpunkt (m)", float(np.linalg.norm(kern_com - np.array(g["schwerpunkt"]))))
    s_whole = full(g["traegheit"])
    ratio = [kern_whole[i, i] / s_whole[i, i] for i in range(3)]
    values["gesamttraegheit_kern_zu_soll"] = ratio
    rep.check("modell", "gesamttraegheit", "Trägheit des ganzen Roboters um seinen Schwerpunkt, größte Abweichung (relativ)",
              max(abs(r - 1) for r in ratio), "Kern/SOLL um x, y, z: " + ", ".join(f"{r:.3f}" for r in ratio))
    axis = anchor = limit = home = home_model = 0.0
    for b in ist["koerper"]:
        j = soll_joint.get(b["name"])
        if j is None or "gelenk" not in b:
            continue
        a, s = np.array(b["gelenk"]["achse"]), np.array(j["achse"])
        axis = max(axis, math.acos(max(-1.0, min(1.0, float(a @ s) / float(np.linalg.norm(a) * np.linalg.norm(s))))))
        anchor = max(anchor, float(np.linalg.norm(np.array(b["position"]) + np.array(b["gelenk"]["anker"]) - np.array(j["anker"]))))
        home_model = max(home_model, abs(math.radians(b["gelenk"]["home_grad"]) - j["home"]))
    for j in ist["gelenke"]:
        s = soll_joint.get(j["name"])
        if s is None:
            continue
        limit = max(limit, abs(j["unten"] - s["unten"]), abs(j["oben"] - s["oben"]))
        home = max(home, abs(j["winkel"] - s["home"]))
    rep.check("modell", "achse", "Gelenkachsen (rad)", axis)
    rep.check("modell", "anker", "Gelenkpunkte (m)", anchor)
    rep.check("modell", "grenzen", "Gelenkgrenzen (rad)", limit)
    rep.check("modell", "home", "Home-Winkel im Modell (rad)", home_model)
    rep.check("modell", "home_box3d", "Home-Winkel, wie Box3D sie beim Start liest (rad)", home)
    # The rotor of each servo: on the joint (MuJoCo: armature of the dof), the same value.
    arm = 0.0
    for b in ist["koerper"]:
        j = soll_joint.get(b["name"])
        if j is not None and j["servo"] and "gelenk" in b:
            want = soll.get("aktuator", {}).get("armature", j["armatur"])   # (BAM sets its own on the dofs it drives)
            arm = max(arm, abs(b["gelenk"]["armatur"] - want) / want)
    rep.check("modell", "armatur_wert", "Rotorträgheit am Gelenk, je Servo (relativ)", arm)
    rep.info("modell", "Spiel (Backlash)", f"SOLL-Modell {soll['modell']}: {sum(1 for j in soll['gelenke'] if 'backlash' in j['name'])} Spielgelenke; Kern hat keine")

    # ---------------------------------------------------------------- 2. the policy alone
    net = max(max(abs(a - b) for a, b in zip(p["aktion"], p["aktion_onnx"])) for p in ist["policy"]) if "aktion_onnx" in ist["policy"][0] else float("nan")
    if "aktion_onnx" in ist["policy"][0]:
        rep.check("policy", "eingebaut_gegen_datei", "Kerns eingebautes Netz gegen Kerns ONNX-Leser", net)
    if "--policy" in opt:
        import onnxruntime as ort
        session = ort.InferenceSession(opt["--policy"])
        name_in = session.get_inputs()[0].name
        obs = np.array([p["beobachtung"] for p in ist["policy"]], dtype=np.float32)
        answer = np.vstack([session.run(None, {name_in: o.reshape(1, -1)})[0] for o in obs])
        mine = np.array([p["aktion"] for p in ist["policy"]])
        rep.check("policy", "gegen_onnxruntime", "Kerns Netz gegen onnxruntime, größte Abweichung einer Aktion", float(np.max(np.abs(mine - answer))),
                  f"{len(obs)} Beobachtungen, Aktionen bis {float(np.max(np.abs(answer))):.2f}")
    else:
        rep.info("policy", "onnxruntime", "nicht geprüft (--policy fehlt)")

    # ---------------------------------------------------------------- 3. the robot on its policy
    dt = soll["kontroll_dt"]
    soll_runs = {r["name"]: r for r in soll["laeufe"]}
    first = True
    for run in ist["laeufe"]:
        other = soll_runs.get(run["name"])
        if other is None:
            rep.check("lauf", "fehlt", f"{run['name']}: fehlt im SOLL", 1)
            continue
        a, b = run_metrics(run, dt), run_metrics(other, dt)
        fa, fb = fall_tick(run), fall_tick(other)
        if fa is not None and fb is not None:
            # Both fall (the servos alone do not balance the robot). When an upright robot tips over
            # is decided by the last bit; what can be compared is how it then lies. So each side is
            # measured from one second after its own fall - not over a fixed window, in which one
            # side may still be falling while the other already lies.
            a, b = run_metrics(run, dt, fa * dt + 1.0), run_metrics(other, dt, fb * dt + 1.0)
            rep.info("lauf", f"{run['name']}: fällt um", f"IST nach {fa * dt:.2f} s, SOLL nach {fb * dt:.2f} s; verglichen wird je ab 1 s nach dem eigenen Fall")
        values[run["name"]] = {"ist": a, "soll": b}
        if first:
            # Both start at rest in the home pose: the first observations must say the same thing.
            oa, ob = np.array(run["ticks"][0]["obs"]), np.array(other["ticks"][0]["obs"])
            rep.check("lauf", "beobachtung_start", "erste Beobachtung: Kommando-Plätze", float(np.max(np.abs(oa[48:] - ob[48:]))))
            rep.check("lauf", "beobachtung_schwere", "erste Beobachtung: Schwerkraft im Rumpf", float(np.max(np.abs(oa[3:6] - ob[3:6]))))
            first = False
        label = run["name"]
        cmd = run["kommando"]
        if b["min_auf"] < 0.9:
            # The reference itself does not stay up here (the servos alone, no policy): Kern has to do the same.
            rep.check("lauf", "faellt_wie_soll", f"{label}: Aufrichtung, kleinster Wert, Abweichung vom SOLL", abs(a["min_auf"] - b["min_auf"]),
                      f"IST {a['min_auf']:.3f}, SOLL {b['min_auf']:.3f}: beide bleiben nicht stehen", lauf=label)
        else:
            rep.check("lauf", "steht", f"{label}: Aufrichtung, 1 - kleinster Wert (IST)", 1 - a["min_auf"], f"SOLL {1 - b['min_auf']:.4f}", lauf=label)
            rep.check("lauf", "steht_soll", f"{label}: Aufrichtung, 1 - kleinster Wert (SOLL)", 1 - b["min_auf"], lauf=label)
        rep.check("lauf", "hoehe", f"{label}: mittlere Rumpfhöhe, Abweichung (m)", abs(a["hoehe"] - b["hoehe"]),
                  f"IST {a['hoehe']:.4f}, SOLL {b['hoehe']:.4f}", lauf=label)
        if abs(cmd[0]) > 0:
            rep.check("lauf", "tempo", f"{label}: Laufgeschwindigkeit, Abweichung relativ zum SOLL", abs(a["tempo_vor"] - b["tempo_vor"]) / max(abs(b["tempo_vor"]), 1e-6),
                      f"IST {a['tempo_vor']:.4f} m/s, SOLL {b['tempo_vor']:.4f} m/s, Kommando {cmd[0]:.2f}", lauf=label)
        else:
            rep.check("lauf", "drift", f"{label}: Drift am Ort (m), IST über SOLL hinaus", max(0.0, a["drift"] - b["drift"]), f"IST {a['drift']:.4f}, SOLL {b['drift']:.4f}", lauf=label)
        if abs(cmd[2]) > 0:
            rep.check("lauf", "drehrate", f"{label}: Drehrate, Abweichung relativ zum SOLL", abs(a["drehrate"] - b["drehrate"]) / max(abs(b["drehrate"]), 1e-6),
                      f"IST {a['drehrate']:.4f} rad/s, SOLL {b['drehrate']:.4f} rad/s, Kommando {cmd[2]:.2f}", lauf=label)
        for key, text in (("gelenk_rms", "Gelenkwinkel um Home (Effektivwert)"), ("tempo_rms", "Gelenkgeschwindigkeit (Effektivwert)"),
                          ("aktion_rms", "Aktionen (Effektivwert)"), ("rumpf_drehung_rms", "Rumpf-Drehgeschwindigkeit (Effektivwert)")):
            rep.check("lauf", key, f"{label}: {text}, Abweichung relativ zum SOLL", abs(a[key] - b[key]) / max(abs(b[key]), 1e-6), f"IST {a[key]:.4f}, SOLL {b[key]:.4f}", lauf=label)

    # ---------------------------------------------------------------- 4. one servo on the bench
    ist_bench = {os.path.basename(b["datei"]): b for b in ist.get("pruefstand", [])}
    for b in soll.get("pruefstand", []):
        mine = ist_bench.get(f"pruefstand_{b['name']}.csv")
        if mine is None:
            rep.check("servo", "fehlt", f"{b['name']}: fehlt im IST", 1)
            continue
        x, y = np.array(mine["winkel"]), np.array(b["winkel"])
        swing = float(np.max(np.abs(np.array(b["soll"]))))
        rep.check("servo", "winkel_rms", f"{b['name']}: Winkel über die Zeit, Effektivwert der Abweichung (rad)", float(np.sqrt(np.mean((x - y) ** 2))),
                  f"Sollwerte bis {swing:.2f} rad, größte Abweichung {float(np.max(np.abs(x - y))):.3f} rad, SOLL-Ausschlag {float(np.max(np.abs(y))):.3f}, IST {float(np.max(np.abs(x))):.3f}",
                  lauf=b["name"])
        rep.check("servo", "endwinkel", f"{b['name']}: Winkel am Ende (rad)", abs(float(x[-1] - y[-1])), f"IST {float(x[-1]):.4f}, SOLL {float(y[-1]):.4f}", lauf=b["name"])
    if not soll.get("pruefstand"):
        rep.info("servo", "Prüfstand", "nicht im SOLL")

    unused = [f"{g}.{k}" for g in limits for k in limits[g] if (g, k) not in rep.used and not k.startswith("_") and k != "fehlt"]
    lines = ["# Referenzvergleich: Kern (IST) gegen Pollens Simulator (SOLL)", "",
             f"SOLL: MuJoCo {soll.get('mujoco', '?')} + BAM, Pollens Code. IST: Kern, Box3D, Skala {ist['skala']:g}, {ist['schritt_hz']:g} Hz, {ist['substeps']} Sub-Steps.", ""]
    state = rep.worst()
    lines += [{"ok": "**Ergebnis: alle Prüfungen innerhalb der Freigabegrenzen.**",
               "offen": "**Ergebnis: keine Prüfung über ihrer Schranke. Freigabe: NEIN - offene Abweichungen unten.**",
               "FEHLER": "**Ergebnis: FEHLER - mindestens eine Prüfung über ihrer Schranke.**"}[state], ""]
    titles = {"modell": "1. Das Modell in Ruhe", "policy": "2. Die Policy allein", "lauf": "3. Der Roboter auf seiner Policy", "servo": "4. Ein Servo am Prüfstand"}
    for group in ("modell", "policy", "servo", "lauf"):
        lines += [f"## {titles[group]}", "", "| Prüfung | Wert | Freigabegrenze | Stand heute | Urteil | Anmerkung |", "|---|---|---|---|---|---|"]
        for g, name, value, grenze, stand, st, note in rep.rows:
            if g != group:
                continue
            if st == "info":
                lines.append(f"| {name} | | | | | {note} |")
            else:
                lines.append(f"| {name} | {value:.3g} | {grenze:g} | {'' if stand is None else format(stand, 'g')} | {st} | {note} |")
        lines.append("")
    if unused:
        lines += ["Nicht benutzte Grenzen: " + ", ".join(unused), ""]
    text = "\n".join(lines)
    print(text)
    if "--bericht" in opt:
        open(opt["--bericht"], "w").write(text)
    if "--werte" in opt:
        json.dump({"urteil": state, "werte": values,
                   "pruefungen": [{"gruppe": g, "name": n, "wert": v, "grenze": gr, "stand": s, "urteil": st} for g, n, v, gr, s, st, _ in rep.rows if st != "info"]},
                  open(opt["--werte"], "w"), indent=1)
    return 1 if state == "FEHLER" or unused else 0


if __name__ == "__main__":
    sys.exit(main())
