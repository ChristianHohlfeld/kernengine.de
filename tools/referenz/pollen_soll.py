#!/usr/bin/env python3
"""SOLL: Pollen Robotics' Micro Duck in Pollen's own simulator (MuJoCo + BAM), written as JSON.

    python3 -I tools/referenz/pollen_soll.py MICRODUCK_RL VELSTAND_ONNX OUT.json [--laeufe NAME[,NAME...] [--wie-training]]

MICRODUCK_RL   a checkout of github.com/pollen-robotics/microduck_rl at the pinned commit
               (tools/referenz/quelle.json). Its own code runs here, unchanged: the MJCF, the BAM
               actuator setup and the policy loop of scripts/infer_policy.py (load_bam_model,
               load_mujoco_with_bam, PolicyInference) - only its window and keyboard are left out.
VELSTAND_ONNX  the policy (kern/third_party/microduck/velstand.onnx, the file Kern runs).
--laeufe       only these runs with the given policy, and nothing else of the SOLL (no scatter, no
               bench): for a second network next to the SOLL - the joint stop's
               (tools/referenz/anschlag_netz.py) or one trained in Kern.
--wie-training with --laeufe: the robot collides as the velocity recipe trains it - robot_walk.xml
               (scene_walk.xml) with the soles' priority 1 of FULL_COLLISION. There the floor meets the
               two soles alone, and of the robot's own parts the battery holder (power_support, on the
               trunk) and the two lower legs collide with one another, the soles with each other
               (tools/referenz/kollisionen.py builds that model with mjlab's own code and checks that
               this scene is it). Pollen's test scene (scene.xml, robot_groundcontact.xml) also lays
               battery, hips, legs, head shells and jaw on the floor and against one another: a policy
               that turns a leg far enough rubs its leg on its trunk there ("eigenkontakte" counts the
               ticks in which the robot touches itself). For a policy trained in Kern, which has the
               robot as training has it. Not for a robot that lies on the floor: in this model nothing
               but the soles carries it.

Needs mujoco, onnxruntime, numpy and BAM (better-actuator-models at the commit microduck_rl pins).
Kern's side of the comparison is `kern_lehrer --referenz`; tools/referenz/vergleich.py compares
the two. docs/referenzvergleich.md says what is compared and why.
"""
import importlib.util
import copy
import json
import os
import sys
import types

import numpy as np
import mujoco

ROBOT_DIR = "src/mjlab_microduck/robot/microduck"
# The model Kern imported (tools/micro_duck_import.py) and the scene Pollen's CPU simulator runs.
STATIC_XML = "robot_allcollisions_backlash.xml"
RUN_SCENE = "scene.xml"
# The robot of the velocity recipe (microduck_constants.py: MICRODUCK_WALK_ROBOT_CFG, robot_walk.xml).
TRAINING_SCENE = "scene_walk.xml"
LAEUFE = [("home", 0.0, 0.0, 0.0, 4.0), ("stehen", 0.0, 0.0, 0.0, 8.0), ("vor_0.2", 0.2, 0.0, 0.0, 10.0),
          ("vor_0.4", 0.4, 0.0, 0.0, 10.0), ("drehen_1.0", 0.0, 0.0, 1.0, 8.0),
          # On its roller skates, as infer_policy.py --roller runs it: the rollers scene, roller.onnx,
          # the wheels' bearing friction, started 13.5 mm higher; the action scale of Pollen's manifest.
          # At full stick on wheels ([pad_roller] vx_max, infer_policy.py vel_max_x): roller.onnx of set v10
          # (Swizzle) does not start at 0.4 or 0.2 m/s on the script's 0.003 N*m bearings (measured:
          # 0.003 m in 8 s here, 0.002 m in Kern), at 0.6 it skates.
          ("rollen_0.6", 0.6, 0.0, 0.0, 8.0),
          # One of the one-shot moves: it stands a second, then picks from the ground
          # (alpha_ground_pick.onnx, as infer_policy.py --ground-pick runs it: trigger_ground_pick).
          ("aufheben", 0.0, 0.0, 0.0, 6.0),
          # With gear play, as the policies are trained: every servo joint has a second hinge of
          # +-1 degree in series (scene_backlash.xml). Pollen's script reads the servo's side of it.
          ("home_spiel", 0.0, 0.0, 0.0, 4.0), ("stehen_spiel", 0.0, 0.0, 0.0, 8.0), ("vor_0.4_spiel", 0.4, 0.0, 0.0, 10.0),
          ("drehen_1.0_spiel", 0.0, 0.0, 1.0, 8.0),
          # The pick with gear play, as that policy is trained (Mjlab-GroundPick-Flat-Backlash-MicroDuck).
          ("aufheben_spiel", 0.0, 0.0, 0.0, 6.0),
          # Backwards, without and with gear play.
          ("rueck_0.2", -0.2, 0.0, 0.0, 8.0), ("rueck_0.2_spiel", -0.2, 0.0, 0.0, 8.0),
          # As the game and the robot feed the policy (Kern's Studio duck, robotd): the command through
          # the daemon's EMA (cmd_alpha 0.2 per tick), the joint speeds one control tick old as in
          # training (microduck_velocity_env_cfg.py: joint_vel delay_min_lag = delay_max_lag = 1), gyro and
          # attitude of the state as it is now. Everything else as the script (start, no play, no daemon).
          ("vor_0.4_studio", 0.4, 0.0, 0.0, 10.0), ("drehen_1.0_studio", 0.0, 0.0, 1.0, 8.0)]
STUDIO_CMD_ALPHA = 0.2
PLAY_SCENE = "scene_backlash.xml"
# The runs that are repeated from other start heights: those in which the robot stands. Its joints stick
# and slip, a single run's joint speed is a few jerks (0.0004 to 0.005 rad/s) and moves by itself.
# Backwards at 0.2 m/s is such a run too: Pollen's policy does not walk on that command.
# And turning on the spot: its feet stick and slip on the floor, and where the trunk ends up moves by
# itself - measured in Kern, drehen_1.0_spiel's drift from 0.1 mm higher starts: 0.081 to 0.116 m.
STREUUNG = ("stehen", "stehen_spiel", "rueck_0.2", "rueck_0.2_spiel", "drehen_1.0", "drehen_1.0_spiel")
STREUUNG_RUNS = 8
STREUUNG_STEP = 1e-4           # m
PICK_AT = 1.0                  # s
PICK_PERIOD = 4.0              # s, microduck-policies manifest.json: alpha_ground_pick.onnx period_s
ROLLER_SCENE = "scene_rollers.xml"
ROLLER_ACTION_SCALE = 0.8      # microduck-policies manifest.json: roller.onnx
ROLLER_BEARING = 0.003         # N*m, infer_policy.py --roller: dof_frictionloss of the passive wheel joints
ROLLER_START_HEIGHT = 0.1385   # m, infer_policy.py --roller
CONTROL_DT = 0.02
DECIMATION = 4
BUS_LAG = 1
STEP = 0.005
# One servo on the bench: an arm with a weight on a horizontal axis (kern/lehrer/kalibrierung.h:
# ServoLoad), 0 = hanging down. name, mass kg, arm m, inertia kg m^2 about its centre, signal.
PRUEFSTAND = [("stufen", 0.05, 0.05, 1e-5, "stufen", 0.5), ("stufen_klein", 0.05, 0.05, 1e-5, "stufen", 0.05),
              ("chirp", 0.12, 0.06, 3e-5, "chirp", 0.5), ("halten", 0.12, 0.06, 3e-5, "halten", 1.2),
              ("leer", 0.002, 0.005, 1e-7, "stufen", 0.5)]
BENCH_XML = """<mujoco model="pruefstand">
  <worldbody>
    <body name="arm">
      <joint name="servo" type="hinge" axis="0 1 0"/>
      <inertial pos="0 0 {arm}" mass="{mass}" diaginertia="{inertia} {inertia} {inertia}"/>
    </body>
  </worldbody>
  <actuator><position name="servo" joint="servo" kp="1"/></actuator>
</mujoco>
"""


def load_infer_policy(repo):
    """scripts/infer_policy.py as a module, without its viewer (no display here)."""
    try:
        import mujoco.viewer  # noqa: F401
    except Exception:
        sys.modules["mujoco.viewer"] = types.ModuleType("mujoco.viewer")
    spec = importlib.util.spec_from_file_location("infer_policy", os.path.join(repo, "scripts", "infer_policy.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def name(model, kind, i):
    return mujoco.mj_id2name(model, kind, i) or ""


def tensor6(m):
    return [m[0, 0], m[1, 1], m[2, 2], m[0, 1], m[0, 2], m[1, 2]]


def static_model(repo, ip):
    """Masses, centres, inertia tensors and joints in the policy's home pose, world axes, SI."""
    xml = os.path.join(repo, ROBOT_DIR, STATIC_XML)
    model = mujoco.MjModel.from_xml_path(xml)
    data = mujoco.MjData(model)
    mujoco.mj_resetData(model, data)
    # The home pose is the STAND keyframe of Pollen's scene (the pose Kern imported), by joint name.
    scene = mujoco.MjModel.from_xml_path(os.path.join(repo, ROBOT_DIR, RUN_SCENE))
    key = mujoco.mj_name2id(scene, mujoco.mjtObj.mjOBJ_KEY, "STAND")
    if key < 0:
        raise SystemExit(f"{RUN_SCENE} has no keyframe STAND")
    stand = {name(scene, mujoco.mjtObj.mjOBJ_JOINT, j): float(scene.key_qpos[key][scene.jnt_qposadr[j]])
             for j in range(scene.njnt) if scene.jnt_type[j] == mujoco.mjtJoint.mjJNT_HINGE}
    home = {}
    for j in range(model.njnt):
        n = name(model, mujoco.mjtObj.mjOBJ_JOINT, j)
        if model.jnt_type[j] != mujoco.mjtJoint.mjJNT_HINGE or n.startswith("passive_"):
            continue
        if n not in stand:
            raise SystemExit(f"{STATIC_XML}: the joint {n} is not in {RUN_SCENE}'s STAND keyframe")
        home[j] = stand[n]
        data.qpos[model.jnt_qposadr[j]] = stand[n]
    if len(home) != len(ip.DEFAULT_POSE):
        raise SystemExit(f"{STATIC_XML}: {len(home)} servo joints, the policy has {len(ip.DEFAULT_POSE)}")
    mujoco.mj_forward(model, data)
    trunk = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_BODY, "trunk_base")
    origin = data.xpos[trunk].copy()
    bodies = []
    total = 0.0
    com = np.zeros(3)
    for b in range(1, model.nbody):
        mass = float(model.body_mass[b])
        r = data.ximat[b].reshape(3, 3)
        inertia = r @ np.diag(model.body_inertia[b]) @ r.T
        bodies.append({"name": name(model, mujoco.mjtObj.mjOBJ_BODY, b),
                       "eltern": name(model, mujoco.mjtObj.mjOBJ_BODY, model.body_parentid[b]),
                       "position": (data.xpos[b] - origin).tolist(), "masse": mass,
                       "schwerpunkt": (data.xipos[b] - data.xpos[b]).tolist(), "traegheit": tensor6(inertia)})
        total += mass
        com += mass * data.xipos[b]
    com /= total
    whole = np.zeros((3, 3))
    for b in range(1, model.nbody):
        r = data.ximat[b].reshape(3, 3)
        d = data.xipos[b] - com
        whole += r @ np.diag(model.body_inertia[b]) @ r.T + model.body_mass[b] * (d @ d * np.eye(3) - np.outer(d, d))
    joints = []
    for j in range(model.njnt):
        if model.jnt_type[j] != mujoco.mjtJoint.mjJNT_HINGE:
            continue
        dof = model.jnt_dofadr[j]
        joints.append({"name": name(model, mujoco.mjtObj.mjOBJ_JOINT, j),
                       "koerper": name(model, mujoco.mjtObj.mjOBJ_BODY, model.jnt_bodyid[j]),
                       "achse": data.xaxis[j].tolist(), "anker": (data.xanchor[j] - origin).tolist(),
                       "unten": float(model.jnt_range[j, 0]), "oben": float(model.jnt_range[j, 1]),
                       "begrenzt": bool(model.jnt_limited[j]), "home": home.get(j, 0.0),
                       "servo": j in home, "armatur": float(model.dof_armature[dof]),
                       "daempfung": float(model.dof_damping[dof]), "reibung": float(model.dof_frictionloss[dof])})
    return {"modell": STATIC_XML, "koerper": bodies, "gelenke": joints,
            "gesamt": {"masse": total, "schwerpunkt": (com - origin).tolist(), "traegheit": tensor6(whole)}}


def bam_values(bam_model):
    """Every plain number the BAM motor model carries (kt, R, friction terms ...)."""
    out = {}
    for holder, prefix in ((bam_model, ""), (getattr(bam_model, "actuator", None), "actuator.")):
        if holder is None:
            continue
        for key, value in sorted(vars(holder).items()):
            value = getattr(value, "value", value)
            if isinstance(value, (int, float)) and not isinstance(value, bool):
                out[prefix + key] = float(value)
    try:
        out["actuator.extra_inertia"] = float(bam_model.actuator.get_extra_inertia())
    except Exception:
        pass
    return out


FOOT_GEOMS = ("left_foot_collision", "right_foot_collision")


def hull_graph(model, g):
    """A mesh geom's convex hull as MuJoCo collides it with a plane (mjc_PlaneConvex): which of the
    mesh's points are the hull's (indices into "punkte"), and for each of them its neighbours along
    the hull's edges, in MuJoCo's own order - the order its rule walks them in. From
    mjModel.mesh_graph: numvert, numface, vert_edgeadr[numvert], vert_globalid[numvert],
    edge_localid[numvert + 3 numface], face_globalid[3 numface]; a vertex's edge list ends with -1.
    rbound is the geom's bounding radius, which the rule measures its spacing with."""
    m = int(model.geom_dataid[g])
    adr = int(model.mesh_graphadr[m])
    if adr < 0:
        return None
    graph = model.mesh_graph[adr:]
    numvert, numface = int(graph[0]), int(graph[1])
    return {"ecken": [int(x) for x in graph[2 + numvert:2 + 2 * numvert]],
            "kanten_start": [int(x) for x in graph[2:2 + numvert]],
            "kanten": [int(x) for x in graph[2 + 2 * numvert:2 + 3 * numvert + 3 * numface]],
            "rbound": float(model.geom_rbound[g])}


def contact_model(model, data):
    """What collides and how MuJoCo is told to solve it: every colliding geom with its contact
    parameters, the meshes' points (relative to their body's position, world axes - the home pose,
    trunk upright), and the solver options. The floor is the geom "floor"."""
    def params(g):
        return {"reibung": model.geom_friction[g].tolist(), "condim": int(model.geom_condim[g]),
                "solref": model.geom_solref[g].tolist(), "solimp": model.geom_solimp[g].tolist(),
                "margin": float(model.geom_margin[g]), "gap": float(model.geom_gap[g]),
                "priority": int(model.geom_priority[g]), "solmix": float(model.geom_solmix[g]),
                "contype": int(model.geom_contype[g]), "conaffinity": int(model.geom_conaffinity[g])}
    floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
    geoms = []
    for g in range(model.ngeom):
        if g == floor or (model.geom_contype[g] == 0 and model.geom_conaffinity[g] == 0):
            continue
        b = int(model.geom_bodyid[g])
        entry = {"name": name(model, mujoco.mjtObj.mjOBJ_GEOM, g), "koerper": name(model, mujoco.mjtObj.mjOBJ_BODY, b),
                 "typ": int(model.geom_type[g]),
                 # what MuJoCo takes as the body's inverse inertia where it scales a contact's softness
                 # (mj_diagApprox): translation 1/kg, rotation 1/(kg m^2)
                 "invweight0": model.body_invweight0[b].tolist()}
        entry.update(params(g))
        if model.geom_type[g] == mujoco.mjtGeom.mjGEOM_MESH:
            m = int(model.geom_dataid[g])
            v = np.array(model.mesh_vert[model.mesh_vertadr[m]:model.mesh_vertadr[m] + model.mesh_vertnum[m]], dtype=float)
            r = data.geom_xmat[g].reshape(3, 3)
            entry["punkte"] = (v @ r.T + data.geom_xpos[g] - data.xpos[b]).tolist()
            entry["netz"] = hull_graph(model, g)
            entry["netzname"] = name(model, mujoco.mjtObj.mjOBJ_MESH, m)
        geoms.append(entry)
    # Every hinge with what MuJoCo solves its friction with (the free wheels of the skates have a
    # bearing friction of their own, at the default softness), and every body's inverse inertia.
    joints = []
    for j in range(model.njnt):
        if model.jnt_type[j] != mujoco.mjtJoint.mjJNT_HINGE:
            continue
        d = int(model.jnt_dofadr[j])
        joints.append({"name": name(model, mujoco.mjtObj.mjOBJ_JOINT, j), "koerper": name(model, mujoco.mjtObj.mjOBJ_BODY, int(model.jnt_bodyid[j])),
                       "dof_invweight0": float(model.dof_invweight0[d]), "armatur": float(model.dof_armature[d]),
                       "reibung": float(model.dof_frictionloss[d]), "solref_friction": model.dof_solref[d].tolist(),
                       "solimp_friction": model.dof_solimp[d].tolist(), "daempfung": float(model.dof_damping[d]),
                       "begrenzt": bool(model.jnt_limited[j]), "bereich": model.jnt_range[j].tolist(),
                       "solref_limit": model.jnt_solref[j].tolist(), "solimp_limit": model.jnt_solimp[j].tolist(),
                       "margin": float(model.jnt_margin[j])})
    bodies = {name(model, mujoco.mjtObj.mjOBJ_BODY, b): model.body_invweight0[b].tolist() for b in range(1, model.nbody)}
    o = model.opt
    return {"boden": params(floor), "geome": geoms, "gelenke": joints, "koerper_invweight0": bodies,
            "option": {"timestep": float(o.timestep), "cone": int(o.cone), "impratio": float(o.impratio), "solver": int(o.solver),
                       "iterations": int(o.iterations), "noslip_iterations": int(o.noslip_iterations),
                       "integrator": int(o.integrator), "tolerance": float(o.tolerance), "gravity": o.gravity.tolist(),
                       "o_margin": float(o.o_margin), "o_solref": o.o_solref.tolist(), "o_solimp": o.o_solimp.tolist(),
                       "disableflags": int(o.disableflags), "enableflags": int(o.enableflags)}}


def foot_frames(model, data):
    """The soles: (geom, body, the body's axes in the home pose) for the left and the right foot."""
    feet = []
    for geom in FOOT_GEOMS:
        g = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, geom)
        if g < 0:
            raise SystemExit(f"the scene has no geom {geom}")
        b = int(model.geom_bodyid[g])
        feet.append((g, b, data.xmat[b].reshape(3, 3).copy()))
    return feet


def wheel_frames(model, data):
    """The skates' tyres like foot_frames: (geom, body, the body's axes in the home pose), every
    colliding mesh geom on a body that hangs on a free wheel's joint, in the model's order."""
    wheels = []
    for g in range(model.ngeom):
        b = int(model.geom_bodyid[g])
        if model.geom_contype[g] == 0 and model.geom_conaffinity[g] == 0:
            continue
        if model.body_jntnum[b] != 1 or not name(model, mujoco.mjtObj.mjOBJ_JOINT, int(model.body_jntadr[b])).endswith("_wheel"):
            continue
        wheels.append((g, b, data.xmat[b].reshape(3, 3).copy()))
    return wheels


def link_name(model, body):
    """A body as Kern names its link: after the servo joint that turns it (a body without one is part
    of its parent's link), the trunk "trunk"."""
    while body > 0:
        for j in range(model.body_jntadr[body], model.body_jntadr[body] + model.body_jntnum[body]):
            if model.jnt_type[j] == mujoco.mjtJoint.mjJNT_FREE:
                return "trunk"
            joint = mujoco.mj_id2name(model, mujoco.mjtObj.mjOBJ_JOINT, j)
            if model.jnt_type[j] == mujoco.mjtJoint.mjJNT_HINGE and not joint.startswith("passive_"):
                return joint
        body = int(model.body_parentid[body])
    return "welt"


def floor_loads(model, data):
    """What carries the robot on the floor now, link by link (link_name): the normal force (N) of all
    its geoms' contacts with the floor, soles included - where a fallen robot lies; how many contact
    points carry each link; and which geoms (by name, else "geom <id>") carry how much."""
    floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
    out, points, geoms, force = {}, {}, {}, np.zeros(6)
    for i in range(data.ncon):
        c = data.contact[i]
        g1, g2 = int(c.geom[0]), int(c.geom[1])
        if floor not in (g1, g2):
            continue
        mujoco.mj_contactForce(model, data, i, force)
        if not force[0] > 0:
            continue
        mine = g2 if g1 == floor else g1
        name = link_name(model, int(model.geom_bodyid[mine]))
        out[name] = out.get(name, 0.0) + float(force[0])
        points[name] = points.get(name, 0) + 1
        mesh = int(model.geom_dataid[mine]) if model.geom_type[mine] == mujoco.mjtGeom.mjGEOM_MESH else -1
        geom = (mujoco.mj_id2name(model, mujoco.mjtObj.mjOBJ_GEOM, mine) or
                f"{mujoco.mj_id2name(model, mujoco.mjtObj.mjOBJ_BODY, int(model.geom_bodyid[mine]))}:"
                f"{mujoco.mj_id2name(model, mujoco.mjtObj.mjOBJ_MESH, mesh) if mesh >= 0 else mine}")
        geoms[geom] = geoms.get(geom, 0.0) + float(force[0])
    return out, points, geoms


def foot_contacts(model, data, feet):
    """Each sole's contacts with the floor now: [x, y, z, normal force N, distance m, friction force N,
    then in the contact's own frame: the foot's speed at the point along the normal and the two
    tangents (m/s) and the friction force along the two tangents (N)] per contact, the place in the
    foot's frame of the home pose (as Kern writes it), and how many other contacts the floor has."""
    floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
    out = [{"punkte": []} for _ in feet]
    other = 0
    force = np.zeros(6)
    jacp = np.zeros((3, model.nv))
    for i in range(data.ncon):
        c = data.contact[i]
        g1, g2 = int(c.geom[0]), int(c.geom[1])
        if floor not in (g1, g2):
            continue
        mine = g2 if g1 == floor else g1
        side = next((k for k, (g, _, _) in enumerate(feet) if g == mine), None)
        if side is None:
            other += 1
            continue
        _, b, home = feet[side]
        mujoco.mj_contactForce(model, data, i, force)
        local = home @ (data.xmat[b].reshape(3, 3).T @ (np.array(c.pos) - data.xpos[b]))
        mujoco.mj_jac(model, data, jacp, None, np.array(c.pos), b)
        speed = np.array(c.frame).reshape(3, 3) @ (jacp @ data.qvel)   # (rows of the frame: normal, tangent 1, tangent 2)
        out[side]["punkte"].append([float(local[0]), float(local[1]), float(local[2]), float(force[0]), float(c.dist),
                                    float(np.hypot(force[1], force[2])), float(speed[0]), float(speed[1]), float(speed[2]),
                                    float(force[1]), float(force[2])])
    return out, other


def training_collisions(model):
    """What mjlab's FULL_COLLISION (microduck_constants.py) does to Pollen's models, on a compiled one:
    the two soles get priority 1 (their friction 1 and condim 3 they have already) - and nothing else.
    CollisionCfg.edit_spec means to switch every other geom off (disable_other_geoms), but the other
    geoms have no name, and spec.geom("") finds one geom, a visual one that never collided (mjlab 1.3.0,
    MuJoCo 3.10.0; tools/referenz/kollisionen.py runs mjlab's own code and compares)."""
    for name_ in FOOT_GEOMS:
        g = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, name_)
        assert g >= 0, name_
        model.geom_priority[g] = 1


def run(repo, ip, onnx, lauf, cpu_index=False, lift=0.0, training=False, watch=None, scene_name=None, start=None):
    """One run. `cpu_index`: BAM's CPU controller exactly as it ships (see below); the SOLL is computed
    without it. `lift`: started this much higher (m). `training`: the robot collides as the velocity
    recipe trains it (TRAINING_SCENE, the soles' priority; see --wie-training above). `watch`: an object
    with step(model, data) after every physics step and tick(model, data, action, policy) after every
    control tick (belohnung_soll.py); if it has before(tick, policy), that is called before each tick's
    observation (aufstehen_soll.py: the tick's commands). `scene_name`: this scene of Pollen's, not the
    run's own. `start`: the robot begins as a simulator's reset leaves it, not as infer_policy.py's
    main() - {"z": the trunk's height (m), "q": its attitude (w, x, y, z), "gelenk": the servo joints
    relative to home}, at rest, every servo holding its angle until the first action reaches it."""
    label, vx, vy, wz, seconds = lauf
    studio = label.endswith("_studio")
    rollers = label.startswith("rollen")
    play = label.endswith("_spiel")
    assert not (training and (rollers or play or scene_name)), "the velocity recipe's robot has neither skates nor gear play, and its own scene"
    scene_name = scene_name or (TRAINING_SCENE if training else ROLLER_SCENE if rollers else PLAY_SCENE if play else RUN_SCENE)
    scene = os.path.join(repo, ROBOT_DIR, scene_name)
    if rollers:
        onnx = os.path.join(os.path.dirname(onnx), "roller.onnx")
    bam_model = ip.load_bam_model(ip.BAM_KP_FW, 7.4, 0.0)
    model, data, bam_ctrl, _ = ip.load_mujoco_with_bam(scene, bam_model, 0.005, 0.1, ip.BAM_VIN_MIN)
    if training:
        training_collisions(model)
        mujoco.mj_forward(model, data)
    # The one place where the SOLL is not Pollen's script as it is. BAM's friction grows with the load
    # a joint carries: -qfrc_bias + qfrc_constraint less the joint's own friction force. The CPU
    # controller (bam/mujoco.py, MujocoController.update) finds that force by comparing efc_id with
    # the joint's id - but efc_id of a friction row is the dof's index, and behind a free joint the
    # two differ by five: the legs' own friction stays in their load, and the other servos lose
    # another joint's. BAM's actuator for training (bam/mjlab.py, _dof_friction_force: "efc.id of
    # such a constraint is the DOF index") takes the dof's index, and so does the model's bench (one
    # hinge, id 0 = dof 0). The policies are trained with the dof's index; the SOLL uses it. What the
    # runs give with the controller as it ships is recorded next to it ("cpu_regler").
    reibung_gelenk = [int(j) for j in bam_ctrl.joint_indexes]
    if not cpu_index:
        bam_ctrl.joint_indexes = [int(d) for d in bam_ctrl.dof_indexes]
    if rollers:
        for j in range(model.njnt):
            if name(model, mujoco.mjtObj.mjOBJ_JOINT, j).startswith("passive_"):
                model.dof_frictionloss[model.jnt_dofadr[j]] = ROLLER_BEARING
    # The bus: a command reaches the servos one control tick late (infer_policy.py --delay 1; Kern's
    # game::xl330_profile has the same 20 ms; training draws 15-30 ms).
    pick = label.startswith("aufheben")
    policy = ip.PolicyInference(model, data, bam_ctrl=bam_ctrl, walking_onnx_path=onnx, action_scale=ROLLER_ACTION_SCALE if rollers else 1.0,
                                delay_min_lag=BUS_LAG, delay_max_lag=BUS_LAG,
                                use_projected_gravity=True, new_cmd_obs=True,
                                ground_pick_onnx_path=os.path.join(os.path.dirname(onnx), "alpha_ground_pick.onnx") if pick else None,
                                ground_pick_period=PICK_PERIOD)
    beak = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_SITE, "mouth_tip")
    free = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_JOINT, "trunk_base_freejoint")
    qadr = model.jnt_qposadr[free]
    vadr = model.jnt_dofadr[free]
    # The start of infer_policy.py's main(), line for line.
    data.qpos[qadr:qadr + 3] = [0.0, 0.0, (ROLLER_START_HEIGHT if rollers else 0.125) + lift]
    data.qpos[qadr + 3:qadr + 7] = [1, 0, 0, 0]
    for i, index in enumerate(policy.joint_qpos_indices):
        data.qpos[index] = policy.default_pose[i]
    pose = policy.default_pose
    if start:
        pose = policy.default_pose + np.array(start["gelenk"], dtype=np.float32)
        data.qpos[qadr + 2] = start["z"]
        data.qpos[qadr + 3:qadr + 7] = start["q"]
        for i, index in enumerate(policy.joint_qpos_indices):
            data.qpos[index] = pose[i]
        # (the commands on their way through the bus: the pose it starts in)
        policy.action_buffer = [(pose - policy.default_pose) / policy.action_scale for _ in policy.action_buffer]
    bam_ctrl.reset(data.qpos)
    policy.set_position_targets(pose)
    mujoco.mj_forward(model, data)
    # What stands on the floor: the two soles, on the skates the four tyres (in the order of the model).
    feet = wheel_frames(model, data) if rollers else foot_frames(model, data)
    kontaktmodell = contact_model(model, data)
    if not rollers:
        kontaktmodell["wirksame_masse"] = effective_mass(model, data, feet)
    policy.set_vel_cmd(0.0 if studio else vx, 0.0 if studio else vy, 0.0 if studio else wz)
    if studio:
        # (see LAEUFE: the command through the EMA, the joint speeds of the tick before, the IMU now)
        state = {"cmd": np.zeros(3), "jv": np.zeros(len(policy.joint_qvel_indices), dtype=np.float32), "now": None}
        policy.get_joint_vel = lambda: state["jv"].copy()
        policy.get_base_ang_vel = lambda: state["now"].sensordata[model.sensor_adr[policy.imu_ang_vel_id]:model.sensor_adr[policy.imu_ang_vel_id] + 3].copy().astype(np.float32)
        policy.get_projected_gravity = lambda: policy.quat_rotate_inverse(state["now"].xquat[policy.trunk_base_id].copy().astype(np.float32),
                                                                         np.array([0.0, 0.0, -1.0], dtype=np.float32))
        target = np.array([vx, vy, wz], dtype=np.float64)
    floor_geom = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
    ticks = []
    # What BAM's friction model is given and gives in the last step of each tick (bam/model.py
    # compute_frictions: the motor's torque and the load of the step before, the speed; the budget).
    servo = {}
    original = bam_model.compute_frictions

    def recorded(motor, external, speed):
        loss, damping = original(motor, external, speed)
        servo.update(tm=np.array(motor, dtype=float).tolist(), te=np.array(external, dtype=float).tolist(),
                     dq=np.array(speed, dtype=float).tolist(), reibung=(np.zeros(len(speed)) + loss).tolist(),
                     daempfung=(np.zeros(len(speed)) + damping).tolist())
        return loss, damping
    bam_model.compute_frictions = recorded
    servo_dofs = [int(d) for d in bam_ctrl.dof_indexes]
    # The play behind each servo (its hinge "passive_<joint>_backlash"), where the model has it.
    play_adr = []
    for x in bam_ctrl.actuator:
        j = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_JOINT, f"passive_{x}_backlash") if play else -1
        play_adr.append((int(model.jnt_qposadr[j]), int(model.jnt_dofadr[j])) if j >= 0 else None)
    for tick in range(int(round(seconds / CONTROL_DT))):
        if pick and tick == int(round(PICK_AT / CONTROL_DT)):
            policy.trigger_ground_pick()
        policy.update_ground_pick_phase(CONTROL_DT)
        policy.update_behavior(CONTROL_DT)
        if watch and hasattr(watch, "before"):
            watch.before(tick, policy)
        if studio:
            state["cmd"] += STUDIO_CMD_ALPHA * (target - state["cmd"])
            policy.vel_cmd = state["cmd"].astype(np.float32)
            policy._update_command()
            # the state as it is now, without touching the simulation's own data (BAM reads it)
            state["now"] = copy.copy(data)
            mujoco.mj_forward(model, state["now"])
        obs = policy.get_observations()
        if label in ("home", "home_spiel"):   # no policy: the servos hold the home pose
            action = np.zeros(len(policy.default_pose), dtype=np.float32)
            policy.last_action = action.copy()
        else:
            action = policy.infer()
        policy.apply_action(action)
        if studio:
            state["jv"] = state["now"].qvel[policy.joint_qvel_indices].copy().astype(np.float32)   # this tick's, for the next
        for _ in range(DECIMATION):
            bam_ctrl.update()
            mujoco.mj_step(model, data)
            if watch:
                watch.step(model, data)
        if watch:
            watch.tick(model, data, action, policy)
        kontakt, andere = foot_contacts(model, data, feet)
        lying = floor_loads(model, data)
        # the robot touching itself (two of its own geoms): Pollen's test scene has that, training's model less
        selbst = int(sum(1 for c in data.contact[:data.ncon] if floor_geom not in (int(c.geom[0]), int(c.geom[1]))))
        quat = data.qpos[qadr + 3:qadr + 7].copy()
        rot = np.zeros(9)
        mujoco.mju_quat2Mat(rot, quat)
        rot = rot.reshape(3, 3)
        ticks.append({"p": data.qpos[qadr:qadr + 3].tolist(), "q": quat.tolist(),
                      "v": data.qvel[vadr:vadr + 3].tolist(),                 # free joint: world frame
                      "w": (rot @ data.qvel[vadr + 3:vadr + 6]).tolist(),     # free joint: body frame -> world
                      "gelenk": (data.qpos[policy.joint_qpos_indices] - policy.default_pose).tolist(),
                      "schnabel": data.site_xpos[beak].tolist() if beak >= 0 else None,   # the beak's tip (site mouth_tip)
                      "tempo": data.qvel[policy.joint_qvel_indices].tolist(),
                      "aktion": action.tolist(), "obs": obs.tolist(),
                      "moment": data.ctrl[:len(policy.default_pose)].tolist(),
                      "kontakt": kontakt, "boden_sonst": andere, "boden_glieder": lying[0], "boden_punkte": lying[1], "boden_geome": lying[2], "selbst": selbst, "servo": dict(servo),
                      **({"spiel": [float(data.qpos[a[0]]) for a in play_adr], "spiel_tempo": [float(data.qvel[a[1]]) for a in play_adr]}
                         if play and all(play_adr) else {}),
                      # the friction each servo's joint gave in the last step (N*m)
                      "reibkraft": [float(sum(data.efc_force[k] for k in range(data.nefc)
                                              if data.efc_type[k] == mujoco.mjtConstraint.mjCNSTR_FRICTION_DOF and data.efc_id[k] == d))
                                    for d in servo_dofs]})
    bam_model.compute_frictions = original
    kontaktmodell["servo"] = {"namen": [str(x) for x in bam_ctrl.actuator], "gelenk_id": reibung_gelenk, "dof_id": servo_dofs,
                              "reibung_index": [int(j) for j in bam_ctrl.joint_indexes],
                              "dof_invweight0": [float(model.dof_invweight0[d]) for d in servo_dofs],
                              "dof_solref_friction": [model.dof_solref[d].tolist() for d in servo_dofs],
                              "dof_solimp_friction": [model.dof_solimp[d].tolist() for d in servo_dofs]}
    return {"name": label, "kommando": [vx, vy, wz], "szene": scene_name, "ticks": ticks}, bam_values(bam_model), kontaktmodell


# One sole on the bench (kern/tools/kern_lehrer.cpp writes the same): the left sole alone under
# half the robot's weight, at rest for a second, then turned by a torque about the vertical.
SOHLE = {"masse": 0.37, "traegheit": 2e-4, "ruhe": 1.0, "rampe": 0.02, "dauer": 6.0,
         "schwerpunkt": [0.007, -0.016, 0.030]}   # above the sole's lowest point, world axes of the home pose
SOHLE_SCHIEBEN = 0.5   # N per second, the push along x
SOLE_XML = """<mujoco model="sohle">
  <compiler angle="radian"/>
  <asset><mesh name="sohle" file="{file}"{scale}/></asset>
  <worldbody>
    <geom name="floor" size="0 0 0.05" pos="0 0 0" type="plane"/>
    <body name="fuss" pos="0 0 {height}" quat="{quat}">
      <freejoint/>
      <inertial pos="{com}" mass="{mass}" diaginertia="{inertia} {inertia} {inertia}"/>
      <geom name="left_foot_collision" type="mesh" mesh="sohle" pos="{gpos}" quat="{gquat}"/>
    </body>
  </worldbody>
</mujoco>
"""


def sole_bench(repo, folder, push=False, warp=False):
    """Pollen's left sole - its mesh, placed on the foot as the robot's model places it, the foot
    turned as in the home pose - alone on MuJoCo's floor with the scene's default contact. Turned by a
    torque about the vertical or, with `push`, pushed along x by a force at the height of the floor
    (no tipping moment), growing by SOHLE_SCHIEBEN N per second.
    `warp`: stepped in MuJoCo Warp (on the CPU), the simulator Pollen trains in, with mjlab's
    options for the velocity task (MujocoCfg: implicitfast, pyramidal, impratio 1, Newton;
    velocity_env_cfg: 10 iterations, 20 line-search iterations). Warp picks other contact points on a
    mesh than MuJoCo itself (collision_primitive.py plane_convex: up to four)."""
    import xml.etree.ElementTree as ET
    robot = os.path.join(repo, ROBOT_DIR, "robot_groundcontact.xml")   # what scene.xml includes
    root = ET.parse(robot).getroot()
    geom = next(g for g in root.iter("geom") if g.get("name") == FOOT_GEOMS[0])
    # (a mesh without a name is named after its file)
    mesh = next(m for m in root.iter("mesh") if (m.get("name") or os.path.splitext(os.path.basename(m.get("file", "")))[0]) == geom.get("mesh"))
    meshdir = root.find("compiler").get("meshdir", "")
    scale = f' scale="{mesh.get("scale")}"' if mesh.get("scale") else ""
    # The foot in the home pose: how its body is turned, and how far below it the sole reaches.
    scene = mujoco.MjModel.from_xml_path(os.path.join(repo, ROBOT_DIR, RUN_SCENE))
    data = mujoco.MjData(scene)
    mujoco.mj_resetDataKeyframe(scene, data, mujoco.mj_name2id(scene, mujoco.mjtObj.mjOBJ_KEY, "STAND"))
    mujoco.mj_forward(scene, data)
    g = mujoco.mj_name2id(scene, mujoco.mjtObj.mjOBJ_GEOM, FOOT_GEOMS[0])
    b = int(scene.geom_bodyid[g])
    m = int(scene.geom_dataid[g])
    v = np.array(scene.mesh_vert[scene.mesh_vertadr[m]:scene.mesh_vertadr[m] + scene.mesh_vertnum[m]], dtype=float)
    low = float(np.min((v @ data.geom_xmat[g].reshape(3, 3).T + data.geom_xpos[g] - data.xpos[b])[:, 2]))
    home = data.xmat[b].reshape(3, 3).copy()
    com = home.T @ (np.array(SOHLE["schwerpunkt"]) + np.array([0.0, 0.0, low]))
    xml = os.path.join(folder, "sohle.xml")
    with open(xml, "w") as f:
        f.write(SOLE_XML.format(file=os.path.join(repo, ROBOT_DIR, meshdir, mesh.get("file")), scale=scale, height=repr(-low + 0.0005),
                                quat=" ".join(repr(float(x)) for x in data.xquat[b]), com=" ".join(repr(float(x)) for x in com),
                                mass=SOHLE["masse"], inertia=SOHLE["traegheit"], gpos=geom.get("pos", "0 0 0"), gquat=geom.get("quat", "1 0 0 0")))
    model = mujoco.MjModel.from_xml_path(xml)
    model.opt.timestep = STEP
    if warp:
        model.opt.integrator = mujoco.mjtIntegrator.mjINT_IMPLICITFAST
        model.opt.cone = mujoco.mjtCone.mjCONE_PYRAMIDAL
        model.opt.impratio = 1.0
        model.opt.solver = mujoco.mjtSolver.mjSOL_NEWTON
        model.opt.iterations = 10
        model.opt.ls_iterations = 20
    data = mujoco.MjData(model)
    mujoco.mj_forward(model, data)
    stepper = None
    if warp:
        import warp as wp
        import mujoco_warp as mjw
        wp.config.quiet = True
        wp.set_device("cpu")
        wmodel = mjw.put_model(model)
        wdata = mjw.put_data(model, data, nconmax=16, njmax=64)

        def stepper():
            wdata.xfrc_applied.assign(data.xfrc_applied.reshape(1, -1, 6).astype(np.float32))
            mjw.step(wmodel, wdata)
            mjw.get_data_into(data, model, wdata)
    body = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_BODY, "fuss")
    sole = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, FOOT_GEOMS[0])
    floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
    start = data.xmat[body].reshape(3, 3).copy()
    force = np.zeros(6)
    ticks = []
    ramp = SOHLE_SCHIEBEN if push else SOHLE["rampe"]
    x0 = float(data.xpos[body][0])
    for n in range(int(round(SOHLE["dauer"] / STEP))):
        t = n * STEP
        torque = 0.0 if t < SOHLE["ruhe"] else ramp * (t - SOHLE["ruhe"])   # (pushing: the force, N)
        if push:
            # xfrc_applied acts at the body's centre of mass: the moment that puts the force on the floor's height.
            data.xfrc_applied[body, 0] = torque
            data.xfrc_applied[body, 4] = -float(data.xipos[body][2]) * torque
        else:
            data.xfrc_applied[body, 5] = torque
        if stepper is None:
            mujoco.mj_step(model, data)
        else:
            stepper()
        turned = data.xmat[body].reshape(3, 3) @ start.T
        points = []
        for i in range(data.ncon):
            c = data.contact[i]
            if {int(c.geom[0]), int(c.geom[1])} != {floor, sole}:
                continue
            mujoco.mj_contactForce(model, data, i, force)
            local = np.array(c.pos) - data.xpos[body]   # world axes, relative to the body: it only turns about the vertical
            points.append([float(local[0]), float(local[1]), float(local[2]), float(force[0]), float(c.dist), float(np.hypot(force[1], force[2]))])
        ticks.append({"t": t + STEP, "moment": torque, "gier": float(np.arctan2(turned[1, 0], turned[0, 0])),
                      "x": float(data.xpos[body][0]) - x0, "punkte": points})
    return {"masse": SOHLE["masse"], "traegheit": SOHLE["traegheit"], "ruhe": SOHLE["ruhe"], "rampe": ramp, "ticks": ticks}


def effective_mass(model, data, feet):
    """How the free robot answers a force on a sole (MuJoCo's A = J M^-1 J^T, the rotors' armature in
    M): per foot, at the middle of the sole's underside in the pose `data` holds - the inverse mass
    along x, y and the vertical (1/kg) and the inverse inertia about the vertical (1/(kg m^2)).
    MuJoCo's contact softness is relative to this, Box3D's to the bodies that touch."""
    out = []
    for g, b, _ in feet:
        m = int(model.geom_dataid[g])
        v = np.array(model.mesh_vert[model.mesh_vertadr[m]:model.mesh_vertadr[m] + model.mesh_vertnum[m]], dtype=float)
        world = v @ data.geom_xmat[g].reshape(3, 3).T + data.geom_xpos[g]
        low = world[world[:, 2] <= world[:, 2].min() + 0.0003]
        point = np.array([0.5 * (low[:, 0].min() + low[:, 0].max()), 0.5 * (low[:, 1].min() + low[:, 1].max()), world[:, 2].min()])
        jacp, jacr = np.zeros((3, model.nv)), np.zeros((3, model.nv))
        mujoco.mj_jac(model, data, jacp, jacr, point, b)
        j = np.vstack([jacp, jacr[2:3]])
        solved = np.zeros_like(j)
        mujoco.mj_solveM(model, data, solved, j)
        a = j @ solved.T
        out.append({"punkt": (point - data.xpos[b]).tolist(), "x": float(a[0, 0]), "y": float(a[1, 1]), "z": float(a[2, 2]), "hochachse": float(a[3, 3])})
    return out


def signal(kind, size, i):
    """The commanded angle at sample i (5 ms): held over a control tick, as the robot's bus sends it."""
    t = (i // DECIMATION) * DECIMATION * STEP
    if kind == "stufen":
        return size if (i // 80) % 2 else -size
    if kind == "chirp":
        return size * float(np.sin(2 * np.pi * (0.5 + 0.6 * t) * t))
    return size if t >= 0.2 else 0.0   # halten: up against gravity, and stay


def bench(ip, folder, spec):
    """Pollen's actuator (the same setup as on the robot) on one joint with a known load."""
    label, mass, arm, inertia, kind, size = spec
    xml = os.path.join(folder, f"pruefstand_{label}.xml")
    with open(xml, "w") as f:
        f.write(BENCH_XML.format(arm=-arm, mass=mass, inertia=inertia))
    bam_model = ip.load_bam_model(ip.BAM_KP_FW, 7.4, 0.0)
    model, data, bam_ctrl, _ = ip.load_mujoco_with_bam(xml, bam_model, STEP, 0.1, ip.BAM_VIN_MIN)
    mujoco.mj_forward(model, data)
    bam_ctrl.reset(data.qpos)
    time, target, angle, torque = [], [], [], []
    for i in range(480):
        goal = signal(kind, size, i)
        time.append(i * STEP)
        target.append(goal)
        angle.append(float(data.qpos[0]))   # the angle at the sample time, before this step
        bam_ctrl.q_target[:] = goal
        bam_ctrl.update()
        torque.append(float(data.ctrl[0]))
        mujoco.mj_step(model, data)
    with open(os.path.join(folder, f"pruefstand_{label}.csv"), "w") as f:   # kern/lehrer/kalibrierung.h: a bench log
        f.write(f"# mass {mass:.9g}\n# arm {arm:.9g}\n# inertia {inertia:.9g}\n# horizontal 1\ntime,target,angle\n")
        for a, b, c in zip(time, target, angle):
            f.write(f"{a:.9g},{b:.9g},{c:.9g}\n")
    return {"name": label, "last": {"masse": mass, "arm": arm, "traegheit": inertia}, "zeit": time, "soll": target,
            "winkel": angle, "moment": torque, "armatur": float(model.dof_armature[0])}


def main():
    only = None
    training = len(sys.argv) == 7 and sys.argv[6] == "--wie-training"
    if len(sys.argv) in (6, 7) and sys.argv[4] == "--laeufe" and (len(sys.argv) == 6 or training):
        only = sys.argv[5].split(",")
        if not only or any(name not in [lauf[0] for lauf in LAEUFE] for name in only):
            raise SystemExit("--laeufe: one of " + ", ".join(lauf[0] for lauf in LAEUFE))
    elif len(sys.argv) != 4:
        raise SystemExit(__doc__)
    repo, onnx, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
    ip = load_infer_policy(repo)
    if only is not None:
        result = {"quelle": "pollen", "einheiten": "SI", "mujoco": mujoco.__version__, "kontroll_dt": CONTROL_DT,
                  "home": [float(x) for x in ip.DEFAULT_POSE], "netz": os.path.basename(onnx)}
        cwd = os.getcwd()
        os.chdir(repo)   # infer_policy.py names its files relative to the repository
        try:
            runs = []
            for lauf in LAEUFE:
                if lauf[0] in only:
                    one, _, kontaktmodell = run(repo, ip, onnx, lauf, training=training)
                    runs.append(one)
                    result["gelenke"] = [j for j in kontaktmodell["gelenke"] if j["name"] in kontaktmodell["servo"]["namen"]]
        finally:
            os.chdir(cwd)
        result["laeufe"] = runs
        result["wie_training"] = training
        # in how many ticks of each run the robot touched itself
        result["eigenkontakte"] = {r["name"]: sum(1 for t in r["ticks"] if t["selbst"] > 0) for r in runs}
        with open(out, "w") as f:
            json.dump(result, f)
        print(f"wrote {out}: {len(runs)} runs with {os.path.basename(onnx)}" + (", colliding as the velocity recipe trains" if training else "") + f"; ticks with the robot touching itself: {result['eigenkontakte']}")
        return
    result = {"quelle": "pollen", "einheiten": "SI", "mujoco": mujoco.__version__, "kontroll_dt": CONTROL_DT,
              "home": [float(x) for x in ip.DEFAULT_POSE]}
    result.update(static_model(repo, ip))
    cwd = os.getcwd()
    os.chdir(repo)   # infer_policy.py names its files relative to the repository
    try:
        runs, cpu, scatter = [], [], {}
        # How far a run's numbers move by themselves: the standing (and the turning) robot started a little
        # higher, in steps of 0.1 mm. (Its joints and feet stick and slip: a few short jerks a second.)
        for lauf in LAEUFE:
            if lauf[0] in STREUUNG:
                scatter[lauf[0]] = []
                for k in range(1, STREUUNG_RUNS + 1):
                    one, _, _ = run(repo, ip, onnx, lauf, lift=STREUUNG_STEP * k)
                    scatter[lauf[0]].append({"anheben": STREUUNG_STEP * k,
                                             "ticks": [{key: t[key] for key in ("p", "q", "v", "w", "gelenk", "tempo", "aktion")} for t in one["ticks"]]})
        for lauf in LAEUFE:
            one, bam, kontaktmodell = run(repo, ip, onnx, lauf)
            runs.append(one)
            if lauf[0].endswith("_spiel"):
                result["kontaktmodell_spiel"] = kontaktmodell
                continue
            # The same run with BAM's CPU controller as it ships (measured only: run()).
            other, _, _ = run(repo, ip, onnx, lauf, cpu_index=True)
            cpu.append({"name": other["name"], "kommando": other["kommando"],
                        "ticks": [{k: t[k] for k in ("p", "q", "v", "w", "gelenk", "tempo", "aktion")} for t in other["ticks"]]})
            if not lauf[0].startswith("rollen"):
                result["aktuator"] = bam
                result["kontaktmodell"] = kontaktmodell
            else:
                result["kontaktmodell_rollen"] = kontaktmodell
    finally:
        os.chdir(cwd)
    result["laeufe"] = runs
    result["eigenkontakte"] = {r["name"]: sum(1 for t in r["ticks"] if t["selbst"] > 0) for r in runs}
    result["streuung"] = scatter
    result["cpu_regler"] = cpu
    result["pruefstand"] = [bench(ip, os.path.dirname(out), spec) for spec in PRUEFSTAND]
    result["sohle"] = sole_bench(repo, os.path.dirname(out))
    result["sohle_schieben"] = sole_bench(repo, os.path.dirname(out), push=True)
    result["sohle_warp"] = sole_bench(repo, os.path.dirname(out), warp=True)
    result["sohle_schieben_warp"] = sole_bench(repo, os.path.dirname(out), push=True, warp=True)
    with open(out, "w") as f:
        json.dump(result, f)
    print(f"wrote {out}: {len(result['koerper'])} bodies, {len(result['gelenke'])} joints, {len(runs)} runs")


if __name__ == "__main__":
    main()
