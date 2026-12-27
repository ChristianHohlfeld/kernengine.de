#!/usr/bin/env python3
"""A robot's profile is the robot kern_lehrer computes with: where the head's centre of mass is (robotHeadForward,
robotHeadUp) counts from the file as it does from the command line, and the command line wins over the file.

    python3 kern/tests/lehrer_profil_test.py path/to/kern_lehrer

One clean episode is traced tick by tick (--trace): the same robot gives the same text, another one another.
"""
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
NETWORK = ROOT / "kern/policies/velocity_hd1910.onnx"


def main():
    lehrer = str(pathlib.Path(sys.argv[1]).resolve())
    base = json.loads((ROOT / "kern/servos/hd1910-chris.json").read_text())
    for key in ("robotHeadForward", "robotHeadUp", "robotHeadSpread", "robotHeadPlace"):
        base.pop(key, None)
    with tempfile.TemporaryDirectory() as folder:
        def trace(fields, *options):
            path = pathlib.Path(folder) / "robot.json"
            path.write_text(json.dumps({**base, **fields}))
            r = subprocess.run([lehrer, "--trace", str(NETWORK), "--task", "velocity", "--kommando", "0.3,0,0", "--profil", str(path), *options],
                               capture_output=True, text=True, timeout=300)
            assert r.returncode == 0, r.stderr
            assert len(r.stdout) > 1000, "no episode: " + r.stdout + r.stderr
            return r.stdout

        model = trace({})
        for key, option in (("robotHeadForward", "--kopf-vor"), ("robotHeadUp", "--kopf-hoch")):
            of_the_file = trace({key: -0.012})
            assert of_the_file != model, f"{key} of the profile changes nothing"
            assert of_the_file == trace({}, option, "-12"), f"{key} of the profile is not {option}"
            assert trace({key: -0.012}, option, "0") == model, f"{option} does not win over {key} of the profile"
    print("ok   the head's centre of mass counts from the profile as from the command line")


if __name__ == "__main__":
    main()
