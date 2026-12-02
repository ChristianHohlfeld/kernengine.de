#!/usr/bin/env python3
"""The scale is a unit system: Kern's reference run, built at several scales, must be the same.

  skala.py ist_4.json ist_1.json ist_16.json [--bericht skala.md]

Each file is `kern_lehrer --referenz` of a build with another KERN_WALKER_SCALE (kern/tools/lehrer.sh).
Everything the run records is in real units: the model as Box3D holds it, the motor bench, every
tick of every run (trunk pose and velocity, joint angles and speeds, actions, foot contacts), the
sole benches. All of it must be equal bit for bit - only the two header fields that name the scale
differ. Exit code 1 on the first difference (kern/docs/walker.md "Skala").
"""
import json
import sys

HEADER = ("skala", "schritt_hz")  # the scale itself and the step rate that follows from it


def differences(a, b, path, out, limit=5):
    """Counts the values of `a` (recursively), appending the first `limit` that differ in `b`."""
    if isinstance(a, dict) and isinstance(b, dict):
        if a.keys() != b.keys():
            out.append((path, "Felder", sorted(a.keys() ^ b.keys())))
            return 0
        return sum(differences(a[k], b[k], f"{path}/{k}", out, limit) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            out.append((path, f"Länge {len(a)}", f"Länge {len(b)}"))
            return 0
        return sum(differences(x, y, f"{path}[{i}]", out, limit) for i, (x, y) in enumerate(zip(a, b)))
    if a != b and len(out) < limit:
        out.append((path, a, b))
    return 1


def main(argv):
    files = [a for a in argv[1:] if not a.startswith("--")]
    bericht = argv[argv.index("--bericht") + 1] if "--bericht" in argv else None
    if bericht in files:
        files.remove(bericht)
    if len(files) < 2:
        print(__doc__)
        return 2
    runs = [json.load(open(f)) for f in files]
    scales = [r["skala"] for r in runs]
    lines = ["## Skala: derselbe Roboter in anderen Einheiten", ""]
    ok = True
    if len(set(scales)) != len(scales):
        lines.append(f"FEHLER: die Läufe haben nicht verschiedene Skalen ({scales}) - der Vergleich wäre leer.")
        ok = False
    base, s0 = runs[0], scales[0]
    lines += ["| Block | Werte | " + " | ".join(f"Skala {s:g} gegen {s0:g}" for s in scales[1:]) + " |",
              "|---|---|" + "---|" * (len(runs) - 1)]
    first = []
    blocks = [k for k in base if k not in HEADER and k != "laeufe"] + [f"laeufe/{l['name']}" for l in base.get("laeufe", [])]
    for block in blocks:
        row, count = [], 0
        for other, s in zip(runs[1:], scales[1:]):
            if block.startswith("laeufe/"):
                name = block.split("/", 1)[1]
                a = next(l for l in base["laeufe"] if l["name"] == name)
                b = next((l for l in other.get("laeufe", []) if l["name"] == name), None)
            else:
                a, b = base[block], other.get(block)
            out = []
            count = differences(a, b, block, out) if b is not None else 0
            if b is None:
                out.append((block, "vorhanden", "fehlt"))
            if out:
                ok = False
                first += [(s, *o) for o in out[:2]]
                row.append(f"**{'verschieden'}** ab `{out[0][0]}`")
            else:
                row.append("Bit für Bit gleich")
        lines.append(f"| {block} | {count} | " + " | ".join(row) + " |")
    lines.append("")
    if first:
        lines.append("Erste Abweichungen:")
        lines += [f"- Skala {s:g}: `{p}` = {b!r}, bei Skala {s0:g} {a!r}" for s, p, a, b in first[:10]]
    lines.append(("**Gleich.** Die Skala ändert nichts: " if ok else "**FEHLER.** Die Skala ändert die Simulation: ") +
                 "Skalen " + ", ".join(f"{s:g}" for s in scales) + ".")
    text = "\n".join(lines) + "\n"
    print(text)
    if bericht:
        open(bericht, "w").write(text)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
