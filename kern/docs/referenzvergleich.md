# Referenzvergleich: Kern (IST) gegen Pollens Simulator (SOLL)

Die Micro Duck ist ein Roboter von Pollen Robotics. Ihre Policies wurden in Pollens Simulator
trainiert: MuJoCo mit dem Motormodell BAM. **Dieser Simulator ist das SOLL.** Kern simuliert
denselben Roboter mit Box3D, unverändert eingebunden. **Das ist das IST.**

Zwei verschiedene Solver rechnen nie dieselben Zahlen. Verlangt ist deshalb nicht Gleichheit auf das
Bit, sondern: Jede Abweichung ist **gemessen**, hat eine **Grenze**, und wo sie die Grenze noch nicht
einhält, steht das offen im Bericht. Niemand vermutet mehr, woran es liegt. Der Vergleich sagt es.

MuJoCo ist dabei **Prüfstand, nicht zweiter Physikkern**: Es läuft nur im Workflow
`Pollen-Referenz`, nie im Produkt. Kern hat genau eine Physik.

## Was läuft

| Seite | Wer rechnet | Aufruf |
|---|---|---|
| SOLL | Pollens eigener Code, unverändert: das MJCF, der BAM-Aufbau und die Policy-Schleife aus `scripts/infer_policy.py` von `microduck_rl`. Nur Fenster und Tastatur fehlen; eine Stelle ist berichtigt (BAMs Reibungsindex, siehe unten). | `tools/referenz/pollen_soll.py` |
| IST | Kern: dieselbe Ente wie im Studio und im Lehrer, Box3D. | `kern_lehrer --referenz ist.json --policies kern/third_party/microduck` |
| Vergleich | Grenzen aus `tools/referenz/toleranzen.json` | `tools/referenz/vergleich.py ist.json soll.json --policy velstand.onnx` |

Die Stände der Referenz sind in `tools/referenz/quelle.json` festgenagelt (microduck_rl, BAM,
MuJoCo). Der Workflow holt genau diese, baut Kern, rechnet beide Seiten **in jedem Lauf neu** und
legt `ist.json`, `soll.json` und `bericht.md` als Artefakt ab. Nichts wird zwischen Läufen behalten.

Alle Werte stehen in SI-Einheiten des echten Roboters. Kern rechnet die Ente in Box3D in anderen
Einheiten (siehe unten) und rechnet an genau einer Stelle zurück.

## Was verglichen wird

**1. Das Modell in Ruhe.** Home-Pose, Weltachsen. Hier gibt es keinen Solver und deshalb keine
Ausrede: Die Werte müssen bis auf die Rundung von 32-Bit-Zahlen gleich sein.

- Masse, Schwerpunkt und Trägheitstensor jedes Glieds, so wie **Box3D sie hält** (nicht wie der
  Import sie schrieb);
- Lage der Glieder, Gelenkpunkte, Gelenkachsen, Gelenkgrenzen, Home-Winkel;
- Gesamtmasse, Gesamtschwerpunkt und die Trägheit des ganzen Roboters um seinen Schwerpunkt.

**2. Die Policy allein.** 64 feste Beobachtungen gehen durch Kerns eingebautes Netz, durch Kerns
ONNX-Leser und durch onnxruntime. Die Aktionen müssen gleich sein.

**3. Ein Servo am Prüfstand.** Ein Gelenk, ein Arm mit Gewicht, waagrechte Achse. Pollens Aktuator
(derselbe Aufbau wie am Roboter) und Kerns Servogesetz (`lehrer::simulate_servo`) bekommen dieselben
Sollwerte: große und kleine Stufen, ein Chirp, Halten gegen die Schwerkraft, ein fast leerer Arm.
Verglichen wird der Winkel über die Zeit. **Erst wenn ein einzelnes Gelenk das SOLL trifft, lohnt
sich Arbeit am ganzen Roboter.** Derselbe Prüfstand läuft auch mit dem zweiten Servo, dem Feetech
HD-1910 (`hd1910_<lauf>`): `tools/referenz/hd1910_soll.py` stellt BAMs Fit aus
LuwuDynamics/xgoduck_rl (festgenagelt in `quelle.json`) mit BAMs Feetech-Regler in MuJoCo auf den
Prüfstand, so wie `bam/mjlab.py` ihn fürs Training aufbaut; Kern spielt dieselben Sollwerte mit
`hd1910_profile()` nach (es wählt den Servo am Dateinamen `pruefstand_hd1910_*.csv`).

**4. Der Roboter auf seiner Policy.** Stehen, Laufen mit zwei Kommandos, Drehen: dieselben
Kommandos auf beiden Seiten, `velstand.onnx`, Aktionen im Maßstab 1 wie im Training. Kontakt­
simulationen laufen nach wenigen Schritten auseinander, ein Vergleich Schritt für Schritt wäre
sinnlos. Verglichen wird, was der Roboter **tut**: Bleibt er stehen, wie schnell läuft und dreht er,
wie hoch steht der Rumpf, wie stark arbeiten Gelenke und Aktionen (Effektivwerte).

**5. Die Sohlen auf dem Boden.** Gemessen, noch ohne Grenzen: erst messen, dann ändern.

- die Hülle der Sohle auf beiden Seiten (größter Abstand der Hüllen, die Standfläche) und Pollens
  Kontaktparameter (Reibung, `condim`, `solref`, `solimp`, Löser-Optionen), so wie MuJoCo sie nach
  dem Laden hält;
- in jedem Lauf je Fuß: Anteil der Zeit am Boden, Zahl der tragenden Kontaktpunkte, Normalkraft,
  Druckpunkt und benutzte Fläche auf der Sohle, Eindringtiefe. Die Punkte stehen im Rahmen des
  Fußes in der Home-Pose, auf beiden Seiten gleich. Die Reibkraft gibt nur das SOLL aus; Box3D
  hält sie je Kontaktfläche, Kerns Schnittstelle gibt je Punkt nur die Normalkraft.
- je Fuß der Hebel gegen Verdrehen: Last der Punkte mal ihr Abstand vom Druckpunkt, je Newton. Mit
  Reibung an den Punkten ist das, mal Reibwert und Last, das Moment, das den Fuß am Drehen um die
  Hochachse hindert. Ein Punkt allein: 0.
- eine Sohle am Prüfstand: die linke Sohle allein unter 0,37 kg (das halbe Gewicht), eine Sekunde
  in Ruhe, dann ein Moment um die Hochachse, das um 0,02 N·m je Sekunde wächst. Wie sie liegt und
  bei welchem Moment sie sich dreht, ohne dass der Gang entscheidet, wie der Fuß steht.
- derselbe Prüfstand **in MuJoCo Warp**, dem Simulator, in dem Pollen trainiert (`sohle_warp`,
  `sohle_schieben_warp`): Das SOLL rechnet ihn mit `mujoco_warp` selbst auf der CPU, in den Ständen
  aus Pollens `uv.lock` (mujoco 3.10.0, mujoco-warp 3.8.1, warp-lang 1.12.0) und mit den Optionen
  des Laufrezepts (implicitfast, Pyramide, impratio 1, Newton mit 10 Iterationen); Kern mit den
  Kontaktpunkten, auf denen die Ente trainiert und läuft. Diese Prüfung hat Grenzen
  (`toleranzen.json`, Gruppe `sohle_warp`): tragende Punkte, Hebel, Moment bis 0,01 / 0,1 / 1 rad
  Verdrehung, Kraft bis 1 / 10 mm Rutschen.

**6. Auf Rollschuhen.** Gemessen, noch ohne Grenzen: die Rollen-Ente mit `roller.onnx` bei Kommando
0,6 m/s (voller Stick auf Rollen, `[pad_roller]`; das Netz aus Satz v10 fährt bei 0,4 und 0,2 m/s auf
den Lagern des Skripts nicht an - im SOLL 0,003 m in 8 s, in Kern 0,002 m), im SOLL so, wie `infer_policy.py --roller` sie laufen lässt (Szene `scene_rollers.xml`,
Lagerreibung 0,003 N·m je Rad, Start 13,5 mm höher, Aktionsmaßstab 0,8 aus Pollens Manifest). Der Weg
nach 4 und 8 s entscheidet, was Kerns Test `micro_duck_rolls_forward_on_its_skates` verlangen darf.

## Grenzen und Urteil

Jede Prüfung hat in `toleranzen.json` eine **Freigabegrenze** (`grenze`). Wo Kern sie heute nicht
einhält, steht daneben der **Stand heute** (`stand`): so weit ist Kern weg, weiter darf es nicht
werden.

| Urteil | Bedeutung | Workflow |
|---|---|---|
| ok | innerhalb der Freigabegrenze | grün |
| offen | über der Freigabegrenze, innerhalb des Stands: bekannte, bezifferte Abweichung | grün, Bericht sagt „Freigabe: NEIN" |
| FEHLER | über dem Stand, oder über der Grenze ohne Stand | rot |

Ein `stand` wird nur **enger** gestellt, nie weiter: Wer eine Abweichung verkleinert, zieht ihn
nach. Ist er an der Freigabegrenze angekommen, wird er gelöscht. Eine Freigabegrenze ändert man
nicht, um grün zu werden.

## Einheiten: die Ente ist in Box3D viermal so groß

Erin Catto schreibt in Box3Ds Handbuch: Box3D ist auf MKS-Einheiten abgestimmt, bewegte Körper
sollen **größer als 1 cm** sein, abgestimmt ist es auf bewegte Formen **zwischen 0,1 und 10 Metern**
([Box3D Overview](https://box2d.org/documentation3d)). Die Glieder der Ente sind 2 bis 4 cm groß:
über der harten Untergrenze, unter dem abgestimmten Bereich. Die Toleranzen des Solvers (Linear
Slop 5 mm, Speculative Distance 20 mm) sind feste Längen und wären ein Viertel eines Glieds.

Kern wählt deshalb für die Ente andere **Einheiten**: Länge ×4, Zeit ×2, Masse ×64. Die
Schwerkraft bleibt damit 9,81. Das ist ein Wechsel des Einheitensystems und keine andere Physik:
Der Test `physics_scale_is_a_unit_system` zeigt, dass ein frei hängendes Servo-Bein in 1-facher
und 4-facher Größe **Bit für Bit gleich** läuft. Umgerechnet wird an einer Stelle
(`game::kWalkerScale`, `scaled()` in `walker.cpp`). Box3Ds eigene Stellschraube
`b3SetLengthUnitsPerMeter` gilt für die ganze Welt und kommt nicht in Frage, weil in einem Level
Autos und Roboter zusammen vorkommen.

Für den ganzen Roboter beweist das der CI-Job „skala": Der Referenzlauf dieses Dokuments (IST), gebaut
in Skala 1, 4 und 16, ist **Bit für Bit gleich** – jedes Gelenk, der Rumpf, der Motorprüfstand, die
Sohlen, in jedem Tick (`tools/referenz/skala.py`, `docs/physics.md` „Die Skala ändert nichts").
Umgerechnet werden dafür auch die Größen des Lösers: Kontaktweichheit, Steifigkeit der
Gelenkbindung und Box3Ds feste Längen.

Was dabei **nicht** mitskaliert, sind Box3Ds feste Längen und Frequenzen. Genau das ist der Zweck:
In Einheiten des echten Roboters ist der Slop dann 1,25 mm statt 5 mm. Ob das Ergebnis stimmt,
entscheidet nicht diese Überlegung, sondern Teil 3 des Vergleichs, der in echten Einheiten misst.

## Offene Abweichungen

Der Bericht des letzten Laufs ist die Wahrheit (Artefakt `pollen-referenz`, `bericht.md`). Diese
Liste erklärt, was dahinter steht.

### Das Netz: velstand v7 (7.12.2026)

Seit dem 7.12.2026 vergleicht der Workflow mit **velstand v7**, Pollens offiziellem Laufnetz
(`kern/third_party/microduck/README.md`); v8 wurde zurückgenommen. Die Tabellen weiter unten mit
älterem Datum sind mit v8 gemessen. Mit v7 (Lauf vom 7.12.2026, IST / SOLL):

| Lauf | IST | SOLL |
|---|---|---|
| vor_0.2 | läuft nicht (0,0001 m/s) | läuft nicht (0,0000 m/s) |
| vor_0.4 | 0,2083 m/s | 0,2085 m/s |
| drehen_1.0 | 0,8209 rad/s | 0,8271 rad/s |
| vor_0.4_spiel | 0,2083 m/s | 0,2080 m/s |
| drehen_1.0_spiel | 0,6427 rad/s | 0,7027 rad/s |
| vor_0.4_studio | 0,2052 m/s | 0,2046 m/s |
| drehen_1.0_studio | 0,0122 rad/s | 0,0126 rad/s |

**Gefüttert wie im Spiel und auf dem Roboter (`_studio`).** Pollens Skript gibt dem Netz das
Kommando sofort, die Gelenkgeschwindigkeiten des laufenden Schritts und die IMU 5 ms alt. Das Spiel
und `robotd` geben das Kommando durch die EMA des Daemons (`cmd_alpha` 0,2 je Takt), die
Gelenkgeschwindigkeiten einen Takt alt wie im Training (`microduck_velocity_env_cfg.py`:
`joint_vel` mit `delay_min_lag = delay_max_lag = 1`) und Lage und Gyro, wie sie sind. Die zwei Läufe
mit Endung `_studio` rechnen beide Seiten so (`tools/referenz/pollen_soll.py`, `STUDIO_CMD_ALPHA`;
`kern_lehrer --referenz`, `Lauf.studio`). Unter diesem Futter dreht v7 aus dem Stand **nicht**:
Pollens eigener Lauf 0,0126 rad/s auf 1,0 rad/s, Kerns 0,0122. Das Drehen der Ente im Studio und das
Ballspiel mit v7 folgen daraus (`docs/walker.md` Abschnitte 6 und 9).

### Erledigt

**Rotorträgheit.** Pollens Motormodell rechnet die Trägheit des Servo-Rotors durch das Getriebe
mit: 0,0018 kg·m² je Gelenk (MuJoCo: `armature`), das Hundertfache der Trägheit eines Glieds. Als
Scheibe auf dem Glied machte sie den ganzen Roboter um x, y und z 4,2-, 5,3- und 14-mal zu träge.
Heute ist sie ein Zustand des Drehgelenks (`JointComponent::armature`, Box3D-Patch
`kern/third_party/box3d/kern-armature.patch`): Die Trägheit des ganzen Roboters ist 1,000 / 1,000 /
1,000 des SOLL.

**Motor.** Kern rechnet Pollens BAM-Gesetz (`game::ServoMotor`, Modell `xl330-m6`,
`servo_motor_step`). Am Prüfstand liegt der Winkel eines Gelenks im Mittel 0,005 rad neben dem SOLL
(vorher 0,05), Grenze 0,02. Kleine Stufen von 0,05 rad: SOLL 0,027 rad Ausschlag, Kern 0,028.

**„Gelenkzittern im Stand“ war ein Messfehler.** Gemessen waren 0,105 rad/s gegen 0,006 im SOLL.
Die Bewegung saß in den vier Kopfgelenken und begann nach 4 s: Der Daemon des Roboters lässt die
Ente sich umsehen, wenn sie 2 s still steht (`GameWorld::idle_walker`). Pollens Simulator hat das
nicht. Die Referenzläufe halten den Kopf jetzt gerade (`walker_look` in `kern_lehrer --referenz`).
Damit: Gelenkgeschwindigkeit 0,0057 gegen 0,0060 rad/s, Gelenkwinkel um Home 0,0428 gegen 0,0447.
Beides innerhalb der Freigabegrenze.

**So rechnet Pollens Simulator - und Kern jetzt auch (3.12.2026).** Die drei großen Abweichungen
(der Rumpf stand zu still, kleine Kommandos liefen nicht an, Laufen und Drehen zu langsam; früher
B1 bis B3) hatten eine gemeinsame Ursache: Kern hat andere Gleichungen gelöst als MuJoCo. Gemessen
wurde das mit drei Werkzeugen: Pollens Aktionen in Kern nachgespielt (offener Kreis, Bahn gegen
Bahn), die Streuung beider Simulatoren (neun Läufe mit 0,1 mm anderer Starthöhe: das SOLL streut
1 bis 2 %) und BAMs Reibungsbudget Tick für Tick. Was MuJoCo rechnet, steht in seinem Quelltext
(3.10.0, `engine_collision_convex.c`, `engine_core_constraint.c`); Kern rechnet es für den Roboter
jetzt genauso (`docs/physics.md` Abschnitt 5a, Box3D-Patch `KERN: contact points`, `soft contact`,
`tree`):

1. **Kontaktpunkte der Sohle.** MuJoCo stellt ein Netz nicht mit einer Fläche auf eine Ebene. Seine
   Regel (`mjc_PlaneConvex`): der tiefste Eckpunkt der konvexen Hülle, gefunden durch Bergsteigen
   entlang der Hüllenkanten ab Ecke 0, dazu höchstens zwei seiner Nachbarn, die unter der Ebene
   liegen und mindestens 0,3 × Hüllradius (10,65 mm) vom ersten Kontakt entfernt sind. Der Bericht
   prüft die Regel an jedem Kontaktpunkt des SOLL (Abschnitt 5). Beim Laufen steht der Fuß damit
   in 65 bis 87 % seiner Bodenzeit auf einem einzigen Punkt und dreht frei darauf.
2. **Kontaktgesetz.** Je Punkt eine Reibungspyramide aus vier Kanten e = n ± μ t; jede Kante ist
   eine Kraft f ≥ 0 mit R f = aref − a, aref = −b v + k d(r) r. k und b kommen aus `solref`
   (0,02 s, 1), die Impedanz d(r) aus `solimp` (0,9 bis 0,95 über 1 mm), R = 2 μ² (1 + μ²) (1 − d) /
   (d m) mit der Punktmasse m = 1 / `body_invweight0` (Knöchel: 5,943 1/kg). Die Kraft wirkt auf
   die *gelenkige* Trägheit des ganzen Roboters, nicht auf die 30 g des Fußes.
3. **Gelenkreibung.** BAMs Reibungsbudget ist in MuJoCo eine weiche Zeile auf der Gelenkgeschwindigkeit
   (`frictionloss`, von Pollen steif gestellt: `BAM_STIFF_SOLREF_FRICTION`), in derselben Lösung wie
   die Kontakte.
4. **Ein Schritt.** MuJoCo löst Gelenke, Kontakte und Reibung einmal je 5-ms-Schritt aus dem Zustand
   am Schrittanfang und ändert dann das Tempo einmal (halbimplizites Euler). Kern hat dieselben
   Kräfte vorher in 64 Teilschritten gelöst: glatter und physikalisch genauer, aber nicht das, worauf
   die Policies trainiert sind. Erst mit dem einen Schritt stimmen das Wiegen im Stand und der
   Sohlen-Prüfstand.
5. **Die Last am Gelenk.** BAMs Reibung wächst mit der Last, die ein Getriebe trägt. Kern liest sie
   als Impulsbilanz des Teilbaums hinter dem Gelenk (`World::joint_inertial_torque`). Dort lag ein
   eigener Fehler: Die Suche nach dem Teilbaum hielt die Gelenke, die nur eine Kollision abschalten
   (zwischen Rumpfschale und Beinen), für Verbindungen und nahm dann nur das eine Glied hinter dem
   Gelenk. Gefunden am Servoprotokoll (Abschnitt 7 des Berichts), behoben.
6. **Alles, was den Boden berührt.** Sohlen, Gehäuse, Schalen, Schnabel und die Reifen der
   Rollschuhe berühren nach demselben Gesetz, jedes Glied mit seiner eigenen Punktmasse
   (`body_invweight0`). Die Reifen stehen wie die Sohlen auf den Punkten, die MuJoCo findet (je Rad
   einer), und ihre Lager haben die Reibung des Skripts (0,003 N·m, als `frictionloss`-Zeile mit der
   Weichheit der Radgelenke).
7. **Der Vergleich selbst.** Pollens Skript startet den Roboter 8 mm über dem Stand (Rumpf auf
   0,125 m), gibt das Kommando als Sprung und der Policy die Gelenkgeschwindigkeit des laufenden
   Ticks. Kerns Referenzlauf tut jetzt dasselbe (`GameWorld::set_walker_script_timing`, Start in
   `kern_lehrer --referenz`); das Spiel und der Roboter behalten die Glättung des Kommandos und die
   einen Tick alte Gelenkgeschwindigkeit des Trainings.

Die Zahlen, mit denen MuJoCo dabei rechnet und die nur es selbst kennt (Hüllen mit Kantengraph,
`body_invweight0`, `dof_invweight0`, `solref`, `solimp`), stehen in
`kern/third_party/microduck/mujoco_constants.json`. `tools/referenz/simulatorwerte.py` schreibt die
Datei aus dem SOLL, der Importer liest sie, und der Workflow prüft sie in jedem Lauf gegen den
Simulator. Der Bericht prüft außerdem, was Kern daraus macht (Abschnitt 1: Kontaktgesetz je Form,
Gelenkreibung als Zeile).

### Kontaktpunkte wie im Training: MuJoCo Warp (7.12.2026)

Pollens SOLL-Skript (`scripts/infer_policy.py`) rechnet mit MuJoCo auf der CPU. **Trainiert** wird aber
in mjlab, und mjlab rechnet mit **MuJoCo Warp** (`mjlab/sim/sim.py`; Pollens `uv.lock`: mujoco-warp
3.8.1). Kontaktgesetz, Pyramide, `solref`, `solimp` und `body_invweight0` sind dort dieselben
(`constraint.py`, `_efc_row` und die Pyramide: R = 2 μ² (1 + μ²) (1 − d) / (d m), Zeile für Zeile
gelesen). Die Kontaktpunkte eines Netzes auf der Ebene sind es **nicht**:

| | MuJoCo (CPU, `mjc_PlaneConvex`) | MuJoCo Warp (`plane_convex`) |
|---|---|---|
| Punkte | der tiefste Eckpunkt und höchstens zwei seiner **Nachbarn**, die unter der Ebene liegen und ≥ 10,65 mm vom ersten entfernt sind | bis zu **vier** Eckpunkte unter der Ebene, höchstens 1 mm über dem tiefsten: der tiefste, der am weitesten von ihm, der am weitesten von deren Linie, der am weitesten von den beiden anderen Seiten des Dreiecks |
| beim Laufen | der Fuß steht in 65 bis 87 % seiner Bodenzeit auf **einem** Punkt und dreht frei darauf | der Fuß steht auf 3 bis 4 Punkten über die ganze Sohle |

Damit hält ein Fuß im Training anders gegen Verdrehen, Kippen und Rutschen als im CPU-Simulator. Kern
rechnet die Sohlen deshalb jetzt mit Warps Regel (Box3D-Patch `KERN: contact points`, `band` > 0;
`game::ContactModel::band` 1 mm). Gemessen in Kern mit Pollens `velstand.onnx` (Kern IST, MuJoCos Regel
→ Warps Regel):

| Lauf | MuJoCos Regel | Warps Regel |
|---|---|---|
| tragende Punkte je Fuß am Boden, Laufen | 1,3 bis 1,5 | 3,4 bis 3,6 |
| drehen_1.0: Drehrate (Kommando 1,0 rad/s) | 1,326 rad/s | 1,020 rad/s |
| drehen_1.0_spiel | 1,222 | 1,016 |
| vor_0.2: Laufgeschwindigkeit | 0,0725 m/s | 0,0874 m/s |
| vor_0.4 | 0,1712 | 0,1689 |
| vor_0.4_spiel | 0,1861 | 0,1878 |
| Sohlen-Prüfstand: Moment bei 0,01 / 0,1 / 1 rad | 0,0072 / 0,0231 / 0,0396 N·m | 0,0084 / 0,0272 / 0,0526 N·m |

Pollens Netz dreht mit Warps Punkten fast genau so schnell, wie es soll (1,02 auf 1,0); mit MuJoCos
Punkten dreht es 33 % zu schnell, in Kern wie im CPU-SOLL (1,31 bis 1,35). Auch das spricht dafür, dass
es auf Warps Punkten trainiert ist.

Der Vergleich der Läufe gegen das CPU-SOLL bleibt Äpfel mit Äpfeln: `kern_lehrer --referenz` nimmt für
den ganzen Roboter MuJoCos Regel (`game::use_cpu_mujoco_contacts`, Modellname mit `@mujoco`);
`--kontakte warp` rechnet dieselben Läufe mit Warps Regel. Dass Kerns Warp-Regel die von Warp ist,
prüft der Sohlen-Prüfstand in Warp selbst (oben, Teil 5).

Die **Reifen** der Rollschuhe sind in Pollens Modell ebenfalls Netze, also rechnet Warp auch sie mit
bis zu vier Punkten. Mit Warps Regel rollte `roller.onnx` (bis Satz v9) in Kern 0,30 m in 8 s statt 1,1 m (Test
`micro_duck_rolls_forward_on_its_skates` verlangt 0,3 m). Ohne Prüfstand in Warp ist das nicht
geprüft; die Reifen bleiben deshalb bei MuJoCos Regel, bis einer es ist.

**Reibung.** Pollens Sohlen haben `priority` 1 (`FULL_COLLISION`): MuJoCo nimmt dann die Reibung der
Sohle allein, der Boden zählt nicht, und der Zufallswert des Trainings (0,7 bis 1,3) ist die Reibung.
Kern nahm die Wurzel aus Sohle mal Boden, also 0,84 bis 1,14. Jetzt: `ColliderComponent::priority`,
die Sohlen 1. Am Referenzlauf ändert das nichts (Sohle und Boden 1).

### Wo das SOLL nicht Pollens Skript ist, wie es ist

An einer Stelle, und sie ist im SOLL-Skript vermerkt (`pollen_soll.py`, `run`). BAMs Regler für die
CPU (`bam/mujoco.py`, Stand 62bd8ce) zieht die eigene Reibung eines Gelenks aus dessen Last ab,
indem er `efc_id` mit der Gelenknummer vergleicht. `efc_id` einer Reibungszeile ist aber die Nummer
des Freiheitsgrads, und hinter dem freien Gelenk des Rumpfs liegen beide um fünf auseinander: Die
Beine behalten ihre eigene Reibung in der Last, den übrigen Servos wird die eines anderen Gelenks
abgezogen. BAMs Aktuator für das Training (`bam/mjlab.py`, `_dof_friction_force`) nimmt die Nummer
des Freiheitsgrads, und am Prüfstand des Modells (ein Gelenk, Nummer 0) ist beides gleich. Die
Policies sind also mit dem richtigen Index trainiert, und das SOLL rechnet mit ihm. Was dieselben
Läufe mit dem Regler geben, wie er ausgeliefert ist, steht daneben (Bericht, Abschnitt 7): Laufen
0,070 statt 0,072 m/s, Drehen 1,29 statt 1,35 rad/s, auf Rollschuhen 0,142 statt 0,162 m/s.

Gegen dieses SOLL lokal gemessen (IST / SOLL, Stand `versuch/mujoco-schritt`):

| Prüfung | vorher (gegen das SOLL von damals) | jetzt | Grenze |
|---|---|---|---|
| 0,2 m/s: Laufgeschwindigkeit | 0,000 / 0,070 | 0,0695 / 0,0721 | 10 % |
| 0,4 m/s: Laufgeschwindigkeit | 0,139 / 0,170 | 0,1646 / 0,1695 | 10 % |
| Drehen: Drehrate | 0,77 / 1,29 | 1,332 / 1,350 | 10 % |
| Stehen: Gelenkgeschwindigkeit | 0,0045 / 0,0060 | 0,0055 / 0,0060 | 20 % |
| Stehen: Rumpfdrehung | 0,0018 / 0,041 | 0,0387 / 0,0413 | 25 % |
| Rumpfhöhe Stehen / 0,2 / 0,4 / Drehen | bis 7 mm zu tief | auf 0,5 mm | 3 mm |
| Rollschuhe: Weg in 8 s | 0,11 / 1,05 m | 1,157 / 1,181 m | 10 % |
| Aufheben (`alpha_ground_pick`): tiefster Punkt der Schnabelspitze | | 27,6 mm nach 2,36 s / 27,7 mm nach 2,32 s; 81,2 / 80,4 mm vor dem Start | (gemessen) |
| home bis zum Umkippen (1,06 s), Tick für Tick | | Gelenke auf 0,17 mrad (Effektivwert), Rumpf auf 0,21 mm | (gemessen) |
| home danach: Rumpfhöhe, Drift, Gelenkwinkel | 4 Zeilen über der Schranke | 1,4 mm, 0,0 mm, 5,6 % | 3 mm, 20 mm, 15 % |
| Sohlen-Prüfstand: Einsinken | 0,31 / 0,167 mm | 0,167 / 0,167 mm | |
| Sohlen-Prüfstand: Drehmoment bei 0,01 / 0,1 / 1 rad | | 0,0072 / 0,0231 / 0,0396 gegen 0,0073 / 0,0232 / 0,0397 N·m | |

Die Ente läuft dabei in den Maßstäben 1, 4 und 16 Bit für Bit gleich. Dafür nehmen Körper, die so
integriert werden, nicht mehr an Box3Ds kontinuierlicher Kollision teil: Sie griff bei 2 mm
Sohlenweg je Schritt ein, was es in MuJoCo nicht gibt.

### Mit Getriebespiel, wie trainiert

Pollens Policies sind auf einem Modell mit Getriebespiel trainiert: hinter jedem Servogelenk ein
zweites Scharnier mit ±1° (`robot_*_backlash.xml`). Pollens Testszene hat es nicht, deshalb liefen
die Referenzläufe bisher ohne. Jetzt rechnen beide Seiten fünf Läufe zusätzlich mit Spiel
(`scene_backlash.xml`; in Kern `docs/physics.md` 5a). Pollens Skript liest dabei die Motorseite
des Spiels (Regelkreis und Beobachtung); Kerns Referenzlauf tut dasselbe
(`set_walker_script_timing`), sonst liest Kern wie das Training am Glied.

| Mit Spiel (IST / SOLL) | Wert | Grenze |
|---|---|---|
| home_spiel bis zum Umkippen (0,78 s): Spielwinkel je Servo, Tick für Tick | Effektivwert der Abweichung 0,010°, größte 0,064°; größter Ausschlag 1,248° / 1,249° | (gemessen) |
| home_spiel: Gelenkwinkel, Tick für Tick; Rumpf | 0,18 mrad; 0,14 mm | (gemessen) |
| stehen_spiel, Mittel aus 9 Läufen: Gelenkgeschwindigkeit, Rumpf-Drehgeschwindigkeit | 0,0049 / 0,0049; 0,0319 / 0,0321 | 20 %, 25 % |
| vor_0.4_spiel: Laufgeschwindigkeit | 0,1763 / 0,1804 m/s | 10 % |
| drehen_1.0_spiel: Drehrate | 1,186 / 1,231 rad/s | 10 % |
| aufheben_spiel: tiefster Punkt der Schnabelspitze | 21,5 mm nach 2,42 s / 21,5 mm nach 2,42 s; 76,3 / 75,5 mm vor dem Start, 9,4 / 9,1 mm seitlich | (gemessen) |
| aufheben_spiel: Schnabelspitze, Tick für Tick (Weg im SOLL 207 mm) | Effektivwert der Abweichung 2,1 mm, größte 8,9 mm | (gemessen) |

Was das Spiel in Pollens Simulator ändert: Laufen bei 0,4 m/s Kommando 0,180 statt 0,169 m/s,
Drehen 1,23 statt 1,31 rad/s, und beim Aufheben kommt die Schnabelspitze 6 mm tiefer (21,5 statt
27,7 mm): Die Gelenke geben unter dem vorgebeugten Körper nach. Das Aufheben ist mit Spiel trainiert
(`Mjlab-GroundPick-Flat-Backlash-MicroDuck`: Absenken bis Phase 0,375, unten bis 0,425, dann hoch
mit 10 bis 40 g im Schnabel).

### Rückwärts

Auf das Kommando −0,2 m/s läuft Pollens velstand nicht rückwärts: Der Roboter bleibt stehen, im
SOLL (0,000 m in 8 s, mit Spiel 0,002 m) wie in Kern (0,001 und 0,003 m). Beide Seiten rechnen die
Läufe `rueck_0.2` und `rueck_0.2_spiel` mit; ein Kommando, auf das das SOLL nicht läuft (unter einem
Zwanzigstel davon), wird wie Stehen beurteilt (Drift am Ort).
Für Kerns Autonomie heißt das: Der „Schritt zurück“, mit dem die nachgebaute Ballsuche einen aus
dem Bild geratenen Ball wiederfinden will, ist eine Bewegung, die das Netz nicht hat. In der alten
Physik ging die Ente dabei zurück; das war falsch.

Auf das Kommando „rückwärts 0,2“ geht Pollens Netz nicht: Der Roboter steht. Seine Gelenke haften
und rutschen dann wie im Lauf „stehen“, die Gelenkgeschwindigkeit eines einzelnen Laufs ist ein paar
Rucke (mit Spiel 0,0004 bis 0,0008 rad/s über neun Starts in Kern, also von selbst um das Doppelte
verschieden). Beide Läufe werden deshalb wie „stehen“ aus neun Starthöhen gerechnet. Gemessen wird,
wie weit Kerns Mittel **außerhalb der Spanne** von Pollens neun Einzelläufen liegt (relativ zu Pollens
Mittel; innerhalb: 0). Der Abstand zweier Mittelwerte sagt dort nichts: Pollens eigene Läufe streuen
mit Spiel von 0,0004 bis 0,0043 rad/s (Mittel 0,0014), Kerns von 0,0004 bis 0,0008 (Mittel 0,0005).
Das gilt für alle Läufe, die aus neun Starthöhen gerechnet werden.

### Teilschritte

Der Roboter wird einmal je Physikschritt gelöst (`docs/physics.md` 5a). Box3Ds Teilschritte halten
danach nur noch seine Gelenke zusammen, während integriert wird, und tragen alles andere in der Welt
(Bälle, Socken). Wie viele es braucht, ist gemessen (IST je Zahl der Teilschritte gegen dasselbe
SOLL):

| | SOLL | 64 | 16 | 8 | 4 |
|---|---|---|---|---|---|
| vor_0.4: Laufgeschwindigkeit (m/s) | 0,1692 | 0,1641 | 0,1638 | 0,1636 | 0,1636 |
| drehen_1.0: Drehrate (rad/s) | 1,313 | 1,318 | 1,327 | 1,338 | 1,329 |
| vor_0.4_spiel: Laufgeschwindigkeit (m/s) | 0,1804 | 0,1763 | 0,1790 | 0,1780 | 0,1772 |
| drehen_1.0_spiel: Drehrate (rad/s) | 1,231 | 1,186 | 1,168 | 1,188 | 1,176 |
| rollen_0.4: Tempo (m/s) | 0,1620 | 0,1596 | 0,1596 | 0,1603 | 0,1585 |
| home bis zum Umkippen: Gelenkwinkel, Tick für Tick (mrad, Effektivwert der Abweichung) | | 0,299 | 0,299 | 0,298 | 0,32 |
| aufheben_spiel: tiefster Punkt der Schnabelspitze (mm) | 21,5 | 21,5 | 21,7 | 21,7 | 21,4 |
| Prüfungen außerhalb der Grenze | | 0 | 0 | 0 | 1 (home: Gelenkgeschwindigkeit 22 %, Grenze 20 %) |
| Rechenzeit des Referenzlaufs (ein Kern) | | 88 s | 26 s | 15 s | 11 s |

Mit 64, 16 und 8 Teilschritten ist der Vergleich derselbe; die Unterschiede haben keine Richtung und
liegen in der Streuung des SOLL (nächster Abschnitt). Mit 4 fällt eine Prüfung. Kern rechnet die
Ente mit 16 (`kWalkerSubsteps`), dem doppelten Abstand zur kleinsten Zahl, die besteht. Die 64 stammen aus
der Zeit, als die Rotorzeilen der Servos noch über die Teilschritte konvergieren mussten.

### Wie weit die Zahlen von selbst wandern

- **Stehen.** Die Gelenkgeschwindigkeit des stehenden Roboters ist Haften und Gleiten der Knöchel
  und Knie: wenige kurze Rucke je Sekunde. Der Effektivwert über 6 s wandert von Lauf zu Lauf, auf
  beiden Seiten: neun Läufe, je 0,1 mm höher gestartet, geben im SOLL 0,0052 bis 0,0062, in Kern
  0,0045 bis 0,0059. Eine Grenze von 20 % gegen einen einzelnen Lauf ist enger als diese Streuung.
  Beide Seiten rechnen deshalb die neun Läufe in jedem Vergleich mit („streuung“), und die vier
  Effektivwerte des Stehens werden am Mittel geprüft, mit den Grenzen wie zuvor; die Einzelwerte
  stehen in der Anmerkung. Mittel: 0,0050 / 0,0058 (13 %); mit Spiel 0,0049 / 0,0049.
- **Drehen auf der Stelle.** Wohin der Rumpf beim Drehen wandert, ist Haften und Gleiten der Sohlen:
  Ein Lauf, 0,1 mm höher gestartet, endet anderswo. Gemessen (8.12.2026, velstand v7, neun Starthöhen
  je Seite), Drift mit Spiel im SOLL 0,074 bis 0,122 m, in Kern 0,081 bis 0,116 m; ohne Spiel 0,045
  bis 0,055 und 0,039 bis 0,053 m. Ein einzelner Lauf lag in Kern 2,1 cm über dem einzelnen des SOLL
  (0,105 gegen 0,085 m), über der Grenze von 2 cm - im Mittel der neun Läufe sind es 1,8 mm (0,0910
  gegen 0,0892 m), die Drehrate 0,668 gegen 0,681 rad/s (1,9 %). „drehen_1.0“ und
  „drehen_1.0_spiel“ werden deshalb wie „stehen“ aus neun Starthöhen gerechnet; Drift und Drehrate
  werden am Mittel geprüft, mit den Grenzen wie zuvor. Dass sich die Drift mit Spiel verdoppelt,
  tun beide Simulatoren gleich.
- **Das SOLL ist nicht auf jeder Maschine dasselbe.** Zwei Läufe desselben Workflows auf demselben
  Commit ergaben im SOLL eine Drehrate von 1,3498 und von 1,3130 rad/s (Laufen 0,1695 und 0,1692,
  Rollschuhe 1,181 und 1,182 m). Kerns Werte sind in beiden Läufen dieselben, Bit für Bit. Woran es
  im SOLL liegt, ist nicht untersucht (naheliegend: die Rechenkerne von onnxruntime oder MuJoCo je
  Prozessor). Für die Grenzen heißt das: Unter etwa 3 % ist ein Unterschied zum SOLL beim Laufen und
  Drehen nicht mehr von dessen eigener Streuung zu trennen.

### Wo zwei Läufe auseinandergehen

`kern_lehrer --referenz … --aktionen soll.json` spielt die Aktionen des SOLL in Kern nach, ohne Netz
(offener Kreis); `tools/referenz/auseinander.py` legt die beiden Läufe Tick für Tick nebeneinander
(Kurs, Weg, Gelenke, Spiel, BAMs Last te, Sohlenlast), mit `--servos N` je Tick den Servo, dessen
Last am weitesten abweicht. Die CI rechnet es in jedem Lauf (Abschnitt „Open loop“ der
Zusammenfassung). Nachgespielt mit Kerns eigenen Aktionen gibt Kern seinen Lauf Bit für Bit wieder.

Gemessen (8.12.2026): Gelenke und Spiel liegen in den ersten 0,5 s auf 0,1 mrad beieinander, BAMs
Last auf 0,0002 N·m - mit Spiel wie ohne. Auseinander gehen die Läufe an den Sohlen: Die Last eines
Knöchels springt von Tick zu Tick zwischen etwa 0,015 und 0,04 N·m, je nachdem, auf wie vielen Punkten
die Sohle gerade steht (MuJoCos Regel: einer bis drei), und das in beiden Simulatoren, aber nicht in
denselben Ticks. Ab da laufen die Läufe auseinander (Kurs über 0,01 rad meist nach 0,7 bis 1,3 s, im
Stand mit Spiel nach 7,4 s); beim Drehen fällt der Roboter im offenen Kreis nach etwa 2 s, weil keine
Policy mehr gegenhält. Einzelne Läufe sind deshalb
nicht vergleichbar, nur ihre Mittel (oben, „Wie weit die Zahlen von selbst wandern“).

### Gelenkanschlag

In den Läufen oben berührt nur der Lauf auf Rollschuhen einen Gelenkanschlag (Hüfte, 8 bis 15 mrad).
Dass Kern den Anschlag anders löste als MuJoCo, fiel deshalb erst in der Gegenrichtung auf: Netze,
die in Kern trainiert waren, glitten in Kern mit 2 cm/s über den Boden und standen in Pollens
Simulator still. Die Ursache steht in `docs/physics.md` (Gelenkanschlag): Der Anschlag war keine
Zeile des Schritts, die Bodenreibung antwortete auf einen Servo, der in den Anschlag drückt.

Seitdem läuft ein eigener Vergleich mit: derselbe Lauf „stehen“, aber mit einem Netz, das den Nacken
fest hinter seinen Anschlag kommandiert (`tools/referenz/anschlag_netz.py` macht es aus Pollens
Laufnetz; nur eine Ausgabe der letzten Schicht ist ersetzt). **Beide Simulatoren laden dieselbe
Datei**: Kern mit `kern_lehrer --referenz --laufnetz`, Pollens Skript mit `--laeufe stehen`.
`tools/referenz/anschlag.py` prüft: Die Ente steht in beiden, der Nacken sitzt in beiden hinter
seinem Bereich (höchstens 1 mrad Unterschied), er fährt in beiden gleich weit über den Anschlag
hinaus, wenn er mit 5,7 rad/s ankommt (höchstens 5 mrad Unterschied), und Kerns Ente wandert
höchstens 1 mm/s weiter als Pollens. Gemessen in Kern: 0,1 mm/s (vorher 14,6 mm/s), Nacken in Ruhe
1,6 mrad und beim Einfahren 20,1 mrad hinter dem Anschlag.

Ein weicher Anschlag gibt nach, wenn ein Gelenk hineingeworfen wird. Zwei Tests, die mit Box3Ds
harter Grenze höchstens 20 mrad erlaubten, messen jetzt beim geworfenen Roboter bis 63 mrad und in
der Rolle über den Rücken 99 mrad; ihre Grenzen (120 und 150 mrad) stehen mit diesen Messwerten im
Test.

Am Vergleich oben ändert die neue Zeile zwei Läufe, beide bleiben weit in ihren Grenzen: Auf
Rollschuhen liegt der Weg nach 8 s jetzt 0,2 % neben dem SOLL (vorher 1,0 %), die
Gelenkgeschwindigkeit 1,2 % (vorher 3,0 %).

### Gegenrichtung: ein in Kern trainiertes Netz in Pollens Simulator

Dieselbe Netzdatei läuft in beiden Simulatoren: in Kern mit `kern_lehrer --referenz --laufnetz`, in
Pollens Simulator mit `pollen_soll.py … --laeufe … [--wie-training]`. Drei Dinge musste dieser
Vergleich erst richtigstellen. Jedes ist gemessen.

**1. Der Gelenkanschlag** (oben): ein Fehler in Kern, behoben.

**2. Wann das Skript Gyro und Lage liest.** Pollens `infer_policy.py` nimmt die Drehrate aus
MuJoCos Sensordaten und die Lage des Rumpfs aus `xquat`. Beides rechnet ein Schritt aus, *bevor* er
die Körper bewegt: Nach dem Schritt sind diese Werte einen Physikschritt (5 ms) alt, die
Gelenkwinkel aus `qpos` aber aktuell. Kerns Vergleichsmodus (`set_walker_script_timing`) gab Gyro
und Lage aktuell. Jetzt gibt er sie wie das Skript. In ruhigen Läufen fällt das nicht auf, bei
heftiger Bewegung schon: Die Abweichung der beobachteten Drehrate in den ersten 25 Ticks sinkt im
Lauf „drehen_1.0“ von 0,44 auf 0,04 rad/s, die der Schwerkraftrichtung von 0,021 auf 0,001, in
allen Läufen um das 5- bis 20-Fache. Das betrifft nur den Vergleichsmodus: Im Spiel, im Lehrer und
auf dem Roboter liest die Policy Gyro und Lage, wie sie sind.

**3. Was miteinander kollidiert.** Pollens Testszene (`scene.xml`) lässt Rumpf, Hüften, Beine und
Kiefer des Roboters auch **gegeneinander** stoßen, mit Reibung. Das Lauftraining (mjlab,
`robot_walk.xml`) lässt den Boden nur die Sohlen berühren und von den eigenen Teilen nur Akkuhalter
und Unterschenkel aneinander stoßen (unten, „Was beim Laufen-Lernen kollidiert“). Pollens eigenes Netz
berührt sich in den Läufen oben nicht selbst; ein Netz, das
ein Bein weit eindreht, reibt in der Testszene mit dem Bein am Rumpf (im Versuch 3,6 N) und bleibt
hängen. Das ist ein Unterschied zwischen Pollens Testszene und Pollens Training, kein Unterschied
der Physik. Die Tabelle unten ist mit einem Schalter gemessen, der in Pollens Simulator alles außer
den Sohlen abschaltete (`--nur-sohlen`, bis 14.12.2026): Das hielt man für das Trainingsmodell. Es
ist es nicht ganz – im Training stoßen auch Akkuhalter und Unterschenkel an. Der Schalter heißt jetzt
`--wie-training` und nimmt Pollens Szene des Laufrezepts (`scene_walk.xml`, die Sohlen mit Priorität
1); die Zahlen der Tabelle sind nicht neu gemessen (die Versuchsnetze A und B gibt es nicht mehr).

Gemessen mit zwei Versuchsnetzen (Pollens Laufnetz, in Kern weitertrainiert; A auf der alten Physik,
B nach der Korrektur des Gelenkanschlags auf Vorwärtsgehen mit 0,3 m/s):

| Netz, Lauf | Kern | Pollen, Testszene | Pollen, nur Sohlen |
|---|---|---|---|
| A, drehen 1,0: gedreht in 8 s | 10,77 rad | 0,40 rad (Bein am Rumpf) | 10,67 rad |
| B, vor 0,2: Tempo | 0,279 m/s | 0,227 m/s | 0,290 m/s |
| B, vor 0,4: Tempo | 0,296 m/s | 0,125 m/s | 0,343 m/s |
| B, drehen 1,0: gedreht in 8 s | 6,81 rad | 3,07 rad | 6,31 rad |
| B, rück 0,2: Tempo | 0,121 m/s | 0,097 m/s | 0,118 m/s |
| B, stehen: Tempo | 0,182 m/s | 0,146 m/s | 0,199 m/s |

(Netz B geht auf jedes Kommando vorwärts: Es wurde nur auf ein Kommando geübt. Hier zählt, dass es in
beiden Simulatoren dasselbe tut.) Das SOLL nennt jetzt je Lauf, in wie vielen Ticks der Roboter sich
selbst berührt (`eigenkontakte`), und der Bericht führt es auf.

Was das für einen echten Roboter heißt: Dort stoßen Bein und Rumpf wirklich aneinander. Pollens
Training erfährt davon nur an Akkuhalter und Unterschenkeln, Kerns ebenso (`docs/walker.md`,
„Selbstkollision“).

### Was beim Laufen-Lernen kollidiert

`tools/referenz/kollisionen.py MICRODUCK_RL MJLAB KERN_LEHRER` baut Pollens Modell, wie das Lauftraining
es baut, und hält Kerns Ente dagegen; die CI rechnet es in jedem Lauf (`pollen-referenz.yml`, mjlab am
Stand aus `quelle.json`). Nichts davon ist abgeschrieben: Pollens `microduck_constants.py` läuft selbst
(der Roboter, den `microduck_velocity_env_cfg.py` nennt, sein `spec_fn`, seine `collisions`), mjlabs
`CollisionCfg.edit_spec` läuft selbst (mjlabs Paket lässt sich ohne Warp nicht laden; seine zwei Dateien
`utils/spec_config.py` und `utils/spec.py` laufen unverändert), MuJoCo übersetzt, und aus dem fertigen
Modell wird gelesen, welche Geome kollidieren können (MuJoCos Filter: `contype`/`conaffinity`, nie
zwei Geome eines Körpers, nie Eltern und Kind) und mit welcher Reibung (`mj_contactParam`).

Ergebnis (mjlab 1.3.0, MuJoCo 3.10.0, 14.12.2026): `robot_walk.xml` hat 75 Geome, 73 ohne Namen.
`edit_spec` ändert zwei, die Priorität der Sohlen von 0 auf 1. `spec.geom("")`, das `disable_other_geoms`
für alle unbenannten Geome aufruft, trifft ein einziges Geom (ein Lager am Rumpf, `contype` 0).

| Kollidierendes Geom | `contype` / `conaffinity` | `condim` | Priorität | Reibung |
|---|---|---|---|---|
| `trunk_base` / `power_support` (Akkuhalter) | 2 / 2 | 3 | 0 | 1 |
| `leg` / `leg` (linker Unterschenkel) | 2 / 2 | 3 | 0 | 1 |
| `leg_2` / `leg` (rechter Unterschenkel) | 2 / 2 | 3 | 0 | 1 |
| `ankle_left` / `left_foot_collision` | 1 / 1 | 3 | 1 | 1 |
| `ankle_right` / `right_foot_collision` | 1 / 1 | 3 | 1 | 1 |

Der Boden (`contype` 1) trifft die beiden Sohlen. Eigene Teile gegeneinander: Akkuhalter × linker
Unterschenkel, Akkuhalter × rechter Unterschenkel, Unterschenkel × Unterschenkel, Sohle × Sohle, jedes
mit Reibung 1 und `condim` 3.

Kern (`kern_lehrer --kollisionen --task velocity`: jede Form der Trainingsente mit Glied, Teil,
Kollisionskanälen, Reibung, Priorität, und die Gliederpaare, die nie kollidieren) muss erfüllen:
Den Boden berühren dieselben Teile, und dieselben Paare kollidieren mit derselben Reibung, nicht mehr und
nicht weniger. (Bis 29.12.2026 wurde, was Kern darüber hinaus kollidieren ließ, nur gezählt: 1741 Paare
von Formen zwischen 90 Gliederpaaren, Kerns eigene Druckteile und Gehäuse.) Dieselbe Rechnung prüft, dass
die Szene, die die anderen SOLL-Läufe für „wie im Training“ nehmen (`pollen_soll.py --wie-training`,
`belohnung_soll.py`: `scene_walk.xml` mit Sohlenpriorität 1), genau das kollidieren lässt, was das mit
mjlab gebaute Modell kollidieren lässt.

Stand vor dem 14.12.2026, mit derselben Rechnung gemessen: Der Akkuhalter fehlte Kern (beide Paare
mit ihm gingen hindurch), und Unterschenkel gegen Unterschenkel hatte Reibung 0 statt 1 – die Prüfung
schlägt auf diesem Stand mit genau diesen drei Zeilen fehl.

### Das Lauf- und das Aufstehrezept, Zahl für Zahl

`tools/referenz/rezept_soll.py MICRODUCK_RL MJLAB KERN_LEHRER [--task standup]` hält Pollens Konfiguration gegen das, womit Kern
trainiert (`kern_lehrer --rezept --task velocity`: die Zahlen, mit denen die Aufgabe selbst rechnet). Pollens Seite wird
ausgeführt, nicht abgelesen: mjlabs `make_velocity_env_cfg`, dann Pollens `make_microduck_velocity_env_cfg` und
`MicroduckRlCfg`, jede Klasse von mjlab dabei ein Datensatz ihrer Argumente. Verglichen werden PPO und Netze, die Kommandos,
jede Stufe jedes Lehrplans, Stöße, Reibung, Massen, Schwerpunkte samt Gliedern, Encoder- und IMU-Fehler, Rauschen, Start, Ende
und die Gewichte der Belohnungen. Ein Term, den die Prüfung nicht kennt, ist ein Fehler: Eine neuere Fassung des Rezepts geht
nicht unbemerkt durch. Nicht dabei: was vom Servo kommt (Reibung, Verspätung, Spannung, Rotor; das hält
`kern/tools/pollen_pruefen.py` am Profil), und die Formeln der Belohnungen (nächster Abschnitt).

Das Aufstehen (`--task standup`, seit 29.12.2026; davor prüfte das niemand): dazu die Mischung der Starts mit ihrem Lehrplan,
ihre Höhen, die Gelenke und das Rauschen des Sitzens, die Neigung, das Rollen der Rückenlage, die Körperbefehle mit ihren
unsymmetrischen Grenzen und die Lehrpläne von Stößen und Gewichten. Beim ersten Vergleich: 16 Einstellungen des Lerners, 86 Zahlen
an 33 Runden, kein Unterschied. In einer veränderten Kopie von Pollens Datei findet die Prüfung jede der vier Änderungen.

### Die Belohnungen des Laufrezepts in beiden Simulatoren

`tools/referenz/belohnung_soll.py` lässt ein Netz unter denselben Kommandos (stehen, vor 0,2 m/s,
drehen 0,5 rad/s) in Pollens Simulator (MuJoCo + BAM, der Roboter kollidiert wie im Lauftraining:
`scene_walk.xml`, oben „Was beim Laufen-Lernen kollidiert“) und in Kerns Aufgabe `velocity` laufen (`kern_lehrer --trace … --kommando
vx,vy,wz`). Auf Pollens Seite rechnet es jeden Anteil der Belohnung mit mjlabs Formeln (mjlab 1.3.0,
`tasks/velocity/mdp/rewards.py`) aus MuJoCos eigenen Größen, mit Pollens Gewichten. Es vergleicht je
Anteil die Summe über den Lauf; Grenze 15 % der größeren Summe oder 0,5 absolut (zwei Simulationen
eines Roboters: nahe, nicht gleich). Die CI rechnet es in jedem Lauf mit velstand. Gemessen
(6.12.2026, in beiden nur die Sohlen), vor 0,2, Pollen gegen Kern: Spurhalten linear 13,48 und 12,83,
Drehung 9,62 und 10,92, Luftzeit 12,12 und 12,96, aufrecht 18,97 und 19,12 – alle Anteile in allen
drei Läufen innerhalb der Grenze.

Ein in Kern trainiertes Netz prüft derselbe Lauf, von Hand gestartet mit dem Eingang `netz` (ein
Zweig mit `n.onnx`, etwa ein Trainingsergebnis `versuch/training-ergebnis-…`). Gemessen mit einem
Netz, das Kern noch mit Gehäusen und Schalen trainiert hatte: Es lag auf der Seite und rutschte, in
Kern aufrecht 0,52 und Luftzeit 28, bei Pollen aufrecht 4,8 und Luftzeit 0,1. Seitdem stoßen auch in
Kern beim Laufen nur die Sohlen an (`docs/lehrer.md` Abschnitt 10).

### Die Belohnungen des Aufstehrezepts in beiden Simulatoren

Das Aufstehrezept (`kern/src/lehrer/standup.cpp`, `docs/lehrer.md` Abschnitt 11) prüft
`tools/referenz/aufstehen_soll.py` in drei Schritten; die CI rechnet sie in jedem Lauf mit Pollens
`alpha_stand.onnx` (Schritt „Stand-up rewards“, Ausgabe `referenz/aufstehen.txt`, Kerns Läufe in
`referenz/aufstehen/`).

**1. Das Rezept kommt aus Pollens Datei.** Das Skript liest `microduck_standup_env_cfg.py` selbst: jeden
Belohnungsterm mit Funktion, Gewicht und Parametern, jeden Lehrplan mit seinen Stufen, die Parameter von
`set_random_ground_state`. Nichts davon ist abgeschrieben. Abgeschrieben sind nur die vier Terme, die das
Rezept aus mjlabs Laufaufgabe behält (`body_ang_vel`, `angular_momentum`, `dof_pos_limits` −1,
`action_rate_l2`; mjlab ist in der CI nicht ausgecheckt), und die Formeln selbst: Pollens `mdp.py` und
mjlabs `rewards.py` in numpy, jede unter dem Namen ihrer Funktion. Das ergibt 20 Terme – dieselben 20,
die Kern nennt.

**2. Die Formeln auf denselben Zuständen.** Kern lässt `alpha_stand` aus einem gehaltenen Start laufen
(`kern_lehrer --trace … --task standup --start S [--befehle] --runde N --zustand F`) und schreibt je Tick,
was seine Aufgabe liest (Rumpfhöhe, Lage, Geschwindigkeit, Gelenke, Aktion, Befehle, Servomomente,
Drehimpuls, Selbstkontakte), und jeden Anteil. Pollens Formeln auf **genau diesen Zuständen** müssen
Kerns Anteile ergeben, Tick für Tick: Zwischen beiden steht kein Simulator, also zählt keine
Abweichung der Bahnen. Grenze: 0,1 % des Anteils plus ein Millionstel seines größten Werts im Lauf
(Kern rechnet mit 32 Bit; gemessen weicht ein Anteil höchstens 0,011 % ab, dort, wo er durch null
geht). 18 Läufe zu 300 Ticks: aus allen fünf Starts in der letzten Lehrplanstufe (ab Runde 4000), je einmal im schlichten
Stand und einmal mit den Kopf- und Körperbefehlen des Rezepts, wie Kern sie zieht (sie müssen in den
Bereichen dieser Stufe liegen); dazu stehend mit Befehlen in jeder Runde, in der ein Lehrplan ein
Gewicht ändert (0, 500, 750, 1000, 1250, 1500, 2500, 3000).

Gemessen (13.12.2026): **alle 20 Terme in allen 18 Läufen gleich**; die größte Abweichung ist 0,08 der
Grenze (`height_stand_l1`). Jeder Term gab in mindestens einem Lauf etwas.

Was diese Läufe beweisen, misst das Skript selbst: Es ändert der Reihe nach jede der 62 Zahlen des
Rezepts, von denen eine Belohnung abhängt (Gewichte, jede Stufe eines gestuften Gewichts, Breiten, Tore),
um 5 % und verlangt, dass die Prüfung es merkt. **61 von 62 merkt sie.** Nicht: `max_height` von
`com_upward_velocity` (0,125 m) – der Rumpf von `alpha_stand` ist beim Aufsteigen nie darüber; Kern hat
die Zahl wie das Rezept (gelesen, nicht gerechnet). Ändert sich diese Liste, scheitert der Lauf.
**In `standup.cpp` ist damit kein Fehler in Formel, Gewicht, Vorzeichen, Tor, Einheit oder gestuftem
Gewicht gefunden.** (Mit einer festen Grenze von 2 · 10⁻⁶ je Tick, dem ersten Ansatz, blieben die
Gewichte der beiden kleinsten Terme unbemerkt, `angular_momentum` und `joint_torque_rate_l2`: Ihre
Anteile sind je Tick kleiner als diese Grenze. Deshalb hängt die Grenze jetzt am Term.) Auch die Starts
stimmen: Kerns gehaltene Starts sind die
von `set_random_ground_state` ohne Würfel (Gier 0, keine Neigung, kein Gelenkrauschen, Rückenlage 0 oder
90° gerollt). Bauch- und Rückenlage kommen 0,02° verdreht an (1,7 · 10⁻⁴ im Quaternion): Kern legt den
Rumpf über Eulerwinkel aus, und ±90° Nicken ist deren singuläre Lage. Und eine Kleinigkeit am Rand:
Kerns Home-Pose ist der Keyframe `STAND` aus Pollens Szene, Pollens Training und Skript zählen die
Gelenke von derselben Pose mit vier Nachkommastellen (`HOME_FRAME`, `DEFAULT_POSE`) – bis 4 · 10⁻⁵ rad
daneben.

**3. Die beiden Simulatoren.** Aus dem Zustand, in dem Kern startete, und unter Kerns Befehlen Tick für
Tick steht `alpha_stand` in Pollens Simulator auf (MuJoCo + BAM, `pollen_soll.run` mit Start und
Szene). Jeder Term wird aus MuJoCos eigenen Größen gerechnet, so wie mjlab sie liest: abgeleitete Größen
(Lage, Geschwindigkeit, Sensoren) einen Physikschritt alt, Gelenkwinkel aktuell (`ManagerBasedRlEnv.step`;
gemessen macht das 0,04 von 61 in der Summe einer Episode aus). Verglichen wird je Term die Summe über
die Episode (6 s), Grenze wie beim Laufrezept: 15 % der größeren Summe oder 0,5 absolut.

Der Roboter des SOLL ist der, auf dem das Rezept trainiert: `scene.xml`, also `robot_groundcontact.xml`.
(mjlabs `FULL_COLLISION` ändert daran nur die Priorität der Sohlen: Nachgerechnet mit mjlabs
`CollisionCfg.edit_spec` und MuJoCo 3.10.0 bleiben die unbenannten Kollisionsgeometrien, wie die XML sie
hat – `spec.geom("")` trifft nur die erste unbenannte Geometrie, und die kollidiert ohnehin nicht. Es
stoßen die Sohlen und acht Druckteile an.) Daneben, zum Lesen und nicht bewertet, Pollens Modell, in dem
jedes Teil kollidiert (`scene_allcollisions.xml`). Kerns Ente ist die des Rezepts
(`game::DuckCollisions::standup`; `tools/referenz/kollisionen.py --standup` hält sie Teil für Teil gegen
Pollens Modell: 10 Teile am Boden, 40 Paare).

Gemessen (15.12.2026), schlichter Stand, Summe aller Anteile über die Episode und über die erste
Sekunde, und wann der Rumpf endgültig oben ist (mindestens 0,10 m, höchstens 15°):

| Start | Episode: Rezept / **Kern** / alle Teile | erste Sekunde: Rezept / **Kern** / alle Teile | oben nach: Rezept / **Kern** / alle Teile |
|---|---|---|---|
| Bauch | 64,50 / **64,64** / 64,29 | 8,27 / **8,39** / 8,07 | 0,36 / **0,34** / 0,36 s |
| Rücken | 61,01 / **61,25** / 59,03 | 4,80 / **5,03** / 2,89 | 0,50 / **0,46** / 0,64 s |
| sitzend | 65,67 / **65,77** / 65,38 | 9,37 / **9,41** / 9,09 | 0,24 / **0,24** / 0,24 s |
| stehend | 67,53 / **67,57** / 67,53 | 11,28 / **11,27** / 11,28 | – |
| Seite | 63,30 / **63,23** / 59,15 | 7,06 / **7,04** / 3,02 | 0,34 / **0,34** / 0,72 s |

Mit Befehlen (Kopf bis 1,2 rad, Körper bis 14° und 2,8 cm): Bauch 56,41 / **56,42** / 56,09, Rücken
53,61 / **53,65** / 51,68, sitzend 53,67 / **53,71** / 53,51, stehend 65,98 / **66,00** / 61,28, Seite
61,45 / **61,63** / 56,76; wo am Ende ein Körperbefehl anliegt, steht die Neigung in allen dreien gleich
(9 bis 10°).

- **Über die Episode und in der ersten Sekunde: alle 20 Terme in allen zehn Läufen innerhalb der
  Grenze** gegen den Roboter des Rezepts. Die kleinen Terme haben dieselbe Größe, also dieselben
  Einheiten: `angular_momentum` −2,9 · 10⁻⁶ gegen −3,2 · 10⁻⁶ (Seite, mit Befehlen),
  `joint_torque_rate_l2` −8,4 · 10⁻⁵ gegen −8,8 · 10⁻⁵.
- **Der Aufstieg ist der des Rezepts.** Bis 14.12.2026 trug Kerns Aufsteh-Ente die eigenen Kollisionen
  (`scene`: Gehäuse und Polster am Boden, Rumpf und Kopf ohne Kontakt zu den Beinen). Damals gingen die
  Bahnen aus Rücken- und Seitenlage in der ersten Sekunde über die Grenze hinaus auseinander (oben nach
  0,62 gegen 0,50 und 0,34 s; erste Sekunde aus der Seite 5,11 gegen 7,06). Auf dem Roboter des Rezepts
  sind sie gleich: aus der Seite 0,34 gegen 0,34 s, erste Sekunde 7,04 gegen 7,06.
- **`self_collisions` unterscheidet die beiden Modelle Pollens:** Im Modell mit allen Teilen berührt beim
  Aufstehen der Kiefer den Hals, die Hüften und Oberschenkel den Rumpf (bis −1,44 je Episode), unter
  einem Kopfbefehl liegt der Kiefer 2,5 s am Hals (stehend mit Befehlen: −4,74). Im Roboter des Rezepts
  und in Kern gibt es diese Kontakte nicht.

**Was das nicht deckt.** (a) Die Bahnen sind nur in der letzten Lehrplanstufe verglichen; die früheren
Stufen prüft Schritt 2 an den Gewichten, nicht an Läufen in Pollens Simulator. (b) Nur die saubere Ente
aus gehaltenen Starts: nichts von der Variation (Massen, Servos, Rauschen, Stöße, Reibung der Sohlen),
keine gezogenen Starts (Gier, Neigung, Gelenkrauschen im Sitz, Rollwinkel dazwischen). (c) Die Lehrpläne,
die keine Gewichte sind – Mischung der Starts, Stoßstärke, Schwerpunktbereiche, Bereiche der Befehle –,
sind gegen Pollens Datei gelesen (gleich), nicht gerechnet; von den Befehlen prüft das Skript nur, dass
sie im Bereich ihrer Stufe liegen, nicht ihre Verteilung (30 % Null, Dauer 2 bis 5 s). (d) Die
Beobachtungen des Kritikers und was über Episodengrenzen bleibt (`joint_torque_rate_l2` und `gentle_rise`
tragen ihren letzten Wert in die nächste Episode, wie bei Pollen): gelesen, nicht gerechnet – jeder Lauf
hier ist eine Episode. (e) mjlab ruft einen Term mit Gewicht 0 nicht auf; Kern rechnet ihn und wiegt ihn
mit 0. In der einen Runde, in der `joint_torque_rate_l2` und `head_pose_bias` einsetzen (3000), beginnt
Pollens Gedächtnis dieser Terme deshalb bei null und Kerns nicht: ein Tick. (f) Das SOLL ist Pollens
CPU-Simulator; trainiert wird in MuJoCo Warp. (g) `alpha_stand` ist ein fertiges Netz, das in weniger
als einer Sekunde steht: Zustände, wie ein lernendes Netz sie durchläuft (langes Liegen, halbe
Aufstiege), kommen in Schritt 3 kaum vor; in Schritt 2 sind es die Ticks vor dem Stand. Die eine Zahl,
die es nie erreicht, nennt das Skript (`max_height`, oben).

### Offen

**Der umgefallene Roboter (Lauf „home“ nach 2 s) - gelöst (8.12.2026).** Die Drehgeschwindigkeit
des liegenden Rumpfs lag 43 % unter dem SOLL (IST 0,0157, SOLL 0,0277 rad/s). Gemessen (Bericht
„worauf der Roboter liegt“): Beide liegen auf denselben Gliedern mit denselben Kräften - Kopf 4,24
gegen 4,24 N, Sohlen je 1,5 N. Die Annahme, er liege in Kern auf anderen Formen, war falsch; der
Unterschied war die Achse: Um die Längsachse drehte Kern 0,0029, das SOLL 0,0197 rad/s. Pollens
Testszene (`scene.xml`) ist `robot_groundcontact.xml`: Außer den Sohlen berühren dort Akku, Hüften,
Beine, die beiden Kopfschalen und der Kieferrahmen den Boden, jedes Teil als seine Hülle nach
MuJoCos Punktregel. Den Kopf trägt der Kieferrahmen (`jaw`, 3,96 N) auf meist einem Punkt, auf dem
er kippelt. In Kern trug ihn eine Hülle um den ganzen Kopf auf zwei Punkten, einer Linie, und den
Kieferrahmen gab es als Kollider nicht. Jetzt sind diese acht Teile in Kern dieselben Hüllen mit
MuJoCos Punkten (`mujoco_constants.json` „schalen“): IST 0,0245, SOLL 0,0277 rad/s (11 %; x 0,0208
gegen 0,0197, y 0,0126 gegen 0,0193, z 0,0029 gegen 0,0027), mit Spiel 0,0283 gegen 0,0358 (21 %).
Die Ausnahmen in `toleranzen.json` sind entfernt. Dabei gefunden: Seit die Gehäuse MuJoCos Reibung 1
tragen, hielt Kern sie für Schnabelpolster und ließ sie ohne MuJoCos Kontaktgesetz berühren
(`DuckHullDef.kind` sagt es jetzt).

**Integration.** MuJoCos Euler-Schritt lässt einen fallenden Körper je Sekunde Fallzeit um g · dt / 2
= 24,5 mm/s voreilen. Kern tut das für den Roboter jetzt auch. Für alles andere in der Welt (Bälle,
Kisten) bleibt Box3Ds genauere Integration in Teilschritten.

**Rollschuhe mit Spiel.** Das Rollen-Modell des Trainings hat ebenfalls Spielgelenke; in Kern und
im SOLL fahren die Rollschuhe ohne (Pollens `scene_rollers.xml`).

**Was das für Kerns eigene Inhalte heißt.** Der Lauf „aufheben“ zeigt: In Pollens Simulator kommt
die Schnabelspitze ohne Spiel bis 27,7 mm über den Boden, mit Spiel bis 21,5 mm; in Kern ebenso
(27,7 und 21,5 mm), und sie ist 80 mm (mit Spiel 76 mm) vor dem Rumpf am tiefsten, zwischen Phase
0,30 und 0,375. Mit der alten Physik stand der Rumpf einige Millimeter zu tief, der Schnabel reichte
tiefer und kam näher an den Füßen herunter. Kerns Sockenhaufen, der Ort, an dem er liegen muss, und
der Zeitpunkt des Bisses waren an der alten Physik vermessen: In keinem Feld des Bissfensters
(`kern_lehrer --biss-fenster`) kommt die Socke jetzt mit hoch. Dasselbe gilt für die Netze, die Kern
selbst auf der alten Physik trainiert hat (Sprung, Spielen). Diese Inhalte müssen auf der richtigen
Physik neu vermessen und neu trainiert werden.

Die Socke ist neu vermessen (`docs/walker.md`, „Was der Schnabel greifen kann“): Die Polster des
Schnabels stehen am tiefsten Punkt senkrecht, 30 bis 33 mm über dem Boden. Der alte Haufen (3,4 cm)
kam nicht zwischen sie; die Socke ist jetzt ein Knäuel von 5,9 cm aus würfelförmigen Falten, und der
Biss hält an 53 von 176 Orten des Bissfensters (seit der Kieferrahmen kollidiert; vorher 33).

**Noch nicht verglichen:** die übrigen sieben Netze (Hinsetzen, Schießen, Rolle, Ducken auf Rollen
...). Das Aufstehen (`alpha_stand`) ist an seinen Belohnungen verglichen (oben), nicht in den Größen
des Berichts (`vergleich.py`).
