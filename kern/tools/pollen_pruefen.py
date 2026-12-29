#!/usr/bin/env python3
"""No training that departs from Pollen's recipe unless Chris said so.

    python3 -I kern/tools/pollen_pruefen.py                 every stage of mag's standing order (the CI)
    python3 -I kern/tools/pollen_pruefen.py --stufe N       the stage mag is about to start (mag-lehrer-update.sh)
        [--auftrag FILE] [--servos DIR]                     another order, another folder of profiles

Chris, 29.12.2026: a training is Pollen's recipe, one to one, on the robot as it was weighed, and every
departure needs his word. What this holds, before anything starts:

  * the recipe is trained as it is: from nothing, its rounds at most, 4096 ducks, no other spread to begin
    with, no curriculum entered late, no share of clean episodes; it ends by three passed checks in a row, none
    of them from before its curricula are through;
  * the robot is one that was measured, its profile there: its weights exactly, and nothing on top of what Pollen varies - no
    spread of the head's weight or place, no later sensors, no filter in front of the network.

A departure Chris agreed to stands in the stage itself, "abweichung": {"startFrom": "why, and when he said so"}
- one entry for each thing that departs, none for a thing that does not. It is printed. For walking none has been
agreed to: there the order cannot approve itself (SETTLED).

What the recipe itself is - its rewards, commands, curricula, collisions, PPO's settings - the workflow
Pollen-Referenz holds against Pollen's files (tools/referenz/rezept_soll.py, kollisionen.py, belohnung_soll.py).
Exit code 1: a departure nobody agreed to; 2: the order or a profile cannot be read.
"""
import argparse
import json
import math
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DUCKS = 4096   # Pollen's README trains with --env.scene.num-envs 4096
# max_iterations: MicroduckRlCfg, MicroduckStandUpRlCfg, MicroduckVelStandRlCfg (microduck_rl at the commit of
# tools/referenz/quelle.json; rezept_soll.py runs the first).
ROUNDS = {"velocity": 50000, "standup": 15000, "velstand": 6000}
# Where Kern ends a training before that: after three checked networks in a row that passed, counted from the round at
# which the recipe's curricula are through (Task::curriculum_end; docs/lehrer-mag.md, "Stufen").
PASSES, FROM = 3, {"velocity": 2000, "standup": 4000, "velstand": 1400}
SETTLED = ("velocity",)   # trained as they are, whatever a stage says of an agreement (Chris, 29.12.2026)
# What a stage can ask of the trainer beside the recipe.
EXTRA = {"startFrom": "begins as another network", "initStd": "begins with another spread of the actions",
         "curriculumFrom": "enters the curricula late", "cleanShare": "has episodes on the clean robot",
         "robotMass": "has a weight the profile does not say", "robotHead": "has a head the profile does not say",
         "robotHeadForward": "has a head's place the profile does not say", "robotHeadUp": "has a head's place the profile does not say",
         "robotToes": "stands on its toes", "learningRate": "learns at another rate"}
# The robots that were measured (kern/docs/kalibrierung.md, "Gewogen"): what their profile has to say, in kg, m, s.
MEASURED = {
    "hd1910-chris": {
        "device": "hd1910",
        # the scale, 29.12.2026: 782 g with the battery; the head piece 232 g, with the neck of Pollen's CAD 275 g; it
        # balances about 4 mm in front of the beak's axis
        "robotMass": 0.782, "robotHead": 0.275, "robotHeadForward": -0.005925, "robotHeadUp": 0,
        # Pollen's draws (microduck_constants.py _BAM_ACTUATOR_KWARGS; microduck_velocity_env_cfg.py): the gears'
        # friction, the rotors, the battery. Not Pollen's: the commands come 0 to 6 physics steps of 5 ms late, as
        # xgoduck_rl trains this servo, not 3 to 6 as Pollen's XL330 (Chris, 29.12.2026; kern/docs/lehrer.md)
        "frictionScaleMin": 0.9, "frictionScaleMax": 1.1, "delayMin": 0, "delayMax": 0.03, "spreadArmature": 0.1,
        "voltageMin": 6.5, "voltageMax": 8.2, "voltageDropMin": 0, "voltageDropMax": 0.2,
    },
}
# What is not Pollen's in the training of a measured robot, and who said so: every start says it.
SAID = {"hd1910-chris": "the commands come 0 to 30 ms late, Pollen's XL330 has 15 to 30 - Chris, 29.12.2026"}
# What Pollen's training does not do to a robot: each of these is 0, or not there.
NOTHING = ("robotHeadSpread", "robotHeadPlace", "sensorDelayMax", "sensorFilter", "spreadStiffness", "spreadDamping", "spreadFriction", "spreadTorque")


def departures(stage, profile):
    """{what: how it departs} of a stage and its robot's profile (None: a robot the trainer knows by name)."""
    out = {}
    task = stage.get("task")
    if task in ROUNDS:
        if stage.get("iterations") != ROUNDS[task]:
            out["iterations"] = f"{stage.get('iterations')} rounds at most, Pollen's recipe {ROUNDS[task]}"
        if stage.get("envsTotal") != DUCKS:
            out["envsTotal"] = f"{stage.get('envsTotal')} ducks, Pollen {DUCKS}"
        if stage.get("goOnFrom") is not False:
            out["goOnFrom"] = 'may go on from an earlier training: Pollen\'s begins from nothing ("goOnFrom": false)'
        for key, what in EXTRA.items():
            if key in stage:
                out[key] = f"{what} ({key} {stage[key]})"
        for key, want in (("endAfterPasses", PASSES), ("endNotBefore", FROM[task])):
            if type(stage.get(key)) is not int or stage[key] != want:
                out[key] = f"{key} {stage.get(key)}: it ends after {PASSES} passed checks in a row from round {FROM[task]} on"
        if stage.get("servo") not in MEASURED:
            out["servo"] = f"trains the robot {stage.get('servo', 'xl330')}, not one that was measured ({', '.join(MEASURED)})"
        elif profile is None:
            out["servo"] = f"the profile of {stage['servo']} is missing (kern/servos/{stage['servo']}.json)"
        elif profile.get("name") != stage["servo"] or profile.get("device") != MEASURED[stage["servo"]]["device"]:
            out["servo"] = f"the profile of {stage['servo']} is another robot's: {profile.get('name')}, {profile.get('device')}"
    if profile is not None:
        name = stage.get("servo")
        for key in NOTHING:
            if profile.get(key, 0) != 0:
                out[key] = f"the profile {name} has {key} {profile[key]}: Pollen's training does not vary that"
        if name in MEASURED:
            for key, want in MEASURED[name].items():
                have = profile.get(key, 0)
                if key == "device":
                    continue   # (above)
                if type(have) not in (int, float) or not math.isclose(have, want, rel_tol=1e-5, abs_tol=1e-7):
                    out[key] = f"the profile {name} has {key} {have}, measured {want}"
        # The checks run on the clean robot: it has to be one that training draws (29.12.2026: it was not).
        delay, least, most = (profile.get(k, 0) for k in ("delay", "delayMin", "delayMax"))
        if all(type(v) in (int, float) for v in (delay, least, most)) and not least <= delay <= most:
            out["delay"] = f"the profile {name} is checked with commands {delay * 1000:.3g} ms late, trained with {least * 1000:.3g} to {most * 1000:.3g}"
    return out


def judge(stage, profile):
    """(failures, departures agreed to) as sentences."""
    agreed = stage.get("abweichung", {})
    if not isinstance(agreed, dict) or not all(isinstance(v, str) and v.strip() for v in agreed.values()):
        return ['"abweichung" is not {what departs: why, and when Chris agreed}'], []
    found = departures(stage, profile)
    if stage.get("task") in SETTLED and agreed:
        return list(found.values()) + [f"{stage['task']} is trained as it is: no departure has been agreed to"], []
    failed = [text for what, text in found.items() if what not in agreed]
    failed += [f'"abweichung" names {what}, which does not depart' for what in agreed if what not in found]
    return failed, [f"{text} - agreed: {agreed[what]}" for what, text in found.items() if what in agreed]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--auftrag", default=os.path.join(ROOT, "kern", "tools", "mag-auftrag.json"))
    p.add_argument("--servos", default=os.path.join(ROOT, "kern", "servos"))
    p.add_argument("--stufe", type=int)
    a = p.parse_args()
    try:
        with open(a.auftrag, encoding="utf-8") as f:
            order = json.load(f)
        stages = [s for s in order["stufen"] if isinstance(s, dict)] if isinstance(order.get("stufen"), list) else [order]
        chosen = list(enumerate(stages)) if a.stufe is None else [(a.stufe, stages[a.stufe])]
        bad = 0
        for n, stage in chosen:
            path = os.path.join(a.servos, f"{stage.get('servo')}.json")
            profile = None
            if os.path.isfile(path):
                with open(path, encoding="utf-8") as f:
                    profile = json.load(f)
            failed, agreed = judge(stage, profile)
            for text in agreed:
                print(f"stage {n + 1}: {text}")
            if stage.get("servo") in SAID:
                print(f"stage {n + 1}: {SAID[stage['servo']]}")
            for text in failed:
                print(f"stage {n + 1} departs from Pollen's recipe: {text}", file=sys.stderr)
            if not failed:
                print(f"stage {n + 1}: {stage.get('task')} as Pollen trains it" + (", but for what was agreed" if agreed or stage.get("servo") in SAID else ""))
            bad += bool(failed)
        return 1 if bad else 0
    except (OSError, ValueError, KeyError, IndexError, AttributeError) as e:
        print(f"pollen_pruefen: the standing order cannot be checked: {e!r}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
