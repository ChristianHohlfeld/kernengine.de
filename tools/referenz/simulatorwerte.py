#!/usr/bin/env python3
"""What only Pollen's simulator knows about the Micro Duck's model, for Kern's importer.

  simulatorwerte.py soll.json kern/third_party/microduck/mujoco_constants.json
  simulatorwerte.py soll.json --pruefen kern/third_party/microduck/mujoco_constants.json

Kern computes the robot's contacts and joint friction as MuJoCo does (docs/physics.md 5a). Some of
the numbers MuJoCo solves with are its own, made when it compiles the model, and cannot be derived
from the MJCF without it. This writes them out of the SOLL (tools/referenz/pollen_soll.py) into a
file the importer reads (tools/micro_duck_import.py). With --pruefen it writes nothing and compares
instead: the hulls' graphs must be the same, every number within 1e-9 of its size. The workflow
"Pollen-Referenz" does that in every run: the file in the repository is the pinned simulator's.

* "sohlen", "reifen": the contact points of the soles and of the skates' tyres on flat ground.
  MuJoCo collides a mesh with a plane through the mesh's convex hull (mjc_PlaneConvex): the deepest
  hull vertex, found by climbing along the hull's edges, and up to two of its neighbours. Which
  vertices a hull has and how they are joined is mjModel.mesh_graph, built by qhull at compile time.
  "punkte" - the hull's vertices relative to the link's position, world axes, in the home pose (the
  frame Kern builds its links in), metres; "kanten_start"[i] - where vertex i's neighbours begin in
  "kanten", a list that ends with -1; "abstand" - MuJoCo's spacing between the first contact and the
  others, 0.3 x the geom's bounding radius. The four tyres share one graph.
* "schalen": the same for every other mesh geom that touches the floor in Pollen's test scene
  (scene.xml, robot_groundcontact.xml: the battery, the hips, the legs, the head's shells and the
  beak's frame) - what a robot that fell lies on there. Per geom its body, mesh ("netz"), friction
  and the hull with its graph, in the model's order.
* "aussen": the same for the printed parts of the trunk and the head as the MJCF has them (every mesh
  geom of "trunk_base" and "jaw_soft" but the servo housings, robot_allcollisions_backlash.xml): the
  robot's outside, on which the real robot lies when it falls on its side or back; the importer
  takes those that can touch flat ground.
* "koerper_invweight0": per model ("laufen", "rollen") and body what MuJoCo takes as the body's
  inverse inertia where it sets a contact's softness (mjModel.body_invweight0: translation 1/kg,
  rotation 1/(kg m^2)), with BAM's rotor inertia on the servo joints.
* "dof_invweight0": per model and hinge the same for the joint's friction (mjModel.dof_invweight0,
  1/(kg m^2)).
* "kontakt", "gelenkreibung", "radlager": solref and solimp of the floor contact, of the servo
  joints' friction (as infer_policy.py sets it) and of the free wheels' bearings; "radlager" also
  has the bearing's friction (N*m, infer_policy.py --roller).
* "spiel": the gear play the policies are trained with (the model's "backlash" hinges, one in series
  with every servo joint; the third model, "spiel", has them): the range (rad), the hinge's inertia
  and damping, solref and solimp of its limits, and per servo joint the play hinge's
  dof_invweight0.
* "gelenkanschlag": solref and solimp of the servo joints' own limits (their range), the same for
  every servo joint of the three models, without a margin.
"""
import base64
import gzip
import json
import sys

SPACING = 0.3   # MuJoCo engine_collision_convex.c: tolplanemesh


def graph(geom):
    net = geom["netz"]
    return {"punkte": [geom["punkte"][i] for i in net["ecken"]], "kanten_start": net["kanten_start"], "kanten": net["kanten"],
            "abstand": SPACING * net["rbound"]}


def difference(a, b, where="") -> str:
    """Where two values of the file differ ("" when they do not): numbers within 1e-9 of their size."""
    if isinstance(a, dict) and isinstance(b, dict):
        if a.keys() != b.keys():
            return f"{where}: keys {sorted(set(a) ^ set(b))}"
        return next((d for d in (difference(a[k], b[k], f"{where}/{k}") for k in a) if d), "")
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            return f"{where}: {len(a)} and {len(b)} entries"
        return next((d for d in (difference(x, y, f"{where}[{i}]") for i, (x, y) in enumerate(zip(a, b))) if d), "")
    if isinstance(a, float) or isinstance(b, float):
        return "" if abs(a - b) <= 1e-9 * max(abs(a), abs(b), 1e-3) else f"{where}: {a!r} and {b!r}"
    return "" if a == b else f"{where}: {a!r} and {b!r}"


def main(argv):
    check = "--pruefen" in argv
    if check:
        argv = [a for a in argv if a != "--pruefen"]
    if len(argv) != 3:
        print(__doc__)
        return 2
    soll = json.load(open(argv[1]))
    walk, roll, play = soll["kontaktmodell"], soll.get("kontaktmodell_rollen"), soll.get("kontaktmodell_spiel")
    if roll is None or play is None:
        print("the SOLL has no run on the skates (kontaktmodell_rollen) or none with gear play (kontaktmodell_spiel)")
        return 1
    # the play hinges: all alike but for their inverse inertia
    behind = {j["name"][len("passive_"):-len("_backlash")]: j for j in play["gelenke"] if j["name"].endswith("_backlash")}
    one = next(iter(behind.values()))
    alike = ("bereich", "armatur", "daempfung", "solref_limit", "solimp_limit", "margin", "reibung")
    if any(j[k] != one[k] for j in behind.values() for k in alike) or one["margin"] != 0 or one["reibung"] != 0 or not one["begrenzt"]:
        print("the play hinges are not all alike, or have a margin or a friction")
        return 1
    soles = []
    for geom in walk["geome"]:
        if geom["name"].endswith("_foot_collision"):
            soles.append({"geom": geom["name"], "koerper": geom["koerper"], **graph(geom)})
    if len(soles) != 2:
        print(f"expected the two soles in the SOLL's contact model, found {len(soles)}")
        return 1
    shells = []
    floor = walk["boden"]
    for geom in walk["geome"]:
        touches = (geom["contype"] & floor["conaffinity"]) or (floor["contype"] & geom["conaffinity"])
        if not touches or geom["name"].endswith("_foot_collision"):
            continue
        if geom.get("netz") is None or not geom.get("netzname"):
            print(f"{geom['koerper']}: a geom on the floor that is no mesh with a hull graph (type {geom['typ']})")
            return 1
        if geom["condim"] != 3 or geom["priority"] != 0:
            print(f"{geom['koerper']}/{geom['netzname']}: condim {geom['condim']}, priority {geom['priority']} - not MJCF's defaults")
            return 1
        shells.append({"koerper": geom["koerper"], "netz": geom["netzname"], "reibung": geom["reibung"][0], **graph(geom)})
    outside = []
    for geom in soll.get("aussen", []):
        if geom.get("netz") is None or geom["condim"] != 3 or geom["priority"] != 0:
            print(f"{geom['koerper']}/{geom['netzname']}: no hull graph, or not MJCF's defaults")
            return 1
        outside.append({"koerper": geom["koerper"], "netz": geom["netzname"], "reibung": geom["reibung"][0], **graph(geom)})
    if not outside:
        print("the SOLL names no printed parts of trunk and head (aussen)")
        return 1
    wheel_of = {j["koerper"]: j for j in roll["gelenke"] if j["name"].endswith("_wheel")}
    tyres, shared = [], None
    for geom in roll["geome"]:
        joint = wheel_of.get(geom["koerper"])
        if joint is None:
            continue
        g = graph(geom)
        if shared is None:
            shared = {"kanten_start": g["kanten_start"], "kanten": g["kanten"], "abstand": g["abstand"]}
        if (g["kanten_start"], g["kanten"], g["abstand"]) != (shared["kanten_start"], shared["kanten"], shared["abstand"]):
            print("the tyres do not share one hull graph")
            return 1
        tyres.append({"gelenk": joint["name"], "koerper": geom["koerper"], "punkte": g["punkte"]})
    if len(tyres) != 4:
        print(f"expected four tyres in the SOLL's contact model on the skates, found {len(tyres)}")
        return 1
    hinges = lambda model: {j["name"]: j["dof_invweight0"] for j in model["gelenke"] if "backlash" not in j["name"]}
    if set(behind) != set(hinges(walk)):
        print("not every servo joint has a play hinge")
        return 1
    # the servo joints' own limits: all alike in the three models
    servos = [j for model in (walk, roll, play) for j in model["gelenke"] if "backlash" not in j["name"] and not j["name"].endswith("_wheel")]
    stop = servos[0]
    if any(j[k] != stop[k] for j in servos for k in ("solref_limit", "solimp_limit", "margin")) or stop["margin"] != 0 or not all(j["begrenzt"] for j in servos):
        print("the servo joints' limits are not all alike, or have a margin, or a servo joint has no range")
        return 1
    servo = walk["servo"]
    bearing = next(iter(wheel_of.values()))
    geom = soles[0]["geom"]
    sole = next(g for g in walk["geome"] if g["name"] == geom)
    for g in walk["geome"] + roll["geome"] + play["geome"] + [walk["boden"], roll["boden"], play["boden"]]:
        if (g["solref"], g["solimp"]) != (sole["solref"], sole["solimp"]):
            print("the model's contacts do not all have the same solref and solimp")
            return 1
    out = {"quelle": f"MuJoCo {soll.get('mujoco', '?')} with BAM, the scenes of {soll.get('modell', '?')} and of the skates (tools/referenz/quelle.json)",
           "kontakt": {"solref": sole["solref"], "solimp": sole["solimp"]},
           "gelenkreibung": {"solref": servo["dof_solref_friction"][0], "solimp": servo["dof_solimp_friction"][0]},
           "radlager": {"reibung": bearing["reibung"], "armatur": bearing["armatur"], "solref": bearing["solref_friction"], "solimp": bearing["solimp_friction"]},
           "koerper_invweight0": {"laufen": walk["koerper_invweight0"], "rollen": roll["koerper_invweight0"], "spiel": play["koerper_invweight0"]},
           "dof_invweight0": {"laufen": hinges(walk), "rollen": hinges(roll), "spiel": hinges(play)},
           "spiel": {"bereich": one["bereich"], "armatur": one["armatur"], "daempfung": one["daempfung"], "solref": one["solref_limit"],
                     "solimp": one["solimp_limit"], "dof_invweight0": {name: j["dof_invweight0"] for name, j in behind.items()}},
           "gelenkanschlag": {"solref": stop["solref_limit"], "solimp": stop["solimp_limit"]},
           "sohlen": soles, "reifen": {**shared, "raeder": tyres}, "schalen": shells, "aussen": outside}
    if check:
        have = json.load(open(argv[2]))
        have.pop("quelle", None)
        out.pop("quelle")
        d = difference(json.loads(json.dumps(out)), have)
        print(f"{argv[2]} is not the simulator's: {d}" if d else f"{argv[2]} is the simulator's")
        if d:
            # The simulator's file, to take over where the model or the simulator changed on purpose
            # (gzip, base64, between the two marks): the runner's files do not leave it otherwise.
            full = {"quelle": f"MuJoCo {soll.get('mujoco', '?')} with BAM, the scenes of {soll.get('modell', '?')} and of the skates (tools/referenz/quelle.json)", **out}
            text = json.dumps(full, separators=(",", ":")) + "\n"
            print("----- mujoco_constants.json (gzip, base64) -----")
            blob = base64.b64encode(gzip.compress(text.encode(), mtime=0)).decode()
            for k in range(0, len(blob), 76):
                print(blob[k:k + 76])
            print("----- end -----")
        return 1 if d else 0
    with open(argv[2], "w") as f:
        json.dump(out, f, separators=(",", ":"))
        f.write("\n")
    for s in soles:
        print(f"{s['geom']}: {len(s['punkte'])} points, {len(s['kanten'])} edge entries, spacing {1000 * s['abstand']:.3f} mm")
    print(f"shells: {len(shells)} geoms, {sum(len(x['punkte']) for x in shells)} points")
    print(f"tyres: {len(tyres)} x {len(tyres[0]['punkte'])} points, {len(shared['kanten'])} edge entries, spacing {1000 * shared['abstand']:.3f} mm")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
