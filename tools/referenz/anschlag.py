#!/usr/bin/env python3
"""The joint stop: Kern (IST) against Pollen's simulator (SOLL) with a servo pressed into its stop.

    python3 -I tools/referenz/anschlag.py IST.json SOLL.json [--bericht FILE.md]

Both files hold the run "stehen" with the network of tools/referenz/anschlag_netz.py: Pollen's
walking policy, but the neck's action is constant and asks for a goal 0.15 rad past the joint's
range. IST: kern_lehrer --referenz IST.json --laufnetz anschlag.onnx. SOLL: pollen_soll.py
MICRODUCK_RL anschlag.onnx SOLL.json --laeufe stehen.

What must hold (kern/docs/referenzvergleich.md, "Gelenkanschlag"): the stop alone holds the servo.
The robot stands in both simulators, the neck sits a little beyond its range in both (the stop is a
soft row in MuJoCo), and Kern's robot does not travel further than Pollen's.

The limits, and the measurements they come from (4.12.2026, velstand, neck goal 1.2 rad):
  * travel after the robot has settled (from second 4 to second 8): Kern at most 1 mm/s more than
    Pollen. Kern with the stop as a row of the step: 0.1 mm/s. Kern before, with the engine's rigid
    limit solved after the contacts: 14.6 mm/s - the floor's friction answered the servo's push.
  * the neck beyond its range: Kern within 1 mrad of Pollen. Kern: 1.6 mrad.
  * the neck's arrival in the stop (it drives in at 5.7 rad/s within the first 0.2 s): how far it
    goes beyond the range at most, Kern within 5 mrad of Pollen. Kern: 20.1 mrad.
Exit status 1 if one does not hold.
"""
import json
import math
import sys

LAUF = "stehen"
GELENK = "neck_pitch"
SETTLED = 4.0            # s
MEHR_WEG = 0.001         # m/s
TIEFE = 0.001            # rad
EINFAHREN = 0.005        # rad
AUFRECHT = 0.9           # the trunk's up axis along the world's (1: upright)


def numbers(doc, lower, upper, home, index):
    ticks = next(r for r in doc["laeufe"] if r["name"] == LAUF)["ticks"]
    dt = doc.get("kontroll_dt", 0.02)
    first = int(round(SETTLED / dt))
    a, b = ticks[first], ticks[-1]
    seconds = (len(ticks) - 1 - first) * dt
    angle = [t["gelenk"][index] + home for t in ticks[first:]]
    return {"aufrecht": min(1 - 2 * (t["q"][1] ** 2 + t["q"][2] ** 2) for t in ticks),
            "weg": math.hypot(b["p"][0] - a["p"][0], b["p"][1] - a["p"][1]) / seconds,
            "tiefe": sum(max(lower - x, x - upper) for x in angle) / len(angle),
            "einfahren": max(max(lower - t["gelenk"][index] - home, t["gelenk"][index] + home - upper) for t in ticks),
            "moment": sum(t["moment"][index] for t in ticks[first:]) / (len(ticks) - first)}


def main(argv):
    report = None
    if len(argv) == 5 and argv[3] == "--bericht":
        report = argv[4]
    elif len(argv) != 3:
        print(__doc__)
        return 2
    ist, soll = json.load(open(argv[1])), json.load(open(argv[2]))
    joints = [j["name"] for j in soll["gelenke"]]
    index = joints.index(GELENK)
    lower, upper = soll["gelenke"][index]["bereich"]
    home = soll["home"][index]
    i, s = numbers(ist, lower, upper, home, index), numbers(soll, lower, upper, home, index)
    checks = [
        ("Die Ente steht (Aufrichtung, kleinster Wert)", f"IST {i['aufrecht']:.3f}, SOLL {s['aufrecht']:.3f}", f"beide über {AUFRECHT}",
         i["aufrecht"] > AUFRECHT and s["aufrecht"] > AUFRECHT),
        ("Der Nacken sitzt im Anschlag (über dem Bereich)", f"IST {1000 * i['tiefe']:.2f} mrad, SOLL {1000 * s['tiefe']:.2f} mrad",
         f"beide über 0, Abstand höchstens {1000 * TIEFE:.0f} mrad", i["tiefe"] > 0 and s["tiefe"] > 0 and abs(i["tiefe"] - s["tiefe"]) <= TIEFE),
        ("Einfahren in den Anschlag (größte Tiefe über dem Bereich)", f"IST {1000 * i['einfahren']:.2f} mrad, SOLL {1000 * s['einfahren']:.2f} mrad",
         f"Abstand höchstens {1000 * EINFAHREN:.0f} mrad", abs(i["einfahren"] - s["einfahren"]) <= EINFAHREN),
        (f"Weg ab Sekunde {SETTLED:.0f}", f"IST {1000 * i['weg']:.2f} mm/s, SOLL {1000 * s['weg']:.2f} mm/s",
         f"IST höchstens {1000 * MEHR_WEG:.0f} mm/s über SOLL", i["weg"] - s["weg"] <= MEHR_WEG),
    ]
    lines = ["## Gelenkanschlag: ein Servo drückt sein Gelenk in den Anschlag", "",
             f"Lauf `{LAUF}`, Pollens Laufnetz, die Aktion des Nackens fest (Ziel hinter dem Anschlag). "
             f"Mittleres Motormoment am Nacken: IST {i['moment']:.3f} N·m, SOLL {s['moment']:.3f} N·m.", "",
             "| Prüfung | Wert | Grenze | Urteil |", "|---|---|---|---|"]
    for name, value, limit, ok in checks:
        lines.append(f"| {name} | {value} | {limit} | {'hält' if ok else '**hält nicht**'} |")
    text = "\n".join(lines) + "\n"
    print(text)
    if report:
        with open(report, "w") as f:
            f.write(text)
    return 0 if all(ok for _, _, _, ok in checks) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
