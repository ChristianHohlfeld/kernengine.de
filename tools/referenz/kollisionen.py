#!/usr/bin/env python3
"""What collides while a Micro Duck learns to walk: Pollen's training model beside Kern's.

    python3 -I tools/referenz/kollisionen.py MICRODUCK_RL MJLAB KERN_LEHRER [--bericht OUT.md]
                                             [--gang NETZ[:PROFIL[:MASSE]][,...] [--sekunden S] [--pollen]] [--raum N]
    python3 -I tools/referenz/kollisionen.py MICRODUCK_RL MJLAB KERN_LEHRER --velstand [--bericht OUT.md]
    python3 -I tools/referenz/kollisionen.py MICRODUCK_RL MJLAB KERN_LEHRER --standup [--bericht OUT.md]

MICRODUCK_RL   a checkout of github.com/pollen-robotics/microduck_rl at the pinned commit
MJLAB          a checkout of github.com/mujocolab/mjlab at the version microduck_rl trains with
               (tools/referenz/quelle.json). Its package is not imported (that needs Warp and torch);
               the two files that edit a robot's collisions run as they are: utils/spec_config.py
               (CollisionCfg.edit_spec) and utils/spec.py (disable_collision).
KERN_LEHRER    Kern's trainer; `kern_lehrer --kollisionen --task velocity` says what its duck collides.

The check (always). Pollen's model is built as its velocity training builds it: the robot the task
names (microduck_velocity_env_cfg.py: cfg.scene.entities), its spec_fn and its collisions from Pollen's
own microduck_constants.py, each CollisionCfg applied by mjlab's edit_spec, mjlab's ground plane under
it, compiled by MuJoCo. From the compiled model: which geoms can collide at all, which with the floor,
which pairs of the robot's own bodies (MuJoCo's filter: the contype / conaffinity bits, never two geoms
of one body, never parent and child), and each pair's friction and condim as MuJoCo mixes them
(mj_contactParam: the higher priority's, else the larger). Kern's duck is held against it:
  * the floor meets the same parts in both (the two soles);
  * the same pairs of the robot's own parts collide in both, with the same friction - nothing more,
    nothing less (until 29.12.2026 what Kern collided beyond Pollen's was counted, not a failure).
And the scene the other SOLL runs take for "as training" (pollen_soll.py --wie-training: scene_walk.xml
with the soles' priority) must collide exactly what the model built here collides.

The measurement (--gang). Each network walks forward, sideways and on the spot, in Kern
(`kern_lehrer --trace --gelenke`, on the servos and the weight it was trained for) and, with --pollen,
in Pollen's simulator on the training model (pollen_soll.run; MuJoCo + BAM with Pollen's XL330 - a
network trained for another servo is not at home there). From the joint angles of every tick, on
Pollen's all-collisions model (every printed part a mesh): how close the parts come that Pollen's
training collides (battery holder / lower legs, leg / leg, sole / sole), and how close any two other
parts come, which the training lets pass through one another and the robot does not - a negative distance
is two bodies in one place. Distances are between
the meshes' convex hulls as MuJoCo collides them (mjModel.mesh_graph), computed here (min_norm, depth):
MuJoCo 3.10.0's own mj_geomDistance gives a wrong answer for about one pose in thirty of two such
meshes (exactly 0, or the wrong sign: measured against this on 1500 poses of lower leg and battery
holder - 2 wrong signs, about 40 zeros, the others equal to 1e-14 mm).

The velstand model (--velstand). Pollen's one network learns on robot_allcollisions.xml
(microduck_velstand_env_cfg.py): every printed part, housing and sole collides with the floor and the
robot, but for MuJoCo's parent/child rule and the model's one exclude. Kern's duck of the task velstand
(game::DuckCollisions::all) must collide exactly that - the same parts on the floor, the same pairs of
the robot's own parts, each with the friction and condim MuJoCo mixes - nothing more, nothing less.

The stand-up model (--standup). Pollen's stand-up recipe learns on robot_groundcontact.xml
(microduck_standup_env_cfg.py: MICRODUCK_STANDUP_ROBOT_CFG): the soles and eight printed parts collide
with the floor and the robot (MuJoCo's parent/child rule), the servo housings are visual only. Kern's
duck of the task standup (game::DuckCollisions::standup) must collide exactly that, by the same strict
check as velstand.

The joint space (--raum N). N poses of one leg, drawn evenly from its joints' ranges (hip yaw, roll,
pitch, knee): in how many the lower leg is inside the battery holder, and in how many of those no
other pair of parts overlaps - the poses only the battery holder forbids.

Needs mujoco, numpy; for --pollen also onnxruntime and BAM (as pollen_soll.py).
"""
import enum
import importlib.util
import itertools
import json
import os
import re
import subprocess
import sys
import types

import numpy as np
import mujoco

here = os.path.dirname(os.path.abspath(__file__))
spec_ = importlib.util.spec_from_file_location("pollen_soll", os.path.join(here, "pollen_soll.py"))
soll = importlib.util.module_from_spec(spec_)
spec_.loader.exec_module(soll)

VELOCITY_CFG = "src/mjlab_microduck/tasks/microduck_velocity_env_cfg.py"
VELSTAND_CFG = "src/mjlab_microduck/tasks/microduck_velstand_env_cfg.py"
STANDUP_CFG = "src/mjlab_microduck/tasks/microduck_standup_env_cfg.py"
CONSTANTS = "src/mjlab_microduck/robot/microduck_constants.py"
ALL_PARTS_XML = "robot_allcollisions.xml"   # every printed part a collision mesh (no gear play: the velocity recipe's joints)
# The commands of the measurement (vx, vy m/s, wz rad/s), inside the recipe's ranges (+-0.4, +-0.3, +-1.0).
GAENGE = [("vor_0.3", 0.3, 0.0, 0.0), ("seit_0.2", 0.0, 0.2, 0.0), ("drehen_0.8", 0.0, 0.0, 0.8)]
NEAR = 0.02     # m: pairs further apart than this (their bounding spheres) are not measured


# ---------------------------------------------------------------- Pollen's model, built as training builds it

class _Cfg:
    """Stands in for the mjlab classes Pollen's constants only fill in (EntityCfg, the actuators): it keeps
    what it is given."""

    def __init__(self, *args, **kwargs):
        self.__dict__.update(kwargs)


class _EntityCfg(_Cfg):
    InitialStateCfg = _Cfg


def _module(name, **attributes):
    m = types.ModuleType(name)
    m.__dict__.update(attributes)
    sys.modules[name] = m
    return m


def pollen_constants(repo, mjlab):
    """Pollen's microduck_constants.py, run as it is, with mjlab's own CollisionCfg. mjlab's package
    cannot be imported here (its __init__ loads Warp): its folders are given as packages without their
    __init__, and of the classes the constants do not run - the entity's and the actuators' configs -
    only a holder of their arguments."""
    src = os.path.join(mjlab, "src", "mjlab")
    for name, path in (("mjlab", src), ("mjlab.utils", os.path.join(src, "utils"))):
        _module(name, __path__=[path])
    # (utils/spec.py imports the actuators' TransmissionType for a table edit_spec never reads)
    _module("mjlab.actuator", XmlActuatorCfg=_Cfg)
    _module("mjlab.actuator.actuator", TransmissionType=enum.Enum("TransmissionType", "JOINT TENDON SITE"))
    _module("mjlab.entity", EntityArticulationInfoCfg=_Cfg, EntityCfg=_EntityCfg)
    _module("mjlab_microduck", __path__=[os.path.join(repo, "src", "mjlab_microduck")])
    _module("mjlab_microduck.actuator", BacklashEncoderBamActuatorCfg=_Cfg, FrictionDRBamActuatorCfg=_Cfg)
    from mjlab.utils.spec_config import CollisionCfg   # noqa: F401  (mjlab's own, from MJLAB)
    spec = importlib.util.spec_from_file_location("mjlab_microduck.robot.microduck_constants", os.path.join(repo, CONSTANTS))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def velocity_robot(repo, cfg_file=VELOCITY_CFG):
    """The name of the robot config a task trains (cfg.scene.entities = {"robot": ...}): the velocity
    task's, or the one of `cfg_file`."""
    text = open(os.path.join(repo, cfg_file)).read()
    found = re.findall(r'cfg\.scene\.entities\s*=\s*\{\s*"robot"\s*:\s*(\w+)\s*\}', text)
    assert len(found) == 1, found
    return found[0]


def training_model(repo, mjlab, robot=None):
    """(model, what edit_spec changed, the robot config's name, its home pose - joint pattern to angle):
    the velocity task's robot as mjlab's
    Entity builds it (spec_fn, then every CollisionCfg's edit_spec) on mjlab's ground plane
    (terrains/terrain_entity.py _import_ground_plane: a plane geom on the body "terrain")."""
    constants = pollen_constants(repo, mjlab)
    robot = robot or velocity_robot(repo)
    cfg = getattr(constants, robot)
    spec = cfg.spec_fn()
    def state():
        return [(g.name, g.parent.name, g.meshname, int(g.contype), int(g.conaffinity), int(g.condim), int(g.priority), float(g.friction[0])) for g in spec.geoms]
    before = state()
    for collision in cfg.collisions:
        collision.edit_spec(spec)
    changed = []
    for b, a in zip(before, state()):
        if a != b:
            changed.append({"geom": a[0] or f"{a[1]}/{a[2]} (unnamed)", "vorher": dict(zip(("contype", "conaffinity", "condim", "priority", "friction"), b[3:])),
                            "nachher": dict(zip(("contype", "conaffinity", "condim", "priority", "friction"), a[3:]))})
    unnamed = sum(1 for g in before if not g[0])
    first = spec.geom("")   # what mjlab's disable_other_geoms reaches under the name ""
    info = {"geome": len(before), "unbenannt": unnamed, "geaendert": changed,
            "geom_ohne_namen": None if first is None else {"glied": first.parent.name, "mesh": first.meshname, "contype": int(first.contype), "conaffinity": int(first.conaffinity)},
            "unbenannt_kollidierend": sum(1 for g in before if not g[0] and (g[3] or g[4]))}
    spec.worldbody.add_body(name="terrain").add_geom(name="terrain", type=mujoco.mjtGeom.mjGEOM_PLANE, size=(0, 0, 0.01))
    return spec.compile(), info, robot, cfg.init_state.joint_pos


def part(model, g):
    """A geom as (body, name or mesh): the soles have names, the printed parts their mesh."""
    name = model.geom(g).name
    mesh = model.mesh(model.geom_dataid[g]).name if model.geom_dataid[g] >= 0 else ""
    return (model.body(model.geom_bodyid[g]).name, name or mesh)


def collisions(model, floor):
    """What a compiled model can collide: its colliding geoms, those the floor meets, and the pairs of
    the robot's own, each with MuJoCo's mix of the two geoms (mj_contactParam). floor: its geom's name;
    None for a model of the robot alone."""
    floor_id = -1 if floor is None else mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, floor)
    assert floor is None or floor_id >= 0, floor
    geoms = [g for g in range(model.ngeom) if model.geom_contype[g] or model.geom_conaffinity[g]]

    # <contact><exclude>: MuJoCo stores each as body1 << 16 | body2 (mj_collision's filter skips the pair)
    excluded = {frozenset((int(s) >> 16, int(s) & 0xFFFF)) for s in model.exclude_signature[:model.nexclude]}

    def can(g1, g2):
        # mj_collideGeoms' filter (engine_collision_driver.c): the bit masks; one body, or welded to one;
        # parent and child (unless the parent is the world) while mjDSBL_FILTERPARENT is not set; the
        # model's excluded body pairs
        if frozenset((int(model.geom_bodyid[g1]), int(model.geom_bodyid[g2]))) in excluded:
            return False
        if not ((model.geom_contype[g1] & model.geom_conaffinity[g2]) or (model.geom_contype[g2] & model.geom_conaffinity[g1])):
            return False
        w1, w2 = model.body_weldid[model.geom_bodyid[g1]], model.body_weldid[model.geom_bodyid[g2]]
        if w1 == w2:
            return False
        if not (model.opt.disableflags & mujoco.mjtDisableBit.mjDSBL_FILTERPARENT) and w1 != 0 and w2 != 0:
            if model.body_weldid[model.body_parentid[w1]] == w2 or model.body_weldid[model.body_parentid[w2]] == w1:
                return False
        return True

    def mix(g1, g2):
        p1, p2 = model.geom_priority[g1], model.geom_priority[g2]
        if p1 != p2:
            g = g1 if p1 > p2 else g2
            return float(model.geom_friction[g][0]), int(model.geom_condim[g])
        return float(max(model.geom_friction[g1][0], model.geom_friction[g2][0])), int(max(model.geom_condim[g1], model.geom_condim[g2]))

    assert model.npair == 0, "the model has explicit contact pairs: this reads the geoms' bits and excludes alone"
    out = {"geome": [], "boden": [], "eigene": []}
    for g in geoms:
        if g == floor_id:
            continue
        body, name = part(model, g)
        out["geome"].append({"glied": body, "teil": name, "contype": int(model.geom_contype[g]), "conaffinity": int(model.geom_conaffinity[g]),
                             "condim": int(model.geom_condim[g]), "priority": int(model.geom_priority[g]), "friction": float(model.geom_friction[g][0]),
                             "margin": float(model.geom_margin[g])})
        if floor is not None and can(g, floor_id):
            f, c = mix(g, floor_id)
            out["boden"].append({"glied": body, "teil": name, "reibung": f, "condim": c})
    for g1, g2 in itertools.combinations([g for g in geoms if g != floor_id], 2):
        if can(g1, g2):
            f, c = mix(g1, g2)
            out["eigene"].append({"a": list(part(model, g1)), "b": list(part(model, g2)), "reibung": f, "condim": c})
    return out


# ---------------------------------------------------------------- Kern's duck

def kern_collisions(lehrer, task="velocity"):
    """Kern's duck of `task` (kern_lehrer --kollisionen): the same lists, by Box3D's filter - two colliders
    of different links meet when each one's category is in the other's mask and no joint is between
    their links; the friction is MuJoCo's mix too (physics::WorldSettings::mujoco_friction)."""
    text = subprocess.run([lehrer, "--kollisionen", "--task", task], check=True, capture_output=True, text=True).stdout
    duck = json.loads(text)
    never = {frozenset(p) for p in duck["nie"]}
    floor = duck["boden"]

    def meet(a, b):
        return bool(a["category"] & b["mask"]) and bool(b["category"] & a["mask"])

    def mix(a, b):
        if a["prioritaet"] != b["prioritaet"]:
            return (a if a["prioritaet"] > b["prioritaet"] else b)["reibung"]
        return max(a["reibung"], b["reibung"])

    def condim(a, b):
        # physics::ShapeMaterial::condim: MuJoCo's - the higher priority's, else the larger
        if a["prioritaet"] != b["prioritaet"]:
            return (a if a["prioritaet"] > b["prioritaet"] else b)["condim"]
        return max(a["condim"], b["condim"])

    out = {"geome": duck["koerper"], "boden": [], "eigene": [], "nie": sorted(sorted(p) for p in never)}
    for c in duck["koerper"]:
        if meet(c, floor):
            out["boden"].append({"glied": c["glied"], "teil": c["teil"], "reibung": c["reibung"] if c["prioritaet"] > 0 else None,
                                 "condim": c["condim"] if c["prioritaet"] > 0 else max(c["condim"], floor["condim"])})
    for a, b in itertools.combinations(duck["koerper"], 2):
        if a["glied"] != b["glied"] and frozenset((a["glied"], b["glied"])) not in never and meet(a, b):
            out["eigene"].append({"a": [a["glied"], a["teil"]], "b": [b["glied"], b["teil"]], "reibung": mix(a, b), "condim": condim(a, b)})
    return out


def key(pair):
    return frozenset((tuple(pair["a"]), tuple(pair["b"])))


def compare(pollen, kern):
    """The failures (a list of sentences) and what Kern collides beyond Pollen's training (a failure too)."""
    failed = []
    p_floor = sorted((x["glied"], x["teil"]) for x in pollen["boden"])
    k_floor = sorted((x["glied"], x["teil"]) for x in kern["boden"])
    if p_floor != k_floor:
        failed.append(f"the floor meets {p_floor} in Pollen's training and {k_floor} in Kern's")
    for x in pollen["boden"]:
        for y in kern["boden"]:
            if (x["glied"], x["teil"]) == (y["glied"], y["teil"]) and y["reibung"] is not None and abs(x["reibung"] - y["reibung"]) > 1e-6:
                failed.append(f"{x['glied']}/{x['teil']} on the floor: friction {x['reibung']} in Pollen's training, {y['reibung']} in Kern's")
    k_pairs = {}
    for pair in kern["eigene"]:
        k_pairs.setdefault(key(pair), []).append(pair)
    p_keys = set()
    for pair in pollen["eigene"]:
        p_keys.add(key(pair))
        name = "%s/%s x %s/%s" % (*pair["a"], *pair["b"])
        mine = k_pairs.get(key(pair))
        if not mine:
            failed.append(f"{name} collides in Pollen's training and passes through in Kern's")
        elif any(abs(m["reibung"] - pair["reibung"]) > 1e-6 for m in mine):
            failed.append(f"{name}: friction {pair['reibung']} in Pollen's training, {sorted({m['reibung'] for m in mine})} in Kern's")
    more = [pair for pair in kern["eigene"] if key(pair) not in p_keys]
    if more:
        names = sorted("%s/%s x %s/%s" % (*pair["a"], *pair["b"]) for pair in more)
        failed.append(f"{len(more)} pairs collide in Kern's training and pass through in Pollen's: {names[:6]}")
    return failed, more


def same_scene(repo, pollen):
    """pollen_soll.py --wie-training's scene collides what the model built here collides: the list of
    differences (empty when it does)."""
    scene = mujoco.MjModel.from_xml_path(os.path.join(repo, soll.ROBOT_DIR, soll.TRAINING_SCENE))
    soll.training_collisions(scene)
    other = collisions(scene, "floor")
    out = []
    for what in ("geome", "boden", "eigene"):
        a, b = sorted(json.dumps(x, sort_keys=True) for x in pollen[what]), sorted(json.dumps(x, sort_keys=True) for x in other[what])
        if a != b:
            out.append(f"{soll.TRAINING_SCENE} with the soles' priority: its '{what}' differ from the training model's: {sorted(set(a) ^ set(b))}")
    return out


def velstand_names(pollen, kern):
    """Both lists by one naming, for the velstand comparison: Pollen's housings (<body>_<k>_servo_collision,
    name_servo_collision_geoms) as their mesh, xl330; Kern's beak - its mouth link and its pads, two hulls
    of Pollen's one jaw_soft geom on the two halves of a beak that opens - as Pollen's jaw_soft body has it."""
    def p_part(t):
        return "xl330" if t.endswith("_servo_collision") else t

    def k_body(b):
        return "jaw_soft" if b == "mouth" else b

    def k_part(t):
        # (the beak's frame on the mouth link is named by its contact model, "jaw_soft/jaw": its geom)
        return "jaw_soft" if t == "pad" else t.rsplit("/", 1)[-1]

    p = {"boden": {(x["glied"], p_part(x["teil"])): (x["reibung"], x["condim"]) for x in pollen["boden"]}, "eigene": {}}
    for x in pollen["eigene"]:
        p["eigene"].setdefault(frozenset(((x["a"][0], p_part(x["a"][1])), (x["b"][0], p_part(x["b"][1])))), set()).add((x["reibung"], x["condim"]))
    k = {"boden": {}, "eigene": {}}
    for x in kern["boden"]:
        k["boden"].setdefault((k_body(x["glied"]), k_part(x["teil"])), set()).add((1.0 if x["reibung"] is None else x["reibung"], x["condim"]))
    for x in kern["eigene"]:
        a, b = (k_body(x["a"][0]), k_part(x["a"][1])), (k_body(x["b"][0]), k_part(x["b"][1]))
        if a[0] == b[0]:
            continue   # (the beak's two halves: one body in Pollen's model)
        k["eigene"].setdefault(frozenset((a, b)), set()).add((x["reibung"], x["condim"]))
    return p, k


def compare_velstand(pollen, kern, model="velstand"):
    """The failures: the floor meets the same parts, and the robot's own parts collide in the same pairs,
    with MuJoCo's friction and condim - nothing more, nothing less. (Kern's floor has the friction of the
    level, 1 in the Lehrer's: a part without priority takes the larger, 1, as on mjlab's ground plane.)"""
    p, k = velstand_names(pollen, kern)
    failed = []
    for what, label in (("boden", "on the floor"), ("eigene", "against each other")):
        only_p, only_k = set(p[what]) - set(k[what]), set(k[what]) - set(p[what])
        if only_p:
            failed.append(f"{len(only_p)} collide {label} in Pollen's {model} model and not in Kern's: {sorted(map(str, only_p))[:6]}")
        if only_k:
            failed.append(f"{len(only_k)} collide {label} in Kern's and not in Pollen's {model} model: {sorted(map(str, only_k))[:6]}")
        for key in set(p[what]) & set(k[what]):
            want = p[what][key] if what == "eigene" else {p[what][key]}
            if k[what][key] != want:
                failed.append(f"{key} {label}: friction, condim {sorted(want)} in Pollen's {model} model, {sorted(k[what][key])} in Kern's")
    return failed, p, k


# ---------------------------------------------------------------- the measurement

def hull_of(model, g):
    """A mesh geom's convex hull as MuJoCo collides it (mjModel.mesh_graph: numvert, numface,
    vert_edgeadr[numvert], vert_globalid[numvert], edge_localid[numvert + 3 numface],
    face_globalid[3 numface]): its points in the geom's frame and its faces' normals."""
    m = int(model.geom_dataid[g])
    adr = int(model.mesh_graphadr[m])
    assert adr >= 0, "a collision mesh without a hull"
    graph = model.mesh_graph[adr:]
    nv, nf = int(graph[0]), int(graph[1])
    ids = np.array(graph[2 + nv:2 + 2 * nv])
    faces = np.array(graph[2 + 3 * nv + 3 * nf:2 + 3 * nv + 6 * nf]).reshape(nf, 3)
    all_ = model.mesh_vert[model.mesh_vertadr[m]:model.mesh_vertadr[m] + model.mesh_vertnum[m]].astype(float)
    n = np.cross(all_[faces[:, 1]] - all_[faces[:, 0]], all_[faces[:, 2]] - all_[faces[:, 0]])
    length = np.linalg.norm(n, axis=1)
    n = n[length > 1e-14] / length[length > 1e-14, None]
    return all_[ids], np.unique(np.round(n, 6), axis=0)


def min_norm(A, B):
    """The point of A - B (the points of two convex hulls) nearest the origin, by Wolfe's algorithm (the
    simplex step of GJK in its general form). Its length is the distance of the two hulls; 0: they overlap."""
    S = [A[0] - B[0]]
    lam = np.array([1.0])
    x = S[0]
    for _ in range(200):
        p = A[np.argmin(A @ x)] - B[np.argmax(B @ x)]   # the point of A - B furthest against x
        if x @ x - x @ p <= 1e-9 * max(1.0, x @ x) or x @ x < 1e-18 or any(np.allclose(p, s, atol=1e-12) for s in S):
            return x
        S.append(p)
        lam = np.append(lam, 0.0)
        while True:
            # the point of the affine hull of S nearest the origin; if it is outside S's hull, go towards
            # it as far as the hull reaches and drop the point that gave way
            M = np.array(S)
            k = len(S)
            K = np.zeros((k + 1, k + 1))
            K[0, 1:] = K[1:, 0] = 1
            K[1:, 1:] = M @ M.T
            rhs = np.zeros(k + 1)
            rhs[0] = 1
            alpha = np.linalg.lstsq(K, rhs, rcond=None)[0][1:]
            if np.all(alpha > 1e-12):
                lam = alpha
                break
            out = alpha <= 1e-12
            theta = np.min(lam[out] / (lam[out] - alpha[out]))
            lam = (1 - theta) * lam + theta * alpha
            keep = lam > 1e-12
            if not keep.any():
                keep[np.argmax(lam)] = True
            S = [s for s, kept in zip(S, keep) if kept]
            lam = lam[keep] / lam[keep].sum()
            if len(S) == 1:
                break
        x = np.array(S).T @ lam
    return x


def depth(A, normals_a, B, normals_b):
    """How far two overlapping convex hulls are in one another, at most: the least overlap along the
    face normals of both. It is the depth when a face carries the contact and larger than the depth when
    two edges do (their cross products are not tried: millions of axes for a pair of these meshes)."""
    def least(axes):
        pa, pb = A @ axes.T, B @ axes.T
        return float(np.minimum(pa.max(0) - pb.min(0), pb.max(0) - pa.min(0)).min())
    return min(least(normals_a), least(normals_b))


class Parts:
    """Pollen's all-collisions model, posed by the 14 servo joints: distances between its parts."""

    def __init__(self, repo, policy_joints, home):
        self.model = mujoco.MjModel.from_xml_path(os.path.join(repo, soll.ROBOT_DIR, ALL_PARTS_XML))
        self.data = mujoco.MjData(self.model)
        self.joint = {j: mujoco.mj_name2id(self.model, mujoco.mjtObj.mjOBJ_JOINT, j) for j in policy_joints}
        self.adr = [int(self.model.jnt_qposadr[self.joint[j]]) for j in policy_joints]
        self.home = np.array(home, dtype=float)
        self.by_part = {}
        for g in range(self.model.ngeom):
            if self.model.geom_contype[g] or self.model.geom_conaffinity[g]:
                self.by_part.setdefault(part(self.model, g), []).append(g)
        self.hulls = {}
        self.world = {}

    def geoms(self, pairs):
        """Pairs of (body, part) as pairs of this model's geoms (a part two meshes of a body share: each)."""
        out = []
        for pair in pairs:
            a, b = tuple(pair["a"]), tuple(pair["b"])
            assert a in self.by_part and b in self.by_part, (a, b)
            out += [(x, y, a, b) for x in self.by_part[a] for y in self.by_part[b]]
        return out

    def pose(self, joints):
        self.data.qpos[self.adr] = self.home + np.asarray(joints, dtype=float)
        mujoco.mj_kinematics(self.model, self.data)
        self.world = {}

    def hull(self, g):
        """The geom's hull in the world, in the current pose: its points and its faces' normals."""
        if g not in self.world:
            if g not in self.hulls:
                self.hulls[g] = hull_of(self.model, g)
            points, normals = self.hulls[g]
            R = self.data.geom_xmat[g].reshape(3, 3)
            self.world[g] = (self.data.geom_xpos[g] + points @ R.T, normals @ R.T)
        return self.world[g]

    def distance(self, g1, g2):
        """The distance of two geoms' hulls (m); negative: they overlap, by at most that much (depth)."""
        (A, na), (B, nb) = self.hull(g1), self.hull(g2)
        d = float(np.linalg.norm(min_norm(A, B)))
        return d if d > 1e-7 else -depth(A, na, B, nb)

    def closest(self, pairs):
        """(distance, a, b) of the closest of `pairs` (from geoms()) in the current pose; pairs whose
        bounding spheres are more than NEAR apart are passed over."""
        best = (NEAR, None, None)
        for g1, g2, a, b in pairs:
            gap = np.linalg.norm(self.data.geom_xpos[g1] - self.data.geom_xpos[g2]) - self.model.geom_rbound[g1] - self.model.geom_rbound[g2]
            if gap >= best[0]:
                continue
            d = self.distance(g1, g2)
            if d < best[0]:
                best = (d, a, b)
        return best


def joint_space(parts, names, holder_pairs, other_pairs, n, seed=7):
    """n poses of the left leg (hip yaw, roll, pitch and knee uniform in their ranges, the rest home).
    Of the poses in which none of `other_pairs` overlaps - those a leg can take in a world that has
    these pairs alone: how many, in how many of them the lower leg is inside the battery holder and
    how deep, and how near the holder it comes at all. And of all poses: in how many it is inside the
    holder, and which of `other_pairs` overlaps most there."""
    leg = ["left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee"]
    rs = np.random.RandomState(seed)
    out = {"posen": n, "frei": 0, "im_halter": 0, "frei_im_halter": 0, "tiefen": [], "frei_naechster": NEAR, "davor": {}}
    for _ in range(n):
        q = np.zeros(len(names))
        for j in leg:
            lo, hi = parts.model.jnt_range[parts.joint[j]]
            q[names.index(j)] = rs.uniform(lo, hi) - parts.home[names.index(j)]
        parts.pose(q)
        d = parts.closest(holder_pairs)[0]
        k, a, b = parts.closest(other_pairs)
        out["im_halter"] += d < 0
        if k >= 0:
            out["frei"] += 1
            out["frei_naechster"] = min(out["frei_naechster"], d)
            if d < 0:
                out["frei_im_halter"] += 1
                out["tiefen"].append(-d)
        elif d < 0:
            name = "%s/%s × %s/%s" % (*a, *b)
            out["davor"][name] = out["davor"].get(name, 0) + 1
    return out


def kern_gait(lehrer, onnx, profile, mass, command):
    """One episode of Kern's velocity task under `command`: the joints of every tick (relative to home)
    and in how many ticks the reward counted a self-collision."""
    cmd = [lehrer, "--trace", onnx, "--task", "velocity", "--kommando", ",".join(str(c) for c in command), "--gelenke"]
    if profile:
        cmd += ["--profil", profile]
    if mass:
        cmd += ["--masse", str(mass)]
    joints, touched, ticks = [], 0, 0
    for line in subprocess.run(cmd, check=True, capture_output=True, text=True).stdout.splitlines():
        if line.startswith("gelenke "):
            joints.append([float(x) for x in line.split()[1:]])
        elif "|" in line:
            ticks += 1
            touched += " self_collisions " in line
    return joints, touched, ticks


def pollen_gait(repo, ip, onnx, label, command, seconds):
    """The same in Pollen's simulator on the training model: the joints of every tick, the ticks with a
    contact among the robot's own parts, and which parts."""
    seen = {"joints": [], "touched": 0, "pairs": {}}

    class Watch:
        def step(self, model, data):
            pass

        def tick(self, model, data, action, policy):
            seen["joints"].append((data.qpos[policy.joint_qpos_indices] - policy.default_pose).tolist())
            floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
            own = [c for c in data.contact[:data.ncon] if floor not in (int(c.geom[0]), int(c.geom[1]))]
            seen["touched"] += bool(own)
            for c in own:
                name = " x ".join(sorted("/".join(part(model, int(g))) for g in c.geom))
                seen["pairs"][name] = seen["pairs"].get(name, 0) + 1

    cwd = os.getcwd()
    os.chdir(repo)   # infer_policy.py names its files relative to the repository
    try:
        soll.run(repo, ip, os.path.abspath(onnx) if os.path.exists(os.path.join(cwd, onnx)) else onnx, (label, *command, seconds), training=True, watch=Watch())
    finally:
        os.chdir(cwd)
    return seen["joints"], seen["touched"], seen["pairs"]


def measure(parts, joints, groups):
    """Over a gait's ticks, per group of pairs: the least distance, between which parts, and the ticks
    in which two of them overlap."""
    out = {name: {"min": NEAR, "wo": None, "ticks_ueberlappt": 0} for name in groups}
    for q in joints:
        parts.pose(q)
        for name, pairs in groups.items():
            d, a, b = parts.closest(pairs)
            if d < out[name]["min"]:
                out[name].update(min=d, wo=None if a is None else "%s/%s x %s/%s" % (*a, *b))
            out[name]["ticks_ueberlappt"] += d < 0
    return out


def mm(x):
    return "über %.0f" % (1000 * NEAR) if x >= NEAR else "%+.2f" % (1000 * x)


def main():
    args = sys.argv[1:]
    options = {}
    for flag, takes in (("--bericht", True), ("--gang", True), ("--sekunden", True), ("--pollen", False), ("--raum", True), ("--velstand", False), ("--standup", False)):
        if flag in args:
            i = args.index(flag)
            options[flag] = args[i + 1] if takes else True
            del args[i:i + (2 if takes else 1)]
    if len(args) != 3:
        sys.exit(__doc__)
    repo, mjlab, lehrer = (os.path.abspath(a) for a in args)
    lines = []

    def say(text=""):
        print(text)
        lines.append(text)

    if "--velstand" in options:
        sys.exit(main_velstand(repo, mjlab, lehrer, options, say, lines))
    if "--standup" in options:
        sys.exit(main_standup(repo, mjlab, lehrer, options, say, lines))
    model, info, robot, home_pose = training_model(repo, mjlab)
    pollen = collisions(model, "terrain")
    kern = kern_collisions(lehrer)
    version = re.search(r'^version\s*=\s*"([^"]+)"', open(os.path.join(mjlab, "pyproject.toml")).read(), re.M).group(1)
    say(f"### Was beim Laufen-Lernen kollidiert (mjlab {version}, MuJoCo {mujoco.__version__})")
    say()
    say(f"Pollens Lauftraining baut `{robot}`: {info['geome']} Geome, {info['unbenannt']} ohne Namen, davon {info['unbenannt_kollidierend']} kollidierend. "
        f"mjlabs `edit_spec` ändert {len(info['geaendert'])}: " + "; ".join(
            "%s %s" % (c["geom"], ", ".join(f"{k} {c['vorher'][k]} → {c['nachher'][k]}" for k in c["vorher"] if c["vorher"][k] != c["nachher"][k])) for c in info["geaendert"]) + ".")
    g0 = info["geom_ohne_namen"]
    if g0:
        say(f"`spec.geom(\"\")`, was `disable_other_geoms` unter dem Namen \"\" erreicht, ist ein einziges Geom: `{g0['glied']}/{g0['mesh']}` (contype {g0['contype']}, conaffinity {g0['conaffinity']}).")
    say()
    say("| Pollens Training: kollidierendes Geom | contype | conaffinity | condim | priority | Reibung |")
    say("|---|---|---|---|---|---|")
    for g in pollen["geome"]:
        say(f"| {g['glied']}/{g['teil']} | {g['contype']} | {g['conaffinity']} | {g['condim']} | {g['priority']} | {g['friction']:g} |")
    say()
    say("Boden gegen: " + ", ".join(f"{x['glied']}/{x['teil']} (Reibung {x['reibung']:g}, condim {x['condim']})" for x in pollen["boden"]) + ".")
    say()
    say("| Eigene Teile gegeneinander (Pollens Training) | Reibung, condim | in Kern |")
    say("|---|---|---|")
    k_pairs = {}
    for pair in kern["eigene"]:
        k_pairs.setdefault(key(pair), []).append(pair)
    for pair in pollen["eigene"]:
        mine = k_pairs.get(key(pair))
        say("| %s/%s × %s/%s | %g, %d | %s |" % (*pair["a"], *pair["b"], pair["reibung"], pair["condim"],
                                               "geht hindurch" if not mine else "kollidiert, Reibung " + ", ".join("%g" % m["reibung"] for m in mine)))
    failed, more = compare(pollen, kern)
    failed += same_scene(repo, pollen)
    links = sorted({" × ".join(sorted((p["a"][0], p["b"][0]))) for p in more})
    say()
    say(f"Kern lässt den Boden berühren: " + ", ".join(f"{x['glied']}/{x['teil']}" for x in kern["boden"]) + f". Kern hat {len(kern['geome'])} Formen an der Ente; "
        f"darüber hinaus kollidieren in Kern {len(more)} Paare von Formen zwischen {len(links)} Gliederpaaren, die Pollens Lauftraining durcheinander gehen lässt.")
    say()
    parts = None
    if "--gang" in options or "--raum" in options:
        names = ["left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch", "head_yaw", "head_roll",
                 "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"]   # the policy's order (infer_policy.py; Kern's link order)
        home = []
        for n in names:
            match = [v for pattern, v in home_pose.items() if re.match(pattern, n)]
            assert len(match) == 1, n
            home.append(match[0])
        parts = Parts(repo, names, home)
        holder = [p for p in pollen["eigene"] if "power_support" in (p["a"][1], p["b"][1])]
        # what the training lets pass through one another and the robot does not: every other pair of the
        # all-collisions model
        trained = {key(p) for p in pollen["eigene"]}
        others = {key(p): p for p in collisions(parts.model, None)["eigene"] if key(p) not in trained}
        groups = {"pollen": parts.geoms(pollen["eigene"]), "halter": parts.geoms(holder), "durch": parts.geoms(others.values())}
    if "--raum" in options:
        n = int(options["--raum"])
        left = parts.geoms([p for p in holder if "leg" in (p["a"][0], p["b"][0])])
        r = joint_space(parts, names, left, groups["durch"], n)
        say("### Gelenkraum: hält nur der Akkuhalter das Bein auf?")
        say()
        say(f"{n} Posen des linken Beins (Hüfte Gier, Rollen, Nicken und Knie gleichverteilt in ihren Bereichen, alles andere Home). In {r['im_halter']} "
            f"({100 * r['im_halter'] / n:.1f} %) steckt der Unterschenkel im Akkuhalter. In {r['frei']} ({100 * r['frei'] / n:.1f} %) überlappt keines der Paare, "
            f"die das Training durchlässt - die Posen, die ein Bein am echten Roboter ohne den Akkuhalter einnehmen kann. In {r['frei_im_halter']} davon steckt der "
            "Unterschenkel im Akkuhalter" + (f" (im Mittel {1000 * float(np.median(r['tiefen'])):.1f} mm, höchstens {1000 * max(r['tiefen']):.1f} mm tief)" if r["tiefen"] else "")
            + f"; am nächsten kommt er ihm dort auf {mm(r['frei_naechster'])} mm.")
        if r["davor"]:
            top = sorted(r["davor"].items(), key=lambda kv: -kv[1])[:4]
            say("Wo er im Akkuhalter steckt, überlappt am tiefsten: " + ", ".join(f"{k} ({v} Posen)" for k, v in top) + ".")
        say()
    if "--gang" in options:
        seconds = float(options.get("--sekunden", 10.0))
        ip = soll.load_infer_policy(repo) if "--pollen" in options else None
        say(f"### Gangarten: Abstände eigener Teile (je Kommando {seconds:g} s; mm, negativ = zwei Teile am selben Ort)")
        say()
        say("| Netz | Simulator | Kommando | Ticks mit Eigenkontakt | Akkuhalter ↔ Unterschenkel | engstes Paar aus Pollens Training | engstes Paar, das das Training durchlässt | Ticks überlappt (kollidierende / durchgelassene Paare) |")
        say("|---|---|---|---|---|---|---|---|")
        for entry in options["--gang"].split(","):
            onnx, profile, mass = (entry.split(":") + ["", ""])[:3]
            for label, vx, vy, wz in GAENGE:
                runs = []
                joints, touched, ticks = kern_gait(lehrer, onnx, profile, float(mass) if mass else 0.0, (vx, vy, wz))
                joints = joints[:int(round(seconds / 0.02))]
                runs.append(("Kern" + (f" ({profile}" + (f", {mass} kg" if mass else "") + ")" if profile else ""), joints, f"{touched} von {ticks} (ganze Episode)"))
                if ip:
                    pj, pt, pairs = pollen_gait(repo, ip, onnx, label, (vx, vy, wz), seconds)
                    runs.append(("Pollen (Trainingsmodell, XL330)", pj, f"{pt} von {len(pj)}" + (": " + ", ".join(f"{k} {v}" for k, v in sorted(pairs.items())) if pairs else "")))
                for where, js, contact in runs:
                    r = measure(parts, js, groups)
                    say(f"| {os.path.basename(onnx)} | {where} | {label} | {contact} | {mm(r['halter']['min'])} | {mm(r['pollen']['min'])} ({r['pollen']['wo']}) | "
                        f"{mm(r['durch']['min'])} ({r['durch']['wo']}) | {r['pollen']['ticks_ueberlappt']} / {r['durch']['ticks_ueberlappt']} von {len(js)} |")
        say()
        say(f"(Abstände zwischen den konvexen Hüllen der Meshes aus `{ALL_PARTS_XML}`, aus den Gelenkwinkeln jedes Ticks; „über {1000 * NEAR:.0f}“: weiter auseinander.)")
        say()
    if failed:
        say("**FEHLER:**")
        for f in failed:
            say("- " + f)
    else:
        say("Kern lässt beim Laufen-Lernen genau das kollidieren, was Pollens Training kollidieren lässt, mit derselben Reibung, und den Boden nur die Sohlen berühren.")
    if "--bericht" in options:
        with open(options["--bericht"], "w") as f:
            f.write("\n".join(lines) + "\n")
    sys.exit(1 if failed else 0)


def main_velstand(repo, mjlab, lehrer, options, say, lines):
    """--velstand: the velstand recipe's robot (microduck_velstand_env_cfg.py: cfg.scene.entities) against
    Kern's duck of the task velstand (DuckCollisions::all). Strict both ways: there every part collides."""
    model, info, robot, _ = training_model(repo, mjlab, velocity_robot(repo, VELSTAND_CFG))
    pollen = collisions(model, "terrain")
    kern = kern_collisions(lehrer, "velstand")
    failed, p, k = compare_velstand(pollen, kern)
    version = re.search(r'^version\s*=\s*"([^"]+)"', open(os.path.join(mjlab, "pyproject.toml")).read(), re.M).group(1)
    say(f"### Was das eine Netz (velstand) beim Lernen kollidieren lässt (mjlab {version}, MuJoCo {mujoco.__version__})")
    say()
    condim = sum(1 for c in info["geaendert"] if c["vorher"]["condim"] != c["nachher"]["condim"])
    priority = sum(1 for c in info["geaendert"] if c["vorher"]["priority"] != c["nachher"]["priority"])
    say(f"Pollens velstand-Rezept baut `{robot}`: {info['geome']} Geome, {len(pollen['geome'])} davon kollidierend; mjlabs `edit_spec` ändert "
        f"{len(info['geaendert'])}: bei {condim} condim 3 → 1 (die Servogehäuse), bei {priority} die Priorität (die Sohlen). "
        f"Pollens Ausnahme: {model.nexclude} Gliederpaar.")
    say(f"Den Boden berühren in Pollens Modell {len(p['boden'])} Teile, in Kerns {len(k['boden'])} (gleich benannt; Kerns Schnabelpolster sind zwei Hüllen "
        f"an den zwei Schnabelhälften, Pollens eine). Eigene Teile gegeneinander: {len(p['eigene'])} Paare von Teilen in Pollens Modell, {len(k['eigene'])} in Kerns.")
    say()
    if failed:
        say("**FEHLER:**")
        for f in failed:
            say("- " + f)
    else:
        say("Kerns Ente für das eine Netz kollidiert, was Pollens velstand-Modell kollidiert, nicht mehr und nicht weniger, mit MuJoCos Reibung und condim.")
    if "--bericht" in options:
        with open(options["--bericht"], "w") as f:
            f.write("\n".join(lines) + "\n")
    return 1 if failed else 0


def main_standup(repo, mjlab, lehrer, options, say, lines):
    """--standup: the stand-up recipe's robot (microduck_standup_env_cfg.py: cfg.scene.entities) against
    Kern's duck of the task standup (DuckCollisions::standup). Strict both ways, as velstand."""
    model, info, robot, _ = training_model(repo, mjlab, velocity_robot(repo, STANDUP_CFG))
    pollen = collisions(model, "terrain")
    kern = kern_collisions(lehrer, "standup")
    failed, p, k = compare_velstand(pollen, kern, "standup")
    version = re.search(r'^version\s*=\s*"([^"]+)"', open(os.path.join(mjlab, "pyproject.toml")).read(), re.M).group(1)
    say(f"### Was das Aufstehrezept (standup) beim Lernen kollidieren lässt (mjlab {version}, MuJoCo {mujoco.__version__})")
    say()
    housings = sum(1 for g in model.geom_dataid if g >= 0 and model.mesh(g).name == "xl330")
    say(f"Pollens Aufstehrezept baut `{robot}`: {info['geome']} Geome, {len(pollen['geome'])} davon kollidierend; mjlabs `edit_spec` ändert "
        f"{len(info['geaendert'])} (die Priorität der Sohlen). Die {housings} Servogehäuse sind dort nur sichtbar (contype 0, conaffinity 0). "
        f"Pollens Ausnahmen: {model.nexclude}.")
    say(f"Den Boden berühren in Pollens Modell {len(p['boden'])} Teile, in Kerns {len(k['boden'])}. "
        f"Eigene Teile gegeneinander: {len(p['eigene'])} Paare von Teilen in Pollens Modell, {len(k['eigene'])} in Kerns.")
    say()
    if failed:
        say("**FEHLER:**")
        for f in failed:
            say("- " + f)
    else:
        say("Kerns Ente für das Aufstehrezept kollidiert, was Pollens Aufstehmodell kollidiert, nicht mehr und nicht weniger, mit MuJoCos Reibung und condim.")
    if "--bericht" in options:
        with open(options["--bericht"], "w") as f:
            f.write("\n".join(lines) + "\n")
    return 1 if failed else 0


if __name__ == "__main__":
    main()
