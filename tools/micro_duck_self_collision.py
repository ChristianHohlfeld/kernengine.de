#!/usr/bin/env python3
"""The Micro Duck's printed parts as colliders among its own links: a foot does not go through a hip.

    python3 -I tools/micro_duck_self_collision.py ROBOT_XML ASSETS_DIR OUT.inc

ROBOT_XML  robot_allcollisions_backlash.xml from pollen-robotics/microduck_rl (as for
           tools/micro_duck_import.py), ASSETS_DIR the STL folder next to it.

Pollen's training lets only the two soles collide (mjlab CollisionCfg FULL_COLLISION: every other
geom is switched off), so in its simulator a foot can pass through a hip or the other leg - the
real robot cannot. Pollen's all-collisions model gives every printed part a collision mesh; this
writes their convex hulls (as MuJoCo collides a mesh: its hull) per link - all but the beak's lower
half, which moves with Kern's mouth link and has its pads - in the frames of
micro_duck_model.inc (relative to the link's origin, world-aligned, home pose), with the XL330
housings among them, and the pairs of
links that never collide:
  * parent and child (MuJoCo's default, and Box3D's for jointed bodies),
  * Pollen's own exclude (allcollisions_contacts.xml: neck_pitch / jaw_soft),
  * links whose parts already touch or overlap in the home pose (within 1 mm): a permanent
    phantom contact, as Pollen measured for the jaw.
Kern gives these hulls to the duck in training and on the Lehrer's stage: they touch only the
robot's own parts, never the floor (docs/walker.md, self-collision).
"""
import os
import sys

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
    xml_path, assets, out = sys.argv[1:4]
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
        for p in l["parts"] + servos:
            if p["mesh"] in imp.MOUTH_PARTS:
                continue  # the beak's lower half moves with Kern's mouth link: its pads are colliders of their own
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
            hulls.append((remap[i], l["name"] + " " + p["mesh"], np.array(l["origin"]), H))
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
            d = distance(hulls[x][3], hulls[y][3])
            if d < NEAR:
                near[pair] = min(d, near.get(pair, 1.0))
    never |= set(near)
    lines = ["// Generated by tools/micro_duck_self_collision.py from Pollen Robotics' microduck_rl",
             "// (robot_allcollisions_backlash.xml, Apache-2.0). Do not edit by hand.",
             "// The printed parts' collision meshes as convex hulls, per link (Kern's link order): they touch",
             "// only the robot's own parts. Points relative to the link's origin, world-aligned, home pose.",
             "struct DuckPartHull { i32 link, first, count; };",
             "const DuckPartHull kDuckPartHulls[] = {"]
    flat = []
    for link, name, origin, H in hulls:
        rel = H - origin
        lines.append("    {%d, %d, %d},  // %s" % (link, len(flat) // 3, len(rel), name))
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
    print("%d part hulls on %d links, %d pairs never collide (%d near at home)" % (
        len(hulls), len({h[0] for h in hulls}), len(never), len(near)))
    for a, b in sorted(near):
        print("  near at home: %s / %s %.2f mm" % (names[a], names[b], 1000 * near[(a, b)]))


if __name__ == "__main__":
    main()
