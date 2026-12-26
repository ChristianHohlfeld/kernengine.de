#!/usr/bin/env python3
"""The velstand recipe's rewards: Pollen's formulas on Kern's states, term for term, beside Kern's.

    python3 -I tools/referenz/velstand_soll.py MICRODUCK_RL VELSTAND_ONNX KERN_LEHRER [--ordner DIR]

Kern's velstand task (kern/src/lehrer/velstand.cpp) is a port of Pollen's
make_microduck_velstand_env_cfg (microduck_rl, tasks/microduck_velstand_env_cfg.py, on mjlab 1.3.0):
the velocity recipe with every curriculum at its final stage (WARM_START) and a layer on top. This
checks that layer, and what it changes of the velocity recipe, in three steps:

1. The recipe is read from Pollen's files themselves (read_recipe): mjlab's velocity rewards, then the
   statements of make_microduck_velocity_env_cfg, the warm start's collapse of its curricula to their
   final stage, then the statements of make_microduck_velstand_env_cfg and _add_body_control - every
   reward term's function, weight and parameters, every curriculum's stages - with the files' own
   constants; nothing is copied. Pollen's formulas (tasks/mdp.py, mjlab's rewards) are written out here
   in numpy (class Terms), each under the name of the function it is.

2. The formulas, weights, gates and curricula (FORMELN): Kern runs Pollen's velstand network on its
   velstand task as training varies it - the recipe's own starts (lying, crouching, sitting, standing),
   commands and shoves - at every iteration at which a curriculum of the layer changes something
   (`kern_lehrer --trace ONNX --task velstand --randomized --runde N --seed S --zustand F`), and writes
   every tick's state as its task reads it, and every term. Pollen's formulas on those very states must
   give Kern's terms, tick by tick, to rounding: no simulator is between the two. Checked so: the
   fourteen terms the layer adds (their parameters and staged weights read from the file), and of the
   velocity recipe's terms the ones the layer changes - upright measured against the commanded roll
   and pitch, the leg pose with its standing-with-a-body-command regime, head_pose_bias with its upright
   gate, action_rate_l2 cut to a tenth while fallen, air_time nothing while fallen. What these runs
   prove is then measured: each number of the layer a reward depends on is changed by 5 % in turn, and
   the check must notice; the numbers it does not notice are printed - the runs never came where they
   matter - and the run fails when there is one.

3. The commands: the body command is the duck's only while it stands (StandingGatedPoseCommand: zero
   whenever the twist is not a standing env's), within the recipe's ranges of that stage.

The robot is the one the layer trains on (robot_allcollisions.xml: tools/referenz/kollisionen.py
--velstand checks it part by part). What this does not cover: the velocity recipe's terms the layer
leaves as they are (tools/referenz/belohnung_soll.py checks those in both simulators), the starts'
distributions (only that they occur: kern_lehrer --kennung), and the learner (distill.h, its tests).
"""
import ast
import json
import math
import multiprocessing
import os
import subprocess
import sys
import tempfile
import types

import numpy as np

VELOCITY = "src/mjlab_microduck/tasks/microduck_velocity_env_cfg.py"
VELSTAND = "src/mjlab_microduck/tasks/microduck_velstand_env_cfg.py"
DT = 0.02             # the control step (decimation 4 x 0.005 s); mjlab's reward is weight x term x dt
STEPS_PER_ENV = 24    # num_steps_per_env: the curricula count env steps
NECK = [5, 6, 7, 8]   # neck_pitch, head_pitch, head_yaw, head_roll
LEGS = [0, 1, 2, 3, 4, 9, 10, 11, 12, 13]
JOINTS = ["left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch", "head_yaw", "head_roll",
          "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"]
# mjlab 1.3.0's velocity task (tasks/velocity/velocity_env_cfg.py): the rewards the recipes start from -
# name: (function, weight, parameters this check reads).
MJLAB_VELOCITY = {"track_linear_velocity": ("track_linear_velocity", 2.0, {}), "track_angular_velocity": ("track_angular_velocity", 2.0, {}),
                  "upright": ("upright", 1.0, {"std": math.sqrt(0.2)}), "pose": ("variable_posture", 1.0, {}),
                  "body_ang_vel": ("body_angular_velocity_penalty", 0.0, {}), "angular_momentum": ("angular_momentum_penalty", 0.0, {}),
                  "dof_pos_limits": ("joint_pos_limits", -1.0, {}), "action_rate_l2": ("action_rate_l2", -0.1, {}),
                  "air_time": ("feet_air_time", 0.0, {}), "foot_clearance": ("feet_clearance", -2.0, {}),
                  "foot_swing_height": ("feet_swing_height", -0.25, {}), "foot_slip": ("feet_slip", -0.1, {}), "soft_landing": ("soft_landing", -1e-5, {})}
# The tolerance of a formula against Kern's term: Kern computes in single precision. Its absolute part:
# the difference of two single-precision numbers near 1 (a potential's step, cos(tilt)) is off by up to
# about 1e-7, which weight 5 x dt 0.02 makes 1e-8.
FORMEL_TOLERANZ = {"relativ": 1e-3, "vom_groessten": 1e-6, "absolut": 2e-8}
PROBE = (1.05, 0.95)  # the sensitivity: each number changed by these factors in turn (noticed by either)
RUNS = 10             # the runs at each stage, each its own seed (its own starts, commands, shoves)
RUNS_LAST = 120       # ... at the last, where every weight is final and stays (a hard landing on the trunk: about one run in
                      # ten; a duck that gets up between 95 and 105 % of recovery_success' height: three in 120, measured)
# Numbers no run can notice, and why: they are checked by reading them, not by a run.
INERT = {
    "com_upward_velocity: max_height": "the term pays only while fallen (tilt beyond 40 degrees), and a fallen trunk is far under 0.125 m",
    "pose: walking_threshold": "the velocity recipe's: a commanded speed is exactly 0 (standing) or drawn, and a draw lands within 5 % of 0.01 "
                               "about once in a million",
}


# ---------------------------------------------------------------- the recipe, read from Pollen's files

class Stub:
    """Stands for anything of mjlab the files name: called, it keeps its keywords; asked for an
    attribute, it gives the attribute's name (microduck_mdp.upright_progress -> "upright_progress")."""

    def __call__(self, *args, **kwargs):
        return types.SimpleNamespace(args=args, **kwargs)

    def __getattr__(self, name):
        return name


class Names(dict):
    def __missing__(self, key):
        return Stub()


class Params(dict):
    """A term's parameters: one this check does not know (an asset's config, say) is a Stub."""
    def __missing__(self, key):
        return Stub()


def read_recipe(repo):
    """The velstand recipe: {"rewards": {name: {"func", "weight", "params"}}, "curricula": {name:
    {"func", "params"}}, "commands": {name: {...}}, "constants": the velstand file's}."""
    rewards = {name: {"func": f, "weight": w, "params": Params(p)} for name, (f, w, p) in MJLAB_VELOCITY.items()}
    curricula, commands = {}, {}

    def reader(path):
        tree = ast.parse(open(path).read(), path)
        names = Names(math=math, range=range, list=list, dict=dict, tuple=tuple, len=len, zip=zip, max=max, min=min, sorted=sorted)

        def value(node):
            return eval(compile(ast.Expression(node), path, "eval"), {"__builtins__": {}}, names)

        def key(node, of):
            """node is cfg.<of>[<key>]: the key."""
            if (isinstance(node, ast.Subscript) and isinstance(node.value, ast.Attribute) and node.value.attr == of
                    and isinstance(node.value.value, ast.Name) and node.value.value.id == "cfg"):
                return value(node.slice)
            return None

        def term_of(name):
            return rewards.setdefault(name, {"func": None, "weight": 0.0, "params": Params()})

        def run(body):
            for node in body:
                try:
                    if step(node):
                        return True
                except Exception:
                    pass   # (a statement of mjlab's objects alone: what this check reads does not come from it)
            return False

        def step(node):
            if True:
                if isinstance(node, ast.Assign) and len(node.targets) == 1:
                    target = node.targets[0]
                    if isinstance(target, ast.Name) and key(node.value, "rewards") is not None:
                        # (pose = cfg.rewards["pose"]: the term as it stands)
                        t = term_of(key(node.value, "rewards"))
                        names[target.id] = types.SimpleNamespace(func=t["func"], weight=t["weight"], params=t["params"])
                    elif isinstance(target, ast.Name) and target.id == "cfg":
                        pass   # (cfg = make_microduck_velocity_env_cfg(...): the cfg read so far)
                    elif isinstance(target, ast.Name) or (isinstance(target, ast.Tuple) and all(isinstance(e, ast.Name) for e in target.elts)):
                        try:
                            if isinstance(target, ast.Name):
                                names[target.id] = value(node.value)
                            else:
                                names.update(zip((e.id for e in target.elts), value(node.value), strict=True))
                        except Exception:
                            pass
                    elif key(target, "rewards") is not None:
                        name = key(target, "rewards")
                        term = value(node.value)
                        rewards[name] = {"func": term.func, "weight": term.weight, "params": Params(getattr(term, "params", {}))}
                    elif isinstance(target, ast.Attribute) and target.attr == "weight" and key(target.value, "rewards") is not None:
                        term_of(key(target.value, "rewards"))["weight"] = value(node.value)
                    elif (isinstance(target, ast.Subscript) and isinstance(target.value, ast.Attribute) and target.value.attr == "params"
                          and key(target.value.value, "rewards") is not None):
                        try:
                            term_of(key(target.value.value, "rewards"))["params"][value(target.slice)] = value(node.value)
                        except Exception:
                            pass
                    elif key(target, "curriculum") is not None:
                        term = value(node.value)
                        curricula[key(target, "curriculum")] = {"func": term.func, "params": dict(term.params)}
                    elif key(target, "commands") is not None:
                        term = value(node.value)
                        commands[key(target, "commands")] = {k: v for k, v in vars(term).items() if k != "args"}
                elif isinstance(node, ast.Delete):
                    for target in node.targets:
                        if key(target, "rewards") is not None:
                            rewards.pop(key(target, "rewards"), None)
                        elif key(target, "curriculum") is not None:
                            curricula.pop(key(target, "curriculum"), None)
                elif isinstance(node, ast.Expr) and isinstance(node.value, ast.Call) and isinstance(node.value.func, ast.Attribute):
                    f = node.value.func
                    if f.attr == "pop" and isinstance(f.value, ast.Attribute) and f.value.attr in ("rewards", "curriculum"):
                        (rewards if f.value.attr == "rewards" else curricula).pop(value(node.value.args[0]), None)
                    elif f.attr == "update" and isinstance(f.value, ast.Attribute) and f.value.attr == "params" and key(f.value.value, "rewards") is not None:
                        term_of(key(f.value.value, "rewards"))["params"].update(value(node.value.args[0]))
                elif isinstance(node, ast.Expr) and isinstance(node.value, ast.Call) and isinstance(node.value.func, ast.Name) and node.value.func.id in functions:
                    run(functions[node.value.func.id].body)   # (a helper of the file: _add_body_control, _collapse_curricula_to_final)
                elif isinstance(node, ast.For) and isinstance(node.target, (ast.Name, ast.Tuple)):
                    for item in value(node.iter):
                        if isinstance(node.target, ast.Name):
                            names[node.target.id] = item
                        else:
                            names.update(zip((e.id for e in node.target.elts), item, strict=True))
                        run(node.body)
                elif isinstance(node, ast.If):
                    try:
                        test = value(node.test)
                        test = True if isinstance(test, (Stub, types.SimpleNamespace)) else bool(test)
                    except Exception:
                        test = True
                    if run(node.body if test else node.orelse):
                        return True
                elif isinstance(node, ast.Return):
                    return True
            return False

        class Terms(dict):   # cfg.rewards as an expression reads it (cfg.rewards["x"].params["y"])
            def __missing__(self, name):
                t = term_of(name)
                return types.SimpleNamespace(func=t["func"], weight=t["weight"], params=t["params"])

            def __getitem__(self, name):
                return self.__missing__(name)

            def __contains__(self, name):
                return name in rewards

        functions = {n.name: n for n in tree.body if isinstance(n, ast.FunctionDef)}
        run([n for n in tree.body if isinstance(n, ast.Assign)])
        names["cfg"] = types.SimpleNamespace(rewards=Terms(), curriculum=curricula, commands=Names(), events=Names(), terminations=Names(),
                                             scene=Stub(), sim=Stub())
        # The file's own small functions of numbers (_body_ranges) as they are; those of a cfg or an env
        # are run statement by statement (run) or are mjlab's.
        for f in functions.values():
            if not {a.arg for a in f.args.args} & {"cfg", "env", "spec", "env_ids"}:
                plain = dict(names)
                try:
                    exec(compile(ast.Module(body=[f], type_ignores=[]), path, "exec"), plain)
                    names[f.name] = plain[f.name]
                except NameError:
                    pass   # (a function whose signature names mjlab's types: not one of numbers)
        names.update(play=False, rough=False)
        return names, functions, run

    # The velocity recipe (its make_ function), then the warm start's collapse of its curricula.
    _, vfunctions, vrun = reader(os.path.join(repo, VELOCITY))
    vrun(vfunctions["make_microduck_velocity_env_cfg"].body)
    constants, functions, run = reader(os.path.join(repo, VELSTAND))
    assert constants["WARM_START"] is True, "the velstand file trains from scratch: this check follows its warm start"
    for c in curricula.values():
        for k, v in list(c["params"].items()):
            if isinstance(v, list) and v and all(isinstance(s, dict) and "step" in s for s in v):
                final = {**v[-1], "step": 0}
                c["params"][k] = [final]
                if k == "weight_stages" and c["params"].get("reward_name") in rewards:
                    rewards[c["params"]["reward_name"]]["weight"] = final["weight"]
    # The velstand layer (its make_ function; it calls _collapse_curricula_to_final, done above, and
    # _add_body_control, which the reader runs).
    body = [n for n in functions["make_microduck_velstand_env_cfg"].body
            if not (isinstance(n, ast.If) and any(isinstance(s, ast.Expr) and isinstance(s.value, ast.Call) and getattr(s.value.func, "id", "") == "_collapse_curricula_to_final" for s in n.body))]
    run(body)
    return {"rewards": rewards, "curricula": curricula, "commands": commands, "constants": constants}


def counter_at(iteration):
    """mjlab's common_step_counter in the first env step of a PPO iteration."""
    return iteration * STEPS_PER_ENV + 1


def weights_at(recipe, iteration):
    """Every reward's weight at `iteration` (reward_weight: the latest stage with counter > step)."""
    weights = {name: term["weight"] for name, term in recipe["rewards"].items()}
    for c in recipe["curricula"].values():
        if c["func"] == "reward_weight":
            for stage in c["params"]["weight_stages"]:
                if counter_at(iteration) > stage["step"]:
                    weights[c["params"]["reward_name"]] = stage["weight"]
    return weights


def ranges_at(recipe, command, iteration):
    """A pose command's ranges at `iteration` (pose_command_range_curriculum: >=)."""
    stages = next(c["params"]["range_stages"] for c in recipe["curricula"].values()
                  if c["func"] == "pose_command_range_curriculum" and c["params"]["command_name"] == command)
    current = stages[0]["ranges"]
    for stage in stages:
        if counter_at(iteration) >= stage["step"]:
            current = stage["ranges"]
    return current


def stages_of_layer(recipe):
    """The iterations at which a curriculum of the velstand layer changes something, and 0."""
    steps = {0}
    for c in recipe["curricula"].values():
        for v in c["params"].values():
            if isinstance(v, list) and len(v) > 1 and all(isinstance(s, dict) and "step" in s for s in v):
                steps.update(s["step"] // STEPS_PER_ENV for s in v)
    return sorted(steps)


# ---------------------------------------------------------------- Pollen's formulas

def smoothstep(t):
    t = min(max(t, 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def rotate_inverse(q, v):
    """v in the frame of the rotation q (w, x, y, z)."""
    w, x, y, z = q
    r = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)],
                  [2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)],
                  [2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)]])
    return r.T @ np.asarray(v, dtype=float)


def std_of(table, joints):
    """mjlab's resolve_matching_names_values: each joint's value by the first pattern it matches."""
    import re
    out = []
    for j in joints:
        out.append(next(v for k, v in table.items() if re.fullmatch(k, j)))
    return np.array(out)


class Terms:
    """Pollen's terms of the velstand layer, and of the velocity recipe's the ones it changes, as mdp.py
    and mjlab compute them, on Kern's states one tick after another (their state across ticks as theirs)."""

    def __init__(self, recipe, iteration, only=None):
        self.r = recipe["rewards"]
        self.w = weights_at(recipe, iteration)
        self.only = only
        self.prev = None

    def params(self, name):
        return self.r[name]["params"]

    def tick(self, s, fresh):
        out = {}
        p = self.prev or {}
        q, z = s["q"], s["z"]
        cos_tilt = 1.0 - 2.0 * (q[1] ** 2 + q[2] ** 2)
        tilt = math.degrees(math.acos(min(max(cos_tilt, -1.0), 1.0)))
        cmd = s["obs"][48:61]
        twist, head, body = cmd[0:3], cmd[3:7], cmd[7:13]

        def fallen(gate_z, gate_tilt):   # _fallen_mask
            return z < gate_z or cos_tilt < math.cos(math.radians(gate_tilt))

        def add(name, value):
            out[name] = self.w[name] * value * DT

        g = rotate_inverse(q, [0.0, 0.0, -1.0])
        spin_b = rotate_inverse(q, s["w"])
        # upright_body_cmd_relative
        k = self.params("upright")
        target = np.array([math.sin(body[4]), -math.sin(body[3]) * math.cos(body[4])])
        add("upright", math.exp(-float(np.sum((g[:2] - target) ** 2)) / k["std"] ** 2))
        # variable_posture_body_relaxed (the legs)
        k = self.params("pose")
        speed = math.hypot(twist[0], twist[1]) + abs(twist[2])
        standing = speed < k["walking_threshold"]
        legs = [JOINTS[i] for i in LEGS]
        active = standing and max(abs(body[i]) for i in k.get("body_active_axes", (2, 3, 4))) > 0
        std = std_of(k["std_body"], legs) if active else std_of(k["std_standing"], legs) if standing else std_of(k["std_walking"], legs)
        err = np.array([s["gelenk"][i] for i in LEGS])
        add("pose", math.exp(-float(np.mean(err ** 2 / std ** 2))))
        # action_rate_l2_fallen_scaled
        k = self.params("action_rate_l2")
        rate = float(np.sum((np.array(s["aktion"]) - np.array(p.get("aktion", [0.0] * 14))) ** 2))
        add("action_rate_l2", rate * (k["fallen_scale"] if fallen(0.0, k["gate_tilt_above_deg"]) else 1.0))
        # head_pose_bias_penalty with the upright gate (tau 1 s)
        k = self.params("head_pose_bias")
        gate = smoothstep((z - k["gate_height_low"]) / max(k["gate_height_high"] - k["gate_height_low"], 1e-6))
        gate *= smoothstep((k["gate_tilt_zero_deg"] - tilt) / max(k["gate_tilt_zero_deg"] - k["gate_tilt_full_deg"], 1e-6))
        ema = np.zeros(4) if fresh else p["ema"]
        alpha = min(1.0, DT / max(k["tau_s"], 1e-6))
        ema = (1 - alpha) * ema + alpha * (np.array([s["gelenk"][i] for i in NECK]) - np.array(head)) * gate
        add("head_pose_bias", -float(np.mean(np.abs(ema))) * gate)
        # track_yaw_rate_fine
        k = self.params("track_yaw_fine")
        add("track_yaw_fine", math.exp(-(twist[2] - spin_b[2]) ** 2 / k["std"] ** 2))
        # body_pose_tracking_locomotion (x, y, yaw weigh 0 here) with the standing gate: the twist of a
        # standing env is exactly zero (no other draw gives it)
        k = self.params("body_pose_tracking")
        w, x, y, zq = q
        roll = math.atan2(2 * (w * x + y * zq), 1 - 2 * (x * x + y * y))
        pitch = math.asin(min(max(2 * (w * y - zq * x), -1.0), 1.0))
        ax = k["axis_weights"]
        assert ax[0] == ax[1] == ax[5] == 0, "x, y and yaw are tracked: Kern does not port those"
        terms = [math.exp(-((z - (k["nominal_height"] + body[2])) / k["z_std"]) ** 2), math.exp(-((roll - body[3]) / k["angle_std"]) ** 2),
                 math.exp(-((pitch - body[4]) / k["angle_std"]) ** 2)]
        value = (ax[2] * terms[0] + ax[3] * terms[1] + ax[4] * terms[2]) / sum(ax)
        add("body_pose_tracking", value * (1.0 if all(c == 0 for c in twist) else 0.0))
        # upright_progress, height_progress
        up = cos_tilt
        height = min(z, self.params("height_progress")["ceiling"])
        add("upright_progress", 0.0 if fresh else up - p["up"])
        add("height_progress", 0.0 if fresh else height - p["height"])
        # com_upward_velocity
        k = self.params("com_upward_velocity")
        vz = s["v"][2]
        add("com_upward_velocity", max(vz, 0.0) * (z < k["max_height"]) * fallen(k["gate_z_below"], k["gate_tilt_above_deg"]))
        # joint_torque_rate_l2_fallen_scaled (the first call of all gives 0)
        k = self.params("joint_torque_rate_l2")
        torque = np.array(s["moment"])
        rate = 0.0 if "moment" not in p else float(np.sum((torque - p["moment"]) ** 2))
        add("joint_torque_rate_l2", rate * (k["fallen_scale"] if fallen(0.0, k["gate_tilt_above_deg"]) else 1.0))
        # body_impact_cost on the three sensors (netforce on the terrain)
        for name, where in (("servo_impact", "gehaeuse"), ("head_impact", "kopf"), ("trunk_impact", "rumpf")):
            add(name, max(float(np.linalg.norm(s["boden"][where])) - self.params(name)["threshold"], 0.0))
        # servo_acc_spike_penalty, servo_stall_penalty
        speed_j = np.array(s["tempo"])
        acc = np.zeros(14) if fresh or "tempo" not in p else (speed_j - p["tempo"]) / DT
        add("servo_acc_spike", float(np.sum(np.maximum(np.abs(acc) - self.params("servo_acc_spike")["acc_thresh"], 0.0))))
        k = self.params("servo_stall")
        add("servo_stall", float(np.sum((np.abs(torque) > k["torque_thresh"]) & (np.abs(speed_j) < k["vel_thresh"]))))
        # trunk_vertical_accel_penalty (gentle_rise)
        a = 0.0 if fresh or "vz" not in p else (vz - p["vz"]) / DT
        add("gentle_rise", -abs(a))
        # fallen_state_penalty with hysteresis
        k = self.params("fallen_tax")
        down = fallen(0.0, k["gate_tilt_above_deg"])
        is_up = cos_tilt > math.cos(math.radians(k["release_tilt_below_deg"])) and z > k["release_z_above"]
        armed = (False if fresh else p.get("armed", False)) or down
        armed = armed and not is_up
        add("fallen_tax", float(armed))
        # recovery_success
        k = self.params("recovery_success")
        fallen_s = 0.0 if fresh else p.get("fallen_s", 0.0)
        ready = False if fresh else p.get("ready", False)
        fallen_s = fallen_s + DT if cos_tilt < math.cos(math.radians(k["fallen_tilt_deg"])) else 0.0
        ready = ready or fallen_s >= k["min_fallen_s"]
        success = ready and cos_tilt > math.cos(math.radians(k["up_tilt_deg"])) and z > k["up_z"]
        if success:
            ready = False
        add("recovery_success", float(success))
        self.prev = {"aktion": s["aktion"], "ema": ema, "up": up, "height": height, "moment": torque, "tempo": speed_j, "vz": vz,
                     "armed": armed, "fallen_s": fallen_s, "ready": ready}
        # air_time is nothing while fallen (feet_air_time_upright): the check reads only that
        out["air_time_gate"] = 0.0 if fallen(0.0, self.params("air_time")["gate_tilt_above_deg"]) else None
        return {n: v for n, v in out.items() if self.only is None or n == self.only or n == "air_time_gate"}


CHECKED = ["upright", "pose", "action_rate_l2", "head_pose_bias", "track_yaw_fine", "body_pose_tracking", "upright_progress", "height_progress",
           "com_upward_velocity", "joint_torque_rate_l2", "servo_impact", "head_impact", "trunk_impact", "servo_acc_spike", "servo_stall",
           "gentle_rise", "fallen_tax", "recovery_success"]


# ---------------------------------------------------------------- Kern's runs and the checks

def kern_run(lehrer, onnx, iteration, seed, folder):
    path = os.path.join(folder, f"kern_{iteration}_{seed}.json")
    subprocess.run([lehrer, "--trace", onnx, "--task", "velstand", "--randomized", "--runde", str(iteration), "--seed", str(seed), "--zustand", path],
                   check=True, capture_output=True, text=True)
    run = json.load(open(path))
    for t in run["ticks"]:
        t["z"] = t["p"][2]
    return run


def check_formulas(recipe, kern, iteration, label, only=None):
    """Pollen's formulas on Kern's states against Kern's terms, tick by tick: the failures."""
    terms = Terms(recipe, iteration, only)
    pollen = [terms.tick(t, n == 0) for n, t in enumerate(kern["ticks"])]
    failed = []
    for name in ([only] if only else CHECKED):
        pairs = [(p[name], t["anteile"][name]) for p, t in zip(pollen, kern["ticks"])]
        floor = FORMEL_TOLERANZ["vom_groessten"] * max(max(abs(a), abs(b)) for a, b in pairs)
        for n, (a, b) in enumerate(pairs):
            if abs(a - b) > FORMEL_TOLERANZ["relativ"] * max(abs(a), abs(b)) + floor + FORMEL_TOLERANZ["absolut"]:
                failed.append(f"{label}/{name}: tick {n + 1}: Pollen's formula {a:+.6g}, Kern {b:+.6g}")
                break
    if only is None:
        for n, (p, t) in enumerate(zip(pollen, kern["ticks"])):
            if p["air_time_gate"] is not None and t["anteile"]["air_time"] != 0:
                failed.append(f"{label}/air_time: tick {n + 1}: fallen, and Kern gives {t['anteile']['air_time']:+.6g}")
                break
    return failed


def check_commands(recipe, kern, iteration, label):
    """The body command: zero while the twist is not a standing env's, within the stage's ranges."""
    failed = []
    ranges = ranges_at(recipe, "body_pose", iteration)
    for n, t in enumerate(kern["ticks"]):
        twist, body = t["obs"][48:51], t["obs"][55:61]
        if any(c != 0 for c in twist) and any(c != 0 for c in body):
            failed.append(f"{label}: tick {n + 1}: a body command {body} while walking (twist {twist})")
            break
        for v, (lo, hi) in zip(body, ranges):
            if not lo - 1e-6 <= v <= hi + 1e-6:
                failed.append(f"{label}: tick {n + 1}: body command {v:+.4f} outside the recipe's ({lo:+.4f}, {hi:+.4f})")
                break
    return failed


def layer_numbers(recipe):
    """Every number of the layer a checked reward depends on: (what, the term, where it is kept, its key)."""
    staged = {c["params"]["reward_name"] for c in recipe["curricula"].values() if c["func"] == "reward_weight"}
    out = []
    for name in CHECKED:
        term = recipe["rewards"][name]
        if name not in staged:
            out.append((f"{name}: weight", name, term, "weight"))
        for key, v in term["params"].items():
            if isinstance(v, float) and v != 0:
                out.append((f"{name}: {key}", name, term["params"], key))
            elif isinstance(v, dict):
                out += [(f"{name}: {key} {k}", name, v, k) for k, x in v.items() if isinstance(x, float) and x != 0]
    for c in recipe["curricula"].values():
        if c["func"] == "reward_weight" and c["params"]["reward_name"] in CHECKED:
            name = c["params"]["reward_name"]
            out += [(f"{name}: weight from iteration {s['step'] // STEPS_PER_ENV}", name, s, "weight") for s in c["params"]["weight_stages"] if s["weight"] != 0]
    return out


# Kern's runs, and the numbers changed one at a time, do not depend on each other: they go over the machine's cores (one
# after the other they took the CI job past its 30 minutes on a slow runner). What is run and checked, and what is said of
# it in which order, does not depend on how many there are. The processes are forks: each has the recipe and the runs as they
# are, and what it changes of the recipe is its own.
SHARED = {}


def one_run(job):
    it, seed = job
    recipe = SHARED["recipe"]
    kern = kern_run(SHARED["lehrer"], SHARED["onnx"], it, seed, SHARED["folder"])
    label = f"iteration {it}, seed {seed}"
    mine = set(kern["ticks"][0]["anteile"])
    if not set(CHECKED + ["air_time"]) <= mine:
        return None, [f"{label}: Kern has no {sorted(set(CHECKED) - mine)}"], None
    failed = check_formulas(recipe, kern, it, label) + check_commands(recipe, kern, it, label)
    tilts = [math.degrees(math.acos(min(max(1 - 2 * (t["q"][1] ** 2 + t["q"][2] ** 2), -1), 1))) for t in kern["ticks"]]
    return kern, failed, (f"  {label}: {len(kern['ticks'])} ticks, the most tilted {max(tilts):.0f} deg, "
                          f"ticks fallen (beyond 40 deg) {sum(x > 40 for x in tilts)}")


def noticed(index):
    """The number `index` of the layer changed by either factor of PROBE: whether a run's check fails."""
    recipe, runs = SHARED["recipe"], SHARED["runs"]
    _, name, holder, key = layer_numbers(recipe)[index]
    true = holder[key]
    try:
        for factor in PROBE:
            holder[key] = true * factor
            if any(check_formulas(recipe, kern, it, "", only=name) for kern, it in runs):
                return True
        return False
    finally:
        holder[key] = true


def main():
    args = sys.argv[1:]
    folder = None
    if "--ordner" in args:
        i = args.index("--ordner")
        folder = args[i + 1]
        del args[i:i + 2]
    if len(args) != 3:
        sys.exit(__doc__)
    repo, onnx, lehrer = (os.path.abspath(a) for a in args)
    folder = folder or tempfile.mkdtemp(prefix="velstand_soll_")
    os.makedirs(folder, exist_ok=True)
    recipe = read_recipe(repo)
    missing = [n for n in CHECKED if n not in recipe["rewards"]]
    if missing:
        sys.exit(f"the recipe as read has no {missing}")
    iterations = stages_of_layer(recipe)
    print(f"the velstand layer's curricula change something at iterations {iterations}")
    failed, runs = [], []
    jobs = [(it, seed) for it in iterations for seed in range(1 + it * 10, 1 + it * 10 + (RUNS_LAST if it == iterations[-1] else RUNS))]
    SHARED.update(recipe=recipe, lehrer=lehrer, onnx=onnx, folder=folder)
    cores, forks = os.cpu_count() or 1, multiprocessing.get_context("fork")
    with forks.Pool(cores) as pool:
        for (it, _), (kern, wrong, said) in zip(jobs, pool.imap(one_run, jobs)):
            failed += wrong
            if kern:
                print(said)
                runs.append((kern, it))
    print("\nFORMELN: Pollen's formulas on Kern's states, tick by tick (allowed: "
          f"{FORMEL_TOLERANZ['relativ']:g} of the term + {FORMEL_TOLERANZ['vom_groessten']:g} of its largest value in the run)")
    for f in failed[:40]:
        print("  FAIL " + f)
    if not failed:
        print(f"  all {len(CHECKED)} terms and air_time's gate as Pollen's formulas give them, in every tick of {len(runs)} runs")
    unnoticed, inert = [], []
    numbers = [what for what, *_ in layer_numbers(recipe)]
    SHARED["runs"] = runs
    with forks.Pool(cores) as pool:   # (forked now: with the runs)
        for what, seen in zip(numbers, pool.imap(noticed, range(len(numbers)))):
            if not seen:
                (inert if what in INERT else unnoticed).append(what)
    print(f"\nsensitivity: each number of the layer changed by +-5 % in turn; {len(numbers)} numbers, "
          f"unnoticed: {', '.join(unnoticed) if unnoticed else 'none'}")
    for what in inert:
        print(f"  (not noticeable, read only: {what} - {INERT[what]})")
    if failed or unnoticed:
        sys.exit(1)


if __name__ == "__main__":
    main()
