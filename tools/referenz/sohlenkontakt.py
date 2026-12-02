#!/usr/bin/env python3
"""The soles' contact points as Pollen's simulator has them, for Kern's importer.

  sohlenkontakt.py soll.json kern/third_party/microduck/sole_contact.json

MuJoCo collides a mesh with a plane through the mesh's convex hull (mjc_PlaneConvex): the deepest
hull vertex, found by climbing along the hull's edges, and up to two of its neighbours. Which
vertices a sole has and how they are joined is MuJoCo's own data (mjModel.mesh_graph, built by
qhull at compile time) - it cannot be derived from the mesh without MuJoCo. This writes it out of
the SOLL (tools/referenz/pollen_soll.py) into a file the importer reads
(tools/micro_duck_import.py). The workflow "Pollen-Referenz" writes it again in every run and
compares: the file in the repository is the pinned simulator's.

Per sole: "punkte" - the hull's vertices relative to the foot link's position, world axes, in the
home pose (the frame Kern builds its links in), metres; "kanten_start"[i] - where vertex i's
neighbours begin in "kanten", a list that ends with -1; "abstand" - MuJoCo's spacing between the
first contact and the others, 0.3 x the geom's bounding radius.
"""
import json
import sys

SPACING = 0.3   # MuJoCo engine_collision_convex.c: tolplanemesh


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    soll = json.load(open(argv[1]))
    soles = []
    for geom in soll["kontaktmodell"]["geome"]:
        net = geom.get("netz")
        if not net:
            continue
        points = [geom["punkte"][i] for i in net["ecken"]]
        soles.append({"geom": geom["name"], "koerper": geom["koerper"], "punkte": points,
                      "kanten_start": net["kanten_start"], "kanten": net["kanten"], "abstand": SPACING * net["rbound"]})
    if len(soles) != 2:
        print(f"expected the two soles in the SOLL's contact model, found {len(soles)}")
        return 1
    out = {"quelle": f"MuJoCo {soll.get('mujoco', '?')}, mjModel.mesh_graph of {soll.get('modell', '?')}'s scene (tools/referenz/quelle.json)",
           "sohlen": soles}
    with open(argv[2], "w") as f:
        json.dump(out, f, separators=(",", ":"))
        f.write("\n")
    for s in soles:
        print(f"{s['geom']}: {len(s['punkte'])} points, {len(s['kanten'])} edge entries, spacing {1000 * s['abstand']:.3f} mm")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
