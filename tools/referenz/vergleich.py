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


def run_metrics(run, dt):
    ticks = run["ticks"]
    n = len(ticks)
    settle = min(n - 1, int(round(2.0 / dt)))   # the first 2 s are the start, not the gait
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


def sphere_directions(n=600):
    """n directions spread evenly over the sphere (a Fibonacci lattice)."""
    i = np.arange(n) + 0.5
    z = 1 - 2 * i / n
    r = np.sqrt(1 - z * z)
    phi = i * math.pi * (3 - math.sqrt(5))
    return np.stack([r * np.cos(phi), r * np.sin(phi), z], axis=1)


def hull_difference(a, b):
    """How far two convex hulls differ, from their points alone: the largest difference of their
    support functions over many directions (metres; 0 for the same hull, whatever points give it)."""
    d = sphere_directions()
    return float(np.max(np.abs(np.max(np.asarray(a) @ d.T, axis=0) - np.max(np.asarray(b) @ d.T, axis=0))))


def sole_face(points, band=0.0003):
    """The part of a hull that stands on the floor in the home pose: its points within `band` of the lowest."""
    p = np.asarray(points)
    low = p[p[:, 2] <= p[:, 2].min() + band]
    return {"z": float(p[:, 2].min()), "punkte": int(len(low)), "x": [float(low[:, 0].min()), float(low[:, 0].max())],
            "y": [float(low[:, 1].min()), float(low[:, 1].max())]}


def foot_contact_metrics(run, dt):
    """What the soles do on the floor from 2 s on, per foot (left, right): contact points that carry
    load ([x, y, z, normal force, distance ...] in the foot's home frame)."""
    ticks = run["ticks"][min(len(run["ticks"]) - 1, int(round(2.0 / dt))):]
    out = []
    for side in range(2):
        counts, forces, loaded, levers, spreads = [], [], [], [], []
        for t in ticks:
            pts = [p for p in t["kontakt"][side]["punkte"] if p[3] > 1e-6]
            counts.append(len(pts))
            forces.append(sum(p[3] for p in pts))
            loaded += pts
            if pts:
                # What holds the foot against being turned about the floor's normal, with friction at
                # the points: each point's load times its distance from the centre of pressure, per
                # newton of load - a lever (m). 0 for one point: the foot pivots freely on it.
                q = np.array(pts)
                centre = (q[:, 3] @ q[:, :2]) / q[:, 3].sum()
                away = np.linalg.norm(q[:, :2] - centre, axis=1)
                levers.append(float(q[:, 3] @ away / q[:, 3].sum()))
                spreads.append(float(2 * away.max()))
        counts, forces = np.array(counts), np.array(forces)
        on = counts > 0
        m = {"anteil": float(np.mean(on)), "punkte": float(np.mean(counts[on])) if on.any() else 0.0,
             "einzeln": float(np.mean(counts[on] == 1)) if on.any() else 0.0,   # of the time on the floor: on a single point
             "kraft": float(np.mean(forces[on])) if on.any() else 0.0, "kraft_mittel": float(np.mean(forces))}
        if loaded:
            m.update({"hebel": float(np.mean(levers)), "breite": float(np.mean(spreads))})
            p = np.array(loaded)
            w = p[:, 3] / p[:, 3].sum()
            m.update({"druckpunkt": [float(w @ p[:, 0]), float(w @ p[:, 1])], "x": [float(p[:, 0].min()), float(p[:, 0].max())],
                      "y": [float(p[:, 1].min()), float(p[:, 1].max())], "tiefe": float(-(w @ p[:, 4]))})
            if p.shape[1] > 5:
                m["reibung"] = float(np.mean([sum(q[5] for q in t["kontakt"][side]["punkte"]) for t in ticks]))
        out.append(m)
    return out


def plane_rule(soll, dt):
    """Do the SOLL's contact points follow MuJoCo's rule for a mesh on a plane (mjc_PlaneConvex)?
    Its first point is the hull's deepest vertex; the others are neighbours of that vertex along the
    hull's edges, at least 0.3 x the geom's bounding radius away from the first contact; three at
    most. Checked on every tick of every run from 2 s on, with the hull and its edges as MuJoCo holds
    them (kontaktmodell.geome[].netz). Returns None without that data."""
    soles = [g for g in soll["kontaktmodell"]["geome"] if g.get("netz")]
    if len(soles) != 2:
        return None
    out = {"punkte": 0, "ecken": 0, "weitere": 0, "nachbarn": 0, "weit": 0, "meiste": 0, "abstand": [], "ecken_je_sohle": []}
    for side, g in enumerate(soles):
        net = g["netz"]
        hull = np.array(g["punkte"])[net["ecken"]]
        out["ecken_je_sohle"].append(len(hull))
        out["abstand"].append(0.3 * net["rbound"])
        neighbours = {}
        for run in soll["laeufe"]:
            if run["name"].startswith("rollen") or "kontakt" not in run["ticks"][0]:
                continue
            for t in run["ticks"][int(round(2.0 / dt)):]:
                pts = t["kontakt"][side]["punkte"]
                if not pts:
                    continue
                ids = []
                for p in pts:
                    d = np.linalg.norm(hull - np.array(p[:3]), axis=1)
                    i = int(np.argmin(d))
                    out["punkte"] += 1
                    out["ecken"] += d[i] < 0.5 * abs(p[4]) + 1e-5   # (a contact lies halfway between the vertex and the plane)
                    ids.append(i)
                out["meiste"] = max(out["meiste"], len(pts))
                first = ids[0]
                if first not in neighbours:
                    k, near = net["kanten_start"][first], set()
                    while net["kanten"][k] >= 0:
                        near.add(net["kanten"][k])
                        k += 1
                    neighbours[first] = near
                for i in ids[1:]:
                    out["weitere"] += 1
                    out["nachbarn"] += i in neighbours[first]
                    out["weit"] += np.linalg.norm(hull[i] - hull[first]) >= 0.3 * net["rbound"] - 1e-3
    return out


def sole_bench_metrics(bench):
    """The sole on the bench: how it lies before the torque comes, and at which torque it has turned."""
    ticks = bench["ticks"]

    def lying(t):
        p = np.array([q for q in t["punkte"] if q[3] > 1e-6])
        if not len(p):
            return None
        centre = (p[:, 3] @ p[:, :2]) / p[:, 3].sum()
        away = np.linalg.norm(p[:, :2] - centre, axis=1)
        return [len(p), float(p[:, 3].sum()), float(p[:, 3] @ away / p[:, 3].sum()), float(2 * away.max()), float(-(p[:, 3] @ p[:, 4]) / p[:, 3].sum())]

    still = [x for x in (lying(t) for t in ticks if 0.5 * bench["ruhe"] <= t["t"] <= bench["ruhe"]) if x]
    m = {}
    if still:
        a = np.mean(np.array(still), axis=0)
        m.update({"punkte": float(a[0]), "kraft": float(a[1]), "hebel": float(a[2]), "breite": float(a[3]), "tiefe": float(a[4])})
    yaw0 = next((t["gier"] for t in ticks if t["t"] >= bench["ruhe"]), 0.0)
    for name, angle in (("moment_001", 0.01), ("moment_01", 0.1), ("moment_1", 1.0)):
        m[name] = next((t["moment"] for t in ticks if abs(t["gier"] - yaw0) >= angle), None)
    return m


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
    # What Kern solves the robot's joint friction and contacts with (docs/physics.md 5a) against what
    # the simulator solves them with: MuJoCo's own numbers of the pinned model.
    km = soll.get("kontaktmodell", {})
    if "servo" in km and "koerper_invweight0" in km:
        want = dict(zip(km["servo"]["namen"], km["servo"]["dof_invweight0"]))
        mine = {b["name"]: b["gelenk"]["servo_invweight"] for b in ist["koerper"] if "gelenk" in b and b["name"] in want}
        rep.check("modell", "servo_invweight", "inverse Trägheit je Servo-Gelenk, mit der die Gelenkreibung gelöst wird (dof_invweight0, relativ)",
                  max(abs(mine.get(n, 0.0) - v) / v for n, v in want.items()))
        ref, imp = km["servo"]["dof_solref_friction"][0], km["servo"]["dof_solimp_friction"][0]
        rate = -ref[1] / imp[1] if ref[0] < 0 else 2 / (imp[1] * ref[0])   # mj_makeImpedance: the row's damping
        rep.check("modell", "reibung_zeile", "Gelenkreibung als Zeile: Dämpfung und Impedanz in Ruhe (relativ)",
                  max(abs(ist["servo"]["reibung_rate"] - rate) / rate, abs(ist["servo"]["reibung_impedanz"] - imp[0]) / imp[0]),
                  f"IST {ist['servo']['reibung_rate']:.3f} 1/s, {ist['servo']['reibung_impedanz']:g}; SOLL solref {ref}, solimp {imp[:2]}")
        ref, imp = km["boden"]["solref"], km["boden"]["solimp"]
        stiffness, damping = 1 / (imp[1] ** 2 * ref[0] ** 2 * ref[1] ** 2), 2 / (imp[1] * ref[0])
        worst, count = 0.0, 0
        for b in ist["koerper"]:
            host = b
            while host["id"] not in link_of:
                host = by_id[host.get("gelenk", {}).get("ziel", host.get("eltern", 0))]
            point_mass = 1 / km["koerper_invweight0"][link_of[host["id"]]][0]
            for f in b.get("formen", []):
                w = f.get("weich")
                if not w or w["masse"] <= 0:
                    continue
                count += 1
                worst = max(worst, abs(w["masse"] - point_mass) / point_mass, abs(w["steifigkeit"] - stiffness) / stiffness, abs(w["daempfung"] - damping) / damping,
                            max(abs(x - y) / y for x, y in zip(w["impedanz"], imp)))
        rep.check("modell", "kontaktgesetz", "Kontaktgesetz je Form: Punktmasse (1 / body_invweight0), Steifigkeit, Dämpfung, Impedanz (relativ)", worst if count else float("nan"),
                  f"{count} Formen; SOLL solref {ref}, solimp {imp}")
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
        values[run["name"]] = {"ist": a, "soll": b}
        if run["name"].startswith("rollen"):
            # On its roller skates (measured first, then judged: docs/referenzvergleich.md; how far Pollen's simulator rolls decides
            # what Kern's test may ask for). The way after 4 s and after 8 s, along the start heading.
            def way(r, seconds):
                p = np.array([t["p"] for t in r["ticks"]])
                i = min(len(p) - 1, int(round(seconds / dt)) - 1)
                return float(np.hypot(p[i][0] - p[0][0], p[i][1] - p[0][1]))
            label = run["name"]
            rep.check("rollen", "steht", f"{label}: Aufrichtung, 1 - kleinster Wert (IST)", 1 - a["min_auf"], f"SOLL {1 - b['min_auf']:.4f}", lauf=label)
            rep.check("rollen", "steht_soll", f"{label}: Aufrichtung, 1 - kleinster Wert (SOLL)", 1 - b["min_auf"], lauf=label)
            rep.check("rollen", "weg", f"{label}: Weg nach 8 s, Abweichung relativ zum SOLL", abs(way(run, 8) - way(other, 8)) / max(way(other, 8), 1e-6),
                      f"IST {way(run, 8):.3f} m, SOLL {way(other, 8):.3f} m, Kommando {run['kommando'][0]:.2f} m/s", lauf=label)
            rep.check("rollen", "hoehe", f"{label}: mittlere Rumpfhöhe, Abweichung (m)", abs(a["hoehe"] - b["hoehe"]), f"IST {a['hoehe']:.4f}, SOLL {b['hoehe']:.4f}", lauf=label)
            for key, text in (("gelenk_rms", "Gelenkwinkel um Home (Effektivwert)"), ("tempo_rms", "Gelenkgeschwindigkeit (Effektivwert)"), ("aktion_rms", "Aktionen (Effektivwert)")):
                rep.check("rollen", key, f"{label}: {text}, Abweichung relativ zum SOLL", abs(a[key] - b[key]) / max(abs(b[key]), 1e-6), f"IST {a[key]:.4f}, SOLL {b[key]:.4f}", lauf=label)
            rep.info("rollen", f"{run['name']}: Weg nach 4 s und nach 8 s (m)", f"IST {way(run, 4):.3f} / {way(run, 8):.3f}, SOLL {way(other, 4):.3f} / {way(other, 8):.3f}; "
                     f"Kommando {run['kommando'][0]:.2f} m/s; Tempo ab 2 s (m/s) IST {a['tempo_vor']:.4f}, SOLL {b['tempo_vor']:.4f}")
            rep.info("rollen", f"{run['name']}: Aufrichtung (kleinster Wert), Rumpfhöhe (m), Gelenkgeschwindigkeit, Aktionen (Effektivwerte)",
                     f"IST {a['min_auf']:.3f}, {a['hoehe']:.4f}, {a['tempo_rms']:.3f}, {a['aktion_rms']:.3f}; SOLL {b['min_auf']:.3f}, {b['hoehe']:.4f}, {b['tempo_rms']:.3f}, {b['aktion_rms']:.3f}")
            continue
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
        # A run that both sides repeat from other start heights ("streuung": the standing robot and the
        # robot turning on the spot, whose feet stick and slip - its numbers move by themselves from run to
        # run, on both sides) is judged by the mean over all its runs; the single runs are named.
        more_a, more_b = ist.get("streuung", {}).get(label), soll.get("streuung", {}).get(label)
        repeated = bool(more_a) and bool(more_b) and len(more_a) == len(more_b)
        if repeated:
            all_a = [a] + [run_metrics(r, dt) for r in more_a]
            all_b = [b] + [run_metrics(r, dt) for r in more_b]

        def mean_of(key):
            """IST's and SOLL's value of a run - the mean over its repeats where it has them - and the words."""
            if not repeated:
                return a[key], b[key], f"IST {a[key]:.4f}, SOLL {b[key]:.4f}"
            va, vb = [m[key] for m in all_a], [m[key] for m in all_b]
            return (float(np.mean(va)), float(np.mean(vb)),
                    f"Mittel aus {len(va)} Läufen: IST {np.mean(va):.4f} (einzeln {min(va):.4f} bis {max(va):.4f}), "
                    f"SOLL {np.mean(vb):.4f} (einzeln {min(vb):.4f} bis {max(vb):.4f})")
        # A command the SOLL does not walk on (under a twentieth of it: velstand stands still when told to
        # go backwards) is judged as standing - a speed relative to none says nothing.
        walks = abs(cmd[0]) > 0 and abs(b["tempo_vor"]) >= 0.05 * abs(cmd[0])
        if walks:
            rep.check("lauf", "tempo", f"{label}: Laufgeschwindigkeit, Abweichung relativ zum SOLL", abs(a["tempo_vor"] - b["tempo_vor"]) / max(abs(b["tempo_vor"]), 1e-6),
                      f"IST {a['tempo_vor']:.4f} m/s, SOLL {b['tempo_vor']:.4f} m/s, Kommando {cmd[0]:.2f}", lauf=label)
        else:
            ma, mb, words = mean_of("drift")
            rep.check("lauf", "drift", f"{label}: Drift am Ort (m), IST über SOLL hinaus", max(0.0, ma - mb),
                      words + (f"; Kommando {cmd[0]:.2f} m/s: das SOLL läuft darauf nicht ({b['tempo_vor']:.4f} m/s), IST {a['tempo_vor']:.4f} m/s" if abs(cmd[0]) > 0 else ""), lauf=label)
        if abs(cmd[2]) > 0:
            ma, mb, words = mean_of("drehrate")
            rep.check("lauf", "drehrate", f"{label}: Drehrate, Abweichung relativ zum SOLL", abs(ma - mb) / max(abs(mb), 1e-6),
                      words + f" rad/s, Kommando {cmd[2]:.2f}", lauf=label)
        for key, text in (("gelenk_rms", "Gelenkwinkel um Home (Effektivwert)"), ("tempo_rms", "Gelenkgeschwindigkeit (Effektivwert)"),
                          ("aktion_rms", "Aktionen (Effektivwert)"), ("rumpf_drehung_rms", "Rumpf-Drehgeschwindigkeit (Effektivwert)")):
            if repeated:
                va, vb = [m[key] for m in all_a], [m[key] for m in all_b]
                ma, mb = float(np.mean(va)), float(np.mean(vb))
                # Judged against the SOLL's own scatter: how far IST's mean lies outside the span of the
                # SOLL's single runs, relative to the SOLL's mean (0 inside it). A standing robot's joints
                # stick and slip; the SOLL itself moves by an order of magnitude from start to start
                # (measured, rueck_0.2_spiel: 0.0004 to 0.0043 rad/s over nine starts, mean 0.0014),
                # so the distance between two means says nothing there.
                outside = max(0.0, min(vb) - ma, ma - max(vb))
                rep.check("lauf", key, f"{label}: {text}, Mittel aus {len(va)} Läufen, Abstand zur Spanne der SOLL-Läufe relativ zum SOLL", outside / max(abs(mb), 1e-6),
                          f"IST {ma:.4f} (einzeln {min(va):.4f} bis {max(va):.4f}), SOLL {mb:.4f} (einzeln {min(vb):.4f} bis {max(vb):.4f}); "
                          f"Starthöhe je Lauf {1000 * more_b[0]['anheben']:g} mm höher", lauf=label)
            else:
                rep.check("lauf", key, f"{label}: {text}, Abweichung relativ zum SOLL", abs(a[key] - b[key]) / max(abs(b[key]), 1e-6), f"IST {a[key]:.4f}, SOLL {b[key]:.4f}", lauf=label)

    # ---------------------------------------------------------------- 3b. the servos in the runs
    # Named, not judged: where the robot of the SOLL touches itself. Pollen's test scene collides trunk,
    # hips, legs and jaw with one another (with friction); Kern has the robot as training has it (soles,
    # and the servo housings without friction). A run in which that happens compares two models there.
    own = soll.get("eigenkontakte")
    if own is not None:
        touched = {name: n for name, n in own.items() if n > 0}
        rep.info("lauf", "SOLL: der Roboter berührt sich selbst (Ticks je Lauf)",
                 ", ".join(f"{name} {n}" for name, n in touched.items()) if touched else "in keinem Lauf")
    # Measured: what the fallen robot lies on (runs "home" and "home_spiel" after 2 s, no policy): the
    # floor's normal force on each link, IST and SOLL, as the mean over the ticks.
    for label in ("home", "home_spiel"):
        x, y = next((r for r in ist["laeufe"] if r["name"] == label), None), soll_runs.get(label)
        if not x or not y or "boden_glieder" not in x["ticks"][0] or "boden_glieder" not in y["ticks"][0]:
            continue
        settle = int(round(2.0 / dt))
        def lies(run):
            ticks = run["ticks"][settle:]
            names = {k for t in ticks for k in t["boden_glieder"]}
            return {k: float(np.mean([t["boden_glieder"].get(k, 0.0) for t in ticks])) for k in names}
        la, lb = lies(x), lies(y)
        order = sorted(set(la) | set(lb), key=lambda k: -max(la.get(k, 0.0), lb.get(k, 0.0)))
        rep.info("lauf", f"{label} nach 2 s: worauf der Roboter liegt (Bodenkraft je Glied, N, IST / SOLL)",
                 ", ".join(f"{k} {la.get(k, 0.0):.2f} / {lb.get(k, 0.0):.2f}" for k in order) +
                 f"; zusammen {sum(la.values()):.2f} / {sum(lb.values()):.2f}")
        if "boden_punkte" in x["ticks"][0] and "boden_punkte" in y["ticks"][0]:
            def points(run, k):
                return float(np.mean([t["boden_punkte"].get(k, 0) for t in run["ticks"][settle:]]))
            rep.info("lauf", f"{label} nach 2 s: Kontaktpunkte je Glied (Mittel, IST / SOLL)",
                     ", ".join(f"{k} {points(x, k):.2f} / {points(y, k):.2f}" for k in order))
        def spin(run):
            w = np.array([t["w"] for t in run["ticks"][settle:]])
            return np.sqrt(np.mean(w ** 2, axis=0))
        sa, sb = spin(x), spin(y)
        rep.info("lauf", f"{label} nach 2 s: Rumpf-Drehgeschwindigkeit je Weltachse x, y, z (Effektivwert, rad/s, IST / SOLL)",
                 ", ".join(f"{a} {u:.4f} / {v:.4f}" for a, u, v in zip("xyz", sa, sb)))
        if "boden_geome" in y["ticks"][0]:
            ticks = y["ticks"][settle:]
            geoms = {g for t in ticks for g in t["boden_geome"]}
            mean = {g: float(np.mean([t["boden_geome"].get(g, 0.0) for t in ticks])) for g in geoms}
            rep.info("lauf", f"{label} nach 2 s: die Geome des SOLL auf dem Boden (N)",
                     ", ".join(f"{g} {v:.2f}" for g, v in sorted(mean.items(), key=lambda kv: -kv[1])))
    # Measured: what BAM's friction model is given and gives, tick by tick, where the two robots are
    # still in the same state - the run "home" (no policy) until the reference tips over.
    names = km.get("servo", {}).get("namen")
    home_ist, home_soll = next((r for r in ist["laeufe"] if r["name"] == "home"), None), soll_runs.get("home")
    if names and home_ist and home_soll and "servo" in home_ist["ticks"][0] and "servo" in home_soll["ticks"][0]:
        n = next((k for k, t in enumerate(home_soll["ticks"]) if up_of(t["q"]) < 0.9), len(home_soll["ticks"]))
        n = min(n, len(home_ist["ticks"]))
        def series(run, get):
            return np.array([get(t) for t in run["ticks"][1:n]])
        rep.info("servo_lauf", "home bis zum Umkippen des SOLL", f"{n} Ticks ({n * dt:.2f} s): beide Roboter fallen aus 9 mm auf die Sohlen und kippen langsam nach vorn; "
                 f"Aufrichtung am Ende IST {up_of(home_ist['ticks'][n - 1]['q']):.3f}, SOLL {up_of(home_soll['ticks'][n - 1]['q']):.3f}")
        for key, text, unit, scale in (("gelenk", "Gelenkwinkel", "mrad", 1000), ("tempo", "Gelenkgeschwindigkeit", "rad/s", 1)):
            x, y = series(home_ist, lambda t: t[key]), series(home_soll, lambda t: t[key])
            rep.info("servo_lauf", f"home: {text}, Tick für Tick", f"Effektivwert der Abweichung {scale * float(np.sqrt(np.mean((x - y) ** 2))):.3g} {unit}, größte "
                     f"{scale * float(np.max(np.abs(x - y))):.3g} {unit}; Effektivwert im SOLL {scale * float(np.sqrt(np.mean(y ** 2))):.3g} {unit}")
        for key, text in (("tm", "Motormoment des Schritts davor"), ("te", "Last am Gelenk (BAMs torque_external)"), ("reibung", "Reibungsbudget")):
            x, y = series(home_ist, lambda t: t["servo"][key]), series(home_soll, lambda t: t["servo"][key])
            rep.info("servo_lauf", f"home: {text}, Tick für Tick (N·mm)", f"Effektivwert der Abweichung {1000 * float(np.sqrt(np.mean((x - y) ** 2))):.3g}, größte "
                     f"{1000 * float(np.max(np.abs(x - y))):.3g}; Effektivwert im SOLL {1000 * float(np.sqrt(np.mean(y ** 2))):.3g}")
        x, y = series(home_ist, lambda t: t["reibkraft"]), series(home_soll, lambda t: t["reibkraft"])
        rep.info("servo_lauf", "home: Reibmoment, das das Gelenk gab, Tick für Tick (N·mm)", f"Effektivwert der Abweichung {1000 * float(np.sqrt(np.mean((x - y) ** 2))):.3g}; "
                 f"Effektivwert im SOLL {1000 * float(np.sqrt(np.mean(y ** 2))):.3g}")
        x, y = series(home_ist, lambda t: t["p"]), series(home_soll, lambda t: t["p"])
        rep.info("servo_lauf", "home: Rumpf, Tick für Tick", f"größte Abweichung der Lage {1000 * float(np.max(np.linalg.norm(x - y, axis=1))):.2f} mm, der Höhe "
                 f"{1000 * float(np.max(np.abs(x[:, 2] - y[:, 2]))):.2f} mm")
    else:
        rep.info("servo_lauf", "Servos im Lauf", "nicht gemessen (Servoprotokoll fehlt im SOLL oder im IST)")
    # With gear play, tick by tick (measured): the run "home_spiel" until the reference tips over.
    play_ist, play_soll = next((r for r in ist["laeufe"] if r["name"] == "home_spiel"), None), soll_runs.get("home_spiel")
    if play_ist and play_soll and "spiel" in play_ist["ticks"][0] and "spiel" in play_soll["ticks"][0]:
        n = next((k for k, t in enumerate(play_soll["ticks"]) if up_of(t["q"]) < 0.9), len(play_soll["ticks"]))
        n = min(n, len(play_ist["ticks"]))
        grab = lambda run, key: np.array([t[key] for t in run["ticks"][1:n]])
        x, y = grab(play_ist, "spiel"), grab(play_soll, "spiel")
        rep.info("servo_lauf", "home_spiel bis zum Umkippen des SOLL: Getriebespiel je Servo, Tick für Tick", f"{n} Ticks ({n * dt:.2f} s); Effektivwert der Abweichung "
                 f"{math.degrees(float(np.sqrt(np.mean((x - y) ** 2)))):.3f}°, größte {math.degrees(float(np.max(np.abs(x - y)))):.3f}°; größter Ausschlag im SOLL "
                 f"{math.degrees(float(np.max(np.abs(y)))):.3f}°, im IST {math.degrees(float(np.max(np.abs(x)))):.3f}° (Bereich ±1°)")
        x, y = grab(play_ist, "gelenk"), grab(play_soll, "gelenk")
        rep.info("servo_lauf", "home_spiel: Gelenkwinkel (Motorseite), Tick für Tick", f"Effektivwert der Abweichung {1000 * float(np.sqrt(np.mean((x - y) ** 2))):.3g} mrad, größte "
                 f"{1000 * float(np.max(np.abs(x - y))):.3g} mrad; Effektivwert im SOLL {1000 * float(np.sqrt(np.mean(y ** 2))):.3g} mrad")
        x, y = grab(play_ist, "p"), grab(play_soll, "p")
        rep.info("servo_lauf", "home_spiel: Rumpf, Tick für Tick", f"größte Abweichung der Lage {1000 * float(np.max(np.linalg.norm(x - y, axis=1))):.2f} mm, der Höhe "
                 f"{1000 * float(np.max(np.abs(x[:, 2] - y[:, 2]))):.2f} mm")

    # One of the one-shot moves, tick by tick (measured): the pick from the ground. Where the beak's tip
    # goes decides whether it gets what lies there.
    for pick in ("aufheben", "aufheben_spiel"):
        pick_ist, pick_soll = next((r for r in ist["laeufe"] if r["name"] == pick), None), soll_runs.get(pick)
        if pick_ist and pick_soll and pick_ist["ticks"][0].get("schnabel") and pick_soll["ticks"][0].get("schnabel"):
            n = min(len(pick_ist["ticks"]), len(pick_soll["ticks"]))
            a, b = np.array([t["schnabel"] for t in pick_ist["ticks"][:n]]), np.array([t["schnabel"] for t in pick_soll["ticks"][:n]])
            ka, kb = int(np.argmin(a[:, 2])), int(np.argmin(b[:, 2]))
            rep.info("aufheben", f"{pick}: Schnabelspitze am tiefsten Punkt", f"Höhe IST {1000 * a[ka, 2]:.1f} mm nach {ka * dt:.2f} s, SOLL {1000 * b[kb, 2]:.1f} mm nach {kb * dt:.2f} s; "
                     f"vor dem Start des Rumpfs IST {1000 * a[ka, 0]:.1f} mm, SOLL {1000 * b[kb, 0]:.1f} mm; seitlich IST {1000 * a[ka, 1]:.1f} mm, SOLL {1000 * b[kb, 1]:.1f} mm")
            rep.info("aufheben", f"{pick}: Schnabelspitze, Tick für Tick", f"größte Abweichung {1000 * float(np.max(np.linalg.norm(a - b, axis=1))):.1f} mm, Effektivwert "
                     f"{1000 * float(np.sqrt(np.mean(np.sum((a - b) ** 2, axis=1)))):.1f} mm; Weg der Spitze im SOLL {1000 * float(np.max(np.linalg.norm(b - b[0], axis=1))):.0f} mm")
            ja, jb = np.array([t["gelenk"] for t in pick_ist["ticks"][:n]]), np.array([t["gelenk"] for t in pick_soll["ticks"][:n]])
            rep.info("aufheben", f"{pick}: Gelenkwinkel, Tick für Tick", f"Effektivwert der Abweichung {1000 * float(np.sqrt(np.mean((ja - jb) ** 2))):.1f} mrad, größte "
                     f"{1000 * float(np.max(np.abs(ja - jb))):.1f} mrad; größter Winkel um Home im SOLL {1000 * float(np.max(np.abs(jb))):.0f} mrad")
            pa, pb = np.array([t["p"] for t in pick_ist["ticks"][:n]]), np.array([t["p"] for t in pick_soll["ticks"][:n]])
            rep.info("aufheben", f"{pick}: Rumpf", f"tiefste Höhe IST {1000 * float(pa[:, 2].min()):.1f} mm, SOLL {1000 * float(pb[:, 2].min()):.1f} mm; größte Abweichung der Lage "
                     f"{1000 * float(np.max(np.linalg.norm(pa - pb, axis=1))):.1f} mm; andere Bodenkontakte im SOLL: {sum(t.get('boden_sonst', 0) for t in pick_soll['ticks'])}")
        else:
            rep.info("aufheben", pick, "nicht gemessen (der Lauf fehlt im SOLL oder im IST)")

    # The SOLL takes a joint's own friction out of its load by the dof's index, as BAM's actuator does
    # in training. BAM's CPU controller as it ships compares with the joint's id (pollen_soll.py):
    # what the same runs give with it.
    servo_ids = km.get("servo", {})
    if servo_ids:
        rep.info("servo_lauf", "BAMs Reibung im SOLL", f"Index der Reibungszeile je Servo: {servo_ids['reibung_index']} (die dofs {servo_ids['dof_id']}); "
                 f"BAMs CPU-Regler (bam/mujoco.py), wie er ausgeliefert ist, vergleicht mit den Gelenknummern {servo_ids['gelenk_id']}")
    for other in soll.get("cpu_regler", []):
        mine = soll_runs.get(other["name"])
        if mine is None:
            continue
        a, b = run_metrics(mine, dt), run_metrics(other, dt)
        cmd = other["kommando"]
        what = (f"Laufgeschwindigkeit {a['tempo_vor']:.4f} / {b['tempo_vor']:.4f} m/s, " if abs(cmd[0]) > 0 else "") + (f"Drehrate {a['drehrate']:.4f} / {b['drehrate']:.4f} rad/s, " if abs(cmd[2]) > 0 else "")
        rep.info("servo_lauf", f"{other['name']}: SOLL (Index wie im Training) / mit dem CPU-Regler, wie er ausgeliefert ist",
                 f"{what}Rumpfhöhe {a['hoehe']:.4f} / {b['hoehe']:.4f} m, Gelenkgeschwindigkeit {a['tempo_rms']:.4f} / {b['tempo_rms']:.4f}, "
                 f"Rumpf-Drehgeschwindigkeit {a['rumpf_drehung_rms']:.4f} / {b['rumpf_drehung_rms']:.4f}")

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

    # ---------------------------------------------------------------- 5. the soles on the floor
    # Measured, not yet judged: what stands on the floor and how (docs/referenzvergleich.md).
    mm = lambda v: f"{1000 * v:.2f}"
    span = lambda r: f"{mm(r[0])} bis {mm(r[1])}"
    model = soll.get("kontaktmodell")
    if model is None or "kontakt" not in ist["laeufe"][0]["ticks"][0]:
        rep.info("kontakt", "Fußkontakt", "nicht gemessen (kontaktmodell fehlt im SOLL oder kontakt im IST)")
    else:
        o, floor = model["option"], model["boden"]
        soll_geom = {g["name"]: g for g in model["geome"]}
        rep.info("kontakt", "SOLL: Löser", f"Schritt {o['timestep']:g} s, cone {o['cone']} (0 pyramidal, 1 elliptisch), impratio {o['impratio']:g}, "
                 f"solver {o['solver']}, {o['iterations']} Iterationen, noslip {o['noslip_iterations']}, integrator {o['integrator']}")
        rep.info("kontakt", "SOLL: Boden", f"Reibung {floor['reibung']}, condim {floor['condim']}, solref {floor['solref']}, solimp {floor['solimp']}, margin {floor['margin']:g}")
        ist_body = {b["name"]: b for b in ist["koerper"]}
        for side, (geom, link) in enumerate((("left_foot_collision", "left_ankle"), ("right_foot_collision", "right_ankle"))):
            which = ("links", "rechts")[side]
            g = soll_geom.get(geom)
            soles = [f for f in ist_body.get(link, {}).get("formen", []) if f["reibung"] > 0]
            if g is None or "punkte" not in g or not soles:
                rep.info("kontakt", f"Sohle {which}", "fehlt im SOLL oder im IST")
                continue
            a, b = np.array([p for f in soles for p in f["punkte"]]), np.array(g["punkte"])   # (a sole may be several hulls)
            fa, fb = sole_face(a), sole_face(b)
            rep.info("kontakt", f"Sohle {which}: Parameter im SOLL", f"Reibung {g['reibung']}, condim {g['condim']}, solref {g['solref']}, solimp {g['solimp']}, "
                     f"margin {g['margin']:g}, priority {g['priority']}; IST Reibung {soles[0]['reibung']:g}")
            rep.info("kontakt", f"Sohle {which}: Hülle", f"größter Abstand der Hüllen {mm(hull_difference(a, b))} mm; Punkte IST {len(a)}, SOLL {len(b)}; "
                     f"Ausdehnung x/y/z mm IST {span([a[:, 0].min(), a[:, 0].max()])} / {span([a[:, 1].min(), a[:, 1].max()])} / {span([a[:, 2].min(), a[:, 2].max()])}, "
                     f"SOLL {span([b[:, 0].min(), b[:, 0].max()])} / {span([b[:, 1].min(), b[:, 1].max()])} / {span([b[:, 2].min(), b[:, 2].max()])}")
            rep.info("kontakt", f"Sohle {which}: Standfläche (Punkte bis 0,3 mm über dem tiefsten)", f"IST {fa['punkte']} Punkte, x {span(fa['x'])}, y {span(fa['y'])} mm, tiefster {mm(fa['z'])}; "
                     f"SOLL {fb['punkte']} Punkte, x {span(fb['x'])}, y {span(fb['y'])} mm, tiefster {mm(fb['z'])}")
        others = sorted({g["koerper"] for g in model["geome"] if g["name"] not in ("left_foot_collision", "right_foot_collision")})
        mine = sorted(b["name"] for b in ist["koerper"] if b.get("formen"))
        rep.info("kontakt", "Was sonst kollidiert", f"SOLL (Szene {soll['laeufe'][0].get('szene', '?')}): Körper {', '.join(others)}; IST: Glieder {', '.join(mine)}")
        rule = plane_rule(soll, dt)
        if rule is None:
            rep.info("kontakt", "SOLL: Regel für die Kontaktpunkte (MuJoCo, Netz auf Ebene)", "nicht geprüft (die Hülle mit ihren Kanten fehlt im SOLL)")
        else:
            values["kontaktregel"] = {k: (int(v) if not isinstance(v, list) else v) for k, v in rule.items()}
            rep.info("kontakt", "SOLL: Regel für die Kontaktpunkte (MuJoCo mjc_PlaneConvex: tiefste Ecke der Sohlenhülle und bis zu zwei ihrer Nachbarn)",
                     f"Sohlenhülle {rule['ecken_je_sohle'][0]} / {rule['ecken_je_sohle'][1]} Ecken; {rule['punkte']} Kontaktpunkte geprüft: {rule['ecken']} sind Ecken der Hülle; "
                     f"{rule['weitere']} weitere Punkte neben dem ersten: {rule['nachbarn']} sind Nachbarn der ersten Ecke, {rule['weit']} mindestens "
                     f"{mm(rule['abstand'][0])} mm (0,3 × Hüllradius) von ihr entfernt; höchstens {rule['meiste']} Punkte je Fuß. Kern stellt Sohlen und Reifen nach derselben Regel auf (docs/physics.md 5a)")
        weight = 9.81 * sum(b.get("masse", 0.0) for b in ist["koerper"])
        for run in ist["laeufe"]:
            other = soll_runs.get(run["name"])
            if other is None or run["name"] == "home" or run["name"].startswith("rollen") or "kontakt" not in other["ticks"][0]:
                continue
            a, b = foot_contact_metrics(run, dt), foot_contact_metrics(other, dt)
            values[run["name"]]["kontakt"] = {"ist": a, "soll": b}
            label = run["name"]
            both = lambda m, key, f: " / ".join(f(x[key]) if key in x else "-" for x in m)
            num = lambda digits: (lambda v: f"{v:.{digits}f}")
            rep.info("kontakt", f"{label}: Anteil der Zeit am Boden (links / rechts)", f"IST {both(a, 'anteil', num(3))}, SOLL {both(b, 'anteil', num(3))}")
            rep.info("kontakt", f"{label}: tragende Kontaktpunkte je Fuß am Boden", f"IST {both(a, 'punkte', num(2))}, SOLL {both(b, 'punkte', num(2))}")
            rep.info("kontakt", f"{label}: Anteil der Bodenzeit auf einem einzigen Punkt (der Fuß dreht dann frei)", f"IST {both(a, 'einzeln', num(2))}, SOLL {both(b, 'einzeln', num(2))}")
            rep.info("kontakt", f"{label}: Normalkraft je Fuß am Boden (N)", f"IST {both(a, 'kraft', num(3))}, SOLL {both(b, 'kraft', num(3))}; "
                     f"beide Füße im Mittel IST {sum(x['kraft_mittel'] for x in a):.3f}, SOLL {sum(x['kraft_mittel'] for x in b):.3f}, Gewicht {weight:.3f}")
            rep.info("kontakt", f"{label}: Druckpunkt auf der Sohle x, y (mm)", f"IST {both(a, 'druckpunkt', lambda r: mm(r[0]) + ', ' + mm(r[1]))}; SOLL {both(b, 'druckpunkt', lambda r: mm(r[0]) + ', ' + mm(r[1]))}")
            rep.info("kontakt", f"{label}: benutzte Fläche x und y (mm)", f"IST {both(a, 'x', span)} und {both(a, 'y', span)}; SOLL {both(b, 'x', span)} und {both(b, 'y', span)}")
            rep.info("kontakt", f"{label}: Hebel gegen Verdrehen, Last mal Abstand vom Druckpunkt je Newton (mm)", f"IST {both(a, 'hebel', mm)}, SOLL {both(b, 'hebel', mm)}; "
                     f"Breite der gleichzeitig tragenden Punkte (mm) IST {both(a, 'breite', mm)}, SOLL {both(b, 'breite', mm)}")
            rep.info("kontakt", f"{label}: Eindringtiefe, mit der Kraft gewichtet (mm)", f"IST {both(a, 'tiefe', mm)}, SOLL {both(b, 'tiefe', mm)}")
            rep.info("kontakt", f"{label}: Reibkraft je Fuß im Mittel (N, nur SOLL: Box3D gibt sie je Punkt nicht aus)", f"SOLL {both(b, 'reibung', num(3))}; "
                     f"andere Bodenkontakte im SOLL je Tick {np.mean([t.get('boden_sonst', 0) for t in other['ticks']]):.2f}")

    # What one contact point of a sole is in Pollen's simulator, read off its runs: MuJoCo's soft
    # contact acts, point by point, like a spring and a damper along the normal and a damper along
    # the floor (docs/referenzvergleich.md). Fitted over all loaded points of each run.
    for other in soll["laeufe"]:
        rows = [p for t in other["ticks"][int(round(2.0 / dt)):] for k in t.get("kontakt", []) for p in k["punkte"] if len(p) >= 11 and p[3] > 1e-6]
        if len(rows) < 50:
            continue
        q = np.array(rows)
        depth, fn = -q[:, 4], q[:, 3]
        (stiff, damp), *_ = np.linalg.lstsq(np.stack([depth, -q[:, 6]], axis=1), fn, rcond=None)
        only_spring = float(depth @ fn / (depth @ depth))
        vt, ft = np.concatenate([q[:, 7], q[:, 8]]), np.concatenate([q[:, 9], q[:, 10]])
        slip = float(-(vt @ ft) / (vt @ vt)) if vt @ vt > 0 else float("nan")
        used = q[:, 5] / q[:, 3]
        pyramid = (np.abs(q[:, 9]) + np.abs(q[:, 10])) / q[:, 3]
        values.setdefault(other["name"], {})["kontaktpunkt"] = {"steife": float(stiff), "daempfung": float(damp), "steife_allein": only_spring, "schlupf": slip}
        rep.info("kontakt", f"SOLL {other['name']}: ein Kontaktpunkt als Feder und Dämpfer ({len(q)} Punkte)",
                 f"Normalkraft = {stiff:.0f} N/m · Tiefe + {damp:.2f} N·s/m · Eindringtempo (nur Feder: {only_spring:.0f} N/m); mittlere Tiefe {1000 * depth.mean():.3f} mm, Kraft {fn.mean():.3f} N; "
                 f"Reibkraft = {slip:.1f} N·s/m · Gleittempo; Gleittempo im Mittel {1000 * np.abs(vt).mean():.2f} mm/s; "
                 f"Reibkraft/Normalkraft im Mittel {used.mean():.3f}, größte {used.max():.3f}; (|f1|+|f2|)/Normalkraft größte {pyramid.max():.3f}, Anteil über 0,95: {np.mean(pyramid > 0.95):.3f}")

    def slide(bench):
        ticks = bench["ticks"]
        x0 = next((t["x"] for t in ticks if t["t"] >= bench["ruhe"]), 0.0)   # where it lies when the push begins
        at = lambda dist: next((t["moment"] for t in ticks if t["t"] >= bench["ruhe"] and abs(t["x"] - x0) >= dist), None)
        # the speed while the force is at 1 N and at 2 N (over 0.1 s around it)
        def speed(force):
            near = [t for t in ticks if abs(t["moment"] - force) <= 0.05 * bench["rampe"] + 1e-9 or abs(t["moment"] - force) <= 0.025]
            return (near[-1]["x"] - near[0]["x"]) / (near[-1]["t"] - near[0]["t"]) if len(near) > 1 else float("nan")
        return at(0.0001), at(0.001), at(0.01), speed(1.0), speed(2.0)

    def relative(a, b):
        return float("nan") if a is None or b is None else abs(a - b) / abs(b)

    # The sole bench, with the points CPU MuJoCo picks (measured) and with those MuJoCo Warp picks, the
    # simulator Pollen trains in (checked: the SOLL steps that bench in Warp itself).
    for suffix, where in (("", ""), ("_warp", " - MuJoCo Warp, wie Pollen trainiert")):
        turn, push = "sohle" + suffix, "sohle_schieben" + suffix
        if turn in ist and turn in soll:
            a, b = sole_bench_metrics(ist[turn]), sole_bench_metrics(soll[turn])
            values[turn] = {"ist": a, "soll": b}
            nm = lambda v: "dreht nicht so weit" if v is None else f"{v:.4f}"
            head = f"Sohle am Prüfstand{where} ({ist[turn]['masse']:g} kg, Moment um die Hochachse +{ist[turn]['rampe']:g} N·m/s)"
            if "kraft" in a and "kraft" in b:
                rep.info("kontakt", f"{head}: in Ruhe", f"tragende Punkte IST {a['punkte']:.2f}, SOLL {b['punkte']:.2f}; Normalkraft N IST {a['kraft']:.3f}, SOLL {b['kraft']:.3f}; "
                         f"Hebel gegen Verdrehen mm IST {1000 * a['hebel']:.2f}, SOLL {1000 * b['hebel']:.2f}; Breite mm IST {1000 * a['breite']:.1f}, SOLL {1000 * b['breite']:.1f}; "
                         f"Eindringtiefe mm IST {1000 * a['tiefe']:.3f}, SOLL {1000 * b['tiefe']:.3f}")
            rep.info("kontakt", f"{head}: Moment (N·m), bei dem sie 0,01 / 0,1 / 1 rad verdreht ist",
                     f"IST {nm(a['moment_001'])} / {nm(a['moment_01'])} / {nm(a['moment_1'])}, SOLL {nm(b['moment_001'])} / {nm(b['moment_01'])} / {nm(b['moment_1'])}")
            if suffix:
                rep.check("sohle_warp", "punkte", "Sohle (Warp) in Ruhe: tragende Punkte, IST − SOLL",
                          abs(a.get("punkte", float("nan")) - b.get("punkte", float("nan"))))
                rep.check("sohle_warp", "hebel", "Sohle (Warp) in Ruhe: Hebel gegen Verdrehen, relativ",
                          relative(a.get("hebel"), b.get("hebel")))
                for key, angle in (("moment_001", "0,01"), ("moment_01", "0,1"), ("moment_1", "1")):
                    rep.check("sohle_warp", "moment", f"Sohle (Warp): Moment bei {angle} rad verdreht, relativ",
                              relative(a[key], b[key]), f"IST {nm(a[key])}, SOLL {nm(b[key])} N·m")
        if push in ist and push in soll:
            a, b = slide(ist[push]), slide(soll[push])
            values[push] = {"ist": a, "soll": b}
            nm = lambda v: "rutscht nicht so weit" if v is None else f"{v:.3f}"
            rep.info("kontakt", f"Sohle am Prüfstand{where} geschoben (Kraft längs x auf Bodenhöhe +{ist[push]['rampe']:g} N/s): Kraft (N), bei der sie 0,1 / 1 / 10 mm gerutscht ist",
                     f"IST {nm(a[0])} / {nm(a[1])} / {nm(a[2])}, SOLL {nm(b[0])} / {nm(b[1])} / {nm(b[2])}; Geschwindigkeit bei 1 N und 2 N (mm/s) IST {1000 * a[3]:.3f} / {1000 * a[4]:.3f}, "
                     f"SOLL {1000 * b[3]:.3f} / {1000 * b[4]:.3f}")
            if suffix:
                for i, dist in ((1, "1"), (2, "10")):
                    rep.check("sohle_warp", "rutschen", f"Sohle (Warp) geschoben: Kraft bei {dist} mm gerutscht, relativ",
                              relative(a[i], b[i]), f"IST {nm(a[i])}, SOLL {nm(b[i])} N")
    if model is not None and "wirksame_masse" in model:
        for which, e in zip(("links", "rechts"), model["wirksame_masse"]):
            rep.info("kontakt", f"SOLL: wirksame inverse Masse an der Sohle {which} (freier Roboter, Home-Pose)",
                     f"längs x {e['x']:.3f}, y {e['y']:.3f}, senkrecht {e['z']:.3f} 1/kg (also {1 / e['x']:.4f}, {1 / e['y']:.4f}, {1 / e['z']:.4f} kg); um die Hochachse {e['hochachse']:.1f} 1/(kg·m²) ({1 / e['hochachse']:.6f} kg·m²)")

    unused = [f"{g}.{k}" for g in limits for k in limits[g] if (g, k) not in rep.used and not k.startswith("_") and k != "fehlt"]
    lines = ["# Referenzvergleich: Kern (IST) gegen Pollens Simulator (SOLL)", "",
             f"SOLL: MuJoCo {soll.get('mujoco', '?')} + BAM, Pollens Code. IST: Kern, Box3D, Skala {ist['skala']:g}, {ist['schritt_hz']:g} Hz, {ist['substeps']} Sub-Steps.", ""]
    state = rep.worst()
    lines += [{"ok": "**Ergebnis: alle Prüfungen innerhalb der Freigabegrenzen.**",
               "offen": "**Ergebnis: keine Prüfung über ihrer Schranke. Freigabe: NEIN - offene Abweichungen unten.**",
               "FEHLER": "**Ergebnis: FEHLER - mindestens eine Prüfung über ihrer Schranke.**"}[state], ""]
    titles = {"modell": "1. Das Modell in Ruhe", "policy": "2. Die Policy allein", "lauf": "3. Der Roboter auf seiner Policy", "servo": "4. Ein Servo am Prüfstand",
              "kontakt": "5. Fußkontakt (gemessen, noch ohne Grenzen)", "rollen": "6. Auf Rollschuhen",
              "servo_lauf": "7. Die Servos im Lauf (gemessen)", "aufheben": "8. Vom Boden aufheben (gemessen)"}
    for group in ("modell", "policy", "servo", "lauf", "kontakt", "rollen", "servo_lauf", "aufheben"):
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
