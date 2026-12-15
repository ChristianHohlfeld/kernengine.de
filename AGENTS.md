# Für KI-Agenten: wo wir stehen, was wir machen

Diese Datei liest jeder Agent zuerst, der an diesem Repository arbeitet. Wer einen Schritt fertig
macht, schreibt sie im selben Pull Request fort: was jetzt steht, was läuft, was als Nächstes kommt.
Stand: 15.12.2026 (nachmittags).

## Das Ziel

Chris' echte Micro Duck (Pollen Robotics' Entwurf, nachgebaut mit Feetech-HD-1910-Servos, 0,82 kg)
soll laufen und aufstehen, und sie soll weiter trainiert werden können. Kern ist der ganze Stack dafür:
Engine (C++20, Box3D), Simulation der Ente, Trainer (`kern_lehrer`), Roboter-Daemon (`kern_robotd`).
Trainiert wird genau nach Pollens Rezepten (`pollen-robotics/microduck_rl`, mjlab), 1:1.

## Arbeitsweise

- **Nicht raten.** Jede Zahl und jede Ursache kommt aus Pollens Quellen (festgenagelt in
  `tools/referenz/quelle.json`) oder aus einer Messung. Eine Vermutung ist keine Erklärung.
- **Sauber, nicht hacky.** Fertig heißt im Stack integriert, getestet, dokumentiert, CI grün.
- **Jeden Teilschritt einzeln mergen**, sobald er fertig ist. Ein Thema je Commit.
- **Rechenzeit nicht verbrennen.** Jedes Training hat ein Ende, das sich prüfen lässt. Das Ende kommt
  aus dem, was die Quelle ausliefert, nicht aus dem Maximum der Konfiguration. Ein Training, das
  festsitzt, wird abgebrochen und die Ursache gesucht.
- Tests werden nie aufgeweicht. Zahlen werden ehrlich berichtet, Ungeprüftes wird so genannt.

## Feste Regeln

- Box3D wird nur über `kern/third_party/box3d/kern-armature.patch` geändert.
- Kein Force-Push, nie direkt auf `main`. Gemergt wird nur bei grüner CI (Workflows CI, SpawnCity,
  Pollen-Referenz).
- Firmware und die Web-Dateien des Spiels SpawnCity werden nicht angefasst; neu konvertierte
  Artefakte kommen aus dem CI-Workflow `spawncity-konvert.yml`.
- Das Repository ist öffentlich: nichts über Netzwerk, Nutzer oder Schlüssel.

## Wie die Ente lernt (Überblick)

- Rezepte in `kern/src/lehrer/`: `velocity` (Laufen), `standup` (Aufstehen), `velstand` (das eine Netz:
  läuft, steht, fällt geschützt, steht auf; lernt durch Destillation vom Läufer und vom Aufsteher).
  Beschreibung: `kern/docs/lehrer.md`.
- Kollisionen der Ente je Rezept wie in Pollens Modell (`game::DuckCollisions`: `walking`, `standup`,
  `all`; `scene` ist Kerns ganze Ente für Studio und Roboter). `tools/referenz/kollisionen.py` prüft
  jedes Rezept Teil für Teil in der CI (`kern/docs/walker.md`).
- Belohnungen gegen Pollens Simulator und Formeln: `tools/referenz/aufstehen_soll.py`,
  `velstand_soll.py`, `belohnung_soll.py` (`kern/docs/referenzvergleich.md`).
- Trainiert wird auf dem Server mag (GPU). Der Dauerauftrag ist `kern/tools/mag-auftrag.json`, eine
  Folge von Stufen. mag holt jede veröffentlichte Version von `main` selbst, baut den Trainer und
  startet die Stufe. Was mag tut, steht alle zehn Minuten auf dem Zweig `mag/bericht`; geprüfte Netze
  liegen auf `netz/<aufgabe>-<lauf>-<runde>`, bestandene auf `netz/<aufgabe>-<servo>-bestanden`
  (`kern/docs/lehrer-mag.md`).
- Bestanden heißt: `kern_lehrer --eval` sagt `verdict: PASS`. Laufen: steht still, mindestens die
  halbe verlangte Geschwindigkeit (0,3 m/s) und Drehrate (0,8 rad/s), höchstens eine von 16 gestreuten
  Episoden mit Sturz. Aufstehen: aus Bauch-, Rücken-, Sitz-, Seiten- und Standlage und in neun von zehn
  gestreuten Episoden. velstand: beides.

## Stand

| Netz | Stand |
|---|---|
| Laufen, HD-1910 | **bestanden** (Lauf `ede63ecc`). Runde 19 500 ist in `kern_robotd` eingebaut (`kern/policies/velocity_hd1910.onnx`): 0,24 m/s bei 0,3, 0,79 rad/s bei 0,8, 0 von 32 Stürzen. |
| Aufstehen, HD-1910 | **trainiert auf mag** (Lauf `d19e217c`, seit 15.12.2026 auf Pollens Roboter des Rezepts, von null). Bestehen frühestens ab Runde 4000. Der Lauf davor (`402baa6f`) trainierte auf Kerns eigener Ente statt Pollens Modell und saß bei 9 von 64 fest; behoben in PR #143. |
| velstand, HD-1910 | **wartet**: zweite Stufe des Dauerauftrags. Sie startet, sobald der Aufsteher bestanden hat, als der bestandene Läufer, und ahmt Läufer und Aufsteher nach. Bestehen frühestens ab Runde 2500, höchstens 6000 Runden. |

`kern_robotd` fährt die Gangart `alpha`: Kerns HD-1910-Läufer und zum Aufstehen Pollens `alpha_stand`.
Der ist für XL330-Servos trainiert, nicht für die HD-1910. Im Studio und im Spiel wählt Details › Robot
(`components.controller.servos`: `xl330` Pollens Ente, `hd1910` Chris' Nachbau) Servos, Gewicht und die Netze dieses
Roboters auf einmal (`game::walker_policy_of`, Tabelle `kRobotNetworks` in `kern/src/game/walker_policy.cpp`).

## Als Nächstes

1. Sobald `netz/standup-hd1910-bestanden` existiert: das Netz als `kern/policies/standup_hd1910.onnx`
   in `kern_robotd` als `alpha_stand.onnx` der Gangart `alpha` einbauen, an Pollens Stelle
   (`kern/tools/kern_robotd_networks.S`, `tools/microduck_netze.py --check`, `kern/policies/README.md`,
   `kern/docs/roboter.md`), und in `kRobotNetworks` (Rolle `alpha_stand.onnx` für `hd1910`) samt
   `KERN_POLICIES` in `kern/web/studio/game.mjs`, damit Studio und Spiel denselben nehmen.
2. velstand auf mag beobachten. Bleiben die Prüfungen ab Runde 1500 hängen: Ursache messen, nicht bis
   6000 laufen lassen.
3. Hat velstand bestanden: als Gangart `velstand` und Voreinstellung in `kern_robotd`.
4. An der Hardware (Chris): die Ente wiegen (eingestellt 0,82 kg) und die Messfahrt mit einem Servo
   (`kern/docs/kalibrierung.md`); daraus das eigene Servomodell und ein Nachtraining.
