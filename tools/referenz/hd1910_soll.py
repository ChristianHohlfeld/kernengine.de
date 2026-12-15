#!/usr/bin/env python3
"""SOLL for a second servo: the Feetech HD-1910 (HLS1910) on the servo bench, in MuJoCo with BAM.

    python3 -I tools/referenz/hd1910_soll.py XGODUCK_RL SOLL.json

XGODUCK_RL  a checkout of github.com/LuwuDynamics/xgoduck_rl at the pinned commit
            (tools/referenz/quelle.json). Its BAM fit of the servo (params/1910_m6.json) and the way it
            trains with it (robot/xgoduck_constants.py: firmware P 5, 7.4-8.0 V, sag floor 7.0 V) are
            the reference; the actuator code is BAM's own (bam/feetech/actuator.py, bam/mujoco.py at
            the commit quelle.json pins for BAM).
SOLL.json   the SOLL that tools/referenz/pollen_soll.py wrote: the HD-1910's bench runs are added to
            its "pruefstand" list (and their logs, pruefstand_hd1910_<run>.csv, next to it), so that
            `kern_lehrer --referenz --pruefstand` replays them with Kern's HD-1910 (it picks the servo
            by that name) and tools/referenz/vergleich.py compares them like the XL330's.

The same five runs, loads and commands as the XL330's bench (pollen_soll.py PRUEFSTAND), at the
nominal 7.4 V without sag, the motor alone (no bus delay). The spec as bam/mjlab.py BamActuator.edit_spec
builds it for training - a torque motor, joint damping and frictionloss left to BAM, BAM's stiff
friction row; the armature is set by BAM's controller - with the torque's ceiling as a run on one
battery has it (Pollen's scripts/infer_policy.py load_mujoco_with_bam: vin x kt / R; mjlab's training
takes the highest battery it draws).
"""
import json
import os
import sys

import mujoco
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pollen_soll  # noqa: E402  (the bench: PRUEFSTAND, signal, BENCH_XML, STEP)

FIT = "src/mjlab_microduck/robot/xgoduck/params/1910_m6.json"
KP_FW = 5.0          # xgoduck_constants.py: kp_fw
VIN = 7.4            # BAM's STS3215 default
# bam/mjlab.py BamActuator._STIFF_SOLREF_FRICTION / _STIFF_SOLIMP_FRICTION (stiff_frictionloss, on by default)
SOLREF_FRICTION = (-5.0e4, -2.0e2)
SOLIMP_FRICTION = (0.99, 0.9999, 0.001, 0.5, 2.0)


def bench(fit, folder, spec):
    from bam.model import load_model
    from bam.mujoco import MujocoController

    label, mass, arm, inertia, kind, size = spec
    model_bam = load_model(fit)
    model_bam.actuator.kp = KP_FW
    model_bam.actuator.vin = VIN
    # bam/feetech/actuator.py creates its rate-limited goal in load_log, which a controller never calls;
    # xgoduck_rl (actuator/friction_dr_bam.py) seeds it with 0 so, and so does BAM's bench (zeros).
    model_bam.actuator.q_target_smooth = 0.0
    force_limit = VIN * model_bam.kt.value / model_bam.R.value

    xml = os.path.join(folder, f"pruefstand_hd1910_{label}.xml")
    with open(xml, "w") as f:
        f.write(pollen_soll.BENCH_XML.format(arm=-arm, mass=mass, inertia=inertia))
    s = mujoco.MjSpec.from_file(xml)
    for act in s.actuators:
        act.set_to_motor()
        act.forcelimited = True
        act.forcerange = (-force_limit, force_limit)
        act.ctrllimited = False
        act.gear = [1.0, 0, 0, 0, 0, 0]
    for joint in s.joints:
        joint.damping = np.zeros((3, 1))
        joint.frictionloss = 0.0
        joint.solref_friction = SOLREF_FRICTION
        joint.solimp_friction = SOLIMP_FRICTION
    model = s.compile()
    model.opt.timestep = pollen_soll.STEP
    data = mujoco.MjData(model)
    ctrl = MujocoController(model_bam, ["servo"], model, data)
    mujoco.mj_forward(model, data)
    ctrl.reset(data.qpos)
    # The firmware's goal slew moves by max_velocity x dt. bam/mujoco.py takes dt as the time since its
    # last update, 0 at the first; training (bam/mjlab.py BamActuator.compute) passes the physics step
    # from the first step on. The bench runs as training does.
    ctrl.last_ts = data.time - pollen_soll.STEP
    time, target, angle, torque = [], [], [], []
    for i in range(480):
        goal = pollen_soll.signal(kind, size, i)
        time.append(i * pollen_soll.STEP)
        target.append(goal)
        angle.append(float(data.qpos[0]))   # the angle at the sample time, before this step
        ctrl.q_target[:] = goal
        ctrl.update()
        torque.append(float(data.ctrl[0]))
        mujoco.mj_step(model, data)
    with open(os.path.join(folder, f"pruefstand_hd1910_{label}.csv"), "w") as f:   # kern/lehrer/kalibrierung.h: a bench log
        f.write(f"# mass {mass:.9g}\n# arm {arm:.9g}\n# inertia {inertia:.9g}\n# horizontal 1\ntime,target,angle\n")
        for a, b, c in zip(time, target, angle):
            f.write(f"{a:.9g},{b:.9g},{c:.9g}\n")
    return {"name": "hd1910_" + label, "servo": "hd1910", "last": {"masse": mass, "arm": arm, "traegheit": inertia}, "zeit": time,
            "soll": target, "winkel": angle, "moment": torque, "armatur": float(model.dof_armature[0])}


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    repo, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    fit = os.path.join(repo, FIT)
    with open(out) as f:
        soll = json.load(f)
    runs = [bench(fit, os.path.dirname(out), spec) for spec in pollen_soll.PRUEFSTAND]
    soll["pruefstand"] = [b for b in soll.get("pruefstand", []) if b.get("servo") != "hd1910"] + runs
    with open(out, "w") as f:
        json.dump(soll, f)
    for b in runs:
        print(f"{b['name']}: end {b['winkel'][-1]:.4f} rad, largest |torque| {max(abs(x) for x in b['moment']):.4f} N*m")


if __name__ == "__main__":
    main()
