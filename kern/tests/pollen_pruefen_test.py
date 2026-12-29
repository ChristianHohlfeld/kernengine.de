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

WALK = {"task": "velocity", "servo": "hd1910-chris", "iterations": 50000, "envsTotal": 4096, "seed": 1, "goOnFrom": False}
with open(os.path.join(ROOT, "kern", "servos", "hd1910-chris.json"), encoding="utf-8") as f:
    DUCK = json.load(f)


class Departures(unittest.TestCase):
    def failures(self, stage=None, profile=None):
        return tool.judge({**WALK, **(stage or {})}, {**DUCK, **(profile or {})})[0]

    def test_the_recipe_on_the_weighed_duck_starts(self):
        self.assertEqual(self.failures(), [])

    def test_every_departure_of_the_order_is_held(self):
        for key, value in (("iterations", 10000), ("envsTotal", 2048), ("startFrom", "velocity_hd1910"), ("initStd", 0.2), ("curriculumFrom", 2000),
                           ("cleanShare", 0.2), ("robotMass", 0.82), ("robotHead", 0.38), ("robotToes", 0.05), ("goOnFrom", None)):
            with self.subTest(key):
                self.assertEqual(len(self.failures({key: value})), 1)

    def test_every_guess_about_the_robot_is_held(self):
        for key, value in (("robotHead", 0.38), ("robotHeadUp", 0.005), ("robotHeadForward", 0), ("robotMass", 0.8), ("robotHeadSpread", 0.045),
                           ("robotHeadPlace", 0.01), ("sensorDelayMax", 0.04), ("sensorFilter", 1), ("spreadStiffness", 0.1), ("frictionScaleMax", 1.5),
                           ("delayMax", 0.04)):
            with self.subTest(key):
                self.assertEqual(len(self.failures(profile={key: value})), 1)
        self.assertEqual(len(tool.judge(WALK, {k: v for k, v in DUCK.items() if k != "robotHead"})[0]), 1)

    def test_a_robot_nobody_measured_is_held(self):
        self.assertEqual(len(self.failures({"servo": "another"})), 1)

    def test_what_was_agreed_starts_and_is_said(self):
        failed, agreed = tool.judge({**WALK, "startFrom": "alpha_stand", "abweichung": {"startFrom": "Chris, 1.1.2027"}}, DUCK)
        self.assertEqual(failed, [])
        self.assertEqual(len(agreed), 1)
        self.assertEqual(len(self.failures({"startFrom": "alpha_stand", "abweichung": {"initStd": "Chris"}})), 2)   # (another thing was agreed to)
        self.assertEqual(len(self.failures({"startFrom": "alpha_stand", "abweichung": {"startFrom": " "}})), 1)
        self.assertEqual(len(self.failures({"abweichung": "yes"})), 1)

    def test_the_order_as_a_program(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "order.json")

            def run(order, *args):
                with open(path, "w", encoding="utf-8") as f:
                    f.write(order if isinstance(order, str) else json.dumps(order))
                return subprocess.run([sys.executable, "-I", TOOL, "--auftrag", path, *args], capture_output=True, text=True).returncode

            wrong = {**copy.deepcopy(WALK), "iterations": 500}
            self.assertEqual(run(WALK), 0)
            self.assertEqual(run({"stufen": [WALK, wrong]}), 1)
            self.assertEqual(run({"stufen": [WALK, wrong]}, "--stufe", "0"), 0)
            self.assertEqual(run({"stufen": [WALK, wrong]}, "--stufe", "1"), 1)
            self.assertEqual(run({"stufen": [WALK]}, "--stufe", "1"), 2)
            self.assertEqual(run("no order"), 2)


if __name__ == "__main__":
    unittest.main()
