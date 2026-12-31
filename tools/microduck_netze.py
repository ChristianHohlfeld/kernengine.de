#!/usr/bin/env python3
"""The Micro Duck's networks exist once: every place that carries one carries the same.

  python3 -I tools/microduck_netze.py --check

Kern has one copy of each network: Pollen's set in kern/third_party/microduck/*.onnx, Kern's own in
kern/policies/*.onnx. Everything else is made from these and must say the same:

  * kern/third_party/microduck/README.md names each file of the set with its SHA-256 (and no file
    that is not there); kern/policies/README.md names each of Kern's own files;
  * micro_duck_manifest.inc (the manifest built into the engine) is manifest.json, byte for byte;
  * pickup_detector.inc (the detector built in) is pickup_detector.onnx, byte for byte;
  * micro_duck_velstand.inc (velstand built in) names velstand.onnx's shapes; that its weights are
    velstand.onnx's to the bit is the test micro_duck_policy_loader_reads_the_onnx_files;
  * kern/tools/kern_robotd_networks.S (the three networks the robot's daemon carries: the alpha gait's
    walking and stand-up networks and the velstand network Kern's Lehrer trained for the HD-1910 duck) holds
    no copy: the assembler reads the ones the built duck has in the simulation (kRobotNetworks, "hd1910-heavy") when
    kern/tools/build_robotd.sh builds the daemon;
  * the site, the robot's installer and the Lehrer copy the files from these two folders at build
    time (.github/workflows/ci.yml, kern/tools/install_robotd.sh) - nowhere else lies an .onnx.

Exit code 1 on the first difference.
"""
import hashlib
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SET = os.path.join(ROOT, "kern", "third_party", "microduck")
OWN = os.path.join(ROOT, "kern", "policies")


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def main():
    errors = []
    readme = open(os.path.join(SET, "README.md"), encoding="utf-8").read()
    files = sorted(f for f in os.listdir(SET) if f.endswith(".onnx"))
    named = set(re.findall(r"^\| `([a-z_0-9]+\.onnx)` \|", readme, re.M))
    for f in files:
        row = re.search(r"^\| `" + re.escape(f) + r"` \|([^|]*)\|", readme, re.M)
        if not row:
            errors.append(f"third_party/microduck/README.md: no row for {f}")
            continue
        first = re.search(r"[0-9a-f]{64}", row.group(1))
        if not first or first.group(0) != sha(os.path.join(SET, f)):
            errors.append(f"third_party/microduck/README.md: {f} is {sha(os.path.join(SET, f))}, the README says {first.group(0) if first else 'nothing'}")
    for f in sorted(named - set(files)):
        errors.append(f"third_party/microduck/README.md names {f}, which is not there")
    own_readme = open(os.path.join(OWN, "README.md"), encoding="utf-8").read()
    for f in sorted(f for f in os.listdir(OWN) if f.endswith(".onnx")):
        if f"`{f}`" not in own_readme:
            errors.append(f"policies/README.md: no row for {f}")

    inc = open(os.path.join(SET, "micro_duck_manifest.inc"), encoding="utf-8").read()
    body = re.search(r'R"json\((.*)\)json"', inc, re.S)
    if not body or body.group(1).strip() != open(os.path.join(SET, "manifest.json"), encoding="utf-8").read().strip():
        errors.append("micro_duck_manifest.inc is not manifest.json")
    manifest = json.load(open(os.path.join(SET, "manifest.json"), encoding="utf-8"))
    for p in manifest["policies"]:
        if p["file"] not in files:
            errors.append(f"manifest.json names {p['file']}, which is not in third_party/microduck")

    det = open(os.path.join(SET, "pickup_detector.inc"), encoding="utf-8").read()
    numbers = bytes(int(x) for x in re.findall(r"\b\d+\b", "\n".join(l for l in det.splitlines() if not l.startswith("//"))))
    if numbers != open(os.path.join(SET, "pickup_detector.onnx"), "rb").read():
        errors.append("pickup_detector.inc is not pickup_detector.onnx")

    vel = open(os.path.join(ROOT, "kern", "src", "game", "micro_duck_velstand.inc"), encoding="utf-8").read()
    if "from velstand.onnx" not in vel:
        errors.append("micro_duck_velstand.inc does not say it is made from velstand.onnx")

    # The daemon's three (kern_robotd.cpp load_policies): these files and no others, read at build time. The
    # walking network is one Kern's Lehrer trained for HD-1910 servos (its ONNX metadata: lehrer, servo).
    carried = re.findall(r'^\s*\.incbin\s+"([^"]+)"', open(os.path.join(ROOT, "kern", "tools", "kern_robotd_networks.S"), encoding="utf-8").read(), re.M)
    # ... and the same ones the simulated duck runs, in the example level, the editor and the twin: one duck, one set.
    table = open(os.path.join(ROOT, "kern", "src", "game", "walker_policy.cpp"), encoding="utf-8").read()
    simulated = dict(re.findall(r'\{"hd1910-heavy", "([^"]+)", "([^"]+)"\}', table))
    if set(simulated) != {"alpha_walking.onnx", "alpha_stand.onnx", "velstand.onnx"}:
        errors.append(f"walker_policy.cpp (kRobotNetworks) has {sorted(simulated)} for the built duck, not its three")
    elif carried != ["policies/" + simulated[r] for r in ("alpha_walking.onnx", "alpha_stand.onnx", "velstand.onnx")]:
        errors.append(f"kern_robotd_networks.S carries {carried}, the simulated duck runs {simulated}: they are one duck")
    studio = open(os.path.join(ROOT, "kern", "web", "studio", "game.mjs"), encoding="utf-8").read()
    for name in simulated.values():
        if f'"{name}"' not in studio:
            errors.append(f"game.mjs (KERN_POLICIES) does not load {name}: the simulated duck would stand without it")
    for c in carried:
        if not os.path.isfile(os.path.join(ROOT, "kern", c)):
            errors.append(f"kern_robotd_networks.S names kern/{c}, which is not there")
    for own, task in (("velocity_hd1910.onnx", b"velocity"), ("velocity_hd1910-chris.onnx", b"velocity"), ("standup_hd1910.onnx", b"standup"), ("standup_hd1910_heavy.onnx", b"standup"), ("velstand_hd1910.onnx", b"velstand")):
        path = os.path.join(OWN, own)
        if os.path.isfile(path):
            data = open(path, "rb").read()
            # (one trained on a robot profile of its own names that, and the servo itself as servo_device)
            servo = b"\x0a\x05servo\x12\x06hd1910" in data or b"\x0a\x0cservo_device\x12\x06hd1910" in data
            if b"\x0a\x06lehrer\x12" not in data or not servo or b"\x0a\x04task\x12" + bytes([len(task)]) + task not in data:
                errors.append(f"policies/{own} does not say that Kern's Lehrer trained it ({task.decode()}) for hd1910 servos (the daemon would not run it)")
    if "kern_robotd_networks.S" not in open(os.path.join(ROOT, "kern", "tools", "build_robotd.sh"), encoding="utf-8").read():
        errors.append("build_robotd.sh does not build kern_robotd_networks.S")

    tracked = subprocess.run(["git", "-C", ROOT, "ls-files", "*.onnx"], capture_output=True, text=True, check=True).stdout.split()
    for t in tracked:
        if not (t.startswith("kern/third_party/microduck/") or t.startswith("kern/policies/")):
            errors.append(f"{t}: a network outside kern/third_party/microduck and kern/policies (a copy?)")
    known = {sha(os.path.join(SET, f)): f for f in files}
    known.update({sha(os.path.join(OWN, f)): f for f in os.listdir(OWN) if f.endswith(".onnx")})

    for e in errors:
        print("microduck_netze:", e)
    if errors:
        return 1
    print(f"microduck_netze: {len(files)} networks of Pollen's set and {len(known) - len(files)} of Kern's, each once; README, manifest and built-in copies agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
