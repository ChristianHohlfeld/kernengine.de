#!/usr/bin/env python3
"""The stand-up recipe's rewards in Pollen's own simulator, term for term, beside Kern's.

    python3 -I tools/referenz/aufstehen_soll.py MICRODUCK_RL ALPHA_STAND_ONNX KERN_LEHRER [--ordner DIR]

Kern's standup task (kern/src/lehrer/standup.cpp) is a port of Pollen's
make_microduck_standup_env_cfg (microduck_rl, tasks/microduck_standup_env_cfg.py, on mjlab 1.3.0).
This checks the port's rewards in three steps, each on its own ground:

1. The recipe is read from Pollen's file itself (read_recipe: every reward term's function, weight
   and parameters, every curriculum's stages), not from a copy. The four terms the recipe keeps from
   mjlab's velocity task, mjlab's reward formulas and Pollen's (tasks/mdp.py) are written out here in
   numpy (class Terms), each under the name of the function it is.

2. The formulas, weights, gates and curricula (FORMELN): Kern runs alpha_stand from a held start
   (`kern_lehrer --trace ONNX --task standup --start S [--befehle] --runde N --zustand F`) and writes
   every tick's state as its task reads it, and every term. Pollen's formulas on those very states must
   give Kern's terms, tick by tick, to rounding: no simulator is between the two. Done at every
   iteration at which a curriculum changes a weight, with the plain stand and with the recipe's own
   head and body commands as Kern draws them (which must lie in the recipe's ranges of that stage).
   What these runs prove is then measured: each number of the recipe a reward depends on (a weight,
   a staged weight, a std, a gate) is changed by 5 % in turn, and the check must notice; the numbers it
   does not notice are printed - the runs never came where they matter, and they are not checked.

3. The two simulators (LAEUFE), at the recipe's final stage (iteration 4000 on): Pollen's alpha_stand
   gets up in Pollen's simulator (pollen_soll.run: MuJoCo, BAM, the policy loop of infer_policy.py)
   from the state Kern started in - checked to be the state set_random_ground_state gives for that
   start, drawn nowhere: yaw 0, no tilt, no joint noise, the roll of a face-up start 0 or 90 degrees
   (the side) - under the commands Kern's run had, tick by tick. Every term is computed from MuJoCo's
   own quantities as mjlab reads them (derived quantities one physics step old, joint angles current:
   ManagerBasedRlEnv.step). Each term's sum over the episode (6 s) is printed for both and the run fails
   when they part by more than the tolerance: two simulations of one robot getting up are close, not
   equal. The robot is the one the recipe trains on (scene.xml: robot_groundcontact.xml - mjlab's
   FULL_COLLISION changes nothing of it but the soles' priority, which decides nothing against a floor
   of the same friction and softness). Beside it, to read and not judged: Pollen's model in which
   every part collides (scene_allcollisions.xml). Kern's duck lies on the floor with that model's
   parts (the servo housings too) but touches itself as the recipe's does: its trunk, head and beak
   never touch their own robot (kern/docs/walker.md) - where the two models part, in self_collisions,
   Kern is with the recipe's. Also printed, to read: the sums over the first second alone (the rise,
   where the simulations part most - the rest of the episode is standing), and in the plain stand when
   each robot is up for good (evaluate_standup's measure). A run in which one of them is not up at the
   end fails.

docs/referenzvergleich.md, "Die Belohnungen des Aufstehrezepts", has the measured numbers and what
this does not cover.
"""
import ast
import contextlib
import importlib.util
import io
import json
import math
import os
import subprocess
import sys
import tempfile
import types

import numpy as np
import mujoco

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("pollen_soll", os.path.join(here, "pollen_soll.py"))
soll = importlib.util.module_from_spec(spec)
spec.loader.exec_module(soll)

RECIPE = "src/mjlab_microduck/tasks/microduck_standup_env_cfg.py"
DT = 0.02             # the control step (decimation 4 x 0.005 s); mjlab's reward is weight x term x dt
STEPS_PER_ENV = 24    # num_steps_per_env: the curricula count env steps
NECK = [5, 6, 7, 8]   # _NECK_JOINT_PATTERNS: neck_pitch, head_pitch, head_yaw, head_roll
# What mjlab 1.3.0's velocity task brings (tasks/velocity/velocity_env_cfg.py, rewards): name, function,
# weight. The recipe deletes or re-weights them by name.
MJLAB_VELOCITY = {"track_linear_velocity": ("track_linear_velocity", 2.0), "track_angular_velocity": ("track_angular_velocity", 2.0),
                  "upright": ("upright", 1.0), "pose": ("variable_posture", 1.0), "body_ang_vel": ("body_angular_velocity_penalty", 0.0),
                  "angular_momentum": ("angular_momentum_penalty", 0.0), "dof_pos_limits": ("joint_pos_limits", -1.0),
                  "action_rate_l2": ("action_rate_l2", -0.1), "air_time": ("feet_air_time", 0.0), "foot_clearance": ("feet_clearance", -2.0),
                  "foot_swing_height": ("feet_swing_height", -0.25), "foot_slip": ("feet_slip", -0.1), "soft_landing": ("soft_landing", -1e-5)}
SOFT_LIMIT_FACTOR = 0.9   # MICRODUCK_STANDUP_ROBOT_CFG: soft_joint_pos_limit_factor
STARTS = ("front", "back", "sitting", "standing", "side")   # kern::lehrer::standup_start_name
FINAL = 4000              # the iteration from which no curriculum of the recipe changes any more
# The two simulators: how far a term's sum over the episode may part - a fraction of the larger sum, or
# an absolute amount for terms that stay near zero (belohnung_soll.py's, for the same reason).
TOLERANZ = {"relativ": 0.15, "absolut": 0.5}
# The formulas on Kern's own states: Kern reckons in 32-bit numbers and the state is written with nine
# digits, so a term agrees to rounding (measured: at most 1.1e-4 of the term, where it passes zero). Allowed
# is a fraction of the term, and - for the ticks in which it is next to nothing - a fraction of the
# largest value it has in the run. A wrong weight, std, gate or sign is far outside this.
FORMEL_TOLERANZ = {"relativ": 1e-3, "vom_groessten": 1e-6}
PROBE = 1.05   # the sensitivity check: each number of the recipe times this
# The numbers these runs are known not to reach: alpha_stand's trunk is never above the height at which
# com_upward_velocity ends (0.125 m) while it rises. (Kern has it as the recipe: read, not run.)
NICHT_ERREICHT = ("com_upward_velocity: max_height",)
# Pollen's scenes: the recipe's robot (judged) and the one in which every part collides (to read).
SCENES = (("scene.xml", "Rezept"), ("scene_allcollisions.xml", "alle Teile"))
RISE = 1.0                # s: the part of the episode in which alpha_stand gets up, summed beside the whole
UP_HEIGHT, UP_TILT = 0.10, 15.0   # kern::lehrer::kUpHeight, kUpTilt (env.h): up is at least this high, at most this tilted, for good
# Kern lays the trunk out through Euler angles; lying on its front or back (pitch +-90 degrees, their
# singular attitude) it comes back 0.02 degrees off (measured: 1.7e-4 in the quaternion).
START_TOLERANZ = 1e-3


class Stub:
    """Stands for anything of mjlab the recipe's file names: called, it keeps its keywords; asked for
    an attribute, it gives the attribute's name (microduck_mdp.pose_l1_penalty -> "pose_l1_penalty")."""

    def __call__(self, *args, **kwargs):
        return types.SimpleNamespace(args=args, **kwargs)

    def __getattr__(self, name):
        return name


class Names(dict):
    def __missing__(self, key):
        return Stub()


def read_recipe(repo):
    """Pollen's stand-up recipe from its own file: {"rewards": {name: {"func", "weight", "params"}},
    "curricula": {name: {"func", "params"}}, "events": {name: {"func", "params"}}}. The statements of
    make_microduck_standup_env_cfg that set, re-weight or delete a reward or set a curriculum or an
    event are evaluated in the file's order with the file's own constants; everything of mjlab is a Stub."""
    path = os.path.join(repo, RECIPE)
    tree = ast.parse(open(path).read(), path)
    names = Names(math=math, deepcopy=lambda x: x, range=range, list=list, dict=dict, tuple=tuple, len=len)
    rewards = {name: {"func": func, "weight": weight, "params": {}} for name, (func, weight) in MJLAB_VELOCITY.items()}
    curricula, events = {}, {}

    def value(node):
        return eval(compile(ast.Expression(node), path, "eval"), {"__builtins__": {}}, names)

    def key(node, of):
        """node is cfg.<of>[<key>]: the key."""
        if (isinstance(node, ast.Subscript) and isinstance(node.value, ast.Attribute) and node.value.attr == of
                and isinstance(node.value.value, ast.Name) and node.value.value.id == "cfg"):
            return value(node.slice)
        return None

    def run(body):
        for node in body:
            if isinstance(node, ast.Assign) and len(node.targets) == 1:
                target = node.targets[0]
                if isinstance(target, ast.Name) or (isinstance(target, ast.Tuple) and all(isinstance(e, ast.Name) for e in target.elts)):
                    # (a name of the file's own; what cannot be reckoned without mjlab stays a Stub)
                    try:
                        if isinstance(target, ast.Name):
                            names[target.id] = value(node.value)
                        else:
                            names.update(zip((e.id for e in target.elts), value(node.value), strict=True))
                    except Exception:
                        pass
                elif key(target, "rewards") is not None:
                    term = value(node.value)
                    rewards[key(target, "rewards")] = {"func": term.func, "weight": term.weight, "params": dict(getattr(term, "params", {}))}
                elif isinstance(target, ast.Attribute) and target.attr == "weight" and key(target.value, "rewards") is not None:
                    rewards[key(target.value, "rewards")]["weight"] = value(node.value)
                elif key(target, "curriculum") is not None:
                    term = value(node.value)
                    curricula[key(target, "curriculum")] = {"func": term.func, "params": dict(term.params)}
                elif key(target, "events") is not None:
                    term = value(node.value)
                    events[key(target, "events")] = {"func": term.func, "params": dict(getattr(term, "params", {}))}
            elif isinstance(node, ast.Delete):
                for target in node.targets:
                    if key(target, "rewards") is not None:
                        rewards.pop(key(target, "rewards"), None)
                    elif key(target, "curriculum") is not None:
                        curricula.pop(key(target, "curriculum"), None)
            elif (isinstance(node, ast.Expr) and isinstance(node.value, ast.Call) and isinstance(node.value.func, ast.Attribute)
                  and node.value.func.attr == "pop" and isinstance(node.value.func.value, ast.Attribute) and node.value.func.value.attr == "rewards"):
                rewards.pop(value(node.value.args[0]), None)
            elif isinstance(node, ast.For) and isinstance(node.target, ast.Name):
                for item in value(node.iter):
                    names[node.target.id] = item
                    run(node.body)
            elif isinstance(node, ast.If):
                # A switch of the file (ENABLE_...) decides; a test of the cfg itself ("upright" in
                # cfg.rewards) holds: what it guards is there.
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

    run([n for n in tree.body if isinstance(n, ast.Assign)])
    function = next(n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == "make_microduck_standup_env_cfg")
    names.update(play=False, rough=False)
    run(function.body)
    return {"rewards": rewards, "curricula": curricula, "events": events}


def counter_at(iteration):
    """mjlab's common_step_counter in the first env step of a PPO iteration (the curricula run at
    resets, with thousands of envs in every step)."""
    return iteration * STEPS_PER_ENV + 1


def weights_at(recipe, iteration):
    """Every reward's weight at `iteration`: the recipe's, moved by its reward_weight curricula
    (mdp.py reward_weight: the latest stage with common_step_counter > step)."""
    weights = {name: term["weight"] for name, term in recipe["rewards"].items()}
    for c in recipe["curricula"].values():
        if c["func"] != "reward_weight":
            continue
        for stage in c["params"]["weight_stages"]:
            if counter_at(iteration) > stage["step"]:
                weights[c["params"]["reward_name"]] = stage["weight"]
    return weights


def ranges_at(recipe, command, iteration):
    """A pose command's ranges at `iteration` (pose_command_range_curriculum: the latest stage with
    common_step_counter >= step)."""
    stages = next(c["params"]["range_stages"] for c in recipe["curricula"].values()
                  if c["func"] == "pose_command_range_curriculum" and c["params"]["command_name"] == command)
    current = stages[0]["ranges"]
    for stage in stages:
        if counter_at(iteration) >= stage["step"]:
            current = stage["ranges"]
    return current


def weight_stages(recipe):
    """The iterations at which a reward_weight curriculum of the recipe changes a weight, and 0."""
    steps = {0}
    for c in recipe["curricula"].values():
        if c["func"] == "reward_weight":
            steps.update(stage["step"] // STEPS_PER_ENV for stage in c["params"]["weight_stages"])
    return sorted(steps)


def smoothstep(x, low, high):
    t = min(max((x - low) / max(high - low, 1e-6), 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


class Terms:
    """The recipe's reward terms on one robot's states, tick after tick: Pollen's functions
    (microduck_rl tasks/mdp.py) and mjlab's (mjlab 1.3.0 envs/mdp/rewards.py, tasks/velocity/mdp/
    rewards.py), each a method under its own name, with the parameters the recipe gives it. A state is
    what the functions read: "z" the trunk's height (root_link_pos_w), "q" its attitude (w, x, y, z),
    "vz" its origin's vertical speed and "w" its turning in the world, "gelenk" the 14 servo joints
    relative to home, "moment" the actuators' forces, "drehimpuls" the robot's angular momentum about
    its centre of mass (the sensor root_angmom), "selbst" the self_collision sensor's found, "aktion"
    the policy's action, "kopf" and "koerper" the head and body commands, "grenzen" the joints' soft
    limits relative to home (low, high). What a function keeps between ticks (mdp.py keeps it on the
    env) is kept here; the first tick is the episode's first (episode_length_buf 1)."""

    def __init__(self, recipe, iteration, only=None):
        """`only`: just this term (the others give 0)."""
        self.rewards = recipe["rewards"] if only is None else {only: recipe["rewards"][only]}
        self.weights = weights_at(recipe, iteration)
        self.history = []                     # every tick's terms
        self.ticks = 0
        self.previous_action = np.zeros(14)   # ActionManager.reset
        self.previous_vz = None               # env._prev_trunk_vz
        self.previous_force = None            # env._prev_actuator_forces
        self.ema = None                       # env._head_bias_ema

    def tick(self, state):
        """One control tick: {name: weight x term x dt}. A term of weight 0 is not called (mjlab's
        RewardManager.compute), so what it keeps between ticks stands still."""
        self.ticks += 1
        self.state = state
        out = {}
        for name, term in self.rewards.items():
            weight = self.weights[name]
            value = getattr(self, term["func"])(**term["params"]) if weight != 0.0 else 0.0
            out[name] = weight * value * DT
        self.previous_action = np.array(state["aktion"], dtype=float)
        self.history.append(out)
        return out

    def sums(self, first=0, last=None):
        """Each term's sum over the ticks first .. last."""
        return {name: sum(tick[name] for tick in self.history[first:last]) for name in self.rewards}

    # -- what several functions read
    def tilt_sq(self):
        q = self.state["q"]
        return 2.0 * (q[1] * q[1] + q[2] * q[2])

    def upright_gate(self, height_low, height_high, tilt_full_deg, tilt_zero_deg):
        gate = smoothstep(self.state["z"], height_low, height_high)
        if tilt_full_deg is not None:
            gate *= smoothstep(tilt_zero_deg - tilt_of(self.state["q"]), 0.0, tilt_zero_deg - tilt_full_deg)
        return gate

    def pose_error(self, joint_indices, target_overrides):
        assert target_overrides is None   # the target is HOME
        return np.array(self.state["gelenk"], dtype=float)[joint_indices]

    def head_error(self, command_name):
        assert command_name == "head_pose"
        return np.array(self.state["gelenk"], dtype=float)[NECK] - np.array(self.state["kopf"], dtype=float)

    # -- microduck_rl tasks/mdp.py
    def pose_target_match(self, std, joint_indices, target_overrides):
        return float(np.mean(np.exp(-(self.pose_error(joint_indices, target_overrides) / std) ** 2)))

    def pose_l1_penalty(self, joint_indices, target_overrides):
        return -float(np.mean(np.abs(self.pose_error(joint_indices, target_overrides))))

    def head_pose_tracking(self, command_name, std):
        return float(np.mean(np.exp(-(self.head_error(command_name) / std) ** 2)))

    def head_pose_bias_penalty(self, command_name, tau_s, gate_height_low, gate_height_high, gate_tilt_full_deg, gate_tilt_zero_deg):
        gate = self.upright_gate(gate_height_low, gate_height_high, gate_tilt_full_deg, gate_tilt_zero_deg)
        err = self.head_error(command_name) * gate
        if self.ema is None or self.ticks <= 1:   # fresh: episode_length_buf <= 1
            self.ema = np.zeros(4)
        alpha = min(1.0, DT / max(tau_s, 1e-6))
        self.ema = (1.0 - alpha) * self.ema + alpha * err
        return -float(np.mean(np.abs(self.ema))) * gate

    def height_target_gaussian(self, std, target_height, asset_cfg):
        return math.exp(-((self.state["z"] - target_height) / std) ** 2)

    def height_l1_penalty(self, target_height, asset_cfg):
        return -abs(self.state["z"] - target_height)

    def com_upward_velocity(self, asset_cfg, max_height):
        return max(self.state["vz"], 0.0) if self.state["z"] < max_height else 0.0

    def trunk_vertical_accel_penalty(self, asset_cfg):
        vz = self.state["vz"]
        previous = vz if self.previous_vz is None else self.previous_vz
        a = 0.0 if self.ticks <= 1 else (vz - previous) / DT
        self.previous_vz = vz
        return -abs(a)

    def body_ang_vel_at_height(self, height_low, height_high, tilt_full_deg, tilt_zero_deg, asset_cfg):
        w = self.state["w"]
        return (w[0] * w[0] + w[1] * w[1]) * self.upright_gate(height_low, height_high, tilt_full_deg, tilt_zero_deg)

    def body_upright_linear(self, asset_cfg):
        return 1.0 - self.tilt_sq()

    def upright_gaussian_at_height(self, std, height_low, height_high, asset_cfg):
        return math.exp(-self.tilt_sq() / (std * std)) * smoothstep(self.state["z"], height_low, height_high)

    def standing_composite_score(self, target_height, height_std, upright_std, pose_std, joint_indices, target_overrides, asset_cfg):
        height = math.exp(-((self.state["z"] - target_height) / height_std) ** 2)
        upright = math.exp(-self.tilt_sq() / (upright_std * upright_std))
        pose = math.exp(-float(np.mean(self.pose_error(joint_indices, target_overrides) ** 2)) / (pose_std * pose_std))
        return height * upright * pose

    def body_pose_tracking_locomotion(self, command_name, nominal_height, z_std, angle_std, axis_weights, vel_gate_command_name):
        assert command_name == "body_pose" and vel_gate_command_name is None
        # (x, y and yaw are measured against the feet; the recipe gives them the weight 0)
        assert axis_weights[0] == axis_weights[1] == axis_weights[5] == 0.0
        qw, qx, qy, qz = self.state["q"]
        cmd = self.state["koerper"]
        roll = math.atan2(2.0 * (qw * qx + qy * qz), 1.0 - 2.0 * (qx * qx + qy * qy))
        pitch = math.asin(min(max(2.0 * (qw * qy - qz * qx), -1.0), 1.0))
        r_z = math.exp(-((self.state["z"] - (nominal_height + cmd[2])) / z_std) ** 2)
        r_r = math.exp(-((roll - cmd[3]) / angle_std) ** 2)
        r_p = math.exp(-((pitch - cmd[4]) / angle_std) ** 2)
        return (axis_weights[2] * r_z + axis_weights[3] * r_r + axis_weights[4] * r_p) / max(sum(axis_weights), 1e-6)

    def joint_torque_rate_l2(self):
        force = np.array(self.state["moment"], dtype=float)
        if self.previous_force is None:
            self.previous_force = force
            return 0.0
        rate = force - self.previous_force
        self.previous_force = force
        return float(np.sum(rate ** 2))

    # -- mjlab
    def action_rate_l2(self):
        return float(np.sum((np.array(self.state["aktion"], dtype=float) - self.previous_action) ** 2))

    def body_angular_velocity_penalty(self):
        w = self.state["w"]
        return w[0] * w[0] + w[1] * w[1]

    def angular_momentum_penalty(self):
        return float(np.sum(np.array(self.state["drehimpuls"], dtype=float) ** 2))

    def joint_pos_limits(self):
        joint = np.array(self.state["gelenk"], dtype=float)
        low, high = self.state["grenzen"]
        return float(np.sum(np.maximum(0.0, low - joint) + np.maximum(0.0, joint - high)))

    def self_collision_cost(self, sensor_name):
        return float(self.state["selbst"])   # the sensor keeps no force history: found


def tilt_of(q):
    """The trunk's tilt from upright, degrees (q: w, x, y, z)."""
    return math.degrees(math.acos(min(max(1.0 - 2.0 * (q[1] * q[1] + q[2] * q[2]), -1.0), 1.0)))


def up_after(track):
    """When the trunk is up for good (evaluate_standup's measure): seconds, or None. track: (height, tilt) per tick."""
    since = None
    for n, (z, tilt) in enumerate(track):
        if z >= UP_HEIGHT and tilt <= UP_TILT:
            since = n + 1 if since is None else since
        else:
            since = None
    return None if since is None else since * DT


def soft_limits(model, home):
    """mjlab's soft joint limits (the range's middle +- half the range x the factor) of the 14 servo
    joints in the model's order, relative to home: (low, high)."""
    servo = [j for j in range(model.njnt)
             if model.jnt_type[j] == mujoco.mjtJoint.mjJNT_HINGE and not soll.name(model, mujoco.mjtObj.mjOBJ_JOINT, j).startswith("passive_")]
    assert len(servo) == len(home)
    mid = np.array([0.5 * (model.jnt_range[j][0] + model.jnt_range[j][1]) for j in servo])
    half = np.array([0.5 * (model.jnt_range[j][1] - model.jnt_range[j][0]) * SOFT_LIMIT_FACTOR for j in servo])
    return mid - half - home, mid + half - home


def kern_run(lehrer, onnx, start, commands, iteration, folder):
    """Kern's episode: the start it held and its ticks (state, commands, terms). Each start has a seed
    of its own: another height within the start's range, other commands."""
    path = os.path.join(folder, f"kern_{start}{'_befehle' if commands else ''}_{iteration}.json")
    subprocess.run([lehrer, "--trace", onnx, "--task", "standup", "--start", start, "--runde", str(iteration), "--kontakte", "mujoco",
                    "--seed", str(1 + STARTS.index(start)), "--zustand", path] + (["--befehle"] if commands else []),
                   check=True, capture_output=True, text=True)
    return json.load(open(path))


def kern_state(tick, limits):
    obs = tick["obs"]
    return {"z": tick["p"][2], "q": tick["q"], "vz": tick["v"][2], "w": tick["w"], "gelenk": tick["gelenk"], "moment": tick["moment"],
            "drehimpuls": tick["drehimpuls"], "selbst": tick["selbst"], "aktion": tick["aktion"], "kopf": obs[51:55], "koerper": obs[55:61],
            "grenzen": limits}


def check_formulas(recipe, kern, iteration, limits, label, only=None):
    """Pollen's formulas on Kern's states against Kern's terms, tick by tick (`only`: this term alone).
    Returns the failures and how far the worst tick of each term was off, relative to what is allowed."""
    terms = Terms(recipe, iteration, only)
    names = set(recipe["rewards"])
    if set(kern["ticks"][0]["anteile"]) != names:
        mine = set(kern["ticks"][0]["anteile"])
        return [f"{label}: Kern's terms are not the recipe's: only Kern {sorted(mine - names)}, only the recipe {sorted(names - mine)}"], {}
    pollen = [terms.tick(kern_state(tick, limits)) for tick in kern["ticks"]]
    failed, worst = [], {}
    for name in terms.rewards:
        pairs = [(p[name], tick["anteile"][name]) for p, tick in zip(pollen, kern["ticks"])]
        floor = FORMEL_TOLERANZ["vom_groessten"] * max(max(abs(p), abs(k)) for p, k in pairs)
        worst[name] = 0.0
        for n, (p, k) in enumerate(pairs):
            allowed = FORMEL_TOLERANZ["relativ"] * max(abs(p), abs(k)) + floor
            if abs(p - k) > allowed and worst[name] <= 1.0:
                failed.append(f"{label}/{name}: tick {n + 1}: Pollen's formula {p:+.6g}, Kern {k:+.6g}")
            if abs(p - k) > 0:
                worst[name] = max(worst[name], abs(p - k) / allowed)
    return failed, worst


def recipe_numbers(recipe):
    """Every number of the recipe a reward depends on, as (what it is, the term, where it is kept, its
    key): the terms' parameters, their weights, and each stage of a staged weight (the weight a term
    is given before its curriculum is never used: stage 0 holds from the first step)."""
    staged = {c["params"]["reward_name"] for c in recipe["curricula"].values() if c["func"] == "reward_weight"}
    out = []
    for name, term in recipe["rewards"].items():
        if name not in staged:
            out.append((f"{name}: weight", name, term, "weight"))
        out += [(f"{name}: {key}", name, term["params"], key) for key, value in term["params"].items() if isinstance(value, float)]
    for c in recipe["curricula"].values():
        if c["func"] == "reward_weight":
            name = c["params"]["reward_name"]
            out += [(f"{name}: weight from iteration {stage['step'] // STEPS_PER_ENV}", name, stage, "weight") for stage in c["params"]["weight_stages"]]
    return [n for n in out if n[2][n[3]] != 0]


def unnoticed(recipe, runs, limits):
    """The sensitivity of the formula check: the numbers of the recipe which, changed by PROBE, no run
    notices. runs: (Kern's run, its iteration)."""
    out = []
    for what, name, holder, key in recipe_numbers(recipe):
        true = holder[key]
        holder[key] = true * PROBE
        if not any(check_formulas(recipe, kern, iteration, limits, "", only=name)[0] for kern, iteration in runs):
            out.append(what)
        holder[key] = true
    return out


def check_commands(recipe, kern, commands, iteration, label):
    """The commands of Kern's run: all zero in the plain stand; else head and body inside the recipe's
    ranges of this stage."""
    failed = []
    head, body = ranges_at(recipe, "head_pose", iteration), ranges_at(recipe, "body_pose", iteration)
    if commands and not any(c != 0 for tick in kern["ticks"] for c in tick["obs"][51:61]):
        failed.append(f"{label}: no head or body command in the whole run")
    for n, tick in enumerate(kern["ticks"]):
        cmd = tick["obs"][48:61]
        if not commands:
            if any(c != 0 for c in cmd):
                failed.append(f"{label}: tick {n + 1}: a command in the plain stand")
                break
            continue
        for value, (lo, hi), what in list(zip(cmd[3:7], head, ["head"] * 4)) + list(zip(cmd[7:13], body, ["body"] * 6)):
            if not lo - 1e-6 <= value <= hi + 1e-6:
                failed.append(f"{label}: tick {n + 1}: {what} command {value:+.4f} outside the recipe's ({lo:+.4f}, {hi:+.4f})")
        if failed:
            break
    return failed


def check_start(recipe, kern, start, home):
    """Kern's held start against set_random_ground_state (mdp.py) with nothing drawn: yaw 0, no tilt,
    no joint noise, a face-up start rolled 0 or (the side) 90 degrees. home: Kern's."""
    event = recipe["events"]["set_ground_state"]
    assert event["func"] == "set_random_ground_state"
    p = event["params"]
    s = 2.0 ** -0.5
    face_up = np.array([s, 0.0, -s, 0.0])
    theta = math.radians(90.0)
    assert abs(theta) <= p["face_up_roll_max"] + 1e-9
    ct, st = math.cos(theta * 0.5), math.sin(theta * 0.5)
    w, x, y, z = face_up
    quats = {"front": np.array([s, 0.0, s, 0.0]), "back": face_up, "sitting": np.array([1.0, 0.0, 0.0, 0.0]),
             "standing": np.array([1.0, 0.0, 0.0, 0.0]), "side": np.array([w * ct - z * st, x * ct + y * st, y * ct - x * st, w * st + z * ct])}
    heights = {"front": "prone", "back": "prone", "side": "prone", "sitting": "sitting", "standing": "standing"}
    failed = []
    q = np.array(kern["start"]["q"])
    if min(np.abs(q - quats[start]).max(), np.abs(q + quats[start]).max()) > START_TOLERANZ:
        failed.append(f"{start}: Kern starts turned {q.tolist()}, the recipe {quats[start].tolist()}")
    lo, hi = p[heights[start] + "_z_min"], p[heights[start] + "_z_max"]
    if not lo - 1e-4 <= kern["start"]["p"][2] <= hi + 1e-4:
        failed.append(f"{start}: Kern starts at {kern['start']['p'][2]:.4f} m, the recipe between {lo} and {hi}")
    joints = np.zeros(14)
    if start == "sitting":
        for index, angle in p["sitting_joint_overrides"].items():
            joints[index] = angle - home[index]
    if np.abs(np.array(kern["start"]["gelenk"]) - joints).max() > START_TOLERANZ:
        failed.append(f"{start}: Kern's joints at the start {kern['start']['gelenk']}, the recipe's {joints.tolist()}")
    return failed


def pollen_run(repo, ip, onnx, scene, kern, recipe, home):
    """Pollen's simulator from Kern's start under Kern's commands: the recipe's terms tick by tick
    (Terms), and the trunk's height and tilt. home: Kern's home pose."""
    holder = {}

    class Watch:
        def before(self, tick, policy):
            cmd = kern["ticks"][tick]["obs"][48:61]
            policy.vel_cmd = np.array(cmd[0:3], dtype=np.float32)
            policy.head_offset = np.array(cmd[3:7], dtype=np.float32)
            policy.body_cmd = np.array(cmd[7:13], dtype=np.float32)
            policy._update_command()
            holder["cmd"] = cmd

        def step(self, model, data):
            pass

        def tick(self, model, data, action, policy):
            if "terms" not in holder:
                holder["terms"] = Terms(recipe, FINAL)
                holder["trunk"] = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_BODY, "trunk_base")
                holder["floor"] = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_GEOM, "floor")
                holder["angmom"] = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_SENSOR, "root_angmom")
                assert min(holder["trunk"], holder["floor"], holder["angmom"]) >= 0
                holder["limits"] = soft_limits(model, np.array(policy.default_pose, dtype=float))
            trunk, floor = holder["trunk"], holder["floor"]
            velocity = np.zeros(6)
            mujoco.mj_objectVelocity(model, data, mujoco.mjtObj.mjOBJ_XBODY, trunk, velocity, 0)   # the world frame, at the body's origin
            adr = model.sensor_adr[holder["angmom"]]
            cmd = holder["cmd"]
            state = {"z": float(data.xpos[trunk][2]), "q": data.xquat[trunk].tolist(), "vz": float(velocity[5]), "w": velocity[:3].tolist(),
                     "gelenk": (data.qpos[policy.joint_qpos_indices] - policy.default_pose).tolist(),
                     "moment": data.actuator_force[:len(policy.default_pose)].tolist(), "drehimpuls": data.sensordata[adr:adr + 3].tolist(),
                     "selbst": sum(1 for c in data.contact[:data.ncon] if floor not in (int(c.geom[0]), int(c.geom[1]))),
                     "aktion": np.asarray(action, dtype=float).tolist(), "kopf": cmd[3:7], "koerper": cmd[7:13], "grenzen": holder["limits"]}
            holder["terms"].tick(state)
            holder.setdefault("track", []).append((state["z"], tilt_of(state["q"])))

    # (the same joint angles: pollen_soll.run counts from the script's home, Kern from its own)
    start = {"z": kern["start"]["p"][2], "q": kern["start"]["q"],
             "gelenk": (home + np.array(kern["start"]["gelenk"]) - np.array(ip.DEFAULT_POSE, dtype=float)).tolist()}
    with contextlib.redirect_stdout(io.StringIO()):   # (infer_policy.py tells what it loads, every time)
        soll.run(repo, ip, onnx, ("aufstehen", 0.0, 0.0, 0.0, len(kern["ticks"]) * DT), watch=Watch(), scene_name=scene, start=start)
    return holder["terms"], holder["track"]


def main():
    args = sys.argv[1:]
    folder = None
    if "--ordner" in args:
        i = args.index("--ordner")
        folder = args[i + 1]
        del args[i:i + 2]
    if len(args) != 3:
        sys.exit(__doc__)
    repo, onnx, lehrer = args
    keep = tempfile.TemporaryDirectory() if folder is None else None
    folder = folder or keep.name
    os.makedirs(folder, exist_ok=True)
    recipe = read_recipe(repo)
    missing = sorted(term["func"] for term in recipe["rewards"].values() if not hasattr(Terms, term["func"]))
    if missing:
        sys.exit(f"the recipe has reward functions this script does not know: {missing}")
    ip = soll.load_infer_policy(repo)
    failed = []

    # Kern's home pose is the STAND keyframe of Pollen's scene (tools/micro_duck_import.py); its joints
    # count from there. Pollen's training and script count from the same pose written with four
    # decimals (HOME_FRAME, DEFAULT_POSE). The joints' soft limits are those of Pollen's model.
    model = mujoco.MjModel.from_xml_path(os.path.join(repo, soll.ROBOT_DIR, SCENES[0][0]))
    key = mujoco.mj_name2id(model, mujoco.mjtObj.mjOBJ_KEY, "STAND")
    home = np.array([model.key_qpos[key][model.jnt_qposadr[j]] for j in range(model.njnt) if model.jnt_type[j] == mujoco.mjtJoint.mjJNT_HINGE])
    limits = soft_limits(model, home)
    print(f"Kern's home pose and the script's (four decimals) part by at most {np.abs(home - np.array(ip.DEFAULT_POSE, dtype=float)).max():.1e} rad")

    print("The recipe (microduck_standup_env_cfg.py): reward terms and weights at iteration 0 and from iteration", FINAL)
    first, last = weights_at(recipe, 0), weights_at(recipe, FINAL)
    for name, term in recipe["rewards"].items():
        print(f"  {name:22s} {term['func']:30s} {first[name]:+8.4g} {last[name]:+8.4g}")

    # 2. The formulas: Pollen's on Kern's own states, at every stage of the weights.
    stages = weight_stages(recipe)
    print(f"\nFORMELN: Pollen's formulas on Kern's states, tick by tick (allowed: {FORMEL_TOLERANZ['relativ']:g} of the term "
          f"+ {FORMEL_TOLERANZ['vom_groessten']:g} of its largest value in the run)")
    final_runs, all_runs = {}, []
    nonzero = set()
    for iteration in stages:
        for start in STARTS:
            for commands in (False, True):
                if iteration != stages[-1] and not (start == "standing" and commands):
                    continue   # (before the final stage: one run per stage, standing, with commands - the weights)
                label = f"{start}{' mit Befehlen' if commands else ''} @ {iteration}"
                kern = kern_run(lehrer, onnx, start, commands, iteration, folder)
                all_runs.append((kern, iteration))
                bad, worst = check_formulas(recipe, kern, iteration, limits, label)
                bad += check_commands(recipe, kern, commands, iteration, label)
                bad += check_start(recipe, kern, start, home)
                failed += bad
                nonzero.update(name for tick in kern["ticks"] for name, v in tick["anteile"].items() if v != 0)
                print(f"  {label:32s} {len(kern['ticks'])} ticks, worst term {max(worst, key=worst.get) if worst else '-'} at {max(worst.values(), default=0.0):.3f} of the allowed  {'FAIL' if bad else 'ok'}")
                if iteration == stages[-1]:
                    final_runs[(start, commands)] = kern
    if stages[-1] != FINAL:
        failed.append(f"the recipe's last weight stage is at iteration {stages[-1]}, not {FINAL}")
    silent = sorted(set(recipe["rewards"]) - nonzero)
    print("  terms that gave nothing in any of these runs (their formulas are not checked by them):", ", ".join(silent) if silent else "none")
    blind = unnoticed(recipe, all_runs, limits)
    print(f"  of the recipe's {len(recipe_numbers(recipe))} numbers (weights, staged weights, stds, gates), changed by {PROBE - 1:.0%}, these runs do not notice "
          f"(not checked): {', '.join(blind) if blind else 'none'}")
    if tuple(blind) != NICHT_ERREICHT:
        failed.append(f"the runs do not notice {blind}; known not to be reached: {list(NICHT_ERREICHT)}")

    # 3. The two simulators, at the final stage.
    print(f"\nLAEUFE: alpha_stand in Pollen's simulator and in Kern, from the same start under the same commands, iteration {FINAL} on;")
    print(f"sums of weight x term x dt over the episode (allowed against the recipe's robot: {TOLERANZ['relativ']:.0%} of the larger sum or {TOLERANZ['absolut']};")
    print("'anders': Pollen's all-parts model is beyond that from Kern, not judged)")
    def number(x, width):
        return f"{x:+{width}.3f}" if x == 0 or abs(x) >= 0.01 else f"{x:+{width}.2e}"

    def apart(p, k, share=1.0):
        return abs(p - k) > max(TOLERANZ["relativ"] * max(abs(p), abs(k)), TOLERANZ["absolut"] * share)

    rise = int(round(RISE / DT))
    for (start, commands), kern in final_runs.items():
        label = f"{start}{' mit Befehlen' if commands else ''}"
        runs = {"Kern": ([tick["anteile"] for tick in kern["ticks"]], [(tick["p"][2], tilt_of(tick["q"])) for tick in kern["ticks"]])}
        for scene, what in SCENES:
            terms, track = pollen_run(repo, ip, onnx, scene, kern, recipe, home)
            runs[what] = (terms.history, track)
        order = ("Rezept", "Kern", "alle Teile")
        sums = {who: {name: sum(tick[name] for tick in runs[who][0]) for name in recipe["rewards"]} for who in order}
        early = {who: {name: sum(tick[name] for tick in runs[who][0][:rise]) for name in recipe["rewards"]} for who in order}
        print(f"{label}:")
        print(f"  {'':22s} {'Pollen (Rezept)':>16s} {'Kern':>12s}       {'Pollen (alle Teile)':>20s}")
        for name in recipe["rewards"]:
            a, k, b = (sums[who][name] for who in order)
            mark = "FAIL" if apart(a, k) else "ok"
            print(f"  {name:22s} {number(a, 16)} {number(k, 12)}  {mark:4s} {number(b, 20)}{'  anders' if apart(b, k) else ''}")
            if mark == "FAIL":
                failed.append(f"{label}/{name}: Pollen {a:+.3f}, Kern {k:+.3f}")
        print(f"  {'Summe':22s} " + "       ".join(f"{sum(sums[who].values()):+{w}.3f}" for who, w in zip(order, (16, 12, 13))))
        # The rise alone, to read: where the simulations part, they part here.
        print(f"  {f'Summe, erste {RISE:g} s':22s} " + "       ".join(f"{sum(early[who].values()):+{w}.3f}" for who, w in zip(order, (16, 12, 13))))
        beyond = [name for name in recipe["rewards"] if apart(early["Rezept"][name], early["Kern"][name], RISE / (len(kern["ticks"]) * DT))]
        print(f"  in the first {RISE:g} s beyond the tolerance against the recipe's robot (not judged): " + (", ".join(beyond) if beyond else "none"))
        print("  the trunk at the end: " + ", ".join(f"{who} {runs[who][1][-1][0]:.3f} m {runs[who][1][-1][1]:.0f} deg" for who in order))
        if not commands:   # (a commanded tilt reaches the measure's own 15 degrees)
            ups = [up_after(runs[who][1]) for who in order]
            print("  up for good after: " + ", ".join(f"{who} {'never' if u is None else f'{u:.2f} s'}" for who, u in zip(order, ups)))
            if any(u is None for u in ups):
                failed.append(f"{label}: not up at the end in " + ", ".join(who for who, u in zip(order, ups) if u is None))
    if failed:
        print("FAILED:\n  " + "\n  ".join(failed))
        sys.exit(1)
    print("the stand-up recipe's rewards: Kern's formulas are Pollen's, and Kern as Pollen's simulator")


if __name__ == "__main__":
    main()
