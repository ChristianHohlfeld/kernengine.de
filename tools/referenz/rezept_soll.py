#!/usr/bin/env python3
"""The walking and the stand-up recipe, number for number: Pollen's configuration beside what Kern trains with.

    python3 -I tools/referenz/rezept_soll.py MICRODUCK_RL MJLAB KERN_LEHRER [--task standup] [--bericht OUT.md]
    python3 -I tools/referenz/rezept_soll.py MICRODUCK_RL MJLAB --zeigen [--task standup]

MICRODUCK_RL   a checkout of github.com/pollen-robotics/microduck_rl at the pinned commit
MJLAB          a checkout of github.com/mujocolab/mjlab at the version microduck_rl trains with
KERN_LEHRER    Kern's trainer; `kern_lehrer --rezept --task velocity|standup` says what its recipe is.

Pollen's side is not read, it is run: mjlab's make_velocity_env_cfg and Pollen's
make_microduck_velocity_env_cfg and MicroduckRlCfg (make_microduck_standup_env_cfg and
MicroduckStandUpRlCfg) as their files have them, with every class of mjlab a
plain record of its keywords (nothing of mjlab, Warp or torch is imported). What comes out is the
configuration the training starts with, after every line that changes it.

Held against each other, each a failure when it differs - and one that only one side has, too:
  * the learner (PPO's settings, the networks, the first spread of the actions, the rounds at most);
  * the commands (their ranges, how long each holds, how many stand, go forward, turn on the spot);
  * the curricula at every round at which one of the two changes, and the round before;
  * what is varied: pushes, the soles' friction, the trunk's mass, the centres of mass and the bodies
    they are drawn for, the encoders' and the IMU's errors, the start;
  * which of these last a robot's whole training and which are drawn at every reset;
  * the observations' noise and lateness;
  * the rewards' names and weights (their formulas: belohnung_soll.py).
What Kern's robot is - its servos, its weight - is the profile's (kern/tools/pollen_pruefen.py).
"""
import json
import math
import os
import subprocess
import sys
import types

TASKS = "src/mjlab_microduck/tasks"
VELOCITY = TASKS + "/microduck_velocity_env_cfg.py"
STANDUP = TASKS + "/microduck_standup_env_cfg.py"
BASE = "src/mjlab/tasks/velocity/velocity_env_cfg.py"
STEPS = 24        # NUM_STEPS_PER_ENV: the curricula count env steps
CONTROL = 0.02    # s: a control tick
TOLERANCE = 1e-6  # (Kern reckons in 32-bit numbers)


class Record(types.SimpleNamespace):
    """What a class of mjlab was called with: its keywords as attributes, its name as `is_a`. An
    attribute nobody gave is an empty record (cfg.viz.z_offset = ...), a term's params an empty dict."""

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        value = {} if name == "params" else Record(is_a=name)
        setattr(self, name, value)
        return value


class Named:
    """A class or function of mjlab, by its name: called, a Record of the keywords; asked for an
    attribute, that one's (mdp.foot_height, UniformVelocityCommandCfg.Ranges)."""

    def __init__(self, name):
        self.name = name

    def __call__(self, *args, **kwargs):
        kwargs = {k: v for k, v in kwargs.items() if k not in ("is_a", "args")}
        return Record(is_a=self.name, args=args, **kwargs)

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        return Named(name)

    def __instancecheck__(self, value):
        return isinstance(value, Record) and value.is_a == self.name.split(".")[-1]

    def __repr__(self):
        return self.name


def run_file(path, own):
    """The names a configuration's file defines, run with everything it imports of mjlab, MuJoCo and its
    own package a Named - but for `own`: {name: value} of what is to be the real thing."""
    real = __import__

    def importing(name, globals_=None, locals_=None, fromlist=(), level=0):
        if name.split(".")[0] in ("math", "copy", "typing", "__future__"):
            return real(name, globals_, locals_, fromlist, level)
        return types.SimpleNamespace(**{what: own.get(what, Named(what)) for what in fromlist}) if fromlist else Named(name)

    builtins = dict(vars(__import__("builtins")), __import__=importing)
    names = {"__name__": "recipe", "__file__": path, "__builtins__": builtins}
    exec(compile(open(path, encoding="utf-8").read(), path, "exec"), names)
    return names


def pollen_recipe(repo, mjlab, task):
    base = run_file(os.path.join(mjlab, BASE), {})
    file = run_file(os.path.join(repo, VELOCITY), {"make_velocity_env_cfg": base["make_velocity_env_cfg"]})
    if task == "velocity":
        return file["make_microduck_velocity_env_cfg"](), file["MicroduckRlCfg"]
    shared = {name: file[name] for name in ("HEAD_BODY_NAMES", "HEAD_POSE_CMD_RESAMPLE_S", "BODY_POSE_CMD_RESAMPLE_S")}
    base = run_file(os.path.join(mjlab, BASE), {})   # (its own: a configuration's terms are shared objects)
    file = run_file(os.path.join(repo, STANDUP), {"make_velocity_env_cfg": base["make_velocity_env_cfg"], **shared})
    return file["make_microduck_standup_env_cfg"](), file["MicroduckStandUpRlCfg"]


def show(value, depth=0):
    pad = "  " * depth
    if isinstance(value, Record):
        items = [(k, v) for k, v in vars(value).items() if k not in ("is_a", "args") or (k == "args" and v)]
        head = value.__dict__.get("is_a", "")
        return head + "".join(f"\n{pad}  {k}: {show(v, depth + 1)}" for k, v in items)
    if isinstance(value, dict):
        return "".join(f"\n{pad}  [{k}] {show(v, depth + 1)}" for k, v in value.items()) or "{}"
    return repr(value)


def stage(stages, counter, reached):
    """A step curriculum: the latest stage that has begun. mjlab_microduck's reward_weight,
    standing_envs_curriculum, com_range_curriculum and push_curriculum begin one after its step (>), its
    pose_command_range_curriculum and event_param_curriculum at it (>=)."""
    now = stages[0]
    for s in stages:
        if counter > s["step"] or (reached and counter == s["step"]):
            now = s
    return now


def symmetric(name, pair):
    """A range (-x, x) as x."""
    assert abs(pair[0] + pair[1]) < 1e-12, f"{name}: {pair} is not symmetric: Kern draws it as +-x"
    return pair[1]


def soll(cfg, rl, task):
    """Pollen's configuration in the words of `kern_lehrer --rezept`: (learner, rest, at(iteration)), and the
    curricula's steps. Whatever of the configuration this does not know is a failure (unknown())."""
    a, twist = rl.algorithm, cfg.commands["twist"]
    learner = {"actor": list(rl.actor.hidden_dims), "critic": list(rl.critic.hidden_dims), "init_std": rl.actor.distribution_cfg["init_std"],
               "steps": rl.num_steps_per_env, "epochs": a.num_learning_epochs, "minibatches": a.num_mini_batches, "clip": a.clip_param,
               "gamma": a.gamma, "lam": a.lam, "value": a.value_loss_coef, "entropy": a.entropy_coef, "learning_rate": a.learning_rate,
               "kl": a.desired_kl, "grad": a.max_grad_norm, "adaptive": a.schedule == "adaptive", "clipped_value": a.use_clipped_value_loss}
    assert a.__dict__.get("symmetry_cfg") is None, "Pollen's learner mirrors left and right, Kern's does not"
    events, actor, curriculum = cfg.events, cfg.observations["actor"].terms, cfg.curriculum
    bodies = list(events["randomize_head_com"].params["asset_cfg"].body_names)
    push = events["push_robot"]
    noise = lambda term: symmetric(term, (actor[term].noise.n_min, actor[term].noise.n_max))
    trunk = [math.exp(2 * x) for x in events["randomize_mass_inertia"].params["alpha_range"]]
    fixed = {"twist_x": symmetric("x", twist.ranges.lin_vel_x), "twist_y": symmetric("y", twist.ranges.lin_vel_y), "twist_yaw": symmetric("yaw", twist.ranges.ang_vel_z),
             "twist_hold_min": twist.resampling_time_range[0], "twist_hold_max": twist.resampling_time_range[1],
             "forward": twist.rel_forward_envs,
             "head_hold_min": cfg.commands["head_pose"].resampling_time_range[0], "head_hold_max": cfg.commands["head_pose"].resampling_time_range[1],
             "body_hold_min": cfg.commands["body_pose"].resampling_time_range[0], "body_hold_max": cfg.commands["body_pose"].resampling_time_range[1],
             "sole_friction_min": events["foot_friction"].params["ranges"][0], "sole_friction_max": events["foot_friction"].params["ranges"][1],
             "gyro_noise": noise("base_ang_vel"), "gravity_noise": noise("projected_gravity"), "joint_pos_noise": noise("joint_pos"), "joint_vel_noise": noise("joint_vel"),
             "encoder_bias": symmetric("encoder_bias", events["encoder_bias"].params["bias_range"]),
             "push": symmetric("push", push.params["velocity_range"]["x"]), "push_every_min": push.interval_range_s[0], "push_every_max": push.interval_range_s[1],
             "trunk_mass_min": trunk[0], "trunk_mass_max": trunk[1],
             "imu_lag": actor["base_ang_vel"].delay_max_lag, "imu_lag_period": actor["base_ang_vel"].delay_update_period,
             "imu_mount_deg": actor["base_ang_vel"].params["max_angle_deg"]}
    if task == "velocity":
        start = events["reset_base"].params["pose_range"]
        fixed.update({"turn_in_place": twist.rel_turn_in_place_envs,
                      "turn_in_place_min": 0.4,   # mdp.py: VelocityCommandCommandOnlyCfg.turn_in_place_min_frac's default (checked in main)
                      "start_yaw": symmetric("yaw", start["yaw"]), "start_height_min": start["z"][0], "start_height_max": start["z"][1],
                      "fallen_deg": math.degrees(cfg.terminations["fell_over"].params["limit_angle"])})
    else:
        assert "rel_turn_in_place_envs" not in vars(twist), "the stand-up recipe tells ducks to turn on the spot"   # (0: checked in main)
        ground = events["set_ground_state"].params
        fixed.update({"body_zero": cfg.commands["body_pose"].zero_command_prob, "sitting_noise": ground["sitting_joint_noise_std"],
                      "tilt": ground["sitting_tilt_max"], "face_up_roll": ground["face_up_roll_max"]})
        fixed.update({f"{what}_z_{end}": ground[f"{what}_z_{end}"] for what in ("prone", "sitting", "standing") for end in ("min", "max")})
        fixed.update({f"sitting_joint_{joint}": angle for joint, angle in ground["sitting_joint_overrides"].items()})
    assert push.params["velocity_range"]["x"] == push.params["velocity_range"]["y"], "the pushes differ in x and y"
    for what in ("delay_min_lag", "delay_max_lag", "delay_update_period"):
        assert getattr(actor["projected_gravity"], what) == getattr(actor["base_ang_vel"], what), "gyro and gravity come late differently"
    assert actor["base_ang_vel"].delay_min_lag == 0 and actor["projected_gravity"].params == actor["base_ang_vel"].params
    stages = {name: c.params.get("weight_stages") or c.params.get("standing_stages") or c.params.get("range_stages")
              or c.params.get("param_stages") or c.params.get("push_stages") for name, c in curriculum.items()}

    def at(iteration):
        counter = iteration * STEPS + 1   # (the first env step of this round, as Kern counts)
        out = dict(fixed)
        weights = {name: term.weight for name, term in cfg.rewards.items()}
        out["standing"] = twist.rel_standing_envs
        for name, c in curriculum.items():
            now = stage(stages[name], counter, c.func.name in ("pose_command_range_curriculum", "event_param_curriculum"))
            if c.func.name == "reward_weight":
                weights[c.params["reward_name"]] = now["weight"]
            elif c.func.name == "standing_envs_curriculum":
                out["standing"] = now["rel_standing_envs"]
            elif c.func.name == "com_range_curriculum":
                out[{"randomize_com": "trunk_com", "randomize_head_com": "head_com"}[c.params["event_name"]]] = now["range"]
            elif c.func.name == "pose_command_range_curriculum":
                kind = {"head_pose": "head", "body_pose": "body"}[c.params["command_name"]]
                if kind == "body" and task == "standup":   # (its height is not symmetric: more room to crouch than to stretch)
                    out.update({f"body_{i}_{end}": pair[k] for i, pair in enumerate(now["ranges"]) for k, end in enumerate(("min", "max"))})
                else:
                    out.update({f"{kind}_{i}": symmetric(kind, pair) for i, pair in enumerate(now["ranges"])})
            elif c.func.name == "push_curriculum":
                assert c.params["event_name"] == "push_robot" and now["velocity_range"]["x"] == now["velocity_range"]["y"]
                out["push"] = symmetric("push", now["velocity_range"]["x"])
            elif c.func.name == "event_param_curriculum" and c.params["event_name"] == "set_ground_state":
                mix = {"face_down_prob": "face_down", "face_up_prob": "face_up", "sitting_prob": "sitting", "standing_prob": "on_its_feet"}
                assert set(now["params"]) == set(mix), f"the starts' curriculum changes {sorted(now['params'])}"
                out.update({mix[k]: v for k, v in now["params"].items()})
            else:
                raise SystemExit(f"a curriculum this check does not know: {name} ({c.func})")
        # (a reward that weighs nothing at every round is no reward: body_pose_tracking)
        never = {name for name, w in weights.items() if w == 0 and not any(c.params.get("reward_name") == name for c in curriculum.values())}
        out.update({f"reward {name}": w for name, w in weights.items() if name not in never})
        return out

    return learner, bodies, at, sorted({s["step"] // STEPS for all_ in stages.values() for s in all_})


# What of Pollen's configuration is held against Kern's here, or known to be the same elsewhere. A term that is
# in neither list is a failure: a newer recipe has something nobody has looked at.
KNOWN = {
    "commands": {"twist", "head_pose", "body_pose"},
    "events": {"reset_base", "push_robot", "foot_friction", "encoder_bias", "randomize_com", "randomize_head_com", "randomize_mass_inertia",
               "reset_robot_joints",                             # offsets (0, 0): the home pose
               "base_com",                                       # names no body (mjlab leaves them to the robot's own configuration): nothing
               "expand_bam_friction_fields", "reset_action_history",   # bookkeeping
               "randomize_joint_friction", "randomize_armature"},      # the servo's: its profile (servo.cpp; kern/tools/pollen_pruefen.py)
    "terminations": {"time_out", "fell_over", "out_of_terrain_bounds", "nan_state"},   # (standing up ends at no tilt)
    "actor": {"base_ang_vel", "projected_gravity", "joint_pos", "joint_vel", "actions", "command", "head_command", "body_command"},
}


def unknown(cfg, task):
    out, known = [], {where: set(names) for where, names in KNOWN.items()}
    if task == "standup":
        known["events"].add("set_ground_state")   # the start: what reset_base laid down is overwritten by it
        known["terminations"].discard("fell_over")
    for where, terms in (("commands", cfg.commands), ("events", cfg.events), ("terminations", cfg.terminations), ("actor", cfg.observations["actor"].terms)):
        out += [f"Pollen's recipe has {where} {name}: nobody has looked at it" for name in sorted(set(terms) - known[where])]
        out += [f"Pollen's recipe has no {where} {name} any more" for name in sorted(known[where] - set(terms))]
    joint_vel = cfg.observations["actor"].terms["joint_vel"]
    if (joint_vel.delay_min_lag, joint_vel.delay_max_lag) != (1, 1):   # (Kern: walker_observation gives them one tick old)
        out.append(f"the joints' speeds come {joint_vel.delay_min_lag}..{joint_vel.delay_max_lag} ticks late in Pollen's training, one in Kern's")
    # What is drawn once for a robot and what at every reset, as Kern has it (Task::one_robot; DuckEnv::reset).
    for name, mode in (("foot_friction", "startup"), ("encoder_bias", "startup"), ("randomize_mass_inertia", "startup"), ("randomize_com", "reset"),
                       ("randomize_head_com", "reset"), ("randomize_joint_friction", "reset"), ("randomize_armature", "reset")):
        if cfg.events[name].mode != mode:
            out.append(f"{name} is drawn at {cfg.events[name].mode} in Pollen's recipe, at {mode} in Kern's")
    if cfg.events["base_com"].params["asset_cfg"].body_names != ():
        out.append("Pollen's recipe moves the centre of mass of base_com's bodies")
    return out


def differ(a, b):
    if type(a) is bool or type(b) is bool or isinstance(a, (list, str)):
        return a != b
    return abs(a - b) > TOLERANCE * max(1.0, abs(a), abs(b))


def compare(want, have, where, say=lambda name: name):
    out = []
    for name in sorted(set(want) | set(have)):
        if name not in have:
            out.append(f"{where}: {name} is {want[name]} in Pollen's recipe and nothing in Kern's")
        elif name not in want:
            out.append(f"{where}: {name} is {have[name]} in Kern's recipe and nothing in Pollen's")
        elif differ(want[name], have[name]):
            out.append(f"{where}: {name} is {want[name]} in Pollen's recipe and {have[name]} in Kern's")
    return out


def main():
    args = sys.argv[1:]
    report, task = None, "velocity"
    if "--task" in args:
        i = args.index("--task")
        task = args[i + 1]
        del args[i:i + 2]
    if task not in ("velocity", "standup"):
        sys.exit(f"no such recipe here: {task}")
    if "--bericht" in args:
        i = args.index("--bericht")
        report = args[i + 1]
        del args[i:i + 2]
    if len(args) == 3 and args[2] == "--zeigen":
        cfg, rl = pollen_recipe(*args[:2], task)
        print(show(cfg))
        print(show(rl))
        return 0
    if len(args) != 3:
        sys.exit(__doc__)
    repo, mjlab, lehrer = args
    cfg, rl = pollen_recipe(repo, mjlab, task)
    learner, bodies, at, turns = soll(cfg, rl, task)
    kern = json.loads(subprocess.run([os.path.abspath(lehrer), "--rezept", "--task", task], check=True, capture_output=True, text=True).stdout)
    failed = unknown(cfg, task)
    mdp = open(os.path.join(repo, TASKS, "mdp.py"), encoding="utf-8").read()
    for default in ("turn_in_place_min_frac: float = 0.4\n", "rel_turn_in_place_envs: float = 0.0\n"):
        if default not in mdp:
            failed.append(f"mdp.py: {default.strip()} is not the default any more")
    failed += compare(learner, kern["lerner"], "the learner")
    if differ(cfg.episode_length_s, kern["episode_s"]):
        failed.append(f"an episode is {cfg.episode_length_s} s in Pollen's recipe and {kern['episode_s']} s in Kern's")
    if kern["ein_roboter"] is not True:
        failed.append("Kern draws a new robot every episode, Pollen's training one for each environment")
    want = [b if b != "(bottom_head_shell|jaw_soft)" else "jaw_soft" for b in bodies]
    if want != kern["kopf_schwerpunkt"]:
        failed.append(f"the head's centres of mass drawn: {want} in Pollen's recipe, {kern['kopf_schwerpunkt']} in Kern's")
    # Every round at which either changes, and the one before it; and one far behind the last.
    changes = {int(k) for k in kern["ab_runde"]}
    rounds = sorted({r for t in changes | set(turns) for r in (t - 1, t, t + 1) if r >= 0} | {rl.max_iterations - 1})

    def kern_at(iteration):
        return kern["ab_runde"][str(max(c for c in changes if c <= iteration))]

    seen = set()
    for r in rounds:
        for f in compare(at(r), kern_at(r), "round"):
            if f not in seen:
                seen.add(f)
                failed.append(f"from round {r}: {f[7:]}")
    lines = [f"### Das {'Lauf' if task == 'velocity' else 'Aufsteh'}rezept: Pollens Konfiguration und Kerns, Zahl für Zahl", "",
             f"{len(learner)} Einstellungen des Lerners, {len(at(0))} Zahlen des Rezepts an {len(rounds)} Runden (jede, an der sich auf einer Seite etwas ändert, "
             f"und die davor und danach), dazu die Glieder, deren Schwerpunkt gestreut wird: {', '.join(want)}.", ""]
    lines += ["**FEHLER:**"] + ["- " + f for f in failed] if failed else ["Kein Unterschied."]
    print("\n".join(lines))
    if report:
        with open(report, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
