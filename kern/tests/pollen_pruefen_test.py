#!/usr/bin/env python3
"""kern/tools/pollen_pruefen.py: what stops a training from starting, and what does not.

    python3 -I kern/tests/pollen_pruefen_test.py
"""
import copy
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "kern", "tools", "pollen_pruefen.py")
spec = importlib.util.spec_from_file_location("pollen_pruefen", TOOL)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

WALK = {"task": "velocity", "servo": "hd1910-chris", "iterations": 50000, "envsTotal": 4096, "seed": 1, "goOnFrom": False,
        "endAfterPasses": 3, "endNotBefore": 2000}
with open(os.path.join(ROOT, "kern", "servos", "hd1910-chris.json"), encoding="utf-8") as f:
    DUCK = json.load(f)


class Departures(unittest.TestCase):
    def failures(self, stage=None, profile=None):
        return tool.judge({**WALK, **(stage or {})}, {**DUCK, **(profile or {})})[0]

    def test_the_recipe_on_the_weighed_duck_starts(self):
        self.assertEqual(self.failures(), [])

    def test_every_departure_of_the_order_is_held(self):
        for key, value in (("iterations", 10000), ("envsTotal", 2048), ("startFrom", "velocity_hd1910"), ("initStd", 0.2), ("curriculumFrom", 2000),
                           ("cleanShare", 0.2), ("robotMass", 0.82), ("robotHead", 0.38), ("robotToes", 0.05), ("goOnFrom", None),
                           ("endAfterPasses", 1), ("endAfterPasses", 3.0), ("endAfterPasses", None), ("endNotBefore", 25), ("endNotBefore", None), ("servo", "xl330"), ("servo", "hd1910")):
            with self.subTest(key):
                self.assertEqual(len(self.failures({key: value})), 1)

    def test_every_guess_about_the_robot_is_held(self):
        for key, value in (("robotHead", 0.38), ("robotHeadUp", 0.005), ("robotHeadForward", 0), ("robotMass", 0.8), ("robotHeadSpread", 0.045),
                           ("robotHeadPlace", 0.01), ("sensorDelayMax", 0.04), ("sensorFilter", 1), ("spreadStiffness", 0.1), ("frictionScaleMax", 1.5),
                           ("delayMax", 0.04), ("delayMin", 0.005)):
            with self.subTest(key):
                self.assertEqual(len(self.failures(profile={key: value})), 1)
        self.assertEqual(len(tool.judge(WALK, {k: v for k, v in DUCK.items() if k != "robotHead"})[0]), 1)

    def test_the_checked_duck_is_one_that_training_draws(self):
        for change in ({"delayMin": 0.015}, {"delay": 0.035}):
            with self.subTest(change):
                self.assertIn("is checked with commands", " ".join(self.failures(profile=change)))

    def test_a_robot_nobody_measured_is_held(self):
        self.assertEqual(len(self.failures({"servo": "another"})), 1)
        for stage in (WALK, {**WALK, "servo": "xl330"}, {k: v for k, v in WALK.items() if k != "servo"}):   # (without a profile's file)
            failed, _ = tool.judge(stage, None)
            self.assertEqual(len(failed), 1, stage)
        self.assertIn("missing", tool.judge(WALK, None)[0][0])

    def test_what_was_agreed_starts_and_is_said(self):
        stand = {"task": "standup", "iterations": 15000, "endNotBefore": 4000, "startFrom": "alpha_stand"}
        failed, agreed = tool.judge({**WALK, **stand, "abweichung": {"startFrom": "Chris, 1.1.2027"}}, DUCK)
        self.assertEqual(failed, [])
        self.assertEqual(len(agreed), 1)
        self.assertEqual(len(self.failures({**stand, "abweichung": {"initStd": "Chris"}})), 2)   # (another thing was agreed to)
        self.assertEqual(len(self.failures({**stand, "abweichung": {"startFrom": " "}})), 1)
        self.assertEqual(len(self.failures({"abweichung": "yes"})), 1)

    def test_walking_cannot_approve_itself(self):
        self.assertEqual(len(self.failures({"startFrom": "velocity_hd1910", "abweichung": {"startFrom": "x"}})), 2)

    def test_the_profile_is_that_robots(self):
        for key, value in (("device", "xl330"), ("name", "other"), ("robotMass", True)):
            with self.subTest(key):
                self.assertEqual(len(self.failures(profile={key: value})), 1)

    def test_every_way_it_is_called_holds(self):
        # (the CI: the whole order; mag: the stage it is about to start)
        with tempfile.TemporaryDirectory() as folder:
            order = os.path.join(folder, "order.json")
            for changes, missing in (({}, True), ({"servo": "xl330"}, False), ({"endAfterPasses": 1}, False), ({"endNotBefore": 25}, False),
                                     ({"startFrom": "velocity_hd1910", "abweichung": {"startFrom": "x"}}, False)):
                with open(order, "w", encoding="utf-8") as f:
                    json.dump({"stufen": [{**WALK, **changes}]}, f)
                for flags in ([], ["--stufe", "0"]):
                    with self.subTest(changes=changes, flags=flags):
                        run = subprocess.run([sys.executable, "-I", TOOL, "--auftrag", order, *(["--servos", folder] if missing else []), *flags], capture_output=True)
                        self.assertEqual(run.returncode, 1)

    def test_the_order_as_a_program(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "order.json")

            def run(order, *args):
                with open(path, "w", encoding="utf-8") as f:
                    f.write(order if isinstance(order, str) else json.dumps(order))
                return subprocess.run([sys.executable, "-I", TOOL, "--auftrag", path, *args], capture_output=True, text=True).returncode

            with tempfile.TemporaryDirectory() as empty:
                self.assertEqual(run(WALK, "--servos", empty), 1)
            wrong = {**copy.deepcopy(WALK), "iterations": 500}
            self.assertEqual(run(WALK), 0)
            self.assertEqual(run({"stufen": [WALK, wrong]}), 1)
            self.assertEqual(run({"stufen": [WALK, wrong]}, "--stufe", "0"), 0)
            self.assertEqual(run({"stufen": [WALK, wrong]}, "--stufe", "1"), 1)
            self.assertEqual(run({"stufen": [WALK]}, "--stufe", "1"), 2)
            self.assertEqual(run("no order"), 2)


if __name__ == "__main__":
    unittest.main()
