#!/usr/bin/env python3
"""The velocity recipe's rewards in Pollen's own simulator, term for term, beside Kern's.

    python3 -I tools/referenz/belohnung_soll.py MICRODUCK_RL VELSTAND_ONNX KERN_LEHRER [--sekunden S]

For each command of RUNS, the policy walks in Pollen's simulator (pollen_soll.run: MuJoCo, BAM, the
policy loop of infer_policy.py, the robot colliding as the recipe trains it) and every reward term of mjlab's
velocity task with Pollen's weights (microduck_velocity_env_cfg.py) is computed from MuJoCo's own
quantities - mjlab's formulas (mjlab 1.3.0, tasks/velocity/mdp/rewards.py), its sensors read as mjlab
reads them (the contact sensor every physics step, subtreeangmom, the foot sites). Beside it Kern's
velocity task (kern/src/lehrer/velocity.cpp) gives its terms for the same command
(`kern_lehrer --trace ONNX --task velocity --kommando vx,vy,wz --kontakte mujoco`: the soles on the
points CPU MuJoCo picks, as in this SOLL; Kern trains on MuJoCo Warp's). Each term's sum over the run is
printed for both, and the run fails when a term's sums part by more than the tolerance: the robots
are two simulations of one robot, so the sums are close, not equal (docs/referenzvergleich.md).
"""
import importlib.util
import os
import subprocess
import sys

import numpy as np
import mujoco

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("pollen_soll", os.path.join(here, "pollen_soll.py"))
soll = importlib.util.module_from_spec(spec)
spec.loader.exec_module(soll)

DT = 0.02          # the control step (decimation 4 x 0.005 s)
PHYSICS_DT = 0.005
LEGS = [0, 1, 2, 3, 4, 9, 10, 11, 12, 13]
NECK = [5, 6, 7, 8]
STD_STANDING = [0.1, 0.05, 0.15, 0.15, 0.1]
STD_WALKING = [0.3, 0.05, 0.4, 0.4, 0.25]
# The commands compared (vx, vy m/s, wz rad/s): the ones velstand walks in both simulators.
RUNS = [("stehen", 0.0, 0.0, 0.0), ("vor_0.2", 0.2, 0.0, 0.0), ("drehen_0.5", 0.0, 0.0, 0.5)]
# How far a term's sum over the run may part between the simulators: a fraction of the larger sum,
# or an absolute amount for terms that stay near zero.
TOLERANZ = {"relativ": 0.15, "absolut": 0.5}


class Rewards:
    """mjlab's velocity terms with Pollen's weights; sums of weight x term x dt."""

    def __init__(self, model, data, command):
        self.cmd = np.array(command, dtype=float)
        self.trunk = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_BODY, "trunk_base")
        self.floor = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
        self.feet = [mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, g) for g in soll.FOOT_GEOMS]
        self.sites = [mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_SITE, s) for s in ("left_foot", "right_foot")]
        assert min(self.feet + self.sites + [self.trunk, self.floor]) >= 0
        self.air = [0, 0]       # physics steps in the air / in contact (current_air_time / 0.005)
        self.contact = [0, 0]
        self.peak = [0.0, 0.0]
        self.prev_action = None
        self.sums = {}
        self.ticks = 0

    def touching(self, data, f):
        for c in data.contact[:data.ncon]:
            pair = (int(c.geom[0]), int(c.geom[1]))
            if self.feet[f] in pair and self.floor in pair:
                return True
        return False

    def step(self, model, data):
        for f in range(2):
            if self.touching(data, f):
                self.air[f] = 0
                self.contact[f] += 1
            else:
                self.contact[f] = 0
                self.air[f] += 1

    def add(self, name, weight, value):
        self.sums[name] = self.sums.get(name, 0.0) + weight * value * DT

    def tick(self, model, data, action, policy):
        self.ticks += 1
        action = np.asarray(action, dtype=float)
        if self.prev_action is None:
            self.prev_action = np.zeros_like(action)
        rot = data.xmat[self.trunk].reshape(3, 3)
        vel = np.zeros(6)
        mujoco.mj_objectVelocity(model, data, mujoco.mjtObj.mjOBJ_XBODY, self.trunk, vel, 1)   # the body frame, at its origin
        w_b, v_b = vel[:3], vel[3:]
        gravity = rot.T @ np.array([0.0, 0.0, -1.0])
        world = np.zeros(6)
        mujoco.mj_objectVelocity(model, data, mujoco.mjtObj.mjOBJ_XBODY, self.trunk, world, 0)
        joint = data.qpos[policy.joint_qpos_indices] - policy.default_pose
        cmd = self.cmd
        total = np.linalg.norm(cmd[:2]) + abs(cmd[2])
        moving = 1.0 if total > 0.01 else 0.0
        self.add("track_linear_velocity", 2, np.exp(-((cmd[0] - v_b[0]) ** 2 + (cmd[1] - v_b[1]) ** 2 + v_b[2] ** 2) / 0.1))
        self.add("track_angular_velocity", 2, np.exp(-((cmd[2] - w_b[2]) ** 2 + w_b[0] ** 2 + w_b[1] ** 2) / 0.5))
        self.add("upright", 2, np.exp(-(gravity[0] ** 2 + gravity[1] ** 2) / 0.05))
        stds = STD_STANDING if total < 0.01 else STD_WALKING
        self.add("pose", 1, np.exp(-np.mean([joint[j] ** 2 / stds[i % 5] ** 2 for i, j in enumerate(LEGS)])))
        self.add("body_ang_vel", -0.05, world[0] ** 2 + world[1] ** 2)
        mujoco.mj_subtreeVel(model, data)
        L = data.subtree_angmom[self.trunk]
        self.add("angular_momentum", -0.02, float(L @ L))
        out = 0.0
        for i, q in enumerate(policy.joint_qpos_indices):
            j = int(np.where(model.jnt_qposadr == q)[0][0])
            lo, hi = model.jnt_range[j]
            mid, half = 0.5 * (lo + hi), 0.5 * (hi - lo) * 0.9
            out += max(0.0, mid - half - data.qpos[q]) + max(0.0, data.qpos[q] - (mid + half))
        self.add("dof_pos_limits", -1, out)
        self.add("action_rate_l2", -0.1, float(np.sum((action - self.prev_action) ** 2)))
        self.prev_action = action.copy()
        in_range = sum(1.0 for f in range(2) if 0.125 < self.air[f] * PHYSICS_DT < 0.300)
        self.add("air_time", 3, in_range * moving)
        clearance = slip = swing = 0.0
        for f in range(2):
            sv = np.zeros(6)
            mujoco.mj_objectVelocity(model, data, mujoco.mjtObj.mjOBJ_SITE, self.sites[f], sv, 0)
            speed = float(np.hypot(sv[3], sv[4]))
            height = max(0.0, float(data.site_xpos[self.sites[f]][2]))
            down = self.contact[f] > 0
            clearance += abs(height - 0.02) * speed
            if down:
                slip += speed * speed
            else:
                self.peak[f] = max(self.peak[f], height)
            if 0 < self.contact[f] <= 4:
                swing += (self.peak[f] / 0.02 - 1.0) ** 2
                self.peak[f] = 0.0
        self.add("foot_clearance", -2, clearance * moving)
        self.add("foot_swing_height", -0.25, swing * moving)
        self.add("foot_slip", -0.1, slip * moving)
        # self_collisions: contacts of the robot with itself (mjlab's self_collision sensor, found: the
        # contacts between two geoms of trunk_base's subtree). In this scene, the training's, that is the
        # battery holder and the two lower legs on one another and the two soles on each other.
        self.add("self_collisions", -1, sum(1.0 for c in data.contact[:data.ncon] if self.floor not in (int(c.geom[0]), int(c.geom[1]))))
        self.add("head_pose_tracking", 2, float(np.mean([np.exp(-(joint[j] / 0.5) ** 2) for j in NECK])))


def kern_sums(lehrer, onnx, command, ticks):
    out = subprocess.run([lehrer, "--trace", onnx, "--task", "velocity", "--kommando", ",".join(str(c) for c in command), "--kontakte", "mujoco"],
                         check=True, capture_output=True, text=True).stdout.splitlines()
    sums, n = {}, 0
    for line in out:
        if "|" not in line:
            continue
        n += 1
        if n > ticks:
            break
        parts = line.split("|", 1)[1].split()
        for name, value in zip(parts[::2], parts[1::2]):
            sums[name] = sums.get(name, 0.0) + float(value)
    return sums, min(n, ticks)


def main():
    args = sys.argv[1:]
    seconds = 10.0
    if "--sekunden" in args:
        i = args.index("--sekunden")
        seconds = float(args[i + 1])
        del args[i:i + 2]
    if len(args) != 3:
        sys.exit(__doc__)
    repo, onnx, lehrer = args
    ip = soll.load_infer_policy(repo)
    failed = []
    for label, vx, vy, wz in RUNS:
        holder = {}

        class Watch:
            def step(self, model, data):
                if "r" not in holder:
                    holder["r"] = Rewards(model, data, (vx, vy, wz))
                holder["r"].step(model, data)

            def tick(self, model, data, action, policy):
                holder["r"].tick(model, data, action, policy)

        soll.run(repo, ip, onnx, (label, vx, vy, wz, seconds), training=True, watch=Watch())
        pollen = holder["r"]
        kern, n = kern_sums(lehrer, onnx, (vx, vy, wz), pollen.ticks)
        print(f"{label} (vx {vx}, vy {vy}, wz {wz}): {pollen.ticks} ticks in Pollen's simulator, {n} in Kern")
        if n != pollen.ticks:
            failed.append(f"{label}: Kern ran {n} ticks, Pollen {pollen.ticks}")
        for name in sorted(set(pollen.sums) | set(kern)):
            p, k = pollen.sums.get(name, 0.0), kern.get(name, 0.0)
            allowed = max(TOLERANZ["relativ"] * max(abs(p), abs(k)), TOLERANZ["absolut"])
            mark = "ok" if abs(p - k) <= allowed else "FAIL"
            print(f"  {name:24s} Pollen {p:+9.3f}  Kern {k:+9.3f}  {mark}")
            if mark == "FAIL":
                failed.append(f"{label}/{name}: Pollen {p:+.3f}, Kern {k:+.3f}")
    if failed:
        print("FAILED:\n  " + "\n  ".join(failed))
        sys.exit(1)
    print("the velocity recipe's rewards: Kern as Pollen's simulator")


if __name__ == "__main__":
    main()
