#!/usr/bin/env python3
"""The Micro Duck's printed parts as colliders among its own links: a foot does not go through a hip.

    python3 -I tools/micro_duck_self_collision.py ROBOT_XML ASSETS_DIR ROBOT_WALK_XML OUT.inc

ROBOT_XML       robot_allcollisions_backlash.xml from pollen-robotics/microduck_rl (as for
                tools/micro_duck_import.py), ASSETS_DIR the STL folder next to it.
ROBOT_WALK_XML  robot_walk.xml next to it: the robot of Pollen's velocity recipe.

What Pollen's walking training collides (robot_walk.xml as mjlab builds it; tools/referenz/kollisionen.py
computes it with mjlab's own code): the floor meets the two soles alone; of the robot's own parts the
battery holder on the trunk (power_support) and the two lower legs (leg) collide with one another -
the three geoms of class self_collision_only, contype 2, the MJCF's friction 1 - and the two soles
with each other. Everything else passes through everything: a foot through a hip, an upper leg
through the trunk - the real robot cannot. Pollen's all-collisions model gives every printed part a
collision mesh; this writes their convex hulls (as MuJoCo collides a mesh: its hull) per link - all
but the beak's lower half, which moves with Kern's mouth link and has its pads - in the frames of
micro_duck_model.inc (relative to the link's origin, world-aligned, home pose), with the XL330
housings among them. Each hull says what it is in Pollen's walking training:
  * kDuckPartWalk      it collides there (the lower legs), with the friction it has there;
  * kDuckPartWalkOnly  it collides there and with nothing else in any model of Pollen's (the battery
                       holder: self_collision_only in every model - its hull spans the battery and
                       the servos beside it): in Kern too it meets the kDuckPartWalk hulls alone;
  * kDuckPartOwn       Kern's own: Pollen's walking training lets it pass through everything.
                       Frictionless.
And the pairs of links that never collide:
  * parent and child (MuJoCo's default, and Box3D's for jointed bodies),
  * Pollen's own exclude (allcollisions_contacts.xml: neck_pitch / jaw_soft),
  * links whose parts already touch or overlap in the home pose (within 1 mm): a permanent
    phantom contact, as Pollen measured for the jaw.
Kern gives these hulls to the duck in training and on the Lehrer's stage: they touch only the
robot's own parts, never the floor (docs/walker.md, self-collision).
"""
import os
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np  # noqa: E402
from scipy.optimize import linprog  # noqa: E402
from scipy.spatial import ConvexHull  # noqa: E402

import mesh_simplify as ms  # noqa: E402
import micro_duck_import as imp  # noqa: E402

HULL_POINTS = 40       # as the housings' hulls (micro_duck_import.py)
NEAR = 0.001           # m: links whose parts are this close in the home pose never collide
EXCLUDES = [("neck_pitch", "jaw_soft")]  # allcollisions_contacts.xml
# Box3D takes a hull only when each of its faces has a point at least its linear slop behind it
# (hull.c: minWidth = max(0.001 * extent, B3_LINEAR_SLOP), B3_LINEAR_SLOP = 5 mm of Box3D's units). Kern's
# duck is KERN_WALKER_SCALE = 4 times as large, so a part must be 1.25 mm wide everywhere; thin printed
# plates (the upper legs' rigidity plates, 1.0 mm in their hull) are thickened along their thin axis to WIDTH.
WIDTH = 0.0016
OWN, WALK, WALK_ONLY = "kDuckPartOwn", "kDuckPartWalk", "kDuckPartWalkOnly"
OWN_FRICTION = 0.0     # Kern's own parts slide on one another


def walking_set(xml_path):
    """(body, mesh) -> friction of the geoms that collide among the robot's own in the walking model:
    its class self_collision_only (contype 2), with the friction the MJCF gives them (MuJoCo's default 1)."""
    root = ET.parse(xml_path).getroot()
    classes = [d for d in root.iter("default") if d.get("class") == "self_collision_only"]
    assert len(classes) == 1 and classes[0].find("geom").get("contype") == "2" and classes[0].find("geom").get("conaffinity") == "2"
    default = classes[0].find("geom").get("friction", "1")
    out = {}
    for body in root.iter("body"):
        for g in body.findall("geom"):
            if g.get("class") == "self_collision_only":
                key = (body.get("name"), g.get("mesh"))
                assert key not in out
                out[key] = float(g.get("friction", default).split()[0])
    return out


def distance(a, b):
    """The distance of two convex point sets' hulls (the L-infinity norm, a linear programme):
    min t with |sum la_i a_i - sum mu_j b_j| <= t per axis, la, mu >= 0, sum la = sum mu = 1."""
    na, nb = len(a), len(b)
    n = na + nb + 1
    c = np.zeros(n)
    c[-1] = 1
    A_ub, b_ub = [], []
    for k in range(3):
        for sign in (1, -1):
            row = np.zeros(n)
            row[:na] = sign * a[:, k]
            row[na:na + nb] = -sign * b[:, k]
            row[-1] = -1
            A_ub.append(row)
            b_ub.append(0.0)
    A_eq = np.zeros((2, n))
    A_eq[0, :na] = 1
    A_eq[1, na:na + nb] = 1
    r = linprog(c, A_ub=np.array(A_ub), b_ub=b_ub, A_eq=A_eq, b_eq=[1, 1], bounds=[(0, None)] * n, method="highs")
    assert r.success, r.message
    return float(r.x[-1])


def min_width(points):
    """The least width of the hull over its faces (Box3D's test): for each face, how far the point
    furthest behind it is."""
    hull = ConvexHull(points)
    return min(float(np.max(-(points @ eq[:3] + eq[3]))) for eq in hull.equations)


def main():
    xml_path, assets, walk_path, out = sys.argv[1:5]
    walk = walking_set(walk_path)
    found = set()
    links = imp.load_robot(xml_path, assets)
    by_joint = {l["joint"][0]: i for i, l in enumerate(links) if l["joint"]}
    order = [0] + [by_joint[n] for n in imp.POLICY_ORDER]  # Kern's link order (the mouth, last, has none)
    remap = {old: new for new, old in enumerate(order)}
    cache = {}
    hulls = []  # (kern link, points relative to the link's origin, world-aligned, home pose)
    for i in order:
        l = links[i]
        # the printed parts, and the XL330 housings (Kern's housings in the game collide anyway)
        servos = [{"path": b["path"], "pos": b["gpos"], "R": b["R"], "mesh": "xl330"} for b in l["boxes"] if not b["sole"]]
        for p in l["parts"] + servos + l["self_only"]:
            if p["mesh"] in imp.MOUTH_PARTS:
                continue  # the beak's lower half moves with Kern's mouth link: its pads are colliders of their own
            key = (l["name"], p["mesh"])
            only = any(p is q for q in l["self_only"])
            assert key in walk or not only, "a self_collision_only geom that the walking model does not collide: %s %s" % key
            kind = WALK_ONLY if only else WALK if key in walk else OWN
            if kind != OWN:
                assert key not in found, "two geoms of %s %s: which one walks?" % key
                found.add(key)
            if p["path"] not in cache:
                cache[p["path"]] = ms.weld(ms.read_stl(p["path"]))
            pw = imp.part_world(cache[p["path"]][0], l, {"pos": p["pos"], "R": p["R"]})
            H = ms.hull_points(pw, HULL_POINTS)
            thick = 0.0
            while min_width(H) < WIDTH:
                # thicken along the thinnest axis, as little as it takes (0.1 mm steps)
                thick += 0.0001
                axis = np.linalg.svd(pw - pw.mean(0))[2][2]
                H = ms.hull_points(np.vstack([pw + 0.5 * thick * axis, pw - 0.5 * thick * axis]), HULL_POINTS)
            if thick:
                print("  %s %s: %.1f mm thicker, for Box3D" % (l["name"], p["mesh"], 1000 * thick))
            hulls.append((remap[i], l["name"] + " " + p["mesh"], np.array(l["origin"]), H, p["mesh"], kind, OWN_FRICTION if kind == OWN else walk[key]))
    assert found == set(walk), "the walking model's colliding parts that the all-collisions model lacks: %s" % sorted(set(walk) - found)
    names = [links[i]["name"] for i in order]
    parent = [remap[links[i]["parent"]] if links[i]["parent"] >= 0 else -1 for i in order]
    never = set()
    for a, b in EXCLUDES:
        never.add(tuple(sorted((names.index(a), names.index(b)))))
    for k in range(len(order)):
        if parent[k] >= 0:
            never.add(tuple(sorted((k, parent[k]))))
    near = {}
    for x in range(len(hulls)):
        for y in range(x + 1, len(hulls)):
            la, lb = hulls[x][0], hulls[y][0]
            pair = tuple(sorted((la, lb)))
            if la == lb or pair in never:
                continue
            if WALK_ONLY in (hulls[x][5], hulls[y][5]) and WALK not in (hulls[x][5], hulls[y][5]):
                continue  # (these two never meet: the battery holder meets the lower legs alone)
            d = distance(hulls[x][3], hulls[y][3])
            if d < NEAR:
                near[pair] = min(d, near.get(pair, 1.0))
    never |= set(near)
    lines = ["// Generated by tools/micro_duck_self_collision.py from Pollen Robotics' microduck_rl",
             "// (robot_allcollisions_backlash.xml, Apache-2.0). Do not edit by hand.",
             "// The printed parts' collision meshes as convex hulls, per link (Kern's link order): they touch",
             "// only the robot's own parts. Points relative to the link's origin, world-aligned, home pose.",
             "// walk: what the part is in Pollen's walking training (robot_walk.xml as mjlab builds it):",
             "//   kDuckPartOwn       nothing - there it passes through everything; a collider of Kern's own, frictionless",
             "//   kDuckPartWalk      it collides there with the other parts that do (class self_collision_only, contype 2)",
             "//   kDuckPartWalkOnly  the same, and self_collision_only in every model of Pollen's: it meets the",
             "//                      kDuckPartWalk parts alone",
             "// friction: the MJCF's for the parts of the walking training, 0 for Kern's own.",
             "enum { kDuckPartOwn = 0, kDuckPartWalk = 1, kDuckPartWalkOnly = 2 };",
             "struct DuckPartHull { i32 link, first, count; const char* mesh; i32 walk; f32 friction; };",
             "const DuckPartHull kDuckPartHulls[] = {"]
    flat = []
    for link, name, origin, H, mesh, kind, friction in hulls:
        rel = H - origin
        lines.append('    {%d, %d, %d, "%s", %s, %s},  // %s' % (link, len(flat) // 3, len(rel), mesh, kind, imp.cf(friction), name.split(" ")[0]))
        flat += [float(v) for p in rel for v in p]
    lines.append("};")
    lines.append("const float kDuckPartPoints[] = {")
    for k in range(0, len(flat), 12):
        lines.append("    " + ", ".join(imp.cf(v) for v in flat[k:k + 12]) + ",")
    lines.append("};")
    lines.append("// Pairs of links that never touch each other: parent and child, Pollen's exclude, and links")
    lines.append("// whose parts are within %g mm in the home pose (the distance in a comment)." % (1000 * NEAR))
    lines.append("const i32 kDuckPartNever[][2] = {")
    for a, b in sorted(never):
        why = ("  // %s / %s: %.2f mm apart at home" % (names[a], names[b], 1000 * near[(a, b)])) if (a, b) in near else \
              ("  // %s / %s" % (names[a], names[b]))
        lines.append("    {%d, %d},%s" % (a, b, why))
    lines.append("};")
    open(out, "w").write("\n".join(lines) + "\n")
    print("%d part hulls on %d links (%d of Pollen's walking training), %d pairs never collide (%d near at home)" % (
        len(hulls), len({h[0] for h in hulls}), sum(1 for h in hulls if h[5] != OWN), len(never), len(near)))
    for a, b in sorted(near):
        print("  near at home: %s / %s %.2f mm" % (names[a], names[b], 1000 * near[(a, b)]))


if __name__ == "__main__":
    main()
