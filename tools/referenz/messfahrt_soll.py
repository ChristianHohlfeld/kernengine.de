#!/usr/bin/env python3
"""SOLL for the check of an identification drive: the HD-1910's drives as MuJoCo with BAM runs them.

    python3 -I tools/referenz/messfahrt_soll.py XGODUCK_RL OUT_DIR [--simulator mujoco|bam]

XGODUCK_RL  a checkout of github.com/LuwuDynamics/xgoduck_rl at the pinned commit
            (tools/referenz/quelle.json): its BAM fit of the servo, params/1910_m6.json.
OUT_DIR     one log per drive, in the format bam/feetech/record.py writes and
            `kern_robotd --messfahrt` writes (kern/src/robot/bam_record.cpp).

The drives are those of `kern_robotd --messfahrt --trajektorie alle` (BAM's all_record.py): P 4, 8,
16, 32, each sin_sin, lift_and_drop, up_and_down, sin_time_square - the trajectories from
bam/trajectory.py itself - on a pendulum (bam/testbench.py). The servo is the fit, simulated

  mujoco  in MuJoCo with BAM's controller (bam/mujoco.py MujocoController), the spec as training
          builds it (tools/referenz/hd1910_soll.py: a torque motor with the stall torque as its
          ceiling, BAM's stiff friction row), the torque zeroed where the trajectory switches it off
          (bam/mujoco.py Simulator.step) - the simulator Kern's servo model is checked against;
  bam     by BAM's own simulator (bam/simulate.py, simulate_control), the one bam.fit made the fit
          with - without the fit's q_offset (the bench's zero, not the servo's).

`kern_lehrer --messfahrt-pruefen OUT_DIR` then judges these logs against Kern's HD-1910 model: a
servo that IS the fit must come out as fitting, with next to no offset. What is left is how far
Kern's bench is from the reference on these drives.
"""
import json
import os
import sys

import mujoco
import numpy as np

FIT = "src/mjlab_microduck/robot/xgoduck/params/1910_m6.json"
VIN = 7.4
STEP = 0.005
SECONDS = 6.0           # every trajectory of BAM
MASS, LENGTH, ARM_MASS = 0.2, 0.1, 0.01   # the bench of docs/roboter.md's example, with an arm that weighs
KPS = (4, 8, 16, 32)
TRAJECTORIES = ("brutal", "sin_sin", "lift_and_drop", "up_and_down", "sin_time_square")


def brutal(t):
    """BAM's Brutal (bam/trajectory.py from 0639780 until it was taken out; all_record.py named it on):
    a quarter turn at once between a quarter and two thirds of the six seconds - the one drive that
    holds the servo at its voltage's limit (kern/src/robot/bam_record.cpp, docs/kalibrierung.md)."""
    return (np.pi / 2, True) if SECONDS / 4 < t < SECONDS / 1.5 else (0.0, True)
# bam/mjlab.py BamActuator._STIFF_SOLREF_FRICTION / _STIFF_SOLIMP_FRICTION (as tools/referenz/hd1910_soll.py)
SOLREF_FRICTION = (-5.0e4, -2.0e2)
SOLIMP_FRICTION = (0.99, 0.9999, 0.001, 0.5, 2.0)


def load(fit, kp):
    from bam.model import load_model

    model = load_model(fit)
    model.actuator.kp = float(kp)
    model.actuator.vin = VIN
    model.actuator.q_target_smooth = 0.0   # (bam/feetech/actuator.py creates it in load_log; the bench starts at 0)
    return model


def run_mujoco(fit, kp, name):
    from bam.mujoco import MujocoController
    from bam.testbench_mujoco import Pendulum
    from bam.trajectory import trajectories

    model_bam = load(fit, kp)
    force_limit = VIN * model_bam.kt.value / model_bam.R.value
    spec = Pendulum({"mass": MASS, "arm_mass": ARM_MASS, "length": LENGTH}).build_spec("servo")
    spec.option.noslip_iterations = 0    # (training has none; the friction row is the stiff one instead)
    for act in spec.actuators:
        act.set_to_motor()
        act.forcelimited = True
        act.forcerange = (-force_limit, force_limit)
        act.ctrllimited = False
        act.gear = [1.0, 0, 0, 0, 0, 0]
    for joint in spec.joints:
        joint.damping = np.zeros((3, 1))
        joint.frictionloss = 0.0
        joint.solref_friction = SOLREF_FRICTION
        joint.solimp_friction = SOLIMP_FRICTION
    model = spec.compile()
    model.opt.timestep = STEP
    data = mujoco.MjData(model)
    ctrl = MujocoController(model_bam, ["servo"], model, data)
    mujoco.mj_forward(model, data)
    ctrl.reset(data.qpos)
    ctrl.last_ts = data.time - STEP      # (the goal slew's dt from the first step on, as training: hd1910_soll.py)
    trajectory = brutal if name == "brutal" else trajectories[name]
    entries = []
    for i in range(int(round(SECONDS / STEP))):
        t = i * STEP
        goal, on = trajectory(t)
        entries.append(entry(t, float(data.qpos[0]), float(data.qvel[0]), float(goal), bool(on)))
        ctrl.q_target[:] = goal
        ctrl.update()
        if not on:
            data.ctrl[ctrl.act_indexes] = 0.0
        mujoco.mj_step(model, data)
    return entries


def run_bam(fit, kp, name):
    from bam.simulate import Simulator
    from bam.testbench import Pendulum
    from bam.trajectory import trajectories

    model_bam = load(fit, kp)
    model_bam.q_offset.value = 0.0
    model_bam.actuator.testbench = Pendulum({"mass": MASS, "arm_mass": ARM_MASS, "length": LENGTH})
    sim = Simulator(model_bam)
    sim.reset(0.0, 0.0)
    trajectory = brutal if name == "brutal" else trajectories[name]
    entries = []
    for i in range(int(round(SECONDS / STEP))):
        t = i * STEP
        goal, on = trajectory(t)
        entries.append(entry(t, float(sim.q), float(sim.dq), float(goal), bool(on)))
        control = model_bam.actuator.compute_control(goal, sim.q, sim.dq, STEP)
        sim.step(control, bool(on), STEP)
    return entries


def entry(t, q, dq, goal, on):
    return {"position": q, "speed": dq, "load": 0.0, "input_volts": VIN, "temp": 25.0, "timestamp": t, "goal_position": goal, "torque_enable": on}


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    simulator = "mujoco"
    if "--simulator" in sys.argv:
        simulator = sys.argv[sys.argv.index("--simulator") + 1]
        args.remove(simulator)
    if len(args) != 2 or simulator not in ("mujoco", "bam"):
        raise SystemExit(__doc__)
    fit, out = os.path.join(os.path.abspath(args[0]), FIT), os.path.abspath(args[1])
    os.makedirs(out, exist_ok=True)
    run = run_mujoco if simulator == "mujoco" else run_bam
    n = 0
    for kp in KPS:
        for name in TRAJECTORIES:
            n += 1
            entries = run(fit, kp, name)
            log = {"mass": MASS, "length": LENGTH, "arm_mass": ARM_MASS, "kp": kp, "vin": VIN, "motor": "hd1910", "trajectory": name, "entries": entries}
            with open(os.path.join(out, f"{n:02d}_kp{kp}_{name}.json"), "w") as f:
                json.dump(log, f)
            q = [e["position"] for e in entries]
            print(f"{simulator} kp {kp:2d} {name:16s}: {len(entries)} readings, angle {min(q):+.3f} .. {max(q):+.3f} rad, end {q[-1]:+.4f}")


if __name__ == "__main__":
    main()
