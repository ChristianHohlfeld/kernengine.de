#!/usr/bin/env python3
"""SOLL: Pollen Robotics' Micro Duck in Pollen's own simulator (MuJoCo + BAM), written as JSON.

    python3 -I tools/referenz/pollen_soll.py MICRODUCK_RL VELSTAND_ONNX OUT.json

MICRODUCK_RL   a checkout of github.com/pollen-robotics/microduck_rl at the pinned commit
               (tools/referenz/quelle.json). Its own code runs here, unchanged: the MJCF, the BAM
               actuator setup and the policy loop of scripts/infer_policy.py (load_bam_model,
               load_mujoco_with_bam, PolicyInference) - only its window and keyboard are left out.
VELSTAND_ONNX  the policy (kern/third_party/microduck/velstand.onnx, the file Kern runs).

Needs mujoco, onnxruntime, numpy and BAM (better-actuator-models at the commit microduck_rl pins).
Kern's side of the comparison is `kern_lehrer --referenz`; tools/referenz/vergleich.py compares
the two. docs/referenzvergleich.md says what is compared and why.
"""
import importlib.util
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
LAEUFE = [("home", 0.0, 0.0, 0.0, 4.0), ("stehen", 0.0, 0.0, 0.0, 8.0), ("vor_0.2", 0.2, 0.0, 0.0, 10.0),
          ("vor_0.4", 0.4, 0.0, 0.0, 10.0), ("drehen_1.0", 0.0, 0.0, 1.0, 8.0)]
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
                 "typ": int(model.geom_type[g])}
        entry.update(params(g))
        if model.geom_type[g] == mujoco.mjtGeom.mjGEOM_MESH:
            m = int(model.geom_dataid[g])
            v = np.array(model.mesh_vert[model.mesh_vertadr[m]:model.mesh_vertadr[m] + model.mesh_vertnum[m]], dtype=float)
            r = data.geom_xmat[g].reshape(3, 3)
            entry["punkte"] = (v @ r.T + data.geom_xpos[g] - data.xpos[b]).tolist()
        geoms.append(entry)
    o = model.opt
    return {"boden": params(floor), "geome": geoms,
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


def foot_contacts(model, data, feet):
    """Each sole's contacts with the floor now: [x, y, z, normal force N, distance m, friction force N]
    per contact, the place in the foot's frame of the home pose (as Kern writes it), and how many
    other contacts the floor has."""
    floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
    out = [{"punkte": []} for _ in feet]
    other = 0
    force = np.zeros(6)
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
        out[side]["punkte"].append([float(local[0]), float(local[1]), float(local[2]), float(force[0]), float(c.dist),
                                    float(np.hypot(force[1], force[2]))])
    return out, other


def run(repo, ip, onnx, lauf):
    label, vx, vy, wz, seconds = lauf
    scene = os.path.join(repo, ROBOT_DIR, RUN_SCENE)
    bam_model = ip.load_bam_model(ip.BAM_KP_FW, 7.4, 0.0)
    model, data, bam_ctrl, _ = ip.load_mujoco_with_bam(scene, bam_model, 0.005, 0.1, ip.BAM_VIN_MIN)
    # The bus: a command reaches the servos one control tick late (infer_policy.py --delay 1; Kern's
    # game::xl330_profile has the same 20 ms; training draws 15-30 ms).
    policy = ip.PolicyInference(model, data, bam_ctrl=bam_ctrl, walking_onnx_path=onnx, action_scale=1.0,
                                delay_min_lag=BUS_LAG, delay_max_lag=BUS_LAG,
                                use_projected_gravity=True, new_cmd_obs=True)
    free = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_JOINT, "trunk_base_freejoint")
    qadr = model.jnt_qposadr[free]
    vadr = model.jnt_dofadr[free]
    # The start of infer_policy.py's main(), line for line.
    data.qpos[qadr:qadr + 3] = [0.0, 0.0, 0.125]
    data.qpos[qadr + 3:qadr + 7] = [1, 0, 0, 0]
    for i, index in enumerate(policy.joint_qpos_indices):
        data.qpos[index] = policy.default_pose[i]
    bam_ctrl.reset(data.qpos)
    policy.set_position_targets(policy.default_pose)
    mujoco.mj_forward(model, data)
    feet = foot_frames(model, data)
    kontaktmodell = contact_model(model, data)
    policy.set_vel_cmd(vx, vy, wz)
    ticks = []
    for _ in range(int(round(seconds / CONTROL_DT))):
        policy.update_ground_pick_phase(CONTROL_DT)
        policy.update_behavior(CONTROL_DT)
        obs = policy.get_observations()
        if label == "home":   # no policy: the servos hold the home pose
            action = np.zeros(len(policy.default_pose), dtype=np.float32)
            policy.last_action = action.copy()
        else:
            action = policy.infer()
        policy.apply_action(action)
        for _ in range(DECIMATION):
            bam_ctrl.update()
            mujoco.mj_step(model, data)
        kontakt, andere = foot_contacts(model, data, feet)
        quat = data.qpos[qadr + 3:qadr + 7].copy()
        rot = np.zeros(9)
        mujoco.mju_quat2Mat(rot, quat)
        rot = rot.reshape(3, 3)
        ticks.append({"p": data.qpos[qadr:qadr + 3].tolist(), "q": quat.tolist(),
                      "v": data.qvel[vadr:vadr + 3].tolist(),                 # free joint: world frame
                      "w": (rot @ data.qvel[vadr + 3:vadr + 6]).tolist(),     # free joint: body frame -> world
                      "gelenk": (data.qpos[policy.joint_qpos_indices] - policy.default_pose).tolist(),
                      "tempo": data.qvel[policy.joint_qvel_indices].tolist(),
                      "aktion": action.tolist(), "obs": obs.tolist(),
                      "moment": data.ctrl[:len(policy.default_pose)].tolist(),
                      "kontakt": kontakt, "boden_sonst": andere})
    return {"name": label, "kommando": [vx, vy, wz], "szene": RUN_SCENE, "ticks": ticks}, bam_values(bam_model), kontaktmodell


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
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    repo, onnx, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
    ip = load_infer_policy(repo)
    result = {"quelle": "pollen", "einheiten": "SI", "mujoco": mujoco.__version__, "kontroll_dt": CONTROL_DT,
              "home": [float(x) for x in ip.DEFAULT_POSE]}
    result.update(static_model(repo, ip))
    cwd = os.getcwd()
    os.chdir(repo)   # infer_policy.py names its files relative to the repository
    try:
        runs = []
        for lauf in LAEUFE:
            one, bam, kontaktmodell = run(repo, ip, onnx, lauf)
            runs.append(one)
            result["aktuator"] = bam
            result["kontaktmodell"] = kontaktmodell
    finally:
        os.chdir(cwd)
    result["laeufe"] = runs
    result["pruefstand"] = [bench(ip, os.path.dirname(out), spec) for spec in PRUEFSTAND]
    with open(out, "w") as f:
        json.dump(result, f)
    print(f"wrote {out}: {len(result['koerper'])} bodies, {len(result['gelenke'])} joints, {len(runs)} runs")


if __name__ == "__main__":
    main()
