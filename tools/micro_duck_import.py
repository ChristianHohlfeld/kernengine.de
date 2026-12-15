#!/usr/bin/env python3
"""Imports Pollen Robotics' Micro Duck into Kern: robot model and walking policy.

    python3 -I tools/micro_duck_import.py ROBOT_XML ASSETS_DIR POLICY_ONNX OUT_DIR

ROBOT_XML    robot_allcollisions_backlash.xml from pollen-robotics/microduck_rl
             (src/mjlab_microduck/robot/microduck/), the model the velstand policy was trained on.
ASSETS_DIR   the STL folder next to it. Only the extents of the colliding meshes are read:
             the XL330 servo housing and the two soles. No mesh is copied into Kern.
POLICY_ONNX  velstand.onnx from huggingface.co/pollen-robotics/microduck-policies.

Writes OUT_DIR/micro_duck_model.inc and OUT_DIR/micro_duck_velstand.inc (C++ initialisers,
included by src/game/walker.cpp). Needs only the Python standard library.

What is converted, and how (docs/walker.md explains why):
  * Bodies, joints, masses, centres of mass and full inertia tensors from the MJCF, posed in the
    STAND keyframe (the policy's home pose). Kern builds every link in that pose; the joints carry
    the home angle as their reference, so a joint reads exactly the MJCF angle.
  * Actor frames are world-aligned (no rotation): inertia tensors and collider boxes are rotated
    into the world frame of the home pose.
  * Colliders are what collides in training (mjlab CollisionCfg FULL_COLLISION): the two soles
    (friction 1, priority 1) and every XL330 housing (condim 1, the default friction 1: against the
    terrain MuJoCo takes the larger condim and friction, so a housing on the floor grips); and what
    else touches the floor in Pollen's test scene (robot_groundcontact.xml: battery, hips, legs,
    head shells, the beak's frame - mujoco_constants.json "schalen"). Each becomes the convex hull
    of its mesh.
  * The policy: obs normaliser (mean, divisor) and the four Gemm layers, as exact hex floats.
"""
import json
import math
import os
import struct
import sys
import xml.etree.ElementTree as ET

# ---------------------------------------------------------------- small linear algebra

def qmul(a, b):
    aw, ax, ay, az = a
    bw, bx, by, bz = b
    return (aw * bw - ax * bx - ay * by - az * bz,
            aw * bx + ax * bw + ay * bz - az * by,
            aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw)

def qnorm(q):
    n = math.sqrt(sum(x * x for x in q))
    return tuple(x / n for x in q)

def qmat(q):
    w, x, y, z = qnorm(q)
    return [[1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)],
            [2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)],
            [2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)]]

def mmul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]

def mvec(a, v):
    return [sum(a[i][k] * v[k] for k in range(3)) for i in range(3)]

def mT(a):
    return [[a[j][i] for j in range(3)] for i in range(3)]

def add(a, b):
    return [a[i] + b[i] for i in range(3)]

def rz(angle):
    c, s = math.cos(angle), math.sin(angle)
    return [[c, -s, 0], [s, c, 0], [0, 0, 1]]

def floats(s, n=None):
    v = [float(x) for x in s.split()]
    assert n is None or len(v) == n, s
    return v

# ---------------------------------------------------------------- MJCF

HOME = {  # STAND keyframe (scene.xml) = HOME_FRAME (microduck_constants.py)
    "left_hip_yaw": 0.0, "left_hip_roll": -0.08726646259971647, "left_hip_pitch": -0.457924,
    "left_knee": -0.004940, "left_ankle": 0.452984,
    "neck_pitch": 0.3490658503988659, "head_pitch": 0.3490658503988659, "head_yaw": 0.0, "head_roll": 0.0,
    "right_hip_yaw": 0.0, "right_hip_roll": 0.08726646259971647, "right_hip_pitch": 0.457924,
    "right_knee": 0.004940, "right_ankle": -0.452984,
}
POLICY_ORDER = ["left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle",
                "neck_pitch", "head_pitch", "head_yaw", "head_roll",
                "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"]
SERVO_MESH = "xl330"
TIRE_MESH = "tire"  # the roller skates' wheels (robot_groundcontact_rollers_backlash.xml)
SOLES = {"left_foot_collision", "right_foot_collision"}
SENSOR_SITES = {"head_camera", "tof", "imu", "mouth_tip", "left_foot", "right_foot"}  # camera, ToF, trunk IMU, beak tip, the feet (velocity rewards)


def stl_extent(path):
    data = open(path, "rb").read()
    lo, hi = [1e9] * 3, [-1e9] * 3
    if data[:5] == b"solid" and b"facet" in data[:400]:
        for line in data.decode(errors="ignore").splitlines():
            p = line.split()
            if p and p[0] == "vertex":
                v = [float(x) for x in p[1:4]]
                lo = [min(lo[i], v[i]) for i in range(3)]
                hi = [max(hi[i], v[i]) for i in range(3)]
    else:
        n = struct.unpack_from("<I", data, 80)[0]
        for t in range(n):
            off = 84 + t * 50 + 12
            for k in range(3):
                v = struct.unpack_from("<3f", data, off + 12 * k)
                lo = [min(lo[i], v[i]) for i in range(3)]
                hi = [max(hi[i], v[i]) for i in range(3)]
    return [(lo[i] + hi[i]) / 2 for i in range(3)], [hi[i] - lo[i] for i in range(3)]


def load_robot(xml_path, assets):
    root = ET.parse(xml_path).getroot()
    meshes = {}
    for m in root.iter("mesh"):
        f = m.get("file")
        meshes[m.get("name") or os.path.splitext(f)[0]] = os.path.join(assets, f)
    links = []  # (name, joint, parent index, origin, R, inertial, boxes)
    materials = {m.get("name"): floats(m.get("rgba"), 4) for m in root.iter("material")}

    def walk(body, parent, p_pos, p_R):
        pos = floats(body.get("pos", "0 0 0"), 3)
        quat = floats(body.get("quat", "1 0 0 0"), 4)
        origin = add(p_pos, mvec(p_R, pos))
        R = mmul(p_R, qmat(quat))
        joint = None
        for j in body.findall("joint"):
            name = j.get("name")
            if name.startswith("passive_") and name.endswith("_wheel"):
                joint = (name, None, None)  # a roller's free-spinning wheel (rollers model)
                continue
            if name.startswith("passive_"):
                continue  # gearbox backlash (+-1 degree): not modelled, see docs/walker.md
            assert j.get("type", "hinge") == "hinge" and floats(j.get("axis", "0 0 1")) == [0, 0, 1]
            assert floats(j.get("pos", "0 0 0")) == [0, 0, 0]
            lo, hi = floats(j.get("range"), 2)
            joint = (name, lo, hi)
            R = mmul(R, rz(HOME[name]))  # posed in the home keyframe
        inertial = body.find("inertial")
        ipos = floats(inertial.get("pos"), 3)
        mass = float(inertial.get("mass"))
        fi = floats(inertial.get("fullinertia"), 6)
        assert inertial.get("quat") is None
        I = [[fi[0], fi[3], fi[4]], [fi[3], fi[1], fi[5]], [fi[4], fi[5], fi[2]]]
        boxes = []
        parts = []  # the printed parts' collision meshes (micro_duck_self_collision.py)
        self_only = []  # class self_collision_only (contype 2: the battery holder), for the same tool
        for g in body.findall("geom"):
            if g.get("class") == "self_collision_only":
                self_only.append({"mesh": g.get("mesh"), "path": meshes[g.get("mesh")], "pos": floats(g.get("pos", "0 0 0"), 3),
                                  "R": qmat(floats(g.get("quat", "1 0 0 0"), 4))})
            if g.get("class") not in ("collision",):
                continue
            mesh = g.get("mesh")
            sole = g.get("name") in SOLES
            if not sole and mesh != SERVO_MESH and mesh != TIRE_MESH:
                parts.append({"mesh": mesh, "path": meshes[mesh], "pos": floats(g.get("pos", "0 0 0"), 3),
                              "R": qmat(floats(g.get("quat", "1 0 0 0"), 4))})
                continue  # not colliding in training (CollisionCfg disables unnamed geoms)
            c, size = stl_extent(meshes[mesh])
            gR = qmat(floats(g.get("quat", "1 0 0 0"), 4))
            gpos = floats(g.get("pos", "0 0 0"), 3)
            # body-local centre and orientation of the box, then the joint's home rotation
            local_c = add(gpos, mvec(gR, c))
            boxes.append({"c": local_c, "R": gR, "size": size, "sole": sole, "path": meshes[mesh], "gpos": gpos, "name": g.get("name")})
        visuals = []
        for g in body.findall("geom"):
            if g.get("class") == "visual":
                visuals.append({"mesh": g.get("mesh"), "path": meshes[g.get("mesh")], "pos": floats(g.get("pos", "0 0 0"), 3),
                                "R": qmat(floats(g.get("quat", "1 0 0 0"), 4)), "rgba": materials[g.get("material")]})
        sites = []
        for st in body.findall("site"):
            if st.get("name") in SENSOR_SITES:
                sites.append({"name": st.get("name"), "pos": floats(st.get("pos", "0 0 0"), 3), "R": qmat(floats(st.get("quat", "1 0 0 0"), 4))})
        index = len(links)
        links.append({"name": body.get("name"), "joint": joint, "parent": parent, "origin": origin, "R": R,
                      "mass": mass, "ipos": ipos, "I": I, "boxes": boxes, "sites": sites, "visuals": visuals,
                      "parts": parts, "self_only": self_only})
        for child in body.findall("body"):
            walk(child, index, origin, R)

    trunk = root.find("worldbody").find("body")
    walk(trunk, -1, [0, 0, 0], [[1, 0, 0], [0, 1, 0], [0, 0, 1]])
    return links

# ---------------------------------------------------------------- visuals and the mouth

# The beak's lower half turns on the mouth servo (robotd: MOUTH_CLOSED -5 deg .. MOUTH_OPEN 30 deg).
# The training MJCF models the head as one rigid body; the moving parts are the jaw (the U-shaped
# PLA frame whose ears ride the hinge) and the soft TPU pad it carries.
MOUTH_PARTS = {"jaw": 1240.0, "jaw_soft": 1210.0}  # kg/m^3: printed PLA, TPU
MOUTH_RANGE = (math.radians(0.0), math.radians(35.0))  # 0 = the CAD pose, pads together
HOUSING_FRICTION = 1.0  # MJCF's default geom friction (1 0.005 0.0001): FULL_COLLISION sets the soles' only
GRIP_PADS = {"jaw_soft": "mouth", "soft_mouth_top": "head"}  # the beak's soft pads (TPU, friction 1)
PAD_FRICTION = 1.0
KIND_HOUSING, KIND_SOLE, KIND_PAD, KIND_SHELL = 0, 1, 2, 3  # DuckHullKind (walker.cpp): what a hull is, never told by its friction
MESH_BUDGET = 0.08  # triangles kept per part (vertex clustering, tools/mesh_simplify.py)
THIN_PARTS = ("shell", "face_part")  # printed shells: walls of about 1.5 mm
THIN_CELL = 0.001  # m: clustering cells on them stay below the wall thickness


def part_world(v, link, vis):
    """Part vertices (STL, metres) -> world, home pose (before the lift)."""
    import numpy as np
    R = np.array(link["R"])
    return np.array(link["origin"]) + (R @ (np.array(vis["pos"])[:, None] + np.array(vis["R"]) @ v.T)).T


def jaw_hinge(jaw_world):
    """The mouth hinge: the jaw's ears are discs on the hinge axis (world y in the home pose). The
    axis passes through their centres: the top of each ear and the chord 2.6 mm below it give the
    radius (r = (c^2/4 + h^2) / 2h) and so the centre."""
    import numpy as np
    centres = []
    for side in (1, -1):
        ear = jaw_world[jaw_world[:, 1] * side > 0.035]
        top = ear[:, 2].max()
        h = 0.0026
        band = ear[ear[:, 2] > top - h]
        chord = band[:, 0].max() - band[:, 0].min()
        r = (chord * chord / 4 + h * h) / (2 * h)
        centres.append([(band[:, 0].max() + band[:, 0].min()) / 2, side * np.abs(ear[:, 1]).mean(), top - r])
    c = np.mean(centres, axis=0)
    c[1] = 0.0
    return c, r


def build_visuals(links, mesh_cache):
    """Splits the mouth off the head, then gathers each link's parts in its own frame (origin at the
    joint, world-aligned axes, home pose). Returns (meshes, mouth link)."""
    import numpy as np
    import mesh_simplify as ms
    head = next(l for l in links if l["name"] == "jaw_soft")
    def load(vis):
        if vis["path"] not in mesh_cache:
            mesh_cache[vis["path"]] = ms.weld(ms.read_stl(vis["path"]))
        return mesh_cache[vis["path"]]
    # The mouth: pivot, mass properties (removed from the head's lumped inertial).
    jaw = next(v for v in head["visuals"] if v["mesh"] == "jaw")
    pivot, ear_r = jaw_hinge(part_world(load(jaw)[0], head, jaw))
    Rh = np.array(head["R"])
    m_tot, c_acc, I_parts = 0.0, np.zeros(3), []
    for vis in head["visuals"]:
        if vis["mesh"] in MOUTH_PARTS:
            v, f = load(vis)
            m, c, I = ms.mass_properties(part_world(v, head, vis), f, MOUTH_PARTS[vis["mesh"]])
            m_tot += m
            c_acc += m * c
            I_parts.append((m, c, I))
    com_w = c_acc / m_tot
    def about(m, c, I, p):  # parallel axis: inertia about point p
        d = c - p
        return I + m * (np.dot(d, d) * np.eye(3) - np.outer(d, d))
    I_mouth = sum(about(m, c, I, com_w) for m, c, I in I_parts)
    # head inertial in world terms, minus the mouth
    hm = head["mass"]
    hc = np.array(head["origin"]) + Rh @ np.array(head["ipos"])
    hI = Rh @ np.array(head["I"]) @ Rh.T
    rest_m = hm - m_tot
    rest_c = (hm * hc - m_tot * com_w) / rest_m
    rest_I = about(hm, hc, hI, rest_c) - about(m_tot, com_w, I_mouth, rest_c)
    head["mass"] = rest_m
    head["ipos"] = list(Rh.T @ (rest_c - np.array(head["origin"])))
    head["I"] = (Rh.T @ rest_I @ Rh).tolist()
    mouth = {"name": "mouth", "joint": ("mouth", MOUTH_RANGE[0], MOUTH_RANGE[1]), "parent": links.index(head),
             "origin": list(pivot), "R": head["R"], "axis_world": [0.0, 1.0, 0.0],
             "mass": m_tot, "ipos": list(Rh.T @ (com_w - pivot)), "I": (Rh.T @ I_mouth @ Rh).tolist(),
             "boxes": [], "sites": [], "visuals": [dict(v, frame=head) for v in head["visuals"] if v["mesh"] in MOUTH_PARTS], "ear_r": ear_r}
    head["visuals"] = [v for v in head["visuals"] if v["mesh"] not in MOUTH_PARTS]
    return mouth


def link_mesh(link, mesh_cache, lift):
    """One merged, simplified, crease-shaded mesh for a link, in its frame (vertex colours =
    the parts' MJCF materials, sRGB). Also the pads' boxes (grip) in the link frame."""
    import numpy as np
    import mesh_simplify as ms
    P, N, C, T, pads = [], [], [], [], []
    origin = np.array(link["origin"])
    for vis in link["visuals"]:
        if vis["path"] not in mesh_cache:
            mesh_cache[vis["path"]] = ms.weld(ms.read_stl(vis["path"]))
        v, f = mesh_cache[vis["path"]]
        w = part_world(v, vis.get("frame", link), vis) - origin
        thin = any(k in vis["mesh"] for k in THIN_PARTS)
        v2, f2 = ms.simplify(w, f, max(120, int(len(f) * MESH_BUDGET)), THIN_CELL if thin else None)
        p, n, t = ms.crease_normals(v2, f2)
        T.append(t + sum(len(x) for x in P))
        P.append(p)
        N.append(n)
        C.append(np.tile(vis["rgba"][:3], (len(p), 1)))  # sRGB (the renderer decodes vertex colours)
        if vis["mesh"] in GRIP_PADS:
            pads.append({"hull": ms.hull_points(w, 40)})
    P, N, C, T = np.concatenate(P), np.concatenate(N), np.concatenate(C), np.concatenate(T)
    return P, N, C, T, ms.hull_points(P), pads



def varint(b, i):
    r = s = 0
    while True:
        x = b[i]
        i += 1
        r |= (x & 0x7F) << s
        s += 7
        if x < 0x80:
            return r, i


def fields(b):
    i, out = 0, []
    while i < len(b):
        k, i = varint(b, i)
        f, t = k >> 3, k & 7
        if t == 0:
            v, i = varint(b, i)
        elif t == 1:
            v, i = b[i:i + 8], i + 8
        elif t == 5:
            v, i = b[i:i + 4], i + 4
        elif t == 2:
            n, i = varint(b, i)
            v, i = b[i:i + n], i + n
        else:
            raise ValueError("protobuf wire type %d" % t)
        out.append((f, t, v))
    return out


def load_policy(path):
    model = fields(open(path, "rb").read())
    graph = fields([v for f, t, v in model if f == 7][0])
    meta = {}
    for f, t, v in model:
        if f == 14:
            kv = {ff: vv.decode() for ff, tt, vv in fields(v)}
            meta[kv[1]] = kv.get(2, "")
    inits = {}
    for f, t, v in graph:
        if f != 5:
            continue
        dims, name, raw, flt = [], "", None, None
        for ff, tt, vv in fields(v):
            if ff == 1:
                if tt == 2:
                    j = 0
                    while j < len(vv):
                        x, j = varint(vv, j)
                        dims.append(x)
                else:
                    dims.append(vv)
            elif ff == 8:
                name = vv.decode()
            elif ff == 9:
                raw = vv
            elif ff == 4 and tt == 2:
                flt = list(struct.unpack("<%df" % (len(vv) // 4), vv))
        if raw is not None:
            flt = list(struct.unpack("<%df" % (len(raw) // 4), raw))
        inits[name] = (dims, flt)
    ops = []
    for f, t, v in graph:
        if f == 1:
            node = {"in": [], "op": ""}
            for ff, tt, vv in fields(v):
                if ff == 1:
                    node["in"].append(vv.decode())
                elif ff == 4:
                    node["op"] = vv.decode()
            ops.append(node)
    # The exported rsl_rl actor: Sub(mean) Div(std+eps) then Gemm/Elu x3 and a final Gemm.
    assert [n["op"] for n in ops] == ["Sub", "Div", "Gemm", "Elu", "Gemm", "Elu", "Gemm", "Elu", "Gemm"], [n["op"] for n in ops]
    mean = inits[ops[0]["in"][1]][1]
    div = inits[ops[1]["in"][1]][1]
    layers = []
    for n in ops:
        if n["op"] == "Gemm":
            (wd, w), (bd, b) = inits[n["in"][1]], inits[n["in"][2]]
            layers.append((wd, w, b))
    return meta, mean, div, layers

# ---------------------------------------------------------------- output

def hexf(x):
    """Exact float32 as a C hex literal, trailing zero digits dropped (0x1.645a1cp-4f)."""
    h = float.hex(struct.unpack("<f", struct.pack("<f", x))[0])
    mant, exp = h.split("p")
    if "." in mant:
        mant = mant.rstrip("0").rstrip(".")
    return mant + "p" + exp + "f" if mant not in ("0x0", "-0x0") else mant + ".0p+0f"

def cf(x):
    return ("%.9g" % x).replace("e-0", "e-") + "f" if "." in "%.9g" % x or "e" in "%.9g" % x else "%.9g.0f" % x

def vec(v):
    return "{%s}" % ", ".join(cf(x) for x in v)


def euler_of(R):
    """Kern's Euler degrees (R = Rz(yaw) Ry(pitch) Rx(roll)); None near gimbal lock."""
    if abs(R[2][0]) > 0.999:
        return None
    pitch = math.asin(-R[2][0])
    roll = math.atan2(R[2][1], R[2][2])
    yaw = math.atan2(R[1][0], R[0][0])
    return [math.degrees(roll), math.degrees(pitch), math.degrees(yaw)]


def signed_permutations():
    import itertools
    for perm in itertools.permutations(range(3)):
        for signs in itertools.product((1, -1), repeat=3):
            P = [[0] * 3 for _ in range(3)]
            for i in range(3):
                P[perm[i]][i] = signs[i]
            det = (P[0][0] * (P[1][1] * P[2][2] - P[1][2] * P[2][1]) - P[0][1] * (P[1][0] * P[2][2] - P[1][2] * P[2][0])
                   + P[0][2] * (P[1][0] * P[2][1] - P[1][1] * P[2][0]))
            if det == 1:
                yield P, perm


def box_rotation(R, size):
    """A box is symmetric under signed axis permutations: pick one whose Euler angles are regular."""
    best = None
    for P, perm in signed_permutations():
        R2 = mmul(R, P)
        e = euler_of(R2)
        if e is None:
            continue
        s2 = [size[perm[i]] for i in range(3)]
        score = sum(abs(a) for a in e)
        if best is None or score < best[0]:
            best = (score, e, s2)
    return best[1], best[2]


def export_simulator_constants(path, sole_links, wheels, link_bodies, roller_bodies, w, shell_parts):
    """What only the simulator knows about the model (mujoco_constants.json, written by
    tools/referenz/simulatorwerte.py from Pollen's simulator - MuJoCo's own data, made at its compile).

    * The contact points of the soles and the skates' tyres on flat ground: the mesh's convex hull
      with its edges. MuJoCo's rule (mjc_PlaneConvex) picks the deepest of these points and up to
      two of its neighbours; Kern follows it (physics::ShapeSettings::contact_points). The file's
      points must be the mesh's own: checked against the STL here.
    * The inverse inertias MuJoCo sets the softness of contacts and of joint friction with, and the
      solver parameters (solref, solimp) of contacts, servo friction and wheel bearings.

    sole_links: geom -> (link, mesh points); wheels: joint -> (index in kDuckRollers, mesh points);
    link_bodies: the MJCF body of each link in kDuckLinks' order (None: Kern's own link);
    roller_bodies: the same on the skates; shell_parts: the other parts on the floor in Pollen's test
    scene (key, link, MuJoCo's hull and the mesh relative to the link, the file's entry)."""
    import numpy as np
    data = json.load(open(path))
    w("// What only the simulator knows about the model: %s." % data["quelle"])
    w("// Contact points on flat ground: the full convex hull of a sole's or tyre's mesh as MuJoCo holds")
    w("// it, with each point's neighbours along the hull's edges in MuJoCo's order. Points relative to")
    w("// the link's origin, world-aligned, home pose; a point's neighbours are")
    w("// kDuckContactEdges[kDuckContactEdgeStart[first_point + i] + first_edge ...] up to the first -1.")
    points, starts, edges = [], [], []

    def add(p, mesh, starts_of, edges_of, first_edge):
        far = max(float(np.min(np.linalg.norm(mesh - q, axis=1))) for q in p[::25])
        assert far < 5e-6, "mujoco_constants.json is not this mesh: a point %.4f mm off" % (1000 * far)
        assert max(edges_of) < len(p) and edges_of[-1] < 0 and max(starts_of) < len(edges_of)
        assert len(p) < 32768 and len(edges_of) < 65536
        first = len(points) // 3
        points.extend(x for q in p for x in q)
        starts.extend(starts_of)
        if first_edge is None:
            first_edge = len(edges)
            edges.extend(edges_of)
        return first, first_edge

    soles = []
    for sole in data["sohlen"]:
        link, mesh = sole_links[sole["geom"]]
        p = np.asarray(sole["punkte"], dtype=np.float64)
        fp, fe = add(p, mesh, sole["kanten_start"], sole["kanten"], None)
        soles.append((link, sole["geom"], fp, len(p), fe, len(sole["kanten"]), sole["abstand"]))
    tyres, shared_edges, known = [], None, []
    net = data["reifen"]
    for tyre in net["raeder"]:
        index, mesh = wheels[tyre["gelenk"]]
        p = np.asarray(tyre["punkte"], dtype=np.float64)
        same = next((k for k in known if k[0].shape == p.shape and float(np.max(np.abs(k[0] - p))) == 0.0), None)
        if same is None:   # (the two tyres of a skate are the same points)
            fp, shared_edges = add(p, mesh, net["kanten_start"], net["kanten"], shared_edges)
            known.append((p, fp))
        else:
            fp = same[1]
        tyres.append((index, tyre["gelenk"], fp, len(p), shared_edges, len(net["kanten"]), net["abstand"]))
    shells = []
    for key, link, p, mesh, entry in shell_parts:
        fp, fe = add(p, mesh, entry["kanten_start"], entry["kanten"], None)
        shells.append((link, key, fp, len(p), fe, len(entry["kanten"]), entry["abstand"]))
    for array, defs in (("kDuckSoleContacts", soles), ("kDuckWheelContacts", tyres), ("kDuckShellContacts", shells)):
        w("const DuckContactDef %s[] = {  // %s" % (array, "index in kDuckRollers" if array == "kDuckWheelContacts" else "link"))
        for link, name, fp, np_, fe, ne, spacing in defs:
            w('    {%d, "%s", %d, %d, %d, %d, %s},' % (link, name, fp, np_, fe, ne, cf(spacing)))
        w("};")
    w("const float kDuckContactPoints[] = {")
    for k in range(0, len(points), 12):
        w("    " + ", ".join(cf(x) for x in points[k:k + 12]) + ",")
    w("};")
    w("const unsigned short kDuckContactEdgeStart[] = {")
    for k in range(0, len(starts), 24):
        w("    " + ", ".join(str(x) for x in starts[k:k + 24]) + ",")
    w("};")
    w("const short kDuckContactEdges[] = {")
    for k in range(0, len(edges), 24):
        w("    " + ", ".join(str(x) for x in edges[k:k + 24]) + ",")
    w("};")
    w("// MuJoCo's solver parameters (solref, solimp): the contacts, the servo joints' friction (as")
    w("// infer_policy.py sets it), the free wheels' bearings with their friction (N*m), and the servo")
    w("// joints' own limits (the ends of their range).")
    for name, entry in (("Contact", data["kontakt"]), ("Friction", data["gelenkreibung"]), ("Bearing", data["radlager"]), ("Limit", data["gelenkanschlag"])):
        w("constexpr float kDuck%sSolref[2] = {%s};" % (name, ", ".join(cf(x) for x in entry["solref"])))
        w("constexpr float kDuck%sSolimp[5] = {%s};" % (name, ", ".join(cf(x) for x in entry["solimp"])))
    w("constexpr float kDuckBearingFriction = %s;" % cf(data["radlager"]["reibung"]))
    play = data["spiel"]
    assert play["bereich"][0] == -play["bereich"][1]
    w("// Gear play, as the policies are trained with it (the model's backlash hinges): the range each way")
    w("// (rad), the play's own inertia (kg*m^2) and damping (N*m*s/rad), solref and solimp of its limits,")
    w("// and the play hinge's inverse inertia per policy joint (dof_invweight0, 1/(kg*m^2)).")
    w("constexpr float kDuckPlayRange = %s;" % cf(play["bereich"][1]))
    w("constexpr float kDuckPlayArmature = %s;" % cf(play["armatur"]))
    w("constexpr float kDuckPlayDamping = %s;" % cf(play["daempfung"]))
    w("constexpr float kDuckPlaySolref[2] = {%s};" % ", ".join(cf(x) for x in play["solref"]))
    w("constexpr float kDuckPlaySolimp[5] = {%s};" % ", ".join(cf(x) for x in play["solimp"]))
    w("constexpr float kDuckPlayInvweight[%d] = {%s};" % (len(POLICY_ORDER), ", ".join(cf(play["dof_invweight0"][j]) for j in POLICY_ORDER)))
    w("// What MuJoCo takes as a body's inverse inertia where it sets a contact's softness")
    w("// (body_invweight0, translation, 1/kg) per link, and as a joint's where it sets its friction's")
    w("// (dof_invweight0, 1/(kg*m^2)) per policy joint: [0] on its feet, [1] on the skates, [2] on its feet")
    w("// with gear play. A link of Kern's own (the mouth) has its carrier's.")
    rows = []
    for model, bodies in (("laufen", link_bodies), ("rollen", roller_bodies), ("spiel", link_bodies)):
        inv = data["koerper_invweight0"][model]
        row = []
        for k, (body, parent) in enumerate(bodies):
            row.append(inv[body][0] if body in inv else row[parent])
        rows.append(row)
    w("constexpr float kDuckLinkInvweight[3][%d] = {" % len(link_bodies))
    for row in rows:
        w("    {" + ", ".join(cf(x) for x in row) + "},")
    w("};")
    w("constexpr float kDuckDofInvweight[3][%d] = {" % len(POLICY_ORDER))
    for model in ("laufen", "rollen", "spiel"):
        w("    {" + ", ".join(cf(data["dof_invweight0"][model][j]) for j in POLICY_ORDER) + "},")
    w("};")
    w("// The free wheels, in kDuckRollers' order of wheels: body and joint.")
    order = sorted(tyres)
    w("constexpr float kDuckWheelInvweight[%d] = {%s};" % (len(order), ", ".join(
        cf(data["koerper_invweight0"]["rollen"][next(t["koerper"] for t in net["raeder"] if t["gelenk"] == name)][0]) for _, name, *_ in order)))
    w("constexpr float kDuckWheelDofInvweight[%d] = {%s};" % (len(order), ", ".join(cf(data["dof_invweight0"]["rollen"][name]) for _, name, *_ in order)))


def export_rollers(xml_path, assets, links, order, remap, lift, w, mesh_cache, meshes):
    """The roller skates (pollen-robotics/microduck_rl robot_groundcontact_rollers_backlash.xml, what
    roller.onnx and roller_crouch.onnx train on): the ankles carry a blade instead of the foot, and
    two free wheels hang off each. Everything above the ankles is the walking model."""
    import numpy as np
    import mesh_simplify as ms
    rl = load_robot(xml_path, assets)
    by = {l["name"]: l for l in rl}
    ankle_of = {"ankle_l_v1": "left_ankle", "ankle_r_v1": "right_ankle"}
    joint_link = {links[i]["joint"][0]: remap[i] for i in order if links[i]["joint"]}
    # Lowest wheel point vs the shoes' sole: how much higher the rollers stand.
    lowest = 1e9
    for l in rl:
        for b in l["boxes"]:
            if b["path"].endswith(TIRE_MESH + ".stl"):
                if b["path"] not in mesh_cache:
                    mesh_cache[b["path"]] = ms.weld(ms.read_stl(b["path"]))
                lowest = min(lowest, float(part_world(mesh_cache[b["path"]][0], l, {"pos": b["gpos"], "R": b["R"]})[:, 2].min()))
    raise_by = -lowest - lift
    w("// Roller skates: the ankles' blades and the four free wheels (rollers model). The whole robot")
    w("// stands this much higher on them (metres, real):")
    w("constexpr float kDuckRollerRaise = %s;" % cf(raise_by))
    w("const DuckRollerDef kDuckRollers[] = {")
    flat = []
    wheels, ankles, rows = {}, {}, 0   # joint -> (its row in kDuckRollers, the tyre's mesh); ankle link -> its body on the skates
    for name in ("ankle_l_v1", "ankle_r_v1"):
        a = by[name]
        li = joint_link[ankle_of[name]]
        Iw = mmul(mmul(a["R"], a["I"]), mT(a["R"]))
        P, N, C, T, H, _ = link_mesh(a, mesh_cache, lift)
        meshes.append(("roller/" + name, (P, N, C, T, H)))
        w('    {"%s", "", %d, -1, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, %s, %s, %s, 0, 0},' % (
            name, li, cf(a["mass"]), vec(mvec(a["R"], a["ipos"])), vec([Iw[0][0], Iw[1][1], Iw[2][2], Iw[0][1], Iw[0][2], Iw[1][2]])))
        rows += 1
        ankles[li] = name
        for t in rl:
            if t["parent"] != rl.index(a) or not t["joint"]:
                continue
            Iw = mmul(mmul(t["R"], t["I"]), mT(t["R"]))
            P, N, C, T, H, _ = link_mesh(t, mesh_cache, lift)
            meshes.append(("roller/" + t["joint"][0], (P, N, C, T, H)))
            rel = [t["origin"][k] - a["origin"][k] for k in range(3)]
            axis = [t["R"][0][2], t["R"][1][2], t["R"][2][2]]
            box = t["boxes"][0]
            if box["path"] not in mesh_cache:
                mesh_cache[box["path"]] = ms.weld(ms.read_stl(box["path"]))
            hp = ms.hull_points(part_world(mesh_cache[box["path"]][0], t, {"pos": box["gpos"], "R": box["R"]}) - np.array(t["origin"]), 40)
            full = part_world(mesh_cache[box["path"]][0], t, {"pos": box["gpos"], "R": box["R"]}) - np.array(t["origin"])
            wheels[t["joint"][0]] = (rows, full)
            w('    {"%s", "%s", %d, %d, %s, %s, %s, %s, %s, %d, %d},' % (
                t["joint"][0], t["joint"][0], li, 0, vec(rel), vec(axis), cf(t["mass"]), vec(mvec(t["R"], t["ipos"])),
                vec([Iw[0][0], Iw[1][1], Iw[2][2], Iw[0][1], Iw[0][2], Iw[1][2]]), len(flat) // 3, len(hp)))
            rows += 1
            flat += [x for q in hp for x in q]
    w("};")
    w("const float kDuckRollerHullPoints[] = {")
    for k in range(0, len(flat), 12):
        w("    " + ", ".join(cf(x) for x in flat[k:k + 12]) + ",")
    w("};")
    return wheels, ankles


def write_meshes(path, meshes):
    """The links' meshes as C++ arrays: positions quantised to 16 bits over the mesh bounds, normals
    and sRGB colours to 8 bits, 16-bit indices, hull points as floats (metres, real size)."""
    import numpy as np
    L = ["// Generated by tools/micro_duck_import.py from Pollen Robotics' Micro Duck meshes",
         "// (github.com/pollen-robotics/microduck_rl, src/mjlab_microduck/robot/microduck/assets/*.stl).",
         "// Copyright Pollen Robotics. Licensed under CC BY-NC-SA 4.0",
         "// (https://creativecommons.org/licenses/by-nc-sa/4.0/). Modified: simplified (vertex clustering",
         "// with quadric representatives), merged per link, posed in the STAND keyframe, normals recomputed",
         "// with a crease angle, quantised. Not for commercial use; adaptations under the same licence.",
         "// Do not edit by hand."]
    table = []
    for name, (P, N, C, T, H) in meshes:
        assert len(P) < 65536, name
        lo, hi = P.min(axis=0), P.max(axis=0)
        q = np.round((P - lo) / np.maximum(hi - lo, 1e-9) * 65535 - 32768).astype(int)
        n = np.round(N * 127).astype(int)
        c = np.round(np.clip(C, 0, 1) * 255).astype(int)
        ident = "kDuckMesh_" + name.replace("/", "_")
        def arr(ctype, suffix, values):
            values = list(values)
            L.append("static const %s %s%s[] = {" % (ctype, ident, suffix))
            for k in range(0, len(values), 24):
                L.append("    " + ",".join(str(x) for x in values[k:k + 24]) + ",")
            L.append("};")
        arr("short", "_pos", q.reshape(-1))
        arr("signed char", "_nrm", n.reshape(-1))
        arr("unsigned char", "_col", c.reshape(-1))
        arr("unsigned short", "_idx", T.reshape(-1))
        L.append("static const float %s_hull[] = {%s};" % (ident, ", ".join(cf(x) for x in H.reshape(-1))))
        table.append('    {"duck/%s", %s, %s, %d, %d, %s_pos, %s_nrm, %s_col, %s_idx, %d, %s_hull},' % (
            name, vec(lo), vec(hi), len(P), T.size, ident, ident, ident, ident, len(H), ident))
    L.append("const DuckMeshDef kDuckMeshes[] = {")
    L += table
    L.append("};")
    open(path, "w").write("\n".join(L) + "\n")


def main():
    xml_path, assets, onnx_path, out = sys.argv[1:5]
    meshes_path = sys.argv[5] if len(sys.argv) > 5 else None
    links = load_robot(xml_path, assets)
    mesh_cache = {}
    links.append(build_visuals(links, mesh_cache))
    by_joint = {l["joint"][0]: i for i, l in enumerate(links) if l["joint"]}
    order = [0] + [by_joint[n] for n in POLICY_ORDER] + [len(links) - 1]  # the mouth last
    remap = {old: new for new, old in enumerate(order)}
    # Lowest collider point in the home pose (the meshes, as MuJoCo collides them) -> the trunk
    # height that puts the soles on the ground.
    import mesh_simplify as ms
    lowest = 1e9
    for l in links:
        for b in l["boxes"]:
            if b["path"] not in mesh_cache:
                mesh_cache[b["path"]] = ms.weld(ms.read_stl(b["path"]))
            pw = part_world(mesh_cache[b["path"]][0], l, {"pos": b["gpos"], "R": b["R"]})
            lowest = min(lowest, float(pw[:, 2].min()))
    lift = -lowest
    lines = []
    w = lines.append
    w("// Generated by tools/micro_duck_import.py from Pollen Robotics' microduck_rl")
    w("// (robot_allcollisions_backlash.xml, Apache-2.0). Do not edit by hand.")
    w("// Real size (metres, kilograms), posed in the STAND keyframe with the soles on the ground.")
    w("// Frames are world-aligned; link order = trunk, then the policy's 14 joints.")
    w("const DuckLinkDef kDuckLinks[] = {")
    for i in order:
        l = links[i]
        origin = [l["origin"][0], l["origin"][1], l["origin"][2] + lift]
        axis = l.get("axis_world") or [l["R"][0][2], l["R"][1][2], l["R"][2][2]]
        com = mvec(l["R"], l["ipos"])  # world-aligned, relative to the origin
        Iw = mmul(mmul(l["R"], l["I"]), mT(l["R"]))
        inertia = [Iw[0][0], Iw[1][1], Iw[2][2], Iw[0][1], Iw[0][2], Iw[1][2]]
        if l["joint"]:
            jn, lo, hi = l["joint"]
            home = HOME.get(jn, 0.0)  # the mouth: its CAD pose
        else:
            jn, lo, hi, home = "", 0, 0, 0
        parent = remap[l["parent"]] if l["parent"] >= 0 else -1
        w('    {"%s", "%s", %d, %s, %s, %s, %s, %s, %s, %s, %s},' % (
            l["name"], jn, parent, vec(origin), vec(axis), cf(lo), cf(hi), cf(home), cf(l["mass"]), vec(com), vec(inertia)))
    w("};")
    meshes, pads = [], []
    for i in order:
        P, N, C, T, H, link_pads = link_mesh(links[i], mesh_cache, lift)
        meshes.append((links[i]["name"], (P, N, C, T, H)))
        pads += [(remap[i], p) for p in link_pads]
    w("// Colliders, as MuJoCo collides mesh geoms: the convex hull of each mesh. The soles (friction 1)")
    w("// and the XL330 housings (friction 1 on the floor, as MuJoCo mixes them) as in training, then the beak's soft pads (TPU, friction")
    w("// %g): what grips. Points relative to the link's origin, world-aligned, home pose." % PAD_FRICTION)
    import numpy as np
    import mesh_simplify as ms
    hulls = []
    sole_links = {}
    for i in order:
        l = links[i]
        for b in l["boxes"]:
            if b["path"] not in mesh_cache:
                mesh_cache[b["path"]] = ms.weld(ms.read_stl(b["path"]))
            v = mesh_cache[b["path"]][0]
            pw = part_world(v, l, {"pos": b["gpos"], "R": b["R"]}) - np.array(l["origin"])
            if b["sole"]:
                # The soles stand on the floor. Their Box3D hull: one hull, its points chosen where a
                # floor can touch it (within 30 degrees of straight down) - the 40 extremes of
                # hull_points left it 1.8 mm off there, with a single point in the standing face.
                # On flat ground the contact does not come from this hull at all but from the
                # mesh's full hull as MuJoCo holds it (mujoco_constants.json, below).
                one, floor_side, anywhere = ms.hull_points_fit(pw, 44, toward=(0, 0, -1), cone_deg=30.0, rest=14)
                print("sole on link %d: %d points, %.3f mm from the mesh's hull on the floor's side, %.3f mm anywhere"
                      % (remap[i], len(one), 1000 * floor_side, 1000 * anywhere))
                hulls.append((remap[i], 1.0, KIND_SOLE, one))
                sole_links[b["name"]] = (remap[i], pw)
            else:
                # An XL330 housing: condim 1 and MJCF's default friction (1) in FULL_COLLISION. Against
                # the terrain (condim 3, friction 1, the same priority 0) MuJoCo and MuJoCo Warp take
                # the larger of each (mj_contactParam, mujoco_warp collision_core.contact_params):
                # condim 3, friction 1 - a housing on the floor grips. Among themselves (condim 1 both)
                # they slide, and Kern's self-collision set is frictionless (micro_duck_self.inc).
                hulls.append((remap[i], HOUSING_FRICTION, KIND_HOUSING, ms.hull_points(pw, 40)))
    for li, p in pads:
        hulls.append((li, PAD_FRICTION, KIND_PAD, p["hull"]))
    # What else lies on the floor in Pollen's test scene (scene.xml, robot_groundcontact.xml): the
    # battery, the hips, the legs, the head's shells and the beak's frame (on Kern's mouth link) -
    # each its own convex hull, MJCF's friction, and on flat ground MuJoCo's points (mujoco_constants
    # "schalen", which names them; the STL here must be the same mesh in the same place).
    consts = json.load(open(os.path.join(os.path.dirname(xml_path), "mujoco_constants.json")))
    shell_parts = []  # (key, Kern link, MuJoCo's hull relative to the link, the mesh relative to the link, the entry)
    mouth = links[-1]

    def verts(path):
        if path not in mesh_cache:
            mesh_cache[path] = ms.weld(ms.read_stl(path))
        return mesh_cache[path][0]
    for n, entry in enumerate(consts["schalen"]):
        l = next(x for x in links if x["name"] == entry["koerper"])
        carrier = mouth if entry["netz"] in MOUTH_PARTS else l
        p = np.asarray(entry["punkte"], dtype=np.float64) + (np.array(l["origin"]) - np.array(carrier["origin"]))
        best = None
        for part in (x for x in l["parts"] if x["mesh"] == entry["netz"]):
            rel = part_world(verts(part["path"]), l, part) - np.array(carrier["origin"])
            far = max(float(np.min(np.linalg.norm(rel - q, axis=1))) for q in p[::25])
            if best is None or far < best[0]:
                best = (far, rel)
        assert best is not None and best[0] < 5e-6, "%s/%s: not a part of the MJCF here" % (entry["koerper"], entry["netz"])
        key = "%s/%s" % (entry["koerper"], entry["netz"])
        link = remap[links.index(carrier)]
        shell_parts.append((key, link, p, best[1], entry))
        hulls.append((link, entry["reibung"], KIND_SHELL, ms.hull_points(best[1], 40), n))
    assert len({k for k, *_ in shell_parts}) == len(shell_parts)
    print("lying on: %s" % ", ".join(k for k, *_ in shell_parts))
    flat = []
    w("const DuckHullDef kDuckHulls[] = {")
    kinds = {KIND_HOUSING: "kDuckHousing", KIND_SOLE: "kDuckSole", KIND_PAD: "kDuckPad", KIND_SHELL: "kDuckShell"}
    for li, fr, kind, H, *contact in hulls:
        w("    {%d, %s, %s, %d, %d, %d}," % (li, cf(fr), kinds[kind], len(flat) // 3, len(H), contact[0] if contact else -1))
        flat += [x for p in H for x in p]
    w("};")
    w("const float kDuckHullPoints[] = {")
    for k in range(0, len(flat), 12):
        w("    " + ", ".join(cf(x) for x in flat[k:k + 12]) + ",")
    w("};")
    rollers_xml = os.path.join(os.path.dirname(xml_path), "robot_groundcontact_rollers_backlash.xml")
    wheels, ankles = export_rollers(rollers_xml, assets, links, order, remap, lift, w, mesh_cache, meshes)
    # Each link's MJCF body (the mouth is a link of Kern's own: it takes its carrier's values) and its parent.
    link_bodies = [(links[i]["name"], remap[links[i]["parent"]] if links[i]["parent"] >= 0 else -1) for i in order]
    roller_bodies = [(ankles.get(k, body), parent) for k, (body, parent) in enumerate(link_bodies)]
    export_simulator_constants(os.path.join(os.path.dirname(xml_path), "mujoco_constants.json"), sole_links, wheels, link_bodies, roller_bodies, w, shell_parts)
    if meshes_path:
        write_meshes(meshes_path, meshes)
    w("// Sensor sites: position relative to the link's origin and the site frame's axes, world-aligned in")
    w("// the home pose (MJCF site frames; a MuJoCo camera looks along -Z with +Y up).")
    w("const DuckSiteDef kDuckSites[] = {")
    for i in order:
        l = links[i]
        for st in l["sites"]:
            Rw = mmul(l["R"], st["R"])
            pw = mvec(l["R"], st["pos"])
            col = lambda k: [Rw[0][k], Rw[1][k], Rw[2][k]]
            w('    {"%s", %d, %s, %s, %s, %s},' % (st["name"], remap[i], vec(pw), vec(col(0)), vec(col(1)), vec(col(2))))
    w("};")
    open(os.path.join(out, "micro_duck_model.inc"), "w").write("\n".join(lines) + "\n")

    meta, mean, div, layers = load_policy(onnx_path)
    names = meta.get("joint_names", "").split(",")
    assert names == POLICY_ORDER, names
    default = [float(x) for x in meta["default_joint_pos"].split(",")]
    for n, d in zip(POLICY_ORDER, default):
        assert abs(HOME[n] - d) < 1e-3, (n, d)
    assert meta.get("observation_names", "").split(",") == [
        "base_ang_vel", "projected_gravity", "joint_pos", "joint_vel", "actions", "command", "head_command", "body_command"]
    assert float(meta.get("action_scale", "1")) == 1.0
    p = []
    w = p.append
    w("// Generated by tools/micro_duck_import.py from velstand.onnx (Pollen Robotics,")
    w("// huggingface.co/pollen-robotics/microduck-policies, Apache-2.0). Do not edit by hand.")
    for k in sorted(meta):
        w("// %s: %s" % (k, meta[k][:200].replace("\n", " ")))
    dims = [len(mean)] + [l[0][0] for l in layers]
    w("constexpr int kVelstandDims[] = {%s};" % ", ".join(str(d) for d in dims))
    w("constexpr float kVelstandDefault[] = {%s};" % ", ".join(hexf(x) for x in default))

    def arr(name, values):
        w("alignas(16) constexpr float %s[] = {" % name)
        for k in range(0, len(values), 8):
            w("    " + ", ".join(hexf(x) for x in values[k:k + 8]) + ",")
        w("};")
    arr("kVelstandMean", mean)
    arr("kVelstandDiv", div)
    for li, (wd, wv, bv) in enumerate(layers):
        arr("kVelstandW%d" % li, wv)  # [out][in], Gemm transB=1
        arr("kVelstandB%d" % li, bv)
    open(os.path.join(out, "micro_duck_velstand.inc"), "w").write("\n".join(p) + "\n")
    print("lift %.5f m, %d links, %d boxes, policy %s" % (lift, len(order), sum(len(l["boxes"]) for l in links), dims))


if __name__ == "__main__":
    main()
